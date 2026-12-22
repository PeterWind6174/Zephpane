#pragma once
#include "avc.h"

namespace zeph {
// Profile 1 carries real 8-bit 4:2:2 and 4:4:4 frames. This is independent
// of HEVC Main and Main10, which require both platform hardware adapters.
struct Chroma {
  static std::vector<w::SdpVideoFormat> SupportedFormats();
  static bool IsScalabilityModeSupported(w::ScalabilityMode mode) {
    return mode == w::ScalabilityMode::kL1T1;
  }
  static std::unique_ptr<w::VideoEncoder>
  CreateEncoder(const w::Environment &, const w::SdpVideoFormat &);
  static std::unique_ptr<w::VideoDecoder> CreateDecoder(const w::SdpVideoFormat &);
};
} // namespace zeph
