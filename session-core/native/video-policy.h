#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <chrono>
namespace zeph {
enum class CodecChoice : unsigned {
  Software = 0,
  Automatic = 1,
  PreferHardware = 2,
  PreferHevc = 3
};
inline constexpr unsigned hardwareSlots = 6;
constexpr bool preferAvc(CodecChoice choice, int width, int height, bool,
                         bool failed, unsigned inUse, bool = false) {
  // Route and power affect the link budget, not hardware eligibility.
  return choice != CodecChoice::Software && !failed && inUse < hardwareSlots &&
         width >= 160 && height >= 120 && !((width | height) & 1) &&
         width <= 4096 && height <= 4096 && uint64_t(width) * height <= 4096u * 2304u;
}
enum class HardwarePath { None, Avc, Hevc, Main10 };
constexpr HardwarePath hardwarePath(CodecChoice choice, bool avc, bool hevc,
                                    bool hdr, bool main10) {
  if (choice == CodecChoice::Software)
    return HardwarePath::None;
  if (hdr && main10 && choice != CodecChoice::PreferHardware)
    return HardwarePath::Main10;
  if (avc && choice != CodecChoice::PreferHevc)
    return HardwarePath::Avc;
  return hevc && choice != CodecChoice::PreferHardware
             ? HardwarePath::Hevc : HardwarePath::None;
}

// One recovery opportunity after a transient driver rejection. Only the
// software track pays the cooldown. A healthy HEVC track is left alone.
constexpr bool retryHardware(bool automatic420, bool alreadyTried, bool colorFailed,
                             unsigned interest, bool interacting,
                             std::chrono::steady_clock::duration stableFor) {
  return automatic420 && !alreadyTried && !colorFailed && interest >= 2 &&
         !interacting && stableFor >= std::chrono::seconds(3);
}

// Rebuild the six reservations from live sources, not from focus order.
// Requesters may displace a quiet background source only if all slots
// are occupied. A new grant cannot be displaced in the same pass.
struct HardwarePool {
  struct Slot { uint64_t id{}, used{}; bool reclaimable{}; };
  std::array<Slot, hardwareSlots> entries{};
  unsigned count{};
  constexpr bool contains(uint64_t id) const {
    for (unsigned i = 0; i < count; ++i)
      if (entries[i].id == id)
        return true;
    return false;
  }
  constexpr bool reserve(uint64_t id, bool active, uint64_t used, bool quiet) {
    if (!id || contains(id))
      return false;
    if (count < hardwareSlots) {
      entries[count++] = {id, used, quiet && !active};
      return true;
    }
    if (!active)
      return false;
    Slot *oldest{};
    for (auto &s : entries)
      if (s.reclaimable && (!oldest || s.used < oldest->used))
        oldest = &s;
    if (!oldest)
      return false;
    *oldest = {id, used, false};
    return true;
  }
};
// At 1440p a periodic IDR can exceed half a MiB, stalling several input
// updates in the pacer. Reduce its frequency only when the encoder can
// still honor immediate recovery requests. The codec counts pictures.
constexpr unsigned avcGopFrames(unsigned hz, unsigned width, unsigned height,
                                bool interactive, bool canRequestKey) {
  const auto pixels = uint64_t(width) * height;
  if (!interactive || !canRequestKey || hz < 30 || hz > 120 ||
      pixels < 1280u * 720u)
    return hz * 2;
  return hz * (pixels >= 2560u * 1440u ? 8u : 4u);
}
struct VideoPolicy {
  unsigned hz, kbps, stillDelay, stillKiB;
  bool sharp;
  bool operator==(const VideoPolicy &) const = default;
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
// Auto on a nearby UDP path prioritizes a short frame interval. Unlike
// Smooth, still documents still receive a lossless refresh. Battery operation
// trims the bandwidth budget instead of forcing the entire LAN to 15 fps.
constexpr VideoPolicy interactiveVideo(unsigned profile, bool local, bool udp,
                                       bool battery, unsigned fps, unsigned kbps,
                                       bool detail) {
  if (profile == 6 && local && udp)
    return {60, battery ? 16000u : 22000u, 550, battery ? 1024u : 1700u, false};
  return chooseVideo(profile, local, battery, fps, kbps, detail);
}
constexpr VideoPolicy withFrameRate(VideoPolicy base, unsigned request, bool local,
                                    bool udp, bool battery, bool manualRate) {
  if (request != 30 && request != 60 && request != 120)
    return base;
  base.hz = std::min(request, !udp ? 30u : battery || !local ? 60u : 120u);
  // Leave an explicit bitrate alone. A faster display should not starve
  // every frame of bits, or raise the cap of an internet relay to LAN rates.
  if (!manualRate && base.hz >= 60) {
    auto cap = local ? (base.hz > 60 ? 54000u : 30000u) : 9000u;
    base.kbps = std::clamp(std::max(base.kbps, cap * 2 / 3), 256u, cap);
  }
  return base;
}
} // namespace zeph
