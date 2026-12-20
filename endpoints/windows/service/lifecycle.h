#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace zeph::service {
// Session numbers are recycled. AuthenticationId separates successive
// logons, including two logons of the same person on the same console.
struct Logon {
  uint32_t session{};
  uint64_t authentication{};
  bool operator==(const Logon &) const = default;
};
struct Console {
  Logon id{};
  bool owner{}; // exact SID, primary unelevated token, correct session
  bool active{};
  bool unlocked{};

  bool eligible() const {
    return id.session && id.session != UINT32_MAX && id.authentication &&
           owner && active;
  }
};
enum class Decision { Idle, Start, Keep, Drain };
enum class End { Requested, Quit, Recoverable };

class Lifecycle {
  std::optional<Logon> running, suppressed, failure, recovered;
  bool stopping{}, recoveryPending{}, recoveryLimit{};
  unsigned failures{};
  uint64_t after{};

public:
  Decision poll(const Console &console, uint64_t now) {
    if (running) {
      // Lock leaves the same normal desktop suspended. The host observes
      // the desktop boundary itself. Never move a process across logons.
      stopping |= !console.eligible() || *running != console.id;
      return stopping ? Decision::Drain : Decision::Keep;
    }
    if (!console.eligible() || !console.unlocked || suppressed == console.id ||
        (failure == console.id && (failures >= 3 || now < after)))
      return Decision::Idle;
    return Decision::Start;
  }
  // Only the lifecycle knows whether there really is a pending restart.
  // Recompute this after unlock instead of keeping the last transient state.
  const wchar_t *idleState(const Console &console) const {
    if (!console.eligible() || !console.unlocked)
      return L"Waiting";
    if (suppressed == console.id)
      return recoveryLimit ? L"RecoveryLimit" : L"Exited";
    if (failure == console.id)
      return recoveryPending ? L"Recovery" : failures >= 3 ? L"StartFailed" : L"Retry";
    return L"Waiting";
  }
  // One explicit operator request, limited to this terminal state and
  // this unlocked logon. It cannot grant another automatic recovery.
  bool reopen(const Console &console) {
    if (running || !console.eligible() || !console.unlocked)
      return false;
    if (suppressed == console.id) {
      suppressed.reset();
      recoveryLimit = false;
      return true;
    }
    if (failure == console.id && failures >= 3) {
      failure.reset();
      return true;
    }
    return false;
  }
  void started(Logon id) {
    running = id;
    recoveryPending = false;
    failure.reset();
    stopping = false;
  }
  void failed(Logon id, uint64_t now) {
    recoveryPending = false;
    failures = failure == id ? failures + 1 : 1;
    failure = id;
    after = now + 5000;
  }
  void finished(End reason, uint64_t now) {
    if (!running)
      return;
    const auto last = *running;
    running.reset();
    if (stopping || reason == End::Requested)
      return;
    if (reason == End::Recoverable && recovered != last) {
      // Only one recovery per logon, only after the host explicitly
      // reported opt-in and reached its normal ready state.
      recovered = last;
      failed(last, now);
      recoveryPending = true;
    } else {
      suppressed = last;
      recoveryLimit = reason == End::Recoverable;
    }
  }
};

// Known unhandled Windows exceptions only. Console closure, Task Manager
// termination, normal exits and shutdown are intentional for this purpose.
inline constexpr bool crash(uint32_t code) {
  switch (code) {
  case 0xc0000005u: // access violation
  case 0xc000001du: // illegal instruction
  case 0xc0000094u: // integer division by zero
  case 0xc00000fdu: // stack overflow
  case 0xc0000374u: // heap corruption
  case 0xc0000409u: // fail-fast
  case 0xe06d7363u: // unhandled MSVC exception
    return true;
  default:
    return false;
  }
}

inline constexpr std::wstring_view leasePrefix = L"Global\\Zephpane.host.";
inline bool validLeaseName(std::wstring_view name) {
  if (!name.starts_with(leasePrefix) || name.size() != leasePrefix.size() + 32)
    return false;
  for (auto c : name.substr(leasePrefix.size()))
    if (!(c >= L'0' && c <= L'9') && !(c >= L'a' && c <= L'f'))
      return false;
  return true;
}
} // namespace zeph::service
