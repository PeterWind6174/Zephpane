#include "api/make_ref_counted.h"
#include "api/video/i420_buffer.h"
#include "avc.h"
#include "api/video/i010_buffer.h"
#include "chroma.h"
#include "peer.h"
#include "common_video/h264/h264_common.h"
#include "libyuv.h"
#include "modules/video_coding/include/video_error_codes.h"
#include <VideoToolbox/VideoToolbox.h>
#include <atomic>
#include <iostream>
#include <utility>

namespace zeph {
namespace {
using Bytes = std::vector<uint8_t>;
namespace h264 = w::H264;
template <typename T> struct Owned {
  T value{};
  Owned() = default;
  Owned(const Owned &) = delete;
  ~Owned() { reset(); }
  void reset(T next = nullptr) {
    if (value)
      CFRelease(value);
    value = next;
  }
};
// VideoToolbox already owns a video-range NV12 image. Keep that image
// alive until WebRTC releases the last reference. Display can consume its
// two planes directly without materializing an intermediate I420 image.
class DecoderPixels : public w::NV12BufferInterface {
  CVPixelBufferRef surface;

public:
  explicit DecoderPixels(CVPixelBufferRef locked)
      : surface(CVPixelBufferRetain(locked)) {}
  ~DecoderPixels() override {
    CVPixelBufferUnlockBaseAddress(surface, kCVPixelBufferLock_ReadOnly);
    CVPixelBufferRelease(surface);
  }
  int width() const override { return int(CVPixelBufferGetWidth(surface)); }
  int height() const override { return int(CVPixelBufferGetHeight(surface)); }
  int StrideY() const override {
    return int(CVPixelBufferGetBytesPerRowOfPlane(surface, 0));
  }
  int StrideUV() const override {
    return int(CVPixelBufferGetBytesPerRowOfPlane(surface, 1));
  }
  const uint8_t *DataY() const override {
    return static_cast<const uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(surface, 0));
  }
  const uint8_t *DataUV() const override {
    return static_cast<const uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(surface, 1));
  }
  w::scoped_refptr<w::I420BufferInterface> ToI420() override {
    auto image = w::I420Buffer::Create(width(), height());
    if (libyuv::NV12ToI420(DataY(), StrideY(), DataUV(), StrideUV(),
                           image->MutableDataY(), image->StrideY(),
                           image->MutableDataU(), image->StrideU(),
                           image->MutableDataV(), image->StrideV(), width(), height()))
      return nullptr;
    return image;
  }
};

struct Picture {
  w::scoped_refptr<w::VideoFrameBuffer> pixels;
};

