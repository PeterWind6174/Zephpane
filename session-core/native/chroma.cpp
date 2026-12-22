#include "chroma.h"
#include "api/video/i422_buffer.h"
#include "api/video/i444_buffer.h"
#include "api/video_codecs/video_codec.h"
#include "libyuv.h"
#include "modules/video_coding/include/video_codec_interface.h"
#include "modules/video_coding/include/video_error_codes.h"
#include "third_party/libvpx/source/libvpx/vpx/vp8cx.h"
#include "third_party/libvpx/source/libvpx/vpx/vpx_decoder.h"
#include "third_party/libvpx/source/libvpx/vpx/vp8dx.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace zeph {
namespace {
using Type = w::VideoFrameBuffer::Type;
bool allowed(int width, int height) {
  return width > 0 && height > 0 && width <= 8192 && height <= 8192 &&
         int64_t(width) * height <= 16777216;
}
class ProfileOneEncoder final : public w::VideoEncoder {
  w::EncodedImageCallback *listener{};
  vpx_codec_ctx_t context{};
  vpx_codec_enc_cfg_t cfg{};
  bool live{}, paused{};
  vpx_codec_pts_t pts{};
  int fps{30};
  Type previous{Type::kI420};
public:
  ~ProfileOneEncoder() override { Release(); }
  int32_t RegisterEncodeCompleteCallback(w::EncodedImageCallback *cb) override {
    listener = cb;
    return WEBRTC_VIDEO_CODEC_OK;
  }
  int InitEncode(const w::VideoCodec *config, const Settings &settings) override {
    Release();
    if (!config || config->codecType != w::kVideoCodecVP9 ||
        !allowed(config->width, config->height) ||
        vpx_codec_enc_config_default(vpx_codec_vp9_cx(), &cfg, 0))
      return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
    fps = std::clamp(int(config->maxFramerate), 1, 60);
    cfg.g_profile = 1;
    cfg.g_w = config->width;
    cfg.g_h = config->height;
    cfg.g_threads = std::clamp(settings.number_of_cores, 1, 6);
    cfg.g_timebase = {1, 90000};
    cfg.g_lag_in_frames = 0;
    cfg.g_pass = VPX_RC_ONE_PASS;
    cfg.rc_end_usage = VPX_CBR;
    cfg.rc_target_bitrate = std::clamp(config->startBitrate, 256u, 64000u);
    cfg.rc_min_quantizer = 4;
    cfg.rc_max_quantizer = 56;
    cfg.rc_dropframe_thresh = 0;
    cfg.rc_buf_initial_sz = 150;
    cfg.rc_buf_optimal_sz = 200;
    cfg.rc_buf_sz = 400;
    cfg.kf_mode = VPX_KF_AUTO;
    cfg.kf_max_dist = 4 * fps;
    if (vpx_codec_enc_init(&context, vpx_codec_vp9_cx(), &cfg, 0))
      return WEBRTC_VIDEO_CODEC_ERROR;
    live = true;
    paused = false;
    pts = 0;
    previous = Type::kI420;
    vpx_codec_control(&context, VP8E_SET_CPUUSED, 8);
    vpx_codec_control(&context, VP9E_SET_ROW_MT, 1);
    vpx_codec_control(&context, VP9E_SET_TILE_COLUMNS, cfg.g_w >= 2048 ? 2 : 1);
    vpx_codec_control(&context, VP9E_SET_FRAME_PARALLEL_DECODING, 1);
    vpx_codec_control(&context, VP9E_SET_TUNE_CONTENT, VP9E_CONTENT_SCREEN);
    return WEBRTC_VIDEO_CODEC_OK;
  }
  int32_t Release() override {
    if (live)
      vpx_codec_destroy(&context);
    live = false;
    context = {};
    return WEBRTC_VIDEO_CODEC_OK;
  }
  void SetRates(const RateControlParameters &p) override {
    auto rate = p.bitrate.get_sum_bps();
    paused = !rate;
    if (!live || paused)
      return;
    fps = std::clamp(int(p.framerate_fps + .5), 1, 60);
    rate = std::clamp(rate / 1000, 256u, 64000u);
    if (rate != cfg.rc_target_bitrate) {
      auto update = cfg;
      update.rc_target_bitrate = rate;
      if (!vpx_codec_enc_config_set(&context, &update))
        cfg = update;
    }
  }
  EncoderInfo GetEncoderInfo() const override {
    EncoderInfo info;
    info.implementation_name = "libvpx VP9 Profile 1";
    info.is_hardware_accelerated = false;
    info.requested_resolution_alignment = 1;
    info.supports_simulcast = false;
    info.preferred_pixel_formats = {Type::kI444, Type::kI422};
    return info;
  }
  int32_t Encode(const w::VideoFrame &frame,
                 const std::vector<w::VideoFrameType> *types) override {
    if (!live || !listener)
      return WEBRTC_VIDEO_CODEC_UNINITIALIZED;
    if (paused)
      return WEBRTC_VIDEO_CODEC_OK;
    auto b = frame.video_frame_buffer();
    if (!b || (b->type() != Type::kI444 && b->type() != Type::kI422) ||
        b->width() != int(cfg.g_w) || b->height() != int(cfg.g_h))
      return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
    bool full = b->type() == Type::kI444;
    const w::PlanarYuv8Buffer *planes = full
        ? static_cast<const w::PlanarYuv8Buffer *>(b->GetI444())
        : static_cast<const w::PlanarYuv8Buffer *>(b->GetI422());
    vpx_image_t img{};
    if (!planes || !vpx_img_wrap(&img, full ? VPX_IMG_FMT_I444 : VPX_IMG_FMT_I422,
                                  cfg.g_w, cfg.g_h, 1, const_cast<uint8_t *>(planes->DataY())))
      return WEBRTC_VIDEO_CODEC_ERROR;
    img.planes[0] = const_cast<uint8_t *>(planes->DataY());
    img.planes[1] = const_cast<uint8_t *>(planes->DataU());
    img.planes[2] = const_cast<uint8_t *>(planes->DataV());
    img.stride[0] = planes->StrideY();
    img.stride[1] = planes->StrideU();
    img.stride[2] = planes->StrideV();
    img.cs = VPX_CS_BT_601;
    img.range = VPX_CR_STUDIO_RANGE;
    const bool force = b->type() != previous || (types &&
        std::find(types->begin(), types->end(), w::VideoFrameType::kVideoFrameKey) != types->end());
    int duration = 90000 / fps;
    if (vpx_codec_encode(&context, &img, pts, duration, force ? VPX_EFLAG_FORCE_KF : 0, VPX_DL_REALTIME))
      return WEBRTC_VIDEO_CODEC_ERROR;
    previous = b->type();
    pts += duration;
    vpx_codec_iter_t where{};
    while (auto packet = vpx_codec_get_cx_data(&context, &where)) {
      if (packet->kind != VPX_CODEC_CX_FRAME_PKT)
        continue;
      auto &coded = packet->data.frame;
      const bool key = (coded.flags & VPX_FRAME_IS_KEY) != 0;
      w::EncodedImage image;
      image.SetEncodedData(w::EncodedImageBuffer::Create(
          static_cast<const uint8_t *>(coded.buf), coded.sz));
      image.SetRtpTimestamp(frame.rtp_timestamp());
      image.capture_time_ms_ = frame.timestamp_us() / 1000;
      image.ntp_time_ms_ = frame.ntp_time_ms();
      image._encodedWidth = cfg.g_w;
      image._encodedHeight = cfg.g_h;
      image.SetFrameType(key ? w::VideoFrameType::kVideoFrameKey : w::VideoFrameType::kVideoFrameDelta);
      w::CodecSpecificInfo info{};
      info.codecType = w::kVideoCodecVP9;
      auto &layer = info.codecSpecific.VP9;
      layer.first_frame_in_picture = true;
      layer.inter_pic_predicted = !key;
      layer.ss_data_available = key;
      layer.num_spatial_layers = 1;
      layer.spatial_layer_resolution_present = key;
      layer.temporal_idx = 0;
      layer.width[0] = uint16_t(cfg.g_w);
      layer.height[0] = uint16_t(cfg.g_h);
      layer.gof.SetGofInfoVP9(w::kTemporalStructureMode1);
      layer.num_ref_pics = key ? 0 : 1;
      layer.p_diff[0] = 1;
      if (listener->OnEncodedImage(image, &info).error != w::EncodedImageCallback::Result::OK)
        previous = Type::kI420; // Resume with a keyframe, never a missing reference.
    }
    return WEBRTC_VIDEO_CODEC_OK;
  }
};

class ProfileOneDecoder final : public w::VideoDecoder {
  vpx_codec_ctx_t context{};
  w::DecodedImageCallback *listener{};
  bool live{};
public:
  ~ProfileOneDecoder() override { Release(); }
  bool Configure(const Settings &s) override {
    Release();
    if (s.codec_type() != w::kVideoCodecVP9)
      return false;
    vpx_codec_dec_cfg_t cfg{};
    cfg.threads = 4;
    live = !vpx_codec_dec_init(&context, vpx_codec_vp9_dx(), &cfg, 0);
    return live;
  }
  int32_t RegisterDecodeCompleteCallback(w::DecodedImageCallback *cb) override {
    listener = cb;
    return WEBRTC_VIDEO_CODEC_OK;
  }
  int32_t Release() override {
    if (live)
      vpx_codec_destroy(&context);
    live = false;
    context = {};
    return WEBRTC_VIDEO_CODEC_OK;
  }
  DecoderInfo GetDecoderInfo() const override {
    DecoderInfo info;
    info.implementation_name = "libvpx VP9 Profile 1";
    return info;
  }
  int32_t Decode(const w::EncodedImage &image, int64_t) override {
    if (!live || !listener || !image.data() || !image.size() || image.size() > 16 * 1024 * 1024)
      return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
    vpx_codec_stream_info_t peek{};
    peek.sz = sizeof(peek);
    if (!vpx_codec_peek_stream_info(vpx_codec_vp9_dx(), image.data(), unsigned(image.size()), &peek) &&
        peek.is_kf && !allowed(peek.w, peek.h))
      return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
    if (vpx_codec_decode(&context, image.data(), unsigned(image.size()), nullptr, VPX_DL_REALTIME))
      return WEBRTC_VIDEO_CODEC_ERROR;
    vpx_codec_iter_t where{};
    const auto img = vpx_codec_get_frame(&context, &where);
    if (!img || !allowed(img->d_w, img->d_h))
      return WEBRTC_VIDEO_CODEC_ERROR;
    const auto width = img->d_w, height = img->d_h;
    auto copy = [&](auto out, auto convert) -> w::scoped_refptr<w::VideoFrameBuffer> {
      if (convert(img->planes[0], img->stride[0], img->planes[1], img->stride[1],
                  img->planes[2], img->stride[2], out->MutableDataY(), out->StrideY(),
                  out->MutableDataU(), out->StrideU(), out->MutableDataV(), out->StrideV(),
                  width, height))
        return nullptr;
      return out;
    };
    w::scoped_refptr<w::VideoFrameBuffer> buffer;
    if (img->fmt == VPX_IMG_FMT_I444)
      buffer = copy(w::I444Buffer::Create(width, height), libyuv::I444Copy);
    else if (img->fmt == VPX_IMG_FMT_I422)
      buffer = copy(w::I422Buffer::Create(width, height), libyuv::I422Copy);
    if (!buffer)
      return WEBRTC_VIDEO_CODEC_ERROR;
    auto frame = w::VideoFrame::Builder()
        .set_video_frame_buffer(buffer).set_rtp_timestamp(image.RtpTimestamp())
        .set_ntp_time_ms(image.NtpTimeMs()).build();
    return listener->Decoded(frame);
  }
};
} // namespace

std::vector<w::SdpVideoFormat> Chroma::SupportedFormats() {
  if (!vpx_codec_vp9_cx() || !vpx_codec_vp9_dx())
    return {};
  return {w::SdpVideoFormat("VP9", {{"profile-id", "1"}})};
}
std::unique_ptr<w::VideoEncoder> Chroma::CreateEncoder(
    const w::Environment &, const w::SdpVideoFormat &) {
  return std::make_unique<ProfileOneEncoder>();
}
std::unique_ptr<w::VideoDecoder> Chroma::CreateDecoder(const w::SdpVideoFormat &) {
  return std::make_unique<ProfileOneDecoder>();
}
} // namespace zeph
