#pragma once
#include <algorithm>
#include <cstdint>
namespace zeph {
enum class CodecChoice : unsigned {
  Software = 0,
  Automatic = 1,
  PreferHardware = 2
};
constexpr bool preferAvc(CodecChoice choice, int width, int height, bool lan,
                         bool failed, unsigned inUse, bool nonLocalUdp = false) {
  if (choice == CodecChoice::Software || failed || inUse >= 2 || width < 128 ||
      height < 128 || (width | height) & 1 || width > 4096 || height > 4096)
    return false;
  auto pixels = uint64_t(width) * height;
  if (pixels > 4096u * 2304u)
    return false;
  return choice == CodecChoice::PreferHardware ||
         ((lan || nonLocalUdp) && pixels >= 1920u * 1080u);
}
// At 1440p a periodic IDR can exceed half a MiB, stalling several input
// updates in the pacer. Reduce its frequency only when the encoder can
// still honor immediate recovery requests. The codec counts pictures.
constexpr unsigned avcGopFrames(unsigned hz, unsigned width, unsigned height,
                                bool interactive, bool canRequestKey) {
  const auto pixels = uint64_t(width) * height;
  if (!interactive || !canRequestKey || hz < 30 || hz > 60 ||
      pixels < 1920u * 1080u)
    return hz * 2;
  return hz * (pixels >= 2560u * 1440u ? 8u : 4u);
}
struct VideoPolicy {
  unsigned hz, kbps, stillDelay, stillKiB;
  bool sharp;
  // A newly published sender starts at 60. MF fixes its nominal rate
  // when the first frame arrives. Keep that same initialization on cold
  // and already negotiated tracks, without changing the capture budget.
  constexpr unsigned senderHz(int width, int height, bool localUdpControl,
                              bool avc, bool confirmed) const {
    return localUdpControl && avc && !confirmed && hz == 30 && kbps == 12500 &&
                   !sharp && width > 0 && height > 0 &&
                   uint64_t(width) * height >= 2560u * 1440u
               ? 60u : hz;
  }
  unsigned foreground(unsigned interest, bool nativeFront) const {
    if (interest == 0)
      return 0;
    if (interest == 1)
      return std::min(hz, 3u);
    if (interest == 2 && !nativeFront)
      return std::min(hz, 12u);
    return hz;
  }
};
constexpr VideoPolicy chooseVideo(unsigned profile, bool lan, bool battery,
                                  unsigned fps, unsigned kbps, bool detail) {
  const unsigned high = lan ? 30000u : 8500u;
  if (profile == 6)
    profile = battery ? 3 : (lan ? 1 : 0);
  switch (profile) {
  case 1:
    return {30, lan ? 16000u : 6000u, 340, lan ? 2500u : 320u, true};
  case 2:
    return {60, high, 0, 0, false};
  case 3:
    return {15, 1500, 0, 0, false};
  case 4:
    return {60, high, 200, lan ? 4096u : 560u, true};
  case 5:
    return {std::clamp(fps, 1u, 240u),
            std::clamp(kbps, 256u, lan ? 64000u : 12000u), detail ? 450u : 0u,
            std::clamp(kbps / 16, 64u, lan ? 4096u : 512u), true};
  default:
    return {30, lan ? 12500u : 4200u, 600, lan ? 1700u : 224u, false};
  }
}
} // namespace zeph