class HardwareDecoder final : public w::VideoDecoder {
  Owned<CMVideoFormatDescriptionRef> format;
  Owned<VTDecompressionSessionRef> session;
  w::DecodedImageCallback *listener{};
  Bytes vps, sps, pps;
  const bool hevc, ten;
  std::atomic_bool hardware{};
  bool needKey = true;
  // The submitting thread waits for the callback before releasing the sample
  // or returning to WebRTC. The callback never enters a WebRTC queue.
  static void picture(void *owner, void *context, OSStatus status, VTDecodeInfoFlags,
                      CVImageBufferRef buffer, CMTime, CMTime) {
    const bool high = static_cast<HardwareDecoder *>(owner)->ten;
    if (status || !context || !buffer ||
        CVPixelBufferGetPlaneCount(buffer) != 2 ||
        CVPixelBufferGetPixelFormatType(buffer) !=
            (high ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange :
                    kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange))
      return;
    size_t w1 = CVPixelBufferGetWidth(buffer),
           h = CVPixelBufferGetHeight(buffer);
    if (!w1 || !h || w1 > 8192 || h > 8192 || w1 * h > 16777216 ||
        CVPixelBufferGetHeightOfPlane(buffer, 0) < h ||
        CVPixelBufferGetWidthOfPlane(buffer, 0) < w1 ||
        CVPixelBufferGetHeightOfPlane(buffer, 1) < (h + 1) / 2 ||
        CVPixelBufferGetWidthOfPlane(buffer, 1) < (w1 + 1) / 2)
      return;
    if (CVPixelBufferLockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly) !=
        kCVReturnSuccess)
      return;
    if (high) {
      const auto pitchY = CVPixelBufferGetBytesPerRowOfPlane(buffer, 0);
      const auto pitchUV = CVPixelBufferGetBytesPerRowOfPlane(buffer, 1);
      const auto y = static_cast<const uint16_t *>(CVPixelBufferGetBaseAddressOfPlane(buffer, 0));
      const auto uv = static_cast<const uint16_t *>(CVPixelBufferGetBaseAddressOfPlane(buffer, 1));
      if (!(w1 & 1) && !(h & 1) && y && uv && pitchY >= w1 * 2 && pitchUV >= w1 * 2) {
        auto planes = w::I010Buffer::Create(int(w1), int(h));
        if (!libyuv::P010ToI010(y, int(pitchY / 2), uv, int(pitchUV / 2),
                                planes->MutableDataY(), planes->StrideY(),
                                planes->MutableDataU(), planes->StrideU(),
                                planes->MutableDataV(), planes->StrideV(), int(w1), int(h)))
          static_cast<Picture *>(context)->pixels = std::move(planes);
      }
      CVPixelBufferUnlockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly);
      return;
    }
    auto image = w::make_ref_counted<DecoderPixels>(buffer);
    if (image->DataY() && image->DataUV() &&
        image->StrideY() >= int(w1) && image->StrideUV() >= int((w1 + 1) & ~size_t(1)))
      static_cast<Picture *>(context)->pixels = std::move(image);
  }
  void shutdown() {
    if (session.value) {
      VTDecompressionSessionInvalidate(session.value);
      session.reset();
    }
    hardware.store(false);
    format.reset();
    needKey = true;
  }
  bool create() {
    shutdown();
    if (sps.empty() || pps.empty())
      return false;
    const uint8_t *data[] = {vps.data(), sps.data(), pps.data()};
    const size_t sizes[] = {vps.size(), sps.size(), pps.size()};
    if (hevc) {
      if (vps.empty() || CMVideoFormatDescriptionCreateFromHEVCParameterSets(
              kCFAllocatorDefault, 3, data, sizes, 4, nullptr, &format.value))
        return false;
    } else if (CMVideoFormatDescriptionCreateFromH264ParameterSets(
                   kCFAllocatorDefault, 2, data + 1, sizes + 1, 4, &format.value)) {
      return false;
    }
    auto size = CMVideoFormatDescriptionGetDimensions(format.value);
    if (size.width < 1 || size.height < 1 || size.width > 8192 ||
        size.height > 8192 || int64_t(size.width) * size.height > 16777216)
      return false;
    Owned<CFMutableDictionaryRef> spec, attrs;
    for (auto dict : {&spec, &attrs}) {
      dict->value =
          CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
                                    &kCFTypeDictionaryValueCallBacks);
      if (!dict->value)
        return false;
    }
    CFDictionarySetValue(
        spec.value,
        kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder,
        kCFBooleanTrue);
    int32_t type = ten ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
                       : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    Owned<CFNumberRef> pixelFormat;
    pixelFormat.value = CFNumberCreate(nullptr, kCFNumberSInt32Type, &type);
    if (!pixelFormat.value)
      return false;
    CFDictionarySetValue(attrs.value, kCVPixelBufferPixelFormatTypeKey,
                         pixelFormat.value);
    VTDecompressionOutputCallbackRecord cb{picture, this};
    auto status = VTDecompressionSessionCreate(
        nullptr, format.value, spec.value, attrs.value, &cb, &session.value);
    if (status) {
      std::cerr << "vt-create status=" << status << "\n";
      return false;
    }
    VTSessionSetProperty(session.value, kVTDecompressionPropertyKey_RealTime,
                         kCFBooleanTrue);
    Owned<CFTypeRef> active;
    if (VTSessionCopyProperty(
            session.value,
            kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder,
            nullptr, &active.value) ||
        !active.value || !CFEqual(active.value, kCFBooleanTrue)) {
      shutdown();
      return false;
    }
    hardware.store(true);
    std::cerr << "vt-decoder hardware=1 size=" << size.width << "x"
              << size.height << "\n";
    return true;
  }

