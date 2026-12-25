#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace zeph {
// All grants originate on the sharing computer. The consent record, a
// paired device and a delegated client can only narrow each other's scope.
enum Right : uint32_t {
  Desktop = 1u << 0,
  Fusion = 1u << 1,
  Input = 1u << 2,
  Launch = 1u << 3,
  Inspect = 1u << 4,
  CaptureWindow = 1u << 5,
  Automate = 1u << 6,
  Background = 1u << 7,
  AgentConnect = 1u << 8,
  ClipText = 1u << 9,
  ClipImage = 1u << 10,
  ClipFile = 1u << 11,
  FileSend = 1u << 12,
  FileReceive = 1u << 13,
  Forward = 1u << 14,
  Audio = 1u << 15,
  Layout = 1u << 16
};
constexpr std::array<std::string_view, 17> rightNames{"desktop",
                                                      "fusion",
                                                      "input",
                                                      "launch",
                                                      "agent.query",
                                                      "agent.capture",
                                                      "agent.input",
                                                      "agent.background",
                                                      "agent.connect",
                                                      "clipboard.text",
                                                      "clipboard.image",
                                                      "clipboard.file",
                                                      "file.send",
                                                      "file.receive",
                                                      "tcp",
                                                      "audio",
                                                      "layout"};
constexpr uint32_t fileRights = FileSend | FileReceive;
constexpr uint32_t dataRights =
    ClipText | ClipImage | ClipFile | fileRights | Forward | Audio;
constexpr uint32_t knownRights = (1u << rightNames.size()) - 1;
constexpr uint32_t standard = Desktop | Fusion | Input | Launch;
constexpr uint32_t agentRights =
    Inspect | CaptureWindow | Automate | Background | AgentConnect;
constexpr uint32_t sanitize(uint32_t bits) {
  bits &= knownRights;
  if (!(bits & Fusion))
    bits &= ~(Launch | Layout);
  if (!(bits & Input))
    bits &= ~(Launch | Automate | Layout);
  if (!(bits & Inspect))
    bits &= ~agentRights;
  if (!(bits & FileReceive) || !(bits & FileSend))
    bits &= ~ClipFile;
  return bits;
}
// User-selected ceilings can only reduce an attended human session. Agent
// permissions are negotiated independently and cannot be requested here.
constexpr bool validOneUse(uint64_t scope) {
  return (scope & standard) == standard && !(scope & ~uint64_t(standard | dataRights | Layout)) &&
         sanitize(uint32_t(scope)) == scope;
}
constexpr bool granted(uint32_t have, uint32_t need) {
  return need && (sanitize(have) & need) == need;
}

// Clock is monotonic milliseconds supplied by the endpoint. Change the
// input generation on both sides of a pause so no queued action can replay.
class ControlGate {
  uint64_t until = 0, lastHuman = 0, localEvents = 0;
  static constexpr unsigned threshold = 8;
  static constexpr uint64_t motionWindowMs = 160;
  // One local timestamp per unconsumed unit of relative movement. At most
  // seven can remain, even with a high polling rate. No pointer coordinates.
  std::array<uint64_t, threshold - 1> motionAt{};
  unsigned motion = 0, delay = 3000;
  bool (*heldAtHandoff)() = nullptr;
  bool manual = false, linkHeld = false, frozen = false;
  uint32_t generation = 1;
  bool advance(bool blocked) {
    if (frozen == blocked)
      return false;
    frozen = blocked;
    if (!++generation)
      ++generation;
    return true;
  }

public:
  explicit ControlGate(unsigned ms = 3000, bool (*held)() = nullptr)
      : delay(std::clamp(ms, 500u, 30000u)), heldAtHandoff(held) {}
  // Input may have begun before the endpoint could observe local events.
  // Sample once at handoff, before any remote input is possible.
  void beginHandoff(uint64_t now) {
    if (heldAtHandoff && heldAtHandoff())
      activity(now, true);
  }
  bool activity(uint64_t now, bool definite, unsigned distance = 0) {
    if (!definite && distance < threshold) {
      if (!distance)
        return false;
      // Expire only the old prefix. A single earlier nudge must not split
      // a deliberate movement across an arbitrary interval boundary.
      unsigned kept = 0;
      for (unsigned i = 0; i < motion; ++i)
        if (now - motionAt[i] <= motionWindowMs)
          motionAt[kept++] = motionAt[i];
      if (kept + distance < threshold) {
        std::fill_n(motionAt.begin() + kept, distance, now);
        motion = kept + distance;
        return false;
      }
    }
    motion = 0;
    ++localEvents;
    until = now + delay;
    return advance(true);
  }
  bool pause(bool value, uint64_t now) {
    const bool changed = value != manual;
    manual = value;
    if (changed && !manual && !linkHeld && until)
      until = now;
    if (tick(now))
      return true;
    if (changed)
      invalidate();
    return false;
  }
  void holdForLink(bool value, uint64_t now) {
    if (linkHeld == value)
      return;
    linkHeld = value;
    if (!tick(now))
      invalidate(); // still held by the user, but the cause changed
  }
  bool tick(uint64_t now) {
    if (manual || linkHeld || now < until)
      return advance(true);
    // A local drag may predate raw input delivery even when only a link or
    // manual pause was observed. Recheck on the way out of any pause, never
    // during remote input. A release starts its own full quiet period.
    if (frozen && heldAtHandoff && heldAtHandoff()) {
      until = now + delay;
      return advance(true);
    }
    until = 0;
    return advance(false);
  }
  bool accepts(uint64_t version) const {
    return !frozen && generation == version;
  }
  uint64_t activitySerial() const { return localEvents; }
  bool localHold() const { return until != 0; }
  bool canRetake() const { return frozen && localHold() && !manual && !linkHeld; }
  // The endpoint must first validate the complete, deliberate click on a
  // current surface. A held local key or button always wins this race.
  bool retake(uint64_t version, uint64_t now) {
    if (version != generation || !canRetake() ||
        (heldAtHandoff && heldAtHandoff()))
      return false;
    until = 0;
    motion = 0;
    human(now);
    return advance(false);
  }
  bool paused() const { return frozen; }
  bool explicitPause() const { return manual; }
  bool waitingForLink() const { return linkHeld; }
  uint32_t version() const { return generation; }
  void invalidate() {
    if (!++generation)
      ++generation;
  }
  void human(uint64_t now) { lastHuman = now; }
  // A hint for a future *read* of available control actions. Never queue
  // a write and never promise a resume while a pause or a link hold exists.
  unsigned humanDelayLeft(uint64_t now) const {
    if (frozen || !lastHuman)
      return 0;
    auto age = now >= lastHuman ? now - lastHuman : 0;
    return age < delay ? delay - unsigned(age) : 0;
  }
  bool agentMayWrite(uint64_t now) const {
    return !frozen && humanDelayLeft(now) == 0;
  }
};
} // namespace zeph
