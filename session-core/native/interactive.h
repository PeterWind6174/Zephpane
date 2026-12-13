#pragma once
#include "api/video_codecs/video_encoder.h"
#include "vp8-workers.h"
#include <atomic>
#include <memory>

namespace zeph {
namespace w = webrtc;
// For interactive video, request playout at the first decodable opportunity.
// The extension is a best-effort hint. Loss recovery and pacing stay in WebRTC.
class InteractiveEncoder final : public w::VideoEncoder,
                                 private w::EncodedImageCallback {
  std::atomic<w::EncodedImageCallback *> consumer{};
  Vp8Workers workers;
  std::unique_ptr<w::VideoEncoder> codec;
  Result OnEncodedImage(const w::EncodedImage &frame,
                        const w::CodecSpecificInfo *info) override {
    auto *receiver = consumer.load();
    if (!receiver)
      return Result(Result::ERROR_SEND_FAILED);
    auto image = frame;
    image.SetPlayoutDelay(w::VideoPlayoutDelay::Minimal());
    return receiver->OnEncodedImage(image, info);
  }
  void OnDroppedFrame(DropReason reason) override {
    if (auto *receiver = consumer.load())
      receiver->OnDroppedFrame(reason);
  }

public:
  explicit InteractiveEncoder(std::unique_ptr<w::VideoEncoder> codec)
      : codec(std::move(codec)) {}
  void SetFecControllerOverride(w::FecControllerOverride *fec) override {
    codec->SetFecControllerOverride(fec);
  }
  int InitEncode(const w::VideoCodec *settings, const Settings &env) override {
    auto config = env;
    if (settings && settings->codecType == w::kVideoCodecVP8)
      config.encoder_thread_limit = workers.threads(
          env.number_of_cores, settings->width, settings->height,
          env.encoder_thread_limit.value_or(8));
    else
      workers.release();
    const int result = codec->InitEncode(settings, config);
    if (result != 0)
      workers.release();
    return result;
  }
  int32_t
  RegisterEncodeCompleteCallback(w::EncodedImageCallback *receiver) override {
    consumer.store(receiver);
    return codec->RegisterEncodeCompleteCallback(receiver ? this : nullptr);
  }
  int32_t Release() override {
    const auto result = codec->Release();
    workers.release();
    return result;
  }
  int32_t Encode(const w::VideoFrame &frame,
                 const std::vector<w::VideoFrameType> *types) override {
    return codec->Encode(frame, types);
  }
  void SetRates(const RateControlParameters &params) override {
    codec->SetRates(params);
  }
  void OnPacketLossRateUpdate(float value) override {
    codec->OnPacketLossRateUpdate(value);
  }
  void OnRttUpdate(int64_t value) override { codec->OnRttUpdate(value); }
  void OnLossNotification(const LossNotification &value) override {
    codec->OnLossNotification(value);
  }
  EncoderInfo GetEncoderInfo() const override {
    return codec->GetEncoderInfo();
  }
};
template <typename Adapter> struct Interactive : Adapter {
  static std::unique_ptr<w::VideoEncoder>
  CreateEncoder(const w::Environment &env, const w::SdpVideoFormat &format) {
    auto codec = Adapter::CreateEncoder(env, format);
    if (!codec)
      return {};
    return std::make_unique<InteractiveEncoder>(std::move(codec));
  }
};
} // namespace zeph
