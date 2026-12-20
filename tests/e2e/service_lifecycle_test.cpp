#include "../../endpoints/windows/service/lifecycle.h"
#include <cstdio>
#include <cstdlib>

using namespace zeph::service;

#define CHECK(condition)                                                      \
  do {                                                                        \
    if (!(condition)) {                                                       \
      std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition);             \
      return EXIT_FAILURE;                                                    \
    }                                                                         \
  } while (false)

int main() {
  constexpr Console owner{{1, 121}, true, true, true};
  constexpr Console next{{1, 122}, true, true, true};
  constexpr Console locked{{1, 121}, true, true, false};
  constexpr Console disconnected{{1, 121}, true, false, false};
  constexpr Console other{{2, 436}, false, true, true};
  constexpr Console unknown{};
  for (auto denied : {locked, disconnected, other, unknown, Console{{0, 42}, true, true, true},
                      Console{{1, 0}, true, true, true}}) {
    Lifecycle state;
    CHECK(state.poll(denied, 0) == Decision::Idle);
  }

  Lifecycle state;
  CHECK(state.poll(owner, 0) == Decision::Start);
  state.started(owner.id);
  CHECK(state.poll(owner, 10) == Decision::Keep);
  CHECK(state.poll(locked, 20) == Decision::Keep);
  CHECK(state.poll(locked, 99999) == Decision::Keep);
  CHECK(state.poll(owner, 100000) == Decision::Keep);
  CHECK(state.poll(other, 100010) == Decision::Drain);
  CHECK(state.poll(owner, 100020) == Decision::Drain);
  state.finished(End::Requested, 100021);
  CHECK(state.poll(other, 100030) == Decision::Idle);
  CHECK(state.poll(owner, 100040) == Decision::Start);
  state.started(owner.id);
  // An explicit Quit, duplicate instance or a failure without opt-in
  // must not be undone by unlock or a missed session notification.
  state.finished(End::Quit, 100070);
  CHECK(state.poll(unknown, 100080) == Decision::Idle);
  CHECK(state.poll(locked, 100090) == Decision::Idle);
  CHECK(state.poll(owner, 999999) == Decision::Idle);
  CHECK(state.idleState(owner) == std::wstring_view(L"Exited"));
  CHECK(state.idleState(locked) == std::wstring_view(L"Waiting"));
  CHECK(!state.reopen(locked) && !state.reopen(other) && !state.reopen(next));
  CHECK(state.poll(owner, 999999) == Decision::Idle);
  auto manual = state;
  CHECK(manual.reopen(owner) && !manual.reopen(owner));
  CHECK(manual.poll(owner, 999999) == Decision::Start);
  manual.started(owner.id);
  CHECK(!manual.reopen(owner) && manual.poll(owner, 999999) == Decision::Keep);
  CHECK(state.poll(next, 1000000) == Decision::Start);
  state.started(next.id);
  CHECK(state.poll(owner, 1000010) == Decision::Drain);

  CHECK(crash(0xc0000005) && crash(0xc00000fd) && crash(0xe06d7363));
  CHECK(!crash(0xc000013a) && !crash(0xffffffff) && !crash(2));
  Lifecycle crash;
  crash.started(owner.id);
  crash.finished(End::Recoverable, 250);
  CHECK(crash.poll(owner, 5249) == Decision::Idle);
  CHECK(crash.idleState(owner) == std::wstring_view(L"Recovery"));
  CHECK(!crash.reopen(owner));
  CHECK(crash.poll(locked, 5250) == Decision::Idle);
  CHECK(crash.poll(owner, 5250) == Decision::Start);
  crash.started(owner.id);
  crash.finished(End::Recoverable, 5300);
  CHECK(crash.poll(owner, 5000000) == Decision::Idle);
  CHECK(crash.idleState(owner) == std::wstring_view(L"RecoveryLimit"));
  CHECK(crash.idleState(locked) == std::wstring_view(L"Waiting"));
  CHECK(crash.reopen(owner) && crash.poll(owner, 5000000) == Decision::Start);
  crash.started(owner.id);
  crash.finished(End::Recoverable, 5000010);
  CHECK(crash.poll(owner, 5010000) == Decision::Idle);
  CHECK(crash.idleState(owner) == std::wstring_view(L"RecoveryLimit"));
  CHECK(crash.poll(next, 5000000) == Decision::Start);

  Lifecycle transient;
  transient.failed(owner.id, 10);
  CHECK(transient.poll(owner, 110) == Decision::Idle);
  CHECK(transient.poll(next, 115) == Decision::Start);
  CHECK(transient.poll(owner, 5010) == Decision::Start);
  transient.failed(owner.id, 5010);
  transient.failed(owner.id, 10010);
  CHECK(transient.poll(owner, 600000) == Decision::Idle);
  CHECK(transient.idleState(owner) == std::wstring_view(L"StartFailed"));
  CHECK(!transient.reopen(disconnected) && !transient.reopen(next));
  CHECK(transient.reopen(owner) && transient.poll(owner, 600000) == Decision::Start);
  CHECK(transient.poll(next, 10011) == Decision::Start);

  CHECK(validLeaseName(L"Global\\Zephpane.host.1234567890abcdef1234567890abcdef"));
  for (auto invalid : {L"Global\\Zephpane.host.", L"Local\\Zephpane.host.1234567890abcdef1234567890abcdef",
                       L"Global\\Zephpane.host.1234567890abcdef1234567890abcdeg",
                       L"Global\\Zephpane.host.1234567890abcdef1234567890abcdef.ready",
                       L"Global\\OtherEvent"})
    CHECK(!validLeaseName(invalid));
  std::puts("service owner=ok lock=held disconnect=drain quit=honored "
            "reused-session=isolated retries=bounded lease=checked");
  return 0;
}
