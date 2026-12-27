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
// VBV size in bits. Keep about five pictures at the initial target rate.
constexpr unsigned videoBufferBits(unsigned bps, unsigned hz) {
  return unsigned(std::clamp<uint64_t>(uint64_t(bps) * 5 / std::max(1u, hz),
                                       64000, 12000000));
}
// A large periodic IDR can stall several input updates in the pacer.
// Only extend the interval for interactive hardware that can respond to PLI.
constexpr unsigned avcGopFrames(unsigned hz, unsigned width, unsigned height,
                                bool interactive, bool canRequestKey) {
  if (!interactive || !canRequestKey || hz < 30 || hz > 120 ||
      width < 160 || height < 120)
    return hz * 2;
  return hz * 60;
}
// Preserve a request that arrives during cooldown, even on a quiet desktop.
struct KeyframeRequests {
  using Time = std::chrono::steady_clock::time_point;
  Time next{};
  bool pending{};
  void delivered(Time now) {
    next = now + std::chrono::milliseconds(500);
    pending = false;
  }
  bool take(Time now, bool wanted) {
    pending |= wanted;
    if (!pending || now < next)
      return false;
    delivered(now);
    return true;
  }
};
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
  unsigned foreground(unsigned interest, bool nativeFront, unsigned playbackHz = 0) const {
    if (interest == 0)
      return 0;
    if (interest == 1)
      return std::min(hz, 3u);
    if (interest == 2 && !nativeFront)
      return std::min(hz, std::max(12u, playbackHz));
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
  // Auto on a laptop must still refresh small text after scrolling over
  // Wi-Fi. Reserve the 15 fps / no-detail policy for explicit economy mode.
  if (profile == 6 && battery)
    return {30, local ? 8000u : udp ? 3300u : 2400u, 720, local ? 768u : 160u, false};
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
// A window can override either part independently. The host still owns the
// route, power and display ceilings. No codec changes or stream restart.
struct WindowPicture {
  unsigned preset{7}, rate{1}; // 7/1 inherit. 0 fps means explicit automatic.
  bool operator==(const WindowPicture &) const = default;
  static constexpr WindowPicture bounded(uint64_t preset, uint64_t rate) {
    return {preset <= 6 && preset != 5 ? unsigned(preset) : 7u,
            rate == 0 || rate == 30 || rate == 60 || rate == 120 ? unsigned(rate) : 1u};
  }
  constexpr bool custom() const { return preset != 7 || rate != 1; }
  constexpr unsigned requestedRate(unsigned global) const {
    return rate == 1 ? global : rate;
  }
  constexpr VideoPolicy choose(unsigned global, unsigned frameRate, bool local, bool udp,
                               bool battery, unsigned fps, unsigned kbps, bool detail) const {
    const auto selected = preset != 7 ? preset : global;
    return withFrameRate(interactiveVideo(selected, local, udp, battery, fps, kbps, detail),
                         requestedRate(frameRate), local, udp, battery, selected == 5);
  }
};

// Count sustained motion, not frame deliveries. WGC can produce 60 frames/s
// while only an icon animates or a caret blinks. Reuse the mapped frame and
// keep only a sparse luminance grid on the host. Never gate a video submission
// on this heuristic: tiny changes in a document must still reach the viewer.
struct PictureMotion {
  static constexpr unsigned columns = 16, rows = 10;
  std::array<uint8_t, columns * rows> luma{};
  int width{}, height{};
  bool tenBit{};
  unsigned changes{};
  void observe(const uint8_t *data, int w, int h, int stride, bool p010) {
    if (!data || w < int(columns) || h < int(rows) || w > 16384 || h > 16384 ||
        stride < w * (p010 ? 2 : 4)) return;
    const bool first = w != width || h != height || tenBit != p010;
    width = w;
    height = h;
    tenBit = p010;
    unsigned different = 0;
    for (unsigned y = 0; y < rows; ++y) {
      const auto sy = (2 * y + 1) * h / (2 * rows);
      const auto *line = data + uint64_t(sy) * stride;
      for (unsigned x = 0; x < columns; ++x) {
        const auto sx = (2 * x + 1) * w / (2 * columns);
        const auto *p = line + sx * (p010 ? 2u : 4u);
        // P010 stores luma in the upper ten bits of a little-endian word.
        const unsigned value = p010 ? p[1] : (p[0] + 2u * p[1] + p[2]) / 4u;
        auto &old = luma[y * columns + x];
        if (value > old + 6u || old > value + 6u) ++different;
        old = static_cast<uint8_t>(value);
      }
    }
    if (first) changes = 0;
    else if (different >= 6) ++changes;
  }
};

// The policy reads the motion counter once per media report.
struct PictureActivity {
  enum Kind : unsigned { Manual, Reading, Interaction, Motion, Constrained, Battery, LowData };
  PictureMotion motion;
  unsigned busy{}, still{}, pressure{}, stable{};
  bool playback{}, constrained{};
  void sample(bool slow, bool operated, bool visible, bool background = false) {
    const auto delta = motion.changes;
    motion.changes = 0;
    if (!visible) {
      motion = {};
      busy = still = pressure = stable = 0;
      playback = constrained = false;
      return;
    }
    // One large keyframe or one spell of scrolling should not flip presets.
    if (slow) {
      stable = 0;
      if ((pressure = std::min(pressure + 1, 2u)) == 2) constrained = true;
    } else {
      pressure = 0;
      if ((stable = std::min(stable + 1, 3u)) == 3) constrained = false;
    }
    // An unfocused Fusion window normally delivers at most 12 frames/s.
    // It must be possible to recognize a player without first clicking it.
    if (!operated && delta >= (background ? 9u : 14u)) {
      still = 0;
      if ((busy = std::min(busy + 1, 2u)) == 2) playback = true;
    } else {
      busy = 0;
      if ((still = std::min(still + 1, 3u)) == 3) playback = false;
    }
  }
  unsigned backgroundRate(bool local, bool udp, bool battery, bool lowData) const {
    if (!playback || !udp || battery || (lowData && !local) || constrained || pressure) return 0;
    return local ? 30u : 24u;
  }
  Kind kind(bool automatic, bool battery, bool interacting, bool lowData = false) const {
    if (!automatic) return Manual;
    if (constrained) return Constrained;
    if (lowData) return LowData;
    if (battery) return Battery;
    // A Ctrl shortcut or a click on the player should not cut a WAN
    // movie to 30 fps and then raise it again 450 ms later. Require the
    // same consecutive reports to leave playback as to detect it.
    return playback ? Motion : interacting ? Interaction : Reading;
  }
  VideoPolicy adapt(VideoPolicy plan, bool automatic, bool autoRate, bool local,
                    bool udp, bool battery, bool interacting, bool lowData = false,
                    bool background = false) const {
    if (!automatic) return plan;
    const bool metered = lowData && !local;
    // A busy network must never undo the metered ceiling, including the
    // combination of automatic quality and a user-selected 60 fps limit.
    if (metered) {
      if (autoRate) plan.hz = std::min(plan.hz, 30u);
      plan.kbps = std::min(plan.kbps, 3000u);
      plan.stillDelay = std::max(900u, plan.stillDelay);
      plan.stillKiB = std::min(plan.stillKiB, 144u);
    }
    switch (kind(true, battery, interacting, metered)) {
    case Manual:
    case LowData: break;
    case Constrained:
      if (autoRate) plan.hz = std::min(plan.hz, local ? 45u : 24u);
      plan.kbps = plan.kbps * 2 / 3;
      plan.stillDelay = std::max(950u, plan.stillDelay);
      plan.stillKiB = std::min(plan.stillKiB, local ? 480u : 120u);
      break;
    case Motion:
      if (udp && !background) {
        if (autoRate) plan.hz = 60;
        plan.kbps = std::max(plan.kbps, local ? 26000u : 7600u);
      }
      plan.stillDelay = std::max(850u, plan.stillDelay);
      break;
    case Battery:
      if (autoRate && local && !playback) plan.hz = std::min(30u, plan.hz);
      break;
    case Reading:
      plan.stillDelay = local ? 330u : 480u;
      break;
    case Interaction:
      // Input only delays the still layer. Never resize a text surface or
      // reconfigure an encoder merely because a pointer crossed a window.
      plan.stillDelay = local ? 450u : 680u;
      break;
    }
    if (!plan.stillKiB) plan.stillDelay = 0;
    return plan;
  }
};
} // namespace zeph
