#include "api/video_codecs/video_codec.h"
#include "avc.h"
#include "chroma.h"
#include "peer.h"
#include "common_video/h264/h264_common.h"
#include "libyuv.h"
#include "media-scheduling.h"
#include "modules/video_coding/include/video_codec_interface.h"
#include "modules/video_coding/include/video_error_codes.h"
#include "video-policy.h"
#include "video-trace.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <codecapi.h>
#include <deque>
#include <iostream>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <strmif.h>
#include <thread>
#include <utility>
#include <windows.h>
#include <winsock2.h>
#include <wrl/client.h>

namespace zeph {
namespace {
using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
namespace h264 = w::H264;
void check(HRESULT status) {
  if (FAILED(status))
    throw status;
}
struct Catalog {
  IMFActivate **list{};
  UINT32 count{};
  ~Catalog() {
    for (UINT32 i = 0; i < count; ++i)
      list[i]->Release();
    CoTaskMemFree(list);
  }
};
class Map {
  IMFMediaBuffer *buffer;

public:
  BYTE *data{};
  DWORD length{}, capacity{};
  explicit Map(IMFMediaBuffer *p) : buffer(p) {
    check(p->Lock(&data, &capacity, &length));
  }
  ~Map() { buffer->Unlock(); }
  Map(const Map &) = delete;
};
ComPtr<IMFSample> storage(DWORD size) {
  ComPtr<IMFSample> result;
  ComPtr<IMFMediaBuffer> buffer;
  check(MFCreateSample(&result));
  check(MFCreateMemoryBuffer(size, &buffer));
  check(result->AddBuffer(buffer.Get()));
  return result;
}
struct Sample {
  int64_t position, capture, ntp;
  uint32_t rtp;
  bool forced;
};
class HardwareEncoder final : public w::VideoEncoder {
  const bool hevc, ten;
  w::EncodedImageCallback *output{};
  ComPtr<IMFActivate> active;
  ComPtr<IMFTransform> codec;
  ComPtr<ICodecAPI> options;
  ComPtr<IMFMediaEventGenerator> events;
  MFT_OUTPUT_STREAM_INFO stream{};
  ComPtr<IMFMediaBuffer> outputBytes;
  std::deque<Sample> pending;
  UINT32 width{}, height{}, fps{}, rate{}, inputs{}, outputs{};
  bool com{}, mf{}, paused{}, first{}, recoverKey{}, skipNext{};
  bool longGop{}, resetGop{};
  unsigned missedKeys{};
  KeyframeRequests requests;
  std::atomic_bool accelerated{};
  const char *operation = "start";
  bool set(const GUID &name, uint32_t value, bool boolean = false) {
    if (!options)
      return false;
    VARIANT v{};
    if (boolean) {
      v.vt = VT_BOOL;
      v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
    } else {
      v.vt = VT_UI4;
      v.ulVal = value;
    }
    // S_FALSE is a read-only property, not an applied setting.
    return options->SetValue(&name, &v) == S_OK;
  }
  bool requestKey() {
    return set(CODECAPI_AVEncVideoForceKeyFrame, 1) ||
           set(CODECAPI_AVEncVideoForceKeyFrame, 1, true);
  }
  ComPtr<IMFMediaType> media(bool compressed) {
    ComPtr<IMFMediaType> result;
    check(MFCreateMediaType(&result));
    check(result->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    check(result->SetGUID(MF_MT_SUBTYPE, compressed
        ? (hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264)
        : (ten ? MFVideoFormat_P010 : MFVideoFormat_NV12)));
    if (ten) {
      check(result->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT2020));
      check(result->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_2084));
      check(result->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT2020_10));
      check(result->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235));
    }
    check(MFSetAttributeSize(result.Get(), MF_MT_FRAME_SIZE, width, height));
    check(MFSetAttributeRatio(result.Get(), MF_MT_FRAME_RATE, fps, 1));
    check(MFSetAttributeRatio(result.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
    check(
        result->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
    if (compressed) {
      check(result->SetUINT32(MF_MT_AVG_BITRATE, rate));
      const UINT32 profile = hevc
          ? UINT32(ten ? eAVEncH265VProfile_Main_420_10 : eAVEncH265VProfile_Main_420_8)
          : UINT32(eAVEncH264VProfile_Base);
      check(result->SetUINT32(MF_MT_MPEG2_PROFILE, profile));
    } else {
      const UINT32 pitch = ten ? width * 2 : width;
      check(result->SetUINT32(MF_MT_DEFAULT_STRIDE, pitch));
      check(result->SetUINT32(MF_MT_SAMPLE_SIZE, pitch * height * 3 / 2));
      check(result->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE));
      check(result->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE));
    }
    return result;
  }
  void start(IMFActivate *device, bool interactive, bool &retryDefault) {
    operation = "activate";
    active = device;
    check(active->ActivateObject(IID_PPV_ARGS(&codec)));
    ComPtr<IMFAttributes> attributes;
    check(codec->GetAttributes(&attributes));
    check(attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE));
    attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
    check(codec.As(&events));
    codec.As(&options);
    set(CODECAPI_AVLowLatencyMode, 1, true);
    set(CODECAPI_AVEncCommonRealTime, 1, true);
    set(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR);
    set(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
    // CODECAPI_AVEncCommonBufferSize is in bytes. Keep ~5 frames of headroom
    // with a 256 KiB floor so low initial BWE never crushes desktop text QP.
    const unsigned vbvBytes = unsigned(std::clamp<uint64_t>(
        uint64_t(videoBufferBits(rate, fps)) / 8, 262144u, 2097152u));
    const bool buffered = interactive && set(CODECAPI_AVEncCommonBufferSize, vbvBytes);
    const bool fast = interactive && set(CODECAPI_AVEncCommonQualityVsSpeed, 50);
    retryDefault = buffered || fast;
    const bool forceSupported =
        options &&
        options->IsSupported(&CODECAPI_AVEncVideoForceKeyFrame) == S_OK;
    unsigned gop =
        avcGopFrames(fps, width, height, interactive, forceSupported);
    bool applied = set(CODECAPI_AVEncMPVGOPSize, gop);
    // Drivers can cap the picture count. Don't go below the short GOP.
    while (!applied && gop > fps * 2) {
      gop = std::max(fps * 2, gop / 2);
      applied = set(CODECAPI_AVEncMPVGOPSize, gop);
    }
    longGop = applied && gop > fps * 2;
    retryDefault |= longGop;
    operation = "output-type";
    auto out = media(true);
    check(codec->SetOutputType(0, out.Get(), 0));
    operation = "input-type";
    auto in = media(false);
    check(codec->SetInputType(0, in.Get(), 0));
    check(codec->GetOutputStreamInfo(0, &stream));
    operation = "begin";
    check(codec->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0));
    check(codec->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
    operation = "first-key";
    if (!requestKey() && longGop)
      throw HRESULT(E_FAIL);
    inputs = outputs = 0;
    first = true;
    recoverKey = skipNext = resetGop = false;
    missedKeys = 0;
    requests = {};
    accelerated.store(true);
    std::cerr << "mft-encoder hardware=1 size=" << width << "x" << height
              << " fps=" << fps << " gop_requested=" << gop
              << " gop_set=" << applied << " force_supported=" << forceSupported
              << " vbv_bytes=" << (buffered ? vbvBytes : 0) << " fast=" << fast
              << "\n";
  }
  void close() {
    accelerated.store(false);
    if (codec) {
      codec->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
      codec->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
    }
    outputBytes.Reset();
    events.Reset();
    options.Reset();
    codec.Reset();
    if (active)
      active->ShutdownObject();
    active.Reset();
    pending.clear();
    inputs = outputs = 0;
  }
  bool event() {
    operation = "event";
    ComPtr<IMFMediaEvent> ev;
    auto hr = events->GetEvent(MF_EVENT_FLAG_NO_WAIT, &ev);
    if (hr == MF_E_NO_EVENTS_AVAILABLE)
      return false;
    check(hr);
    HRESULT status{};
    check(ev->GetStatus(&status));
    check(status);
    MediaEventType type{};
    check(ev->GetType(&type));
    if (type == METransformNeedInput)
      ++inputs;
    if (type == METransformHaveOutput)
      ++outputs;
    if (type == MEError)
      throw HRESULT(E_FAIL);
    return true;
  }
  void deliver() {
    --outputs;
    operation = "output";
    ComPtr<IMFSample> sample;
    if (!(stream.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)) {
      // ProcessOutput is synchronous here and EncodedImage takes a copy.
      // Keep a fresh sample (time/flags) but reuse its large payload. Input
      // frames stay independently allocated for asynchronous transforms.
      if (!outputBytes)
        check(MFCreateMemoryBuffer(
            std::max<DWORD>(stream.cbSize, width * height * 2), &outputBytes));
      check(outputBytes->SetCurrentLength(0));
      check(MFCreateSample(&sample));
      check(sample->AddBuffer(outputBytes.Get()));
    }
    MFT_OUTPUT_DATA_BUFFER out{};
    out.pSample = sample.Get();
    DWORD status = 0;
    auto hr = codec->ProcessOutput(0, 1, &out, &status);
    if (out.pEvents)
      out.pEvents->Release();
    if (sample.Get() != out.pSample)
      sample.Attach(out.pSample);
    if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
      return;
    check(hr);
    if (!sample || pending.empty())
      throw HRESULT(E_UNEXPECTED);
    LONGLONG pos{};
    if (SUCCEEDED(sample->GetSampleTime(&pos))) {
      while (pending.size() > 1 && pending[1].position <= pos) {
        pending.pop_front();
        output->OnDroppedFrame(
            w::EncodedImageCallback::DropReason::kDroppedByEncoder);
      }
    }
    auto token = pending.front();
    pending.pop_front();
    operation = "access-unit";
    ComPtr<IMFMediaBuffer> buffer;
    check(sample->ConvertToContiguousBuffer(&buffer));
    Map view(buffer.Get());
    if (!view.length || view.length > 16u * 1024 * 1024)
      throw HRESULT(E_INVALIDARG);
    auto indices = h264::FindNaluIndices({view.data, view.length});
    bool idr = false, slice = false;
    for (const auto &n : indices)
      if (n.payload_size) {
        auto byte = view.data[n.payload_start_offset];
        if (hevc) {
          const int type = (byte >> 1) & 63;
          idr |= type >= 16 && type <= 21;
          slice |= type <= 31;
        } else {
          auto type = h264::ParseNaluType(byte);
          idr |= type == h264::kIdr;
          slice |= type == h264::kSlice;
        }
      }
    if (!idr && !slice)
      throw HRESULT(MF_E_INVALIDMEDIATYPE);
    w::EncodedImage image;
    image.SetEncodedData(w::EncodedImageBuffer::Create(view.data, view.length));
    image.SetRtpTimestamp(token.rtp);
    image.capture_time_ms_ = token.capture;
    image.ntp_time_ms_ = token.ntp;
    image._encodedWidth = width;
    image._encodedHeight = height;
    image.SetFrameType(idr ? w::VideoFrameType::kVideoFrameKey
                           : w::VideoFrameType::kVideoFrameDelta);
    w::CodecSpecificInfo info{};
    info.codecType = hevc ? w::kVideoCodecH265 : w::kVideoCodecH264;
    if (!hevc)
      info.codecSpecific.H264 = {w::H264PacketizationMode::NonInterleaved,
                                 w::kNoTemporalIdx, false, idr};
    traceVideo("encoded", " rtp=", token.rtp, " bytes=", view.length,
               " key=", idr, " bps=", rate, " fps=", fps);
    // The sender can reject a frame when the transport pauses or the
    // transceiver closes. The MFT already produced a valid access unit.
    // Keep it alive, but never predict a frame from a rejected reference.
    auto delivered = output->OnEncodedImage(image, &info);
    if (delivered.error != w::EncodedImageCallback::Result::OK) {
      recoverKey = true;
      traceVideo("send-rejected", " rtp=", token.rtp);
    } else {
      skipNext = delivered.drop_next_frame;
      if (idr) {
        requests.delivered(Clock::now());
        recoverKey = false;
        missedKeys = 0;
        resetGop = false;
      } else if (longGop && (token.forced || missedKeys) && ++missedKeys >= 3) {
        // Some MFTs accept ForceKeyFrame but ignore it. Check actual NALs.
        resetGop = true;
      }
    }
  }
  void wait(bool wantsInput) {
    // Poll on the dedicated WebRTC encoder queue, never the input loop.
    // Some transforms need an extra frame before producing the first output.
    auto start = Clock::now();
    auto deadline = start + (first ? 800ms : 160ms);
    while (Clock::now() < deadline) {
      if (outputs) {
        deliver();
        continue;
      }
      if (wantsInput && inputs)
        return;
      if (!wantsInput &&
          (pending.empty() ||
           (inputs && Clock::now() - start > 16ms && pending.size() < 4)))
        return;
      if (!event()) {
        if (Clock::now() - start < 2ms)
          SwitchToThread();
        else
          std::this_thread::sleep_for(1ms);
      }
    }
    operation = wantsInput ? "input-timeout" : "output-timeout";
    throw HRESULT(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
  }

public:
  explicit HardwareEncoder(bool h265 = false, bool main10 = false) : hevc(h265), ten(main10) {}
  ~HardwareEncoder() override { Release(); }
  int32_t RegisterEncodeCompleteCallback(w::EncodedImageCallback *cb) override {
    output = cb;
    return WEBRTC_VIDEO_CODEC_OK;
  }
  int InitEncode(const w::VideoCodec *cfg, const Settings &) override try {
    Release();
    if (!cfg || cfg->codecType != (hevc ? w::kVideoCodecH265 : w::kVideoCodecH264) ||
        cfg->width < 64 ||
        cfg->height < 64 || (cfg->width | cfg->height) & 1 ||
        cfg->width > 4096 || cfg->height > 4096 ||
        size_t(cfg->width) * cfg->height > 4096u * 2304)
      return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
    width = cfg->width;
    height = cfg->height;
    fps = std::clamp(cfg->maxFramerate, 1u, 120u);
    rate = std::clamp(cfg->startBitrate, 128u, 64000u) * 1000;
    paused = false;
    operation = "startup";
    auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (hr != RPC_E_CHANGED_MODE)
      check(hr);
    com = SUCCEEDED(hr);
    check(MFStartup(MF_VERSION));
    mf = true;
    Catalog devices;
    MFT_REGISTER_TYPE_INFO input{MFMediaType_Video, ten ? MFVideoFormat_P010 : MFVideoFormat_NV12};
    MFT_REGISTER_TYPE_INFO encoded{MFMediaType_Video, hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264};
    operation = "enumerate";
    check(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER,
                    MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
                    &input, &encoded, &devices.list, &devices.count));
    for (UINT32 i = 0; i < devices.count; ++i) {
      bool interactive = cfg->mode == w::VideoCodecMode::kRealtimeVideo;
      for (;;) {
        bool retryDefault = false;
        try {
          start(devices.list[i], interactive, retryDefault);
          return WEBRTC_VIDEO_CODEC_OK;
        } catch (HRESULT status) {
          std::cerr << "mft skipped stage=" << operation << " status=" << status
                    << " retry_default=" << retryDefault << "\n";
          close();
          if (!retryDefault || !interactive)
            break;
          // Some drivers accept a longer GOP but reject the media type
          // or cannot request a key once streaming has begun.
          interactive = false;
        }
      }
    }
    throw HRESULT(MF_E_TOPO_CODEC_NOT_FOUND);
  } catch (HRESULT status) {
    std::cerr << "mft unavailable stage=" << operation << " status=" << status
              << "\n";
    Release();
    return WEBRTC_VIDEO_CODEC_ERROR;
  }
  int32_t Release() override {
    close();
    if (mf) {
      MFShutdown();
      mf = false;
    }
    if (com) {
      CoUninitialize();
      com = false;
    }
    return WEBRTC_VIDEO_CODEC_OK;
  }
  int32_t Encode(const w::VideoFrame &frame,
                 const std::vector<w::VideoFrameType> *types) override try {
    if (!codec || !output)
      return WEBRTC_VIDEO_CODEC_UNINITIALIZED;
    if (paused) {
      output->OnDroppedFrame(
          w::EncodedImageCallback::DropReason::kDroppedByMediaOptimizations);
      return WEBRTC_VIDEO_CODEC_OK;
    }
    MediaThread scheduling;
    const auto pixels = frame.video_frame_buffer();
    if (!pixels || pixels->width() != width || pixels->height() != height)
      return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
    wait(true);
    const bool key = recoverKey || (types && std::find(types->begin(), types->end(),
        w::VideoFrameType::kVideoFrameKey) != types->end());
    if (std::exchange(skipNext, false) && !first && !key) {
      output->OnDroppedFrame(w::EncodedImageCallback::DropReason::kDroppedByMediaOptimizations);
      return WEBRTC_VIDEO_CODEC_OK;
    }
    bool forced = first;
    if (!first && !resetGop && requests.take(Clock::now(), key)) {
      forced = requestKey();
      resetGop = !forced && longGop;
      recoverKey = !forced;
    }
    if (resetGop) {
      // Restart once with conservative settings. Restore a decodable
      // reference immediately instead of waiting up to a minute.
      auto device = active;
      for (size_t i = 0; i < pending.size(); ++i)
        output->OnDroppedFrame(w::EncodedImageCallback::DropReason::kDroppedByEncoder);
      close();
      bool retry = false;
      start(device.Get(), false, retry);
      wait(true);
      forced = true;
    }
    operation = "sample";
    DWORD bytes = width * height * 3 / (ten ? 1 : 2);
    auto sample = storage(bytes);
    ComPtr<IMFMediaBuffer> buffer;
    check(sample->GetBufferByIndex(0, &buffer));
    {
      Map dest(buffer.Get());
      if (dest.capacity < bytes)
        throw HRESULT(E_INVALIDARG);
      if (ten) {
        if (pixels->type() != w::VideoFrameBuffer::Type::kI010)
          throw HRESULT(MF_E_INVALIDMEDIATYPE);
        const auto *yuv = pixels->GetI010();
        auto words = reinterpret_cast<uint16_t *>(dest.data);
        if (!yuv || libyuv::I010ToP010(yuv->DataY(), yuv->StrideY(), yuv->DataU(),
                                       yuv->StrideU(), yuv->DataV(), yuv->StrideV(),
                                       words, width, words + width * height, width,
                                       width, height))
          throw HRESULT(E_INVALIDARG);
      } else if (pixels->type() == w::VideoFrameBuffer::Type::kNV12) {
        const auto *nv = pixels->GetNV12();
        if (libyuv::NV12Copy(nv->DataY(), nv->StrideY(), nv->DataUV(), nv->StrideUV(),
                             dest.data, width, dest.data + width * height, width,
                             width, height))
          throw HRESULT(E_INVALIDARG);
      } else {
        const auto yuv = pixels->ToI420();
        if (!yuv || yuv->width() != width || yuv->height() != height ||
            libyuv::I420ToNV12(yuv->DataY(), yuv->StrideY(), yuv->DataU(),
                               yuv->StrideU(), yuv->DataV(), yuv->StrideV(),
                               dest.data, width, dest.data + width * height,
                               width, width, height))
          throw HRESULT(E_INVALIDARG);
      }
    }
    check(buffer->SetCurrentLength(bytes));
    LONGLONG timestamp = frame.timestamp_us() * 10;
    check(sample->SetSampleTime(timestamp));
    check(sample->SetSampleDuration(10000000 / fps));
    operation = "encode";
    check(codec->ProcessInput(0, sample.Get(), 0));
    inputs--;
    pending.push_back({timestamp, frame.timestamp_us() / 1000,
                       frame.ntp_time_ms(), frame.rtp_timestamp(), forced});
    wait(false);
    traceVideo("return", " rtp=", frame.rtp_timestamp(),
               " pending=", pending.size());
    first = false;
    return WEBRTC_VIDEO_CODEC_OK;
  } catch (HRESULT status) {
    std::cerr << "mft failed stage=" << operation << " status=" << status
              << "\n";
    close();
    return WEBRTC_VIDEO_CODEC_ERROR;
  }
  void SetRates(const RateControlParameters &p) override {
    auto next = p.bitrate.get_sum_bps();
    paused = !next;
    if (!paused && next != rate) {
      const bool applied = set(CODECAPI_AVEncCommonMeanBitRate, next);
      if (applied) {
        rate = next;
        const unsigned vbvBytes = unsigned(std::clamp<uint64_t>(
            uint64_t(videoBufferBits(rate, fps)) / 8, 262144u, 2097152u));
        set(CODECAPI_AVEncCommonBufferSize, vbvBytes);
      }
      traceVideo("rate", " requested=", next, " applied=", applied,
                 " bps=", rate, " fps_request=", p.framerate_fps);
    }
  }
  EncoderInfo GetEncoderInfo() const override {
    EncoderInfo info;
    info.implementation_name = "MediaFoundation";
    info.is_hardware_accelerated = accelerated.load();
    info.requested_resolution_alignment = 2;
    info.supports_simulcast = false;
    info.supports_native_handle = false;
    if (ten)
      info.preferred_pixel_formats = {w::VideoFrameBuffer::Type::kI010};
    else
      info.preferred_pixel_formats = {w::VideoFrameBuffer::Type::kNV12,
                                      w::VideoFrameBuffer::Type::kI420};
    return info;
  }
};
} // namespace
Avc::Runtime::Runtime() {
  // Leave encoder initialization independent if this optimization fails.
  if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
    return;
  active = SUCCEEDED(MFStartup(MF_VERSION));
  if (!active)
    CoUninitialize();
}
Avc::Runtime::~Runtime() {
  if (active) {
    MFShutdown();
    CoUninitialize();
  }
}
std::unique_ptr<w::VideoEncoder> Avc::CreateEncoder(const w::Environment &,
                                                    const w::SdpVideoFormat &) {
  return std::make_unique<HardwareEncoder>();
}
std::unique_ptr<w::VideoEncoder> Hevc::CreateEncoder(
    const w::Environment &, const w::SdpVideoFormat &format) {
  return std::make_unique<HardwareEncoder>(true, main10(format));
}
VideoCapabilities videoCapabilities() {
  static const auto caps = [] {
    VideoCapabilities result{false, false, !Chroma::SupportedFormats().empty()};
    const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE)
      return result;
    if (SUCCEEDED(MFStartup(MF_VERSION))) {
      auto can = [](GUID pixel, GUID codec) {
        MFT_REGISTER_TYPE_INFO in{MFMediaType_Video, pixel};
        MFT_REGISTER_TYPE_INFO out{MFMediaType_Video, codec};
        Catalog devices;
        return SUCCEEDED(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER,
            MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
            &in, &out, &devices.list, &devices.count)) && devices.count > 0;
      };
      result.hevc = can(MFVideoFormat_NV12, MFVideoFormat_HEVC);
      result.main10 = can(MFVideoFormat_P010, MFVideoFormat_HEVC);
      result.avc = can(MFVideoFormat_NV12, MFVideoFormat_H264);
      MFShutdown();
    }
    if (SUCCEEDED(com))
      CoUninitialize();
    return result;
  }();
  return caps;
}
} // namespace zeph
