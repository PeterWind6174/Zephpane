#include "DesktopMarker.h"
#include "agent-invitation.h"
#include "desktop-return.h"
#include "input-pulse.h"
#include "policy.h"
#include "reception.h"
#include "route-selection.h"
#include "video-policy.h"
#include "vp8-workers.h"
#include <array>
#include <barrier>
#include <iostream>
#include <thread>
#include <vector>

// Relative motion is intentionally cumulative within a short interval.
// Synthetic timestamps also cover machines past the low 32-bit tick wrap.
static bool pointerPriority() {
  using zeph::ControlGate;
  constexpr uint64_t wrap = uint64_t{1} << 32;
  ControlGate idle;
  const auto initial = idle.version();
  for (unsigned i = 0; i < 100000; ++i) {
    const auto t = wrap - 1000 + 200ULL * i;
    if (idle.activity(t, false, 3) || idle.activity(t + 20, false, 4) ||
        idle.activity(t + 160, false) || idle.tick(t + 160) ||
        !idle.accepts(initial) || idle.paused())
      return false;
  }
  // A real click or key is never debounced even amid ignored jitter.
  if (!idle.activity(wrap + 20000000, true) || idle.accepts(initial))
    return false;
  for (const auto start : {uint64_t{1000}, wrap - 80, wrap + 1000}) {
    for (unsigned split = 1; split < 8; ++split) {
      for (unsigned wait : {0u, 500u, 3000u, 30000u, 60000u}) {
        const auto delay = wait < 500 ? 500u : wait > 30000 ? 30000u : wait;
        ControlGate moving(wait);
        const auto old = moving.version();
        if (moving.activity(start, false, split) ||
            !moving.activity(start + 160, false, 8 - split) ||
            moving.accepts(old) || !moving.paused())
          return false;
        const auto held = moving.version();
        const auto last = start + 160 + delay - 1;
        if (moving.activity(last, true) || moving.version() != held ||
            moving.tick(last + delay - 1) || !moving.tick(last + delay) ||
            moving.accepts(held) || moving.accepts(old) ||
            !moving.accepts(moving.version()))
          return false;
        ControlGate outside(wait);
        if (outside.activity(start, false, split) ||
            outside.activity(start + 161, false, 8 - split) ||
            !outside.activity(start + 162, false, split))
          return false;
      }
    }
  }
  return true;
}

// A report just before a real movement must not split it across two fixed
// time buckets. Conversely, the expired prefix must not count toward a
// sub-threshold movement. The samples carry distances, not coordinates.
static bool slidingMotion() {
  using zeph::ControlGate;
  constexpr uint64_t start = (uint64_t{1} << 32) - 160;
  for (unsigned lead = 0; lead < 7; ++lead) {
    for (unsigned split = 1; lead + split < 8; ++split) {
      for (unsigned first = 1; first <= 160; ++first) {
        for (unsigned gap = 1; gap <= 161; ++gap) {
          ControlGate g;
          const auto old = g.version();
          const auto end = start + first + gap;
          const bool crossed = gap <= 160;
          if (g.activity(start, false, lead) ||
              g.activity(start + first, false, split) ||
              g.activity(end, false, 8 - split) != crossed ||
              g.paused() != crossed || g.accepts(old) == crossed)
            return false;
        }
      }
    }
  }
  ControlGate jitter;
  for (unsigned i = 0; i < 10000; ++i)
    if (jitter.activity(start + 23 * i, false, 1))
      return false; // Eight consecutive steps require 161 ms.
  if (!jitter.activity(start + 23 * 9999, false, 1))
    return false;
  // A click consumes the old jitter. A subsequent real movement extends
  // the quiet period, without advancing the generation while already held.
  ControlGate held(500);
  if (held.activity(1000, false, 7) || !held.activity(1001, true) ||
      held.activity(1002, false, 1) || !held.tick(1501) ||
      !held.activity(2000, true))
    return false;
  const auto paused = held.version();
  return !held.activity(2300, false, 1) &&
         !held.activity(2459, false, 4) && !held.activity(2461, false, 4) &&
         !held.tick(2500) && !held.tick(2960) && held.version() == paused &&
         held.tick(2961) && !held.accepts(paused);
}

// No raw input was observed before the link or manual pause ended. A local
// button or modifier may still be down when the last blocker goes away.
static bool heldOnResume() {
  static bool held;
  static int checks;
  for (bool link : {false, true})
    for (bool manual : {false, true}) {
      if (!link && !manual)
        continue;
      held = false;
      checks = 0;
      zeph::ControlGate gate(3000, [] {
        ++checks;
        return held;
      });
      auto initial = gate.version();
      if (manual)
        gate.pause(true, 1000);
      if (link)
        gate.holdForLink(true, 1000);
      if (!gate.paused() || checks)
        return false;
      auto blocked = gate.version();
      held = true;
      if (link)
        gate.holdForLink(false, 2000);
      if (manual && (checks || gate.pause(false, 2000)))
        return false;
      if (checks != 1 || !gate.paused() || gate.waitingForLink() ||
          gate.explicitPause() || gate.agentMayWrite(2000) ||
          gate.accepts(gate.version()) || gate.tick(4999) || checks != 1)
        return false;
      held = false;
      if (!gate.tick(5000) || checks != 2 || gate.accepts(initial) ||
          gate.accepts(blocked) || !gate.accepts(gate.version()))
        return false;
      // Resuming with free hands must not impose a fresh quiet period.
      gate.pause(true, 5100);
      if (!gate.pause(false, 5200) || checks != 3 || gate.paused())
        return false;
      held = true; // A subsequent remote drag must not pause itself.
      if (gate.tick(5500) || checks != 3)
        return false;
    }
  return true;
}

