#pragma once
#include "policy.h"

namespace zeph {

// Only an existing personal office grant may keep a control connection idle.
// This never grants access to a protected desktop, even with an active timer.
constexpr bool canWaitForDesktop(uint32_t current, uint32_t saved, bool fusion) {
  return current == saved && !(current & ~standard) &&
         granted(current, Input | (fusion ? Fusion : Desktop));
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