public:
  explicit HardwareDecoder(bool h265 = false, bool main10 = false) : hevc(h265), ten(main10) {}
  ~HardwareDecoder() override { shutdown(); }
  bool Configure(const Settings &s) override {
    shutdown();
    vps.clear();
    sps.clear();
    pps.clear();
    return s.codec_type() == (hevc ? w::kVideoCodecH265 : w::kVideoCodecH264);
  }
  int32_t RegisterDecodeCompleteCallback(w::DecodedImageCallback *cb) override {
    listener = cb;
    return WEBRTC_VIDEO_CODEC_OK;
  }
  int32_t Release() override {
    shutdown();
    vps.clear();
    sps.clear();
    pps.clear();
    return WEBRTC_VIDEO_CODEC_OK;
  }
  DecoderInfo GetDecoderInfo() const override {
    DecoderInfo info;
    info.implementation_name = "VideoToolbox";
    info.is_hardware_accelerated = hardware.load();
    return info;
  }
  int32_t Decode(const w::EncodedImage &image, int64_t) override {
    if (!listener || !image.data() || !image.size() ||
        image.size() > 16 * 1024 * 1024)
      return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
    auto nals = h264::FindNaluIndices({image.data(), image.size()});
    if (nals.empty() || nals.size() > 4096)
      return WEBRTC_VIDEO_CODEC_ERROR;
    bool changed = false, idr = false, slice = false;
    Bytes sample;
    sample.reserve(image.size() + nals.size());
    for (auto &nal : nals) {
      auto n = nal.payload_size;
      if (!n)
        continue;
      auto p = image.data() + nal.payload_start_offset;
      if (hevc && n < 2)
        return WEBRTC_VIDEO_CODEC_ERROR;
      const int type = hevc ? int((*p >> 1) & 63) : int(h264::ParseNaluType(*p));
      const bool isVps = hevc && type == 32;
      const bool isSps = hevc ? type == 33 : type == h264::kSps;
      const bool isPps = hevc ? type == 34 : type == h264::kPps;
      if (isVps || isSps || isPps) {
        if (n > 65535)
          return WEBRTC_VIDEO_CODEC_ERROR;
        auto &prev = isVps ? vps : isSps ? sps : pps;
        if (!std::equal(prev.begin(), prev.end(), p, p + n)) {
          prev.assign(p, p + n);
          changed = true;
        }
        continue;
      }
      if (hevc ? (type == 35 || type == 38) : (type == h264::kAud || type == h264::kFiller))
        continue;
      idr |= hevc ? (type >= 16 && type <= 21) : (type == h264::kIdr);
      slice |= hevc ? type <= 31 : type == h264::kSlice;
      for (int i = 24; i >= 0; i -= 8)
        sample.push_back(uint8_t(n >> i));
      sample.insert(sample.end(), p, p + n);
    }
    if (changed)
      shutdown();
    if (!idr && !slice)
      return WEBRTC_VIDEO_CODEC_NO_OUTPUT;
    if (needKey && !idr)
      return WEBRTC_VIDEO_CODEC_ERROR;
    if (!session.value && !create())
      return WEBRTC_VIDEO_CODEC_ERROR;
    Owned<CMBlockBufferRef> block;
    Owned<CMSampleBufferRef> buffer;
    size_t n = sample.size();
    if (CMBlockBufferCreateWithMemoryBlock(nullptr, sample.data(), n,
                                           kCFAllocatorNull, nullptr, 0, n, 0,
                                           &block.value) ||
        CMSampleBufferCreateReady(nullptr, block.value, format.value, 1, 0,
                                  nullptr, 1, &n, &buffer.value))
      return WEBRTC_VIDEO_CODEC_ERROR;
    Picture decoded;
    VTDecodeInfoFlags flags{};
    auto decode = VTDecompressionSessionDecodeFrame(
        session.value, buffer.value, kVTDecodeFrame_1xRealTimePlayback,
        &decoded, &flags);
    auto wait = VTDecompressionSessionWaitForAsynchronousFrames(session.value);
    if (decode || wait || !decoded.pixels) {
      if (decode == kVTInvalidSessionErr || wait)
        shutdown();
      needKey = true;
      return WEBRTC_VIDEO_CODEC_ERROR;
    }
    needKey = false;
    auto frame = w::VideoFrame::Builder()
                     .set_video_frame_buffer(decoded.pixels)
                     .set_rtp_timestamp(image.RtpTimestamp())
                     .set_ntp_time_ms(image.NtpTimeMs())
                     .build();
    return listener->Decoded(frame);
  }
};
} // namespace
std::unique_ptr<w::VideoDecoder> Avc::CreateDecoder(const w::SdpVideoFormat &) {
  return std::make_unique<HardwareDecoder>();
}
std::unique_ptr<w::VideoDecoder> Hevc::CreateDecoder(const w::SdpVideoFormat &format) {
  return std::make_unique<HardwareDecoder>(true, main10(format));
}
VideoCapabilities videoCapabilities() {
  // A successful hardware-only session is still required at the negotiated
  // profile and resolution, with the first-frame watchdog as the last check.
  static const bool hardware = VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC);
  static const bool avc = VTIsHardwareDecodeSupported(kCMVideoCodecType_H264);
  return {hardware, hardware, !Chroma::SupportedFormats().empty(), avc};
}
} // namespace zeph