static bool heldDuringHandoff() {
  using zeph::ControlGate;
  {
    // A local drag can predate the first raw input message. Keep the
    // quiet period even if a heartbeat recovers first.
    static bool started = true;
    ControlGate first(3000, [] { return started; });
    auto before = first.version();
    first.beginHandoff(1000);
    if (!first.paused() || first.accepts(before) || first.agentMayWrite(1000))
      return false;
    first.holdForLink(true, 1200);
    first.holdForLink(false, 1300);
    if (!first.paused() || first.tick(4000))
      return false;
    started = false;
    if (first.activity(4080, true) || !first.tick(7080) || first.accepts(before))
      return false;
    auto version = first.version();
    first.beginHandoff(7400);
    if (!first.accepts(version))
      return false;
  }
  static int checks;
  static bool held;
  checks = 0;
  held = true;
  ControlGate gate(3000, [] {
    ++checks;
    return held;
  });
  auto initial = gate.version();
  if (gate.tick(1000) || gate.activity(1100, false, 3) || gate.tick(1200) ||
      checks || !gate.activity(1500, true))
    return false;
  auto paused = gate.version();
  // Hold past two deadlines. Never flip the version or allow Agent writes.
  if (gate.tick(4499) || checks || gate.tick(4500) || checks != 1 ||
      gate.tick(7499) || checks != 1 || gate.tick(7500) || checks != 2 ||
      !gate.paused() || gate.version() != paused || gate.agentMayWrite(7500))
    return false;
  held = false;
  if (gate.activity(8010, true) || gate.tick(11009) || checks != 2 ||
      !gate.tick(11010) || checks != 3 || gate.accepts(initial) ||
      gate.accepts(paused) || !gate.accepts(gate.version()) ||
      gate.tick(19000) || checks != 3)
    return false;
  // An independent link recovery and explicit resume cannot steal a hold.
  held = true;
  if (!gate.activity(20000, true))
    return false;
  gate.holdForLink(true, 20100);
  if (gate.tick(26000) || checks != 3)
    return false;
  gate.holdForLink(false, 27000);
  if (checks != 4 || !gate.paused() || gate.waitingForLink() ||
      gate.pause(true, 27100) || gate.tick(33000) || checks != 4 ||
      gate.pause(false, 33100) || !gate.paused() || checks != 5)
    return false;
  // A lost release notification must not strand the session indefinitely.
  held = false;
  return !gate.tick(36099) && gate.tick(36100) && !gate.paused() && checks == 6;
}
static bool numberedSample() {
  struct Frame {
    int width, height;
    std::vector<unsigned char> bgra;
  };
  constexpr unsigned sample = 0x163ba9;
  for (auto id : {0u, 255u << 20, 0xffffffu, 0xffefffu, 63u << 19, 7u})
    if (deskMarker::usable(id))
      return false;
  for (int width : {960, 1901, 2560}) {
    Frame f{width, width * 9 / 16, {}};
    f.bgra.resize(size_t(f.width) * f.height * 4);
    if (deskMarker::read(f, sample) != -1)
      return false;
    for (bool on : {false, true}) {
      for (int i = 0; i < 25; ++i) {
        int offset = 4 * (deskMarker::row(f.height, i) * width +
                          deskMarker::column(width, i));
        for (int ch = 0; ch < 3; ++ch)
          f.bgra[offset + ch] = deskMarker::light(sample, i, on) ? 212 : 33;
      }
      if (deskMarker::read(f, sample) != int(on))
        return false;
      for (int bit = 0; bit < 24; ++bit)
        if (deskMarker::read(f, sample ^ (1u << bit)) != -1)
          return false;
    }
    const int index = int(f.height * deskMarker::y) * width + int(width * deskMarker::x);
    f.bgra[4 * index + 1] = 112;
    if (deskMarker::read(f, sample) != -1)
      return false;
    f.bgra[4 * index + 1] = 244;
    f.bgra.pop_back();
    if (deskMarker::read(f, sample) != -1)
      return false;
    f.width = -1;
    if (deskMarker::read(f, sample) != -1)
      return false;
  }
  return true;
}

