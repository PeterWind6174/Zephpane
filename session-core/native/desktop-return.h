#pragma once
#include "policy.h"

namespace zeph {

// Only ordinary, previously approved control sessions may wait. No version
// ever authorizes access to another desktop. v1 resets video and input on
// the old channel. v2 requires an explicit new authenticated connection:
// file, audio, clipboard and forwarding channels cannot be reused.
constexpr uint32_t resumeControl = 1, reconnectControl = 2;
constexpr uint32_t desktopWaitVersion(uint32_t saved, bool personal) {
  if (!(saved & Input) || !(saved & (Desktop | Fusion)) ||
      sanitize(saved) != saved || (saved & AgentConnect))
    return 0;
  if (!(saved & ~standard))
    return resumeControl;
  return personal ? reconnectControl : 0;
}
constexpr bool canWaitForDesktop(uint32_t current, uint32_t saved, bool fusion,
                                 uint32_t version = resumeControl,
                                 bool personal = false) {
  return current == saved && version &&
         version == desktopWaitVersion(saved, personal) &&
         granted(current, Input | (fusion ? Fusion : Desktop));
}

// Use the grant from before media and file channels were closed. The
// reduced live mask can hide a revocation that occurred during the wait.
constexpr bool desktopAccountMatches(uint32_t original, uint32_t ceiling,
                                     bool temporary, std::string_view expected,
                                     std::string_view actual) {
  return !temporary && !expected.empty() && expected == actual && original &&
         !(original & ~ceiling);
}

// A recovered link or a local handoff must not select whatever is in front.
// A desktop switch is stricter: even window management needs a new selection.
class DesktopSelection {
  enum class Pending { None, Handoff, Desktop };
  Pending pending{};

public:
  void requireClick() { pending = Pending::Desktop; }
  void handoff() {
    if (!needsSelection())
      pending = Pending::Handoff;
  }
  bool needsSelection() const { return pending != Pending::None; }
  bool allows(std::wstring_view action) const {
    if (!needsSelection() || action == L"blur" || action == L"down" ||
        action == L"activate")
      return true;
    // Explicit window commands already name a surface. They cannot grant
    // keyboard focus or resume pointer input on an incidental foreground app.
    return pending == Pending::Handoff &&
           (action == L"resize" || action == L"maximize" ||
            action == L"close" || action == L"layout");
  }
  void accepted(std::wstring_view action) {
    if (action == L"down" || action == L"activate")
      pending = Pending::None;
  }
};

// Drop all media and commands on entry. The host must independently verify
// an unlocked session, saved device grant and ordinary desktop on each edge.
// A second switch invalidates a ready request instead of reusing the click.
class DesktopReturn {
public:
  static constexpr uint64_t timeoutMs = 120000, stableMs = 500;
  enum class State { Waiting, Ready, End };
  explicit DesktopReturn(uint64_t start) : start(start), last(start) {}
  State update(uint64_t now, bool validSession, bool ordinaryDesktop) {
    if (state == State::End || now < last || now - start >= timeoutMs ||
        !validSession || (state == State::Ready && !ordinaryDesktop))
      return state = State::End;
    last = now;
    if (!ordinaryDesktop) {
      stable = false;
    } else if (!stable) {
      stable = true;
      since = now;
    } else if (now - since >= stableMs) {
      state = State::Ready;
    }
    return state;
  }
private:
  const uint64_t start;
  uint64_t last, since{};
  bool stable{};
  State state{State::Waiting};
};
} // namespace zeph
