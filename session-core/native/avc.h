#pragma once
#include "api/environment/environment.h"
#include "api/video_codecs/sdp_video_format.h"
#include "api/video_codecs/video_decoder.h"
#include "api/video_codecs/video_encoder.h"
#include <memory>
#include <vector>

namespace zeph {
namespace w = webrtc;
// For the first controlled direction there is one platform encoder and
// one platform decoder. Never advertise a general software H.264 fallback.
struct Avc {
  static std::vector<w::SdpVideoFormat> SupportedFormats() {
    return {w::SdpVideoFormat("H264", {{"profile-level-id", "42e033"},
                                       {"packetization-mode", "1"},
                                       {"level-asymmetry-allowed", "1"}})};
  }
  static bool IsScalabilityModeSupported(w::ScalabilityMode mode) {
    return mode == w::ScalabilityMode::kL1T1;
  }
#if defined(_WIN32)
  // Optional per-session reference. No samples, devices or transforms
  // survive track removal. Construct and destroy on the same worker.
  struct Runtime {
    Runtime();
    ~Runtime();
    Runtime(const Runtime &) = delete;
    Runtime &operator=(const Runtime &) = delete;

  private:
    bool active{};
  };
  static std::unique_ptr<w::VideoEncoder>
  CreateEncoder(const w::Environment &, const w::SdpVideoFormat &);
#elif defined(__APPLE__)
  static std::unique_ptr<w::VideoDecoder>
  CreateDecoder(const w::SdpVideoFormat &);
#endif
};
struct Hevc {
  static std::vector<w::SdpVideoFormat> SupportedFormats();
  static bool IsScalabilityModeSupported(w::ScalabilityMode mode) {
    return mode == w::ScalabilityMode::kL1T1;
  }
  static bool main10(const w::SdpVideoFormat &format) {
    auto it = format.parameters.find("profile-id");
    return it != format.parameters.end() && it->second == "2";
  }
#if defined(_WIN32)
  static std::unique_ptr<w::VideoEncoder>
  CreateEncoder(const w::Environment &, const w::SdpVideoFormat &);
#elif defined(__APPLE__)
  static std::unique_ptr<w::VideoDecoder> CreateDecoder(const w::SdpVideoFormat &);
#endif
};
} // namespace zeph