static bool desktopReturn() {
  using namespace zeph;
  using State = DesktopReturn::State;
  DesktopSelection selection;
  if (!selection.allows(L"key"))
    return false;
  for (auto action : {L"activate", L"down"}) {
    selection.handoff();
    selection.handoff();
    for (auto window : {L"blur", L"resize", L"close", L"maximize", L"layout"}) {
      if (!selection.allows(window))
        return false;
      selection.accepted(window);
    }
    for (auto blocked : {L"followFocus", L"text", L"key", L"move", L"wheel",
                         L"up", L"zoom", L"unknown"})
      if (selection.allows(blocked))
        return false;
    if (!selection.needsSelection() || !selection.allows(action))
      return false;
    selection.accepted(action);
    if (selection.needsSelection() || !selection.allows(L"wheel"))
      return false;
    selection.handoff();
    selection.requireClick();
    selection.handoff(); // another hold cannot downgrade desktop isolation
    if (!selection.needsSelection() || !selection.allows(L"blur") ||
        !selection.allows(action))
      return false;
    selection.accepted(L"blur");
    for (auto blocked : {L"followFocus", L"text", L"key", L"move", L"wheel",
                         L"up", L"zoom", L"close", L"resize", L"maximize", L"layout"})
      if (selection.allows(blocked))
        return false;
    selection.accepted(action);
    if (selection.needsSelection() || !selection.allows(L"key") ||
        !selection.allows(L"up"))
      return false;
  }
  if (!canWaitForDesktop(standard, standard, true) ||
      !canWaitForDesktop(Input | Desktop, Input | Desktop, false) ||
      canWaitForDesktop(Input | Desktop, Input | Desktop, true) ||
      canWaitForDesktop(Desktop | Fusion, Desktop | Fusion, false) ||
      canWaitForDesktop(standard, standard | Layout, false))
    return false;
  for (uint32_t bit = Inspect; bit; bit <<= 1)
    if (canWaitForDesktop(standard | bit, standard | bit, true))
      return false;
  // An ordinary personal session includes file and sound rights. A
  // protected-desktop interruption destroys these channels. It must never
  // return on a v1 media reset or silently downgrade to a limited grant.
  const auto full = LocalGrant::owner(10).rights;
  if (!desktopAccountMatches(full, full, false, "A", "A") ||
      desktopAccountMatches(full, full & ~dataRights, false, "A", "A") ||
      desktopAccountMatches(full, full, false, "A", "B") ||
      desktopAccountMatches(full, full, false, "", "") ||
      desktopAccountMatches(full, full, true, "A", "A") ||
      desktopAccountMatches(0, full, false, "A", "A"))
    return false;
  if (desktopWaitVersion(full, true) != 2 || desktopWaitVersion(full, false) ||
      desktopWaitVersion(standard, false) != 1 ||
      desktopWaitVersion(viewingRights, true) ||
      desktopWaitVersion(full | AgentConnect, true) ||
      desktopWaitVersion(full | (1u << 31), true) ||
      desktopWaitVersion(Desktop | Input | Layout, true))
    return false;
  for (bool fusion : {false, true}) {
    for (const auto scope : {full, full | interactiveAgent, standard | Audio}) {
      if (!canWaitForDesktop(scope, scope, fusion, 2, true) ||
          canWaitForDesktop(scope, scope, fusion, 1, true) ||
          canWaitForDesktop(scope, scope, fusion, 2, false) ||
          canWaitForDesktop(scope, scope, fusion, 0, true) ||
          canWaitForDesktop(scope, scope, fusion, 3, true) ||
          canWaitForDesktop(standard, scope, fusion, 2, true) ||
          canWaitForDesktop(scope, standard, fusion, 2, true))
        return false;
    }
  }
  DesktopReturn t(10);
  if (t.update(10, true, false) != State::Waiting ||
      t.update(11, true, true) != State::Waiting ||
      t.update(510, true, true) != State::Waiting ||
      t.update(512, true, false) != State::Waiting ||
      t.update(520, true, true) != State::Waiting ||
      t.update(1019, true, true) != State::Waiting ||
      t.update(1020, true, true) != State::Ready ||
      t.update(1030, true, false) != State::End ||
      t.update(1630, true, true) != State::End)
    return false;
  DesktopReturn invalid(42), expired(42), rolledBack(42);
  return invalid.update(43, false, true) == State::End &&
         invalid.update(999, true, true) == State::End &&
         expired.update(42 + DesktopReturn::timeoutMs, true, true) == State::End &&
         rolledBack.update(41, true, true) == State::End;
}

static bool workerLimits() {
  using zeph::Vp8Workers;
  Vp8Workers a, b, c;
  if (a.threads(8, 640, 480, 8) != 1 || a.threads(2, 1920, 1080, 8) != 1 ||
      a.threads(8, 944, 618, 8) != 3 || b.threads(8, 1280, 826, 8) != 3 ||
      c.threads(8, 944, 618, 8) != 1 || a.threads(8, 944, 618, 8) != 3)
    return false;
  a.release();
  a.release();
  if (c.threads(8, 944, 618, 2) != 2 || a.threads(8, 944, 618, 8) != 2)
    return false;
  a.release();
  b.release();
  c.release();
  for (int n : {3, 4, 6, 8, 12, 16}) {
    std::array<int, 12> counts{};
    std::barrier ready(int(counts.size()));
    std::array<std::thread, 12> encoders;
    for (size_t i = 0; i < counts.size(); ++i)
      encoders[i] = std::thread([&, i] {
        Vp8Workers lease;
        ready.arrive_and_wait();
        counts[i] = lease.threads(n, 1920, 1080, 8);
        ready.arrive_and_wait();
      });
    int helpers = 0;
    for (auto &task : encoders)
      task.join();
    for (int count : counts) {
      if (count < 1 || count > 8)
        return false;
      helpers += count - 1;
    }
    if (helpers != (n > 8 ? n - 2 : n / 2))
      return false;
  }
  return a.threads(12, 1920, 1080, 8) == 8 && a.threads(12, 1920, 1080, 1) == 1;
}

static bool smartHandoff() {
  using namespace zeph;
  static bool physical = false;
  ControlGate gate(3000, [] { return physical; });
  auto before = gate.version();
  gate.activity(100, true);
  auto local = gate.version();
  if (!gate.canRetake() || gate.retake(before, 101))
    return false;
  physical = true;
  if (gate.retake(local, 102) || !gate.paused())
    return false;
  physical = false;
  if (!gate.retake(local, 103) || gate.accepts(local) || gate.accepts(before) ||
      gate.retake(local, 105) || gate.agentMayWrite(110))
    return false;
  gate.activity(200, true);
  gate.pause(true, 205);
  if (gate.retake(gate.version(), 280) || !gate.explicitPause())
    return false;
  for (int kind = 0; kind <= 6; ++kind) {
    ControlGate other;
    LinkContinuity old;
    other.holdForLink(true, 100);
    if (!old.begin(other, 100))
      return false;
    if (kind == 1)
      other.activity(200, true);
    if (kind == 2) {
      other.pause(true, 300);
      other.pause(false, 310);
    }
    if (kind == 3)
      other.invalidate();
    if (kind == 4)
      other.activity(200, false, 3); // micro-motion
    if (kind == 5)
      other.activity(200, false, 12);
    if (other.retake(other.version(), 350))
      return false;
    const auto now = kind == 6 ? 10101 : 4100;
    other.holdForLink(false, now);
    if (old.matches(other, now) != (kind == 0 || kind == 4))
      return false;
    other.invalidate();
    if (old.matches(other, now + 1))
      return false;
  }
  return true;
}

int main() {
  if (!smartHandoff())
    return 106;
  if (!slidingMotion())
    return 105;
  if (!pointerPriority())
    return 104;
  if (!heldOnResume())
    return 103;
  if (!heldDuringHandoff())
    return 102;
  if (!numberedSample())
    return 101;
  if (!desktopReturn())
    return 100;
  using namespace zeph;
  {
    const std::string id(64, 'A'), nonce(64, 'B'), other(64, 'C');
    LocalGrant grant{standard, 100, 7};
    for (bool account : {false, true})
      for (bool input : {false, true})
        for (bool capture : {false, true}) {
          AgentInvitation ticket;
          auto mask = agentSession(input, capture);
          if (ticket.offer(account, id, nonce, grant, standard, mask, 500, 101) ||
              ticket.offer(account, id, nonce, grant, mask, mask | Desktop, 500, 101) ||
              ticket.offer(account, id, id, grant, mask, mask, 500, 101) ||
              (input && ticket.offer(account, id, nonce, {viewingRights, 100, 7},
                                     mask, mask, 500, 101)) ||
              !ticket.offer(account, id, nonce, grant, mask, mask, 500, 101) ||
              (savedScope(mask, optionalSavedRights) & agentRights))
            return 122;
          if (ticket.matches(!account, id, grant, mask, 500, 101) ||
              ticket.matches(account, other, grant, mask, 500, 101) ||
              ticket.matches(account, id, {standard, 101, 7}, mask, 500, 101) ||
              ticket.matches(account, id, grant, mask ^ CaptureWindow, 500, 101) ||
              ticket.matches(account, id, grant, mask, 900500, 101) ||
              ticket.matches(account, id, grant, mask, 501, 1001) ||
              ticket.matches(account, id, grant, mask, 499, 101) ||
              ticket.consume(account, id, other, grant, mask, 501, 101) ||
              !ticket.consume(account, id, nonce, grant, mask, 501, 101) ||
              ticket.consume(account, id, nonce, grant, mask, 501, 101))
            return 123;
        }
  }
  {
    using namespace std::chrono_literals;
    using Loss = ice::Interruption;
    using Result = Loss::Result;
    Loss ice;
    const auto t = Loss::Time{} + 1s;
    if (ice.update(true, false, t) != Result::Unchanged ||
        ice.update(false, false, t) != Result::Terminate ||
        ice.update(false, true, t) != Result::Hold ||
        ice.update(false, true, t + 10s) != Result::Unchanged ||
        ice.expired(t + 11999ms) || !ice.expired(t + 12s) ||
        ice.update(true, true, t + 12s) != Result::Terminate)
      return 120;
    ice = {};
    if (ice.update(false, true, t) != Result::Hold ||
        ice.update(true, true, t + 6s) != Result::Rejoined || ice.expired(t + 40s))
      return 121;
  }
  if (!workerLimits())
    return 101;
  for (uint32_t i = 0; i <= knownRights; ++i) {
    uint32_t safe = sanitize(i);
    if ((safe & ~i) || sanitize(safe) != safe ||
        (granted(safe, Automate) && !granted(i, Input | Inspect)) ||
        (granted(safe, Layout) && !granted(i, Fusion | Input)) ||
        (granted(safe, CaptureWindow) && !granted(i, Inspect)))
      return 1;
  }
  using enum CodecChoice;
  for (const auto a : {"host", "srflx", "prflx"}) {
    for (const auto b : {"host", "srflx", "prflx"}) {
      if (!ice::directUdp(a, b, "udp", "udp") ||
          ice::directUdp(a, b, "udp", "tcp") ||
          ice::directUdp(a, b, "", "udp") ||
          ice::directUdp(a, b, "tls", "udp"))
        return 1;
    }
    for (const auto other : {"", "relay", "unknown", "host+relay"}) {
      if (ice::directUdp(a, other, "udp", "udp") ||
          ice::directUdp(other, a, "udp", "udp"))
        return 1;
    }
  }
  static_assert(preferAvc(Automatic, 2560, 1440, false, false, 0,
                          ice::directUdp("host", "prflx", "udp", "udp")));
  static_assert(!ice::directUdp("srflx", "relay", "udp", "udp"));
  static_assert(preferAvc(Automatic, 2560, 1440, false, false, 0, false));
  static_assert(chooseVideo(0, false, false, 30, 0, true).kbps == 4200);
  {
    constexpr auto balanced = chooseVideo(0, true, false, 0, 0, true);
    static_assert(balanced.hz == 30 && balanced.kbps == 12500);
    static_assert(balanced.senderHz(2560, 1440, true, true, false) == 60);
    static_assert(balanced.senderHz(1440, 2560, true, true, false) == 60);
    static_assert(balanced.senderHz(2560, 1440, true, true, true) == 30);
    static_assert(balanced.senderHz(2560, 1440, false, true, false) == 30);
    static_assert(balanced.senderHz(2560, 1440, true, false, false) == 30);
    static_assert(balanced.senderHz(2560, 1438, true, true, false) == 30);
    static_assert(balanced.senderHz(-2560, 1440, true, true, false) == 30);
    static_assert(chooseVideo(0, false, false, 0, 0, true)
                      .senderHz(2560, 1440, true, true, false) == 30);
    static_assert(chooseVideo(1, true, false, 0, 0, true)
                      .senderHz(2560, 1440, true, true, false) == 30);
    static_assert(chooseVideo(5, true, false, 30, 12500, false)
                      .senderHz(2560, 1440, true, true, false) == 30);
    static_assert(chooseVideo(6, true, true, 0, 0, true)
                      .senderHz(2560, 1440, true, true, false) == 15);
  }
  static_assert(preferAvc(Automatic, 1920, 1080, true, false, 0));
  static_assert(preferAvc(Automatic, 1920, 1080, false, false, 0));
  static_assert(preferAvc(Automatic, 1920, 1080, false, false, 0, true));
  static_assert(preferAvc(Automatic, 1280, 720, false, false, 0, true));
  static_assert(!preferAvc(Software, 2560, 1440, false, false, 0, true));
  static_assert(!preferAvc(Automatic, 2560, 1440, false, true, 0, true));
  static_assert(preferAvc(Automatic, 2560, 1440, false, false, 2, true));
  static_assert(preferAvc(Automatic, 1024, 768, true, false, 0));
  static_assert(preferAvc(Automatic, 1298, 1050, true, false, 0));
  static_assert(preferAvc(Automatic, 160, 120, true, false, 5));
  {
    using namespace std::chrono_literals;
    static_assert(retryHardware(true, false, false, 2, false, 3s));
    static_assert(!retryHardware(true, false, false, 3, false, 2999ms));
    static_assert(!retryHardware(true, true, false, 3, false, 5s));
    static_assert(!retryHardware(true, false, false, 1, false, 5s));
    static_assert(!retryHardware(true, false, false, 3, true, 5s));
    static_assert(!retryHardware(false, false, false, 3, false, 5s));
    static_assert(!retryHardware(true, false, true, 3, false, 5s));
  }
  static_assert(!preferAvc(Automatic, 158, 120, true, false, 5));
  static_assert(!preferAvc(Automatic, 160, 120, true, false, 6));
  static_assert(hardwarePath(Automatic, true, true, false, true) == HardwarePath::Avc);
  static_assert(hardwarePath(Automatic, false, true, false, false) == HardwarePath::Hevc);
  static_assert(hardwarePath(Automatic, true, true, true, true) == HardwarePath::Main10);
  static_assert(hardwarePath(PreferHardware, false, true, false, true) == HardwarePath::None);
  static_assert([] {
    HardwarePool pool;
    for (unsigned i = 1; i <= 6; ++i)
      if (!pool.reserve(i, i == 1, i * 20, i != 2))
        return false;
    return !pool.reserve(6, true, 0, false) && !pool.reserve(7, false, 0, true) &&
           pool.reserve(7, true, 120, false) && !pool.contains(3) &&
           pool.contains(1) && pool.contains(2) && pool.contains(6) &&
           pool.reserve(8, true, 130, false) && !pool.contains(4) &&
           pool.reserve(9, true, 140, false) && pool.reserve(10, true, 150, false) &&
           !pool.reserve(11, true, 160, false) && pool.count == 6;
  }());
  static_assert(preferAvc(Automatic, 1280, 720, true, false, 1));
  static_assert(interactiveVideo(6, true, true, true, 0, 0, true).hz == 60);
  static_assert(!WindowPicture::bounded(5, 112).custom());
  static_assert(WindowPicture::bounded(7, 0).requestedRate(120) == 0);
  static_assert(WindowPicture::bounded(7, 1).requestedRate(120) == 120);
  static_assert(WindowPicture::bounded(6, 30).requestedRate(0) == 30);
  static_assert(WindowPicture::bounded(6, 120).choose(1, 0, false, true, false, 0, 0, true).hz == 60);
  {
    PictureActivity flow;
    const auto base = interactiveVideo(6, false, true, false, 0, 0, true);
    const auto chosen = [&] { return flow.adapt(base, true, true, false, true, false, false); };
    // Padding, a caret and identical frames don't turn a document into a
    // video. Exercise the same classifier for BGRA and the P010 luma plane.
    std::array<uint8_t, 80 * 10> image{};
    for (int i = 0; i < 48; ++i) {
      image[1] ^= 255;
      image[78] ^= 255;
      flow.motion.observe(image.data(), 16, 10, 80, false);
    }
    if (flow.motion.changes) return 1;
    const auto play = [&](bool hdr) {
      for (int n = 0; n < 24; ++n) {
        image.fill(n % 2 ? 96 : 48);
        flow.motion.observe(image.data(), 16, 10, 80, hdr);
      }
      flow.sample(false, false, true);
    };
    play(false);
    if (chosen().hz != 30) return 1;
    play(true);
    const auto metered = flow.adapt(base, true, true, false, true, false, false, true);
    if (metered.kbps > 3000 || metered.hz > 30 || !metered.stillDelay ||
        flow.adapt(base, false, true, false, true, false, false, true) != base ||
        flow.adapt(base, true, true, true, true, false, false, true).hz != 60) return 1;
    if (chosen().hz != 60 ||
        flow.adapt(base, true, false, false, true, false, false).hz != 30) return 1;
    flow.sample(true, true, true);
    if (flow.constrained || flow.adapt(base, true, true, false, true, false, true) != chosen())
      return 1;
    flow.sample(true, true, true);
    const auto fixedHz = withFrameRate(base, 60, false, true, false, false);
    const auto limited = flow.adapt(fixedHz, true, false, false, true, false, false, true);
    if (limited.hz != 60 || limited.kbps >= metered.kbps ||
        flow.adapt(fixedHz, false, false, false, true, false, false, true) != fixedHz)
      return 1;
    if (!flow.constrained || chosen().kbps >= base.kbps ||
        flow.adapt(base, false, true, false, true, false, false) != base) return 1;
    for (int i = 0; i < 3; ++i) flow.sample(false, false, true);
    if (chosen().hz != 30 || chosen().kbps != base.kbps || flow.playback) return 1;
    play(true);
    flow.sample(false, false, false);
    if (flow.motion.width || flow.busy || flow.playback || flow.constrained) return 1;
    // A visible second window can never reach the foreground threshold
    // before being detected. No boost on a congested link or on battery.
    for (int i = 0; i < 2; ++i) {
      flow.motion.changes = 12;
      flow.sample(false, false, true);
    }
    if (flow.playback || base.foreground(2, false) != 12) return 1;
    for (int i = 0; i < 2; ++i) {
      flow.motion.changes = 10;
      flow.sample(false, false, true, true);
      if (flow.playback != bool(i)) return 1;
    }
    const auto side = flow.adapt(base, true, true, false, true, false, false, false, true);
    const auto lanRate = flow.backgroundRate(true, true, false, false);
    const auto wanRate = flow.backgroundRate(false, true, false, false);
    if (lanRate != 30 || wanRate != 24 || side.kbps != base.kbps ||
        side.foreground(2, false, wanRate) != 24 || side.foreground(1, false, lanRate) != 3 ||
        side.foreground(0, false, lanRate) || flow.backgroundRate(true, true, true, false) ||
        flow.backgroundRate(false, false, false, false) || flow.backgroundRate(false, true, false, true))
      return 1;
    flow.sample(true, false, true, true);
    if (flow.backgroundRate(true, true, false, false)) return 1;
    flow.sample(false, false, false);
    if (flow.playback) return 1;
  }
  static_assert(WindowPicture::bounded(1, 30).choose(6, 60, true, true, false, 0, 0, true).hz == 30);
  constexpr auto mobile = interactiveVideo(6, false, true, true, 0, 0, true);
  static_assert(mobile.hz == 30 && mobile.stillDelay && mobile.stillKiB &&
                mobile.kbps < interactiveVideo(6, false, true, false, 0, 0, true).kbps);
  static_assert(!interactiveVideo(3, false, true, true, 0, 0, true).stillDelay);
  static_assert(WindowPicture::bounded(7, 1).choose(6, 60, true, true, false, 0, 0, true).hz == 60);
  static_assert(interactiveVideo(6, true, true, false, 0, 0, true).stillDelay > 0);
  static_assert(interactiveVideo(6, true, false, false, 0, 0, true).hz == 30);
  static_assert(interactiveVideo(0, true, true, false, 0, 0, true).hz == 30);
  static_assert(!preferAvc(PreferHardware, 1921, 1080, true, false, 0));
  static_assert(preferAvc(PreferHardware, 1232, 812, false, false, 1));
  static_assert(!preferAvc(PreferHardware, 5120, 2880, true, false, 0));
  static_assert(preferAvc(PreferHardware, 1920, 1080, true, false, 2));
  static_assert(!preferAvc(Automatic, 1920, 1080, true, true, 0));
  static_assert(!preferAvc(Software, 1920, 1080, true, false, 0));
  static_assert(avcGopFrames(60, 2560, 1440, true, true) == 3600);
  static_assert(avcGopFrames(30, 1440, 2560, true, true) == 1800);
  static_assert(avcGopFrames(60, 2560, 1438, true, true) == 3600);
  static_assert(avcGopFrames(60, 2560, 1440, true, false) == 120);
  static_assert(avcGopFrames(15, 2560, 1440, true, true) == 30);
  static_assert(avcGopFrames(60, 1920, 1080, true, true) == 3600);
  static_assert(avcGopFrames(30, 1080, 1920, true, true) == 1800);
  static_assert(avcGopFrames(60, 3840, 2160, false, true) == 120);
  static_assert(avcGopFrames(60, 1920, 1080, true, false) == 120);
  static_assert(avcGopFrames(60, 1920, 1078, true, true) == 3600);
  static_assert(avcGopFrames(60, 1298, 1050, true, true) == 3600);
  static_assert(avcGopFrames(60, 640, 480, true, true) == 3600);
  static_assert(avcGopFrames(15, 1920, 1080, true, true) == 30);
  static_assert(avcGopFrames(120, 1920, 1080, true, true) == 7200);
  static_assert(avcGopFrames(60, 128, 96, true, true) == 120);
  static_assert(videoBufferBits(0, 0) == 64000);
  static_assert(videoBufferBits(12000000, 60) == 1000000);
  static_assert(videoBufferBits(UINT32_MAX, 1) == 12000000);
  {
    using namespace std::chrono_literals;
    KeyframeRequests requests;
    const auto t = KeyframeRequests::Time{} + 1s;
    requests.delivered(t);
    if (requests.take(t + 10ms, true) || requests.take(t + 499ms, true) ||
        !requests.take(t + 500ms, false) || requests.take(t + 501ms, true))
      return 107;
    requests.delivered(t + 520ms);
    if (requests.take(t + 1200ms, false) || !requests.take(t + 1200ms, true))
      return 108;
  }
  ControlGate g;
  const auto initialVersion = g.version();
  if (!g.accepts(initialVersion) || g.activity(30, false, 4) ||
      g.activity(300, false, 4) || !g.activity(321, false, 4) ||
      g.accepts(initialVersion) || g.tick(3320))
    return 2;
  auto paused = g.version();
  if (!g.tick(3321) || g.accepts(initialVersion) || g.accepts(paused) ||
      !g.accepts(g.version()))
    return 3;
  if (!g.activity(3400, true) || g.activity(5000, true) || g.tick(6400) ||
      g.pause(true, 7300) || !g.explicitPause() || g.tick(1000000) ||
      !g.paused() || !g.pause(false, 1000000))
    return 4;
  g.human(1000001);
  if (g.agentMayWrite(1003000) || !g.agentMayWrite(1003001) ||
      g.humanDelayLeft(1000001) != 3000 || g.humanDelayLeft(1003000) != 1 ||
      g.humanDelayLeft(1003001))
    return 5;
  ControlGate recent(500);
  recent.human(100);
  recent.human(300);
  if (recent.humanDelayLeft(601) != 199 || recent.agentMayWrite(601) ||
      !recent.pause(true, 650) || recent.humanDelayLeft(660) ||
      recent.agentMayWrite(900) || !recent.pause(false, 901) ||
      !recent.agentMayWrite(901))
    return 59;
  for (bool lan : {true, false}) {
    const uint64_t step = lan ? 300 : 500, start = 5000;
    {
      InputPulse p;
      ViewerPulse v;
      ControlGate gate;
      p.begin(lan, start);
      const auto delayed = start + 4 * step;
      auto send = [&](uint64_t now) {
        auto token = p.poll(gate, now);
        if (token)
          v.observe(now, token, p.confirmed(), p.timeoutMs());
        return token;
      };
      if (!p.echo(gate, send(start), start + 10) ||
          !p.echo(gate, send(start + step), start + step + 10) ||
          !p.echo(gate, send(delayed), delayed + 10))
        return 140;
      const auto fast = delayed + step / 4;
      if (send(fast - 1) || !send(fast) || p.confirmed() != 3 ||
          v.overdue(start + 6 * step) || send(fast + step - 1))
        return 141;
      // Withhold the reverse path. Both leases must still expire from the
      // last confirmed probe, not the accelerated but unconfirmed one.
      if (!send(fast + step) || !v.overdue(delayed + 5 * step) ||
          !send(delayed + 5 * step) || !gate.waitingForLink() || !v.waiting())
        return 142;
    }
    {
      InputPulse p;
      ViewerPulse v;
      ControlGate gate;
      p.begin(lan, start);
      const auto old = gate.version();
      const auto a = p.poll(gate, start);
      v.observe(start, a, 0, p.timeoutMs());
      p.transport(gate, true, start + 25);
      v.transport(true, start + 25);
      v.observe(start + 27, a + 1, a, p.timeoutMs());
      if (p.echo(gate, a, start + 30) || gate.accepts(old) || !v.waiting() ||
          p.poll(gate, start + 500))
        return 122;
      p.transport(gate, false, start + 550);
      v.transport(false, start + 550);
      const auto b = p.poll(gate, start + 550);
      v.observe(start + 555, b, a, p.timeoutMs());
      if (p.echo(gate, a, start + 580) || !b || !v.waiting() ||
          !p.echo(gate, b, start + 580) || gate.accepts(old) ||
          !gate.accepts(gate.version()))
        return 123;
      const auto follow = start + 550 + step / 4;
      if (p.poll(gate, follow - 1) || !v.waiting()) return 143;
      const auto proof = p.poll(gate, follow);
      v.observe(follow + 5, proof, p.confirmed(), p.timeoutMs());
      if (v.waiting() || v.stats().recovered != 1 || v.stats().interruptions != 1 ||
          !p.echo(gate, proof, follow + 10) || p.poll(gate, follow + step - 1) ||
          !p.poll(gate, follow + step) || gate.accepts(old))
        return 124;
      {
        using R = zeph::Reception;
        R activity;
        activity.note(R::Packet, 1001);
        activity.note(R::Packet, 2940);
        if (activity.during(1000, 3000, 3001) != 0 ||
            activity.during(1000, 1800, 3001) ||
            activity.during(1000, 3000, 2999)) return 146;
        activity.note(R::Packet, 1560);
        if (activity.during(1000, 3000, 3001) != R::Packet) return 147;
        activity.note(R::Picture, 1561);
        if (activity.during(1000, 3000, 3001) != (R::Packet | R::Picture)) return 148;
        activity.note(R::Picture, 9561);
        activity.note(R::Packet, 1562);
        if (activity.during(1000, 3000, 11000) ||
            activity.during(9000, 11000, 11000) != R::Picture) return 149;
      }
      ViewerPulse measured;
      measured.observe(1000, 1, 0, 1500, 0, 996);
      measured.observe(2651, 2, 1, 1500, 301, 1300);
      measured.observe(2700, 3, 2, 1500, 302, 1597);
      const auto &gaps = measured.stats();
      if (gaps.maxGapMs != 1651 || gaps.sendGapMs != 301 ||
          gaps.arrivalGapMs != 304 || gaps.dispatchMs != 1351 || gaps.timeouts != 1 ||
          gaps.quietProbes != 1 || gaps.quietAcks || gaps.bunchedProbes)
        return 176;
      ViewerPulse backlog;
      backlog.observe(1000, 1, 0, 1500, 0, 995);
      backlog.observe(2800, 2, 1, 1500, 303, 2790);
      backlog.observe(2801, 3, 1, 1500, 304, 2790);
      backlog.observe(2876, 4, 1, 1500, 301, 2871);
      backlog.observe(2889, 5, 1, 1500, 75, 2885);
      if (backlog.stats().bunchedProbes != 2) return 144;
      backlog.observe(5100, 6, 1, 1500, 2211, 5099);
      if (backlog.stats().bunchedProbes) return 145;
      ViewerPulse oneWay;
      for (unsigned n = 0; n <= 5; ++n)
        oneWay.observe(start + n * step, n + 1, 0, p.timeoutMs());
      const auto cutoff = start + 5 * step + 8000;
      if (!oneWay.waiting() || oneWay.stats().quietAcks != 1 ||
          oneWay.stats().quietProbes || oneWay.silent(cutoff - 1))
        return 193;
      for (unsigned n = 6; start + n * step <= cutoff; ++n)
        oneWay.observe(start + n * step, n + 1, 0, p.timeoutMs());
      if (!oneWay.silent(cutoff) || !oneWay.waiting())
        return 194;
      ViewerPulse watch;
      ViewerPulse silent;
      silent.observe(1000, 1, 0, 1500);
      silent.poll(2500);
      if (silent.silent(10499) || !silent.silent(10500))
        return 188;
      silent.observe(10501, 2, 1, 1500);
      if (silent.silent(10501) || !silent.waiting())
        return 189;
      silent.transport(true, 11000);
      if (silent.silent(22000))
        return 190;
      silent.transport(false, 22000);
      if (silent.silent(22001) || !silent.silent(30000))
        return 191;
      silent.observe(30001, 3, 0, 1500);
      silent.observe(30301, 4, 3, 1500);
      if (silent.waiting() || silent.silent(43000))
        return 192;
      watch.transport(true, start);
      if (!watch.waiting())
        return 125;
      watch.transport(false, start + 100);
      if (watch.waiting() || watch.stats().lastHoldMs != 100)
        return 126;
    }
    // Old hosts do not acknowledge the echo. They must remain usable.
    ControlGate gate;
    InputPulse pulse;
    ViewerPulse viewer;
    viewer.observe(start, 1, 0, 0);
    viewer.poll(start + 20000);
    if (viewer.waiting() || viewer.overdue(start + 30000) || viewer.enabled() ||
        viewer.stats().timeouts || viewer.stats().maxGapMs)
      return 16;
    if (pulse.poll(gate, start) || pulse.echo(gate, 1, start))
      return 6;
    pulse.begin(lan, start);
    const auto a = pulse.poll(gate, start);
    auto ttl = pulse.timeoutMs();
    if (ttl != 5 * step || pulse.confirmed())
      return 17;
    viewer.observe(start, a, pulse.confirmed(), ttl);
    auto before = gate.version();
    if (!a || pulse.poll(gate, start + step - 1) ||
        pulse.echo(gate, a + 1, start + 1) ||
        !pulse.echo(gate, a, start + 30) || pulse.echo(gate, a, start + 31))
      return 7;
    auto late = pulse.poll(gate, start + step);
    if (pulse.confirmed() != a)
      return 18;
    viewer.observe(start + step, late, pulse.confirmed(), ttl);
    if (viewer.overdue(start + ttl - 1) || !viewer.overdue(start + ttl))
      return 19;
    // Complete loss and late acknowledgements. The first new message
    // cannot release the viewer. No pre-timeout receipt may be reused.
    viewer.observe(start + ttl, 3, late, ttl);
    if (!viewer.waiting())
      return 20;
    viewer.observe(start + ttl + 10, 4, late, ttl);
    viewer.observe(start + ttl + 15, 4, 3, ttl);
    viewer.observe(start + ttl + 20, 5, 5, ttl);
    if (!viewer.waiting())
      return 21;
    viewer.observe(start + ttl + step, 6, 3, ttl);
    if (viewer.waiting() || !viewer.enabled() || viewer.stats().timeouts != 1 ||
        viewer.stats().recovered != 1 || viewer.stats().lastHoldMs != step ||
        viewer.stats().maxGapMs != ttl - step)
      return 22;
    // A stream of fresh requests with no confirmed return path is a
    // unidirectional outage, even though traffic keeps arriving.
    for (uint64_t i = 2; i <= 5; ++i)
      viewer.observe(start + ttl + i * step, 5 + i, 3, ttl);
    if (!viewer.waiting())
      return 23;
    viewer.observe(start + 2 * ttl + 10, 11, 10, ttl);
    if (viewer.waiting() || viewer.stats().timeouts != 2 ||
        viewer.stats().recovered != 2 || viewer.stats().lastHoldMs != 10 ||
        viewer.stats().longestHoldMs != step ||
        viewer.stats().maxGapMs != ttl - step)
      return 24;
    viewer.poll(start);
    if (!viewer.waiting())
      return 25;
    auto valid = pulse.poll(gate, start + 2 * step);
    if (!pulse.echo(gate, valid, start + 3 * step) ||
        pulse.echo(gate, late, start + 3 * step))
      return 8;
    auto cutoff = start + 7 * step; // measured from the send, never the echo
    auto stale = pulse.poll(gate, cutoff - step);
    if (!gate.accepts(before) || pulse.echo(gate, stale, cutoff))
      return 9;
    auto slow = pulse.poll(gate, cutoff);
    auto held = gate.version();
    if (!gate.waitingForLink() || !gate.paused() || gate.accepts(before) ||
        gate.accepts(held) || gate.agentMayWrite(cutoff) ||
        pulse.echo(gate, stale, cutoff + 1) ||
        pulse.echo(gate, slow, cutoff + 3 * step))
      return 10;
    auto recovery = pulse.poll(gate, cutoff + 3 * step);
    if (!pulse.echo(gate, recovery, cutoff + 3 * step + 30) ||
        gate.accepts(before) || gate.accepts(held) ||
        !gate.accepts(gate.version()) || gate.waitingForLink())
      return 11;
    // A manual pause survives loss and recovery, including changed reasons
    // while the gate is already closed. A pulse never overrides local input.
    gate.pause(true, cutoff + 4 * step);
    auto manual = gate.version();
    auto time = cutoff + 8 * step;
    auto next = pulse.poll(gate, time);
    if (manual == gate.version() || !gate.waitingForLink() ||
        !pulse.echo(gate, next, time + 1) || !gate.explicitPause() ||
        !gate.paused() || gate.waitingForLink())
      return 12;
    next = pulse.poll(gate, time += 5 * step);
    gate.activity(time, true);
    if (gate.pause(false, time + 1) || !gate.waitingForLink() ||
        !pulse.echo(gate, next, time + 2) || !gate.paused() ||
        gate.tick(time + 2999) || !gate.tick(time + 3000))
      return 13;
    // Regressed clock, ring wrap, out-of-range token and duplicate replies.
    auto after = gate.version();
    next = pulse.poll(gate, start);
    if (gate.accepts(after) || !gate.waitingForLink() ||
        pulse.echo(gate, UINT64_MAX, start) ||
        pulse.echo(gate, next, start - 1))
      return 14;
    for (int i = 1; i <= 10000; ++i) {
      // Resume the monotonic timeline after the local cooldown. Rewinding
      // the clock must not let network recovery bypass that cooldown.
      auto n = time + 3000 + i * step, token = pulse.poll(gate, n);
      if (!token || !pulse.echo(gate, token, n + 10) ||
          pulse.echo(gate, next, n + 10) || !gate.accepts(gate.version()))
        return 15;
    }
  }
  std::cout << "All grant subsets, local priority, stale input, cooldown, "
               "explicit pause and link recovery OK\n";
}
