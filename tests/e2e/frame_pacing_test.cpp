#include "frame-pacing.h"
#include "media-sample.h"
#include <deque>
#include <iostream>
#include <limits>
#include <map>

namespace {
bool packetSendDelay() {
  zeph::PacketSendDelay a, b;
  // Two independent intervals from the Windows sender in the stutter trial.
  if (a.observe(3642, 26478) != -1 || b.observe(10, 10) != -1 ||
      std::abs(a.observe(3949, 122429) - 312.54397) > .001 ||
      std::abs(a.observe(4347, 559977) - 1099.36683) > .001 ||
      b.observe(15, 15) != 1)
    return false;
  // No transmission is not evidence of zero queueing. A real zero delta
  // with new packets is, and missing or reset counters cannot bridge gaps.
  if (b.observe(15, 15) != -1 || b.observe(19, 15) != 0 ||
      b.observe(20, 2) != -1 || b.observe(25, 7) != 1 ||
      b.observe(5, 20) != -1 || b.observe(6, 20.5) != .5)
    return false;
  for (double gap : {-1., std::numeric_limits<double>::quiet_NaN(),
                     std::numeric_limits<double>::infinity()}) {
    if (a.observe(4400, gap) != -1 || a.observe(4410, 670000) != -1 ||
        a.observe(4420, 670100) != 10)
      return false;
  }
  const auto big = std::numeric_limits<uint64_t>::max();
  return b.observe(0, 0) == -1 && b.observe(big - 3, 400) == -1 &&
         b.observe(big, 406) == 2 && b.observe(1, 407) == -1;
}

bool controlWake() {
  using namespace std::chrono_literals;
  using namespace zeph;
  const auto start = FrameClock::time_point{} + 2s;
  if (waitingForFirstPicture(false, 1, start, start + 5ms) ||
      !waitingForFirstPicture(false, 2, start, start + 40ms) ||
      !waitingForFirstPicture(false, 8, start, start + 90ms) ||
      waitingForFirstPicture(true, 2, start, start + 40ms) ||
      waitingForFirstPicture(false, 2, start, start + 125ms) ||
      waitingForFirstPicture(false, 12, start, start + 15ms))
    return false;
  ControlWake wake;
  if (!wake.due(start) || wake.due(start + 20ms))
    return false; // Still one pending batch, even after a slow readback.
  wake.drained();
  if (!wake.due(start + 21ms))
    return false;
  wake.drained();
  if (wake.due(start + 32ms) || !wake.due(start + 33ms))
    return false;
  // A timer-driven poll can always drain queued input. Bound only the
  // additional wakeups, even if every message starts a new batch.
  for (const auto period : {250us, 16667us}) {
    ControlWake stream;
    int signals = 0;
    for (int i = 0; i < 240; ++i) {
      signals += stream.due(start + period * i);
      stream.drained();
    }
    if (signals != (period == 250us ? 5 : 240))
      return false;
  }
  return true;
}
bool captureOrder() {
  using namespace std::chrono_literals;
  const auto start = zeph::FrameClock::time_point{} + 1s;
  zeph::WindowStarts warm;
  if (!warm.admit(false, start) || !warm.admit(false, start + 1ms) ||
      !warm.admit(false, start + 2ms) || warm.admit(false, start + 3ms) ||
      !warm.admit(true, start + 5ms))
    return false;
  warm = {};
  if (!warm.admit(false, start) || warm.admit(false, start + 25ms) ||
      zeph::paceBackground(true, 16, false, 2, true))
    return false;
  using Start = zeph::WindowStarts::Action;
  zeph::WindowStarts replacing;
  if (replacing.schedule(false, true, true, true, start) != Start::Start ||
      replacing.schedule(false, true, true, true, start + 1ms) != Start::KeepPicture ||
      replacing.schedule(false, false, false, true, start + 2ms) != Start::Defer ||
      replacing.schedule(true, true, true, true, start + 27ms) != Start::Start ||
      replacing.schedule(false, true, false, true, start + 28ms) != Start::Start)
    return false;
  std::map<uint64_t, int> rows{{1, 0}, {2, 0}, {3, 0}, {4, 0}, {5, 0}};
  uint64_t cursor{};
  std::deque<uint64_t> seen;
  for (int i = 0; i < 4; ++i) {
    zeph::captureTurn(rows, rows.find(3), cursor,
                      [&](auto &item) { seen.push_back(item.first); },
                      [] { return true; });
    if (i == 0)
      rows.erase(1);
  }
  if (seen != std::deque<uint64_t>{3, 1, 3, 2, 3, 4, 3, 5})
    return false;
  for (int size = 0; size <= 32; ++size) {
    std::deque<int> tracks;
    for (int i = 0; i < size; i++)
      tracks.push_back(10 + 5 * i);
    for (int first = 0; first <= size; ++first) {
      auto expected = tracks;
      if (first != size)
        std::rotate(expected.begin(), expected.begin() + first,
                    expected.begin() + first + 1);
      std::deque<int> actual;
      zeph::captureFirst(tracks.begin(), tracks.end(), tracks.begin() + first,
                         [&](int &slot) { actual.push_back(slot); });
      if (actual != expected)
        return false;
    }
  }
  return true;
}
bool scrollBurst() {
  using namespace std::chrono_literals;
  const auto start = zeph::FrameClock::time_point{} + 2s;
  zeph::ScrollBurst scroll;
  auto reduced = [&](auto t) {
    return scroll.reduce(t, 2560, 1440, true, false, false);
  };
  scroll.input(true, start);
  scroll.input(true, start + 25ms);
  scroll.input(true, start + 130ms);
  scroll.input(true, start + 145ms);
  if (reduced(start + 145ms) || scroll.active(start + 145ms))
    return false;
  const auto at = start + 160ms;
  if (scroll.preferRecent(at, 30)) return false;
  scroll.input(true, at);
  if (!scroll.preferRecent(at, 30) || !scroll.preferRecent(at + 260ms, 24) ||
      scroll.preferRecent(at + 294ms, 30) || scroll.preferRecent(at, 60) ||
      scroll.preferRecent(at, 0) || scroll.preferRecent(at - 1ms, 30)) return false;
  if (scroll.active(at - 1ms) || !scroll.active(at) ||
      !scroll.active(at + 259ms) || scroll.active(at + 260ms) ||
      !reduced(at) || !reduced(at + 259ms) || reduced(at + 260ms) ||
      reduced(start) || scroll.reduce(at, 1920, 1080, false, false, false) ||
      scroll.reduce(at, 2560, 1440, true, true, false) ||
      scroll.reduce(at, 2560, 1440, true, false, true) ||
      scroll.reduce(at, 1280, 720, true, false, false))
    return false;
  scroll.input(true, at + 105ms);
  if (!reduced(at + 350ms))
    return false;
  scroll.input(false, at + 360ms);
  static_assert(zeph::scrollDivisor(1920, 1080) == 2);
  static_assert(zeph::scrollDivisor(2560, 1440) == 3);
  static_assert(zeph::scrollDivisor(3840, 2160) == 4);
  return !reduced(at + 360ms) && !scroll.active(at + 360ms) &&
         !scroll.preferRecent(at + 360ms, 30);
}

bool nativeRetry() {
  using namespace std::chrono_literals;
  using namespace zeph;
  const auto t = FrameClock::time_point{} + 30s;
  ScrollBurst scroll;
  auto begin = [&] {
    scroll = {};
    scroll.input(true, t - 310ms);
    scroll.input(true, t - 285ms);
    scroll.input(true, t - 260ms);
    scroll.submitted(t, true, true);
  };
  begin();
  if (scroll.takeNativeRetry(t + 159ms, true) ||
      !scroll.takeNativeRetry(t + 160ms, true) ||
      scroll.takeNativeRetry(t + 161ms, true))
    return false;
  for (int change = 0; change < 8; ++change) {
    begin();
    switch (change) {
    case 0: scroll.input(true, t + 80ms); break;
    case 1: scroll.input(false, t + 80ms); break;
    case 2: scroll.submitted(t + 100ms, false, true); break; // a newer image
    case 3: scroll.submitted(t, true, false); break;
    case 4: scroll.submitted(t + 190ms, true, true); break;
    case 5: scroll.submitted(t - 1ms, true, true); break;
    case 6:
      if (scroll.takeNativeRetry(t + 100ms, false))
        return false;
      break;
    case 7: scroll = {}; break;
    }
    if (scroll.takeNativeRetry(t + 160ms, true) ||
        scroll.takeNativeRetry(t + 350ms, true))
      return false;
  }
  begin();
  return !scroll.takeNativeRetry(t + 260ms, true);
}

bool inputTail() {
  using namespace zeph;
  using namespace std::chrono_literals;
  const auto t = FrameClock::time_point{} + 10s;
  const auto deadline = t + localTailDelay;
  const auto input = t + 40ms;
  // The previous pixels are still valid if the new input doesn't change
  // them. Give the new image one turn, then allow the original retry once.
  if (videoRepeatDue(deadline - 1ms, deadline, true, {}, 30) ||
      !videoRepeatDue(deadline, deadline, true, {}, 30) ||
      !videoRepeatDue(deadline, deadline, false, input, 30) ||
      videoRepeatDue(deadline, deadline, true, input, 30) ||
      videoRepeatDue(input + 33ms, deadline, true, input, 30) ||
      !videoRepeatDue(input + 34ms, deadline, true, input, 30) ||
      !videoRepeatDue(input + 17ms, deadline, true, input, 60) ||
      !videoRepeatDue(deadline + 34ms, deadline, true, deadline + 31ms, 30))
    return false;
  CaptureCadence cadence;
  cadence.captured(t, 30);
  if (!cadence.due(t + 34ms))
    return false;
  // A duplicate readback after input must not cost the next 60 Hz
  // desktop update an additional 30 Hz submission interval.
  cadence.captured(t + 34ms, 30, true);
  if (!cadence.due(t + 50ms))
    return false;
  cadence.captured(t + 50ms, 30);
  if (cadence.due(t + 65ms) || !cadence.due(t + 84ms))
    return false;
  // At most one extra read per changed picture, even if WGC keeps
  // reporting identical images. A reduced rate takes effect immediately.
  cadence.captured(t + 84ms, 30, true);
  if (!cadence.due(t + 87ms))
    return false;
  cadence.captured(t + 87ms, 30, true);
  if (cadence.due(t + 90ms) || !cadence.due(t + 121ms))
    return false;
  cadence.captured(t + 121ms, 30, true);
  if (cadence.due(t + 124ms))
    return false;
  cadence.captured(t + 156ms, 30);
  cadence.captured(t + 190ms, 15, true);
  return !cadence.due(t + 230ms) && cadence.due(t + 257ms);
}
bool cadence() {
  using namespace zeph;
  using namespace std::chrono;
  const auto start = FrameClock::time_point{} + 10s;
  // Simulate the same Windows polling intervals for the old relative
  // deadlines and the new cadence. Every poll has fresh pixels available.
  for (unsigned rate = 1; rate <= 240; ++rate) {
    for (bool active : {true, false}) {
      const auto poll =
          rate >= 90 ? 1700us : (active || rate >= 60 ? 3000us : 6500us);
      CaptureCadence schedule;
      unsigned prior{}, aligned{};
      auto relative = start;
      for (auto now = start; now < start + 10s; now += poll) {
        if (now >= relative) {
          relative = now + microseconds(1000000 / rate);
          ++prior;
        }
        if (schedule.due(now)) {
          schedule.captured(now, rate);
          if (schedule.due(now + microseconds(499999 / rate)))
            return false;
          ++aligned;
        }
      }
      if (rate == 30 || (active && (rate == 60 || rate == 120)))
        std::cout << "cadence_hz=" << rate << " poll_us=" << poll.count()
                  << " relative=" << prior << " aligned=" << aligned << "\n";
      if (aligned != 10 * rate)
        return false;
    }
  }
  CaptureCadence schedule;
  schedule.captured(start, 100);
  // Multiple empty polls cannot move the deadline. A large delay cannot
  // create an immediate burst and a rate change resets all old credit.
  if (schedule.due(start + 9ms) || !schedule.due(start + 10ms) ||
      !schedule.due(start + 55ms))
    return false;
  schedule.captured(start + 55ms, 100);
  if (schedule.due(start + 64ms) || !schedule.due(start + 65ms))
    return false;
  schedule.captured(start + 73ms, 100);
  if (schedule.due(start + 77ms) || !schedule.due(start + 78ms))
    return false;
  schedule.captured(start + 80ms, 10);
  if (schedule.due(start + 179ms) || !schedule.due(start + 180ms))
    return false;
  schedule.captured(start + 200ms, 10);
  if (schedule.due(start + 291ms) || !schedule.due(start + 292ms))
    return false;
  schedule.captured(start + 292ms, 0);
  return schedule.due(start + 292ms);
}
struct Result {
  unsigned peak{}, sent{}, messages{}, recovery{}, tail{}, late{}, confirmations{};
  unsigned wirePeak{};
};
struct Link {
  unsigned fps{60}, feedbackMs{8}, busyMs{30}, durationMs{2000}, serviceMs{11};
  bool confirm{}, local{}, nextPoll{};
};
// A 60 fps capture source with a temporary 33 fps service limit. Run a
// deterministic, FIFO path with an 8 ms control return. This is a model of a
// saturated queue, not a measurement of WebRTC on a particular network.
Result simulate(bool enabled, bool congestion, Link link = {},
                unsigned endMs = 11000) {
  using namespace zeph;
  using namespace std::chrono;
  Result result;
  FrameBacklog measure;
  BacklogReport report;
  CapturePacing pace;
  struct Entry {
    unsigned ready, value;
  };
  std::deque<Entry> frames, control;
  // 120 ticks a second represents all planned and limited frame rates.
  unsigned last{}, nextTick{120};
  MediaSample samples;
  SendWindow window;
  uint64_t count{}, total{};
  for (unsigned t = 1000; t < endMs; ++t) {
    auto now = FrameClock::time_point{} + milliseconds(t);
    // Compare consuming a completed report on the next host poll with
    // waiting for the next request. Both request at the same cadence.
    if (link.local && t % 200 == (link.nextPoll ? 3u : 0u))
      pace.sender(samples.takeDelay(1, window, now), now);
    if (link.local && t % 200 == 0) {
      StreamStats report;
      report.track = 1;
      report.sampled = now + 1ms;
      report.packets = count;
      report.packetDelayMs = double(total);
      samples.request(nullptr);
      samples.delivered({report}, true);
    }
    while (!control.empty() && control.front().ready <= t) {
      const auto delay = control.front().value;
      if (link.confirm && delay <= settledVideoDelayMs)
        result.confirmations += pace.recovered(delay, now);
      else
        pace.feedback(delay, now);
      control.pop_front();
    }
    if (t * 120 >= nextTick * 1000) {
      nextTick += 120 / pace.limit(link.fps, now);
      unsigned cost = congestion && t >= 2000 && t < 2000 + link.durationMs
                          ? link.busyMs
                          : link.serviceMs;
      last = std::max(last, t) + cost;
      frames.push_back({last, t});
      ++result.sent;
      if (t >= endMs - 1000)
        ++result.tail;
    }
    while (!frames.empty() && frames.front().ready <= t) {
      result.wirePeak = std::max(result.wirePeak, t - frames.front().value);
      ++count;
      total += t - frames.front().value -
               (congestion && frames.front().value >= 2000 &&
                        frames.front().value < 2000 + link.durationMs
                    ? link.busyMs
                    : link.serviceMs);
      auto lag = measure.observe(frames.front().value * 90, t);
      frames.pop_front();
      result.peak = std::max(result.peak, lag);
      if (lag >= videoDelayThresholdMs) {
        ++result.late;
        result.recovery = t;
      }
      if (enabled && report.due(lag, now, link.confirm)) {
        control.push_back({t + link.feedbackMs, lag});
        ++result.messages;
      }
    }
  }
  return result;
}
bool windowSummary() {
  using namespace zeph;
  using namespace std::chrono_literals;
  const auto t = FrameClock::time_point{} + 5s;
  SendWindow window;
  window.observe(10, 0, t, t);
  if (window.takeSummary(t).count)
    return false;
  // Five queued packets among a hundred hide an entire short stall in
  // the one-second mean (24 ms). The short samples still see the 480 ms.
  window.observe(15, 2400, t + 200ms, t + 200ms);
  window.observe(20, 8000, t + 200ms, t + 210ms); // repeated sample
  window.observe(100, 2400, t + 400ms, t + 400ms);
  window.observe(110, 2400, t + 600ms, t + 600ms);
  auto summary = window.takeSummary(t + 1s);
  if (summary.count != 3 || summary.peakMs != 480 ||
      window.takeSummary(t + 1s).count)
    return false;
  // A report is independent of the comparison baseline. Zero is real,
  // a discontinuity is missing and an expired peak is not replayed.
  window.observe(120, 2400, t + 1s, t + 1s);
  summary = window.takeSummary(t + 1s);
  if (summary.count != 1 || summary.peakMs != 0)
    return false;
  window.observe(130, 2500, t + 1200ms, t + 1200ms);
  if (window.takeSummary(t + 2800ms).count)
    return false;
  window.observe(240, 2600, t + 3s, t + 3s);
  window.observe(241, 65000, t + 3200ms, t + 3200ms);
  if (window.takeSummary(t + 3200ms).count)
    return false;
  window.observe(242, 65050, t + 3400ms, t + 3400ms);
  window = {}; // retired, hidden or republished
  return !window.takeSummary(t + 3500ms).count;
}
bool freshSenderSample() {
  using namespace zeph;
  using namespace std::chrono_literals;
  MediaSample media;
  SendWindow window;
  StreamStats a, b;
  const auto t = FrameClock::time_point{} + 5s;
  a.track = 7;
  b.track = 9;
  a.sampled = b.sampled = t;
  a.packets = 100;
  a.packetDelayMs = 5;
  std::vector<StreamStats> snapshot;
  if (!media.request(&snapshot) || !snapshot.empty() || media.request(nullptr))
    return false;
  media.delivered({b, a}, true);
  if (media.takeDelay(7, window, t + 3ms) != -1 || !media.request(nullptr))
    return false;
  a.sampled = b.sampled = t + 200ms;
  a.packets += 10;
  a.packetDelayMs += 3000;
  media.delivered({b, a}, true);
  if (media.takeDelay(7, window, t + 199ms) != -1 ||
      media.takeDelay(7, window, t + 203ms) != 300 ||
      media.takeDelay(7, window, t + 206ms) != -1 ||
      !media.request(&snapshot) || snapshot.size() != 2 ||
      snapshot[1].packets != 110 || snapshot[1].packetDelayMs != 3005)
    return false;
  a.sampled = t + 400ms;
  a.packets += 10;
  a.packetDelayMs += 5000;
  media.delivered({a}, false); // receiving
  if (media.takeDelay(7, window, t + 403ms) != -1 || !media.request(nullptr))
    return false;
  media.delivered({a}, true);
  if (media.takeDelay(9, window, t + 406ms) != -1 ||
      media.takeDelay(7, window, t + 409ms) != -1)
    return false;
  const auto summary = window.takeSummary(t + 1s);
  return summary.count == 1 && summary.peakMs == 300;
}
bool localPressure() {
  using namespace zeph;
  using namespace std::chrono_literals;
  const auto t = FrameClock::time_point{} + 5s;
  SendWindow window;
  if (window.observe(10, 100, t, t) != -1 ||
      window.observe(15, 1800, t, t + 200ms) != -1 ||
      window.observe(20, 500, t + 200ms, t + 400ms) != 40 ||
      window.observe(40, 8000, t + 400ms, t + 801ms) != -1 ||
      window.observe(50, 9000, t + 900ms, t + 850ms) != -1 ||
      window.observe(60, 9500, t + 1s, t + 1100ms) != -1 ||
      window.observe(65, 10000, t + 1200ms, t + 1400ms) != 100)
    return false;
  PacketSendDelay packets;
  CapturePacing pace;
  {
    CapturePacing local;
    local.sender(47, t, true);
    if (local.limit(60, t) != 60)
      return false;
    local.sender(54, t + 200ms, true);
    if (local.limit(60, t + 200ms) != 30 || local.limit(15, t + 200ms) != 15)
      return false;
    local.sender(8, t + 400ms, true);
    if (local.limit(60, t + 400ms) != 60)
      return false;
  }
  pace.sender(packets.observe(3642, 26478), t);
  if (pace.limit(60, t) != 60)
    return false;
  pace.sender(packets.observe(3949, 122429), t);
  if (pace.limit(30, t) > 15 || pace.limit(3, t) != 3)
    return false;
  pace.sender(packets.observe(4347, 559977), t + 200ms);
  for (auto invalid : {packets.observe(4347, 559977), -1., 60001.,
                       std::numeric_limits<double>::infinity(),
                       std::numeric_limits<double>::quiet_NaN()})
    pace.sender(invalid, t + 300ms);
  if (pace.limit(30, t + 699ms) > 8 || pace.limit(30, t + 700ms) != 30)
    return false;
  pace.sender(1080, t + 1s);
  pace.feedback(380, t + 1s);
  pace.sender(0, t + 1100ms);
  if (pace.sendingSlowly(t + 1100ms) || pace.limit(30, t + 1100ms) != 8)
    return false;
  pace.sender(1080, t + 1200ms);
  if (!pace.recovered(0, t + 1300ms) || pace.limit(30, t + 1300ms) > 8)
    return false;
  unsigned faster = 0, prompt = 0, trials = 0;
  for (unsigned hz : {30u, 60u})
    for (unsigned rtt : {8u, 90u, 180u, 480u})
      for (unsigned cost : {11u, 45u, 75u, 125u, 180u}) {
        Link link{hz, rtt, cost};
        // With a 480 ms return trip the old 11 s run can finish before
        // all congested frames leave the FIFO. Observe through recovery.
        auto before = simulate(true, true, link, 26000);
        link.local = true;
        auto after = simulate(true, true, link, 26000);
        link.nextPoll = true;
        auto fresh = simulate(true, true, link, 26000);
        ++trials;
        faster += after.wirePeak < before.wirePeak;
        prompt += fresh.wirePeak < after.wirePeak;
        if (fresh.wirePeak > after.wirePeak || fresh.late > after.late ||
            (cost == 11 && fresh.sent != after.sent) || fresh.tail != hz)
          return false;
        if (after.peak > before.peak || after.late > before.late ||
            (cost == 11 && after.sent != before.sent) ||
            after.wirePeak > before.wirePeak || before.tail != hz ||
            after.tail != hz) {
          std::cerr << "sender regression " << hz << "/" << rtt << "/"
                    << cost << " peak " << before.peak << "/" << after.peak
                    << " late " << before.late << "/" << after.late
                    << " tail " << before.tail << "/" << after.tail << "\n";
          return false;
        }
      }
  std::cout << "sender_models=" << trials << " lower_peak=" << faster
            << " next_poll_lower_peak=" << prompt << "\n";
  return faster > 0 && prompt > 0;
}
bool isolatedRecovery() {
  using namespace zeph;
  using namespace std::chrono_literals;
  const auto start = FrameClock::time_point{} + 2s;
  BacklogReport low;
  if (!low.due(360, start, true) || low.due(10, start + 30ms, true) ||
      low.due(20, start + 30ms, true) || low.due(40, start + 109ms, true) ||
      low.due(41, start + 110ms, true) || low.due(0, start + 120ms, true) ||
      low.due(0, start + 160ms, true) || !low.due(40, start + 200ms, true) ||
      low.due(0, start + 245ms, true) || low.due(0, start + 330ms, true) ||
      low.due(0, start + 400ms, true))
    return false;
  for (int mode = 0; mode < 4; ++mode) {
    BacklogReport sample;
    if (!sample.due(400, start, mode != 0))
      return false;
    if (mode == 1 && !sample.due(210, start + 190ms, true))
      return false;
    if (mode == 2 && sample.due(0, start + 20ms, false))
      return false;
    auto t = start + (mode == 3 ? 710ms : 240ms);
    for (auto dt : {0ms, 40ms, 80ms, 121ms})
      if (sample.due(0, t + dt, true))
        return false;
  }
  CapturePacing wifi;
  BacklogReport burst;
  if (burst.due(116, start, true, true) || !burst.due(105, start + 42ms, true, true) ||
      burst.due(18, start + 58ms, true, true) || burst.due(17, start + 98ms, true, true) ||
      !burst.due(20, start + 141ms, true, true))
    return false;
  wifi.feedback(105, start + 42ms, true);
  if (wifi.limit(60, start + 95ms) != 30 || !wifi.recovered(20, start + 141ms, true) ||
      wifi.limit(60, start + 142ms) != 60)
    return false;
  wifi.feedback(118, start + 500ms, true);
  wifi.feedback(122, start + 690ms, true);
  if (wifi.limit(60, start + 900ms) != 24)
    return false;
  CapturePacing pace;
  if (pace.recovered(0, start))
    return false;
  pace.feedback(405, start);
  if (pace.recovered(41, start + 110ms) || pace.limit(60, start + 110ms) != 8 ||
      !pace.recovered(40, start + 200ms) || pace.limit(60, start + 200ms) != 24 ||
      pace.limit(18, start + 210ms) != 18 || pace.limit(60, start + 499ms) != 24 ||
      pace.limit(60, start + 500ms) != 60 || pace.recovered(0, start + 550ms))
    return false;
  pace.feedback(400, start + 600ms);
  if (pace.limit(60, start + 650ms) != 8)
    return false;
  unsigned trials{}, improved{};
  auto compare = [&](Link link) {
    auto base = simulate(true, true, link);
    link.confirm = true;
    auto fast = simulate(true, true, link);
    ++trials;
    improved += fast.sent > base.sent;
    return fast.peak <= base.peak && fast.late <= base.late &&
           fast.wirePeak <= base.wirePeak && fast.tail >= base.tail &&
           fast.recovery <= base.recovery && fast.sent >= base.sent &&
           (!fast.confirmations || fast.sent > base.sent);
  };
  for (unsigned fps : {30u, 60u}) {
    for (unsigned feedback : {8u, 40u, 90u, 180u}) {
      for (unsigned cost : {10u, 25u, 30u, 35u, 50u, 75u, 125u, 190u, 260u, 425u})
        for (unsigned ms : {16u, 225u, 600u, 2000u, 6000u})
          if (!compare({fps, feedback, cost, ms, 10}))
            return false;
      for (unsigned cost : {150u, 180u, 220u, 260u, 300u, 340u, 380u, 420u,
                            460u, 500u, 600u, 700u})
        if (!compare({fps, feedback, cost, 1000 / fps, 10}))
          return false;
    }
  }
  std::cout << "queue_models=" << trials << " faster_recovery=" << improved << "\n";
  if (trials != 496 || improved == 0 || improved == trials)
    return false;
  // A private UDP pair also consumes independent, asynchronous sender
  // reports. Confirming one drained receiver backlog must leave both
  // sustained overload and the sender's own rate cap intact.
  trials = improved = 0;
  for (unsigned fps : {30u, 60u})
    for (unsigned feedback : {3u, 8u, 20u, 40u, 90u})
      for (unsigned cost : {10u, 25u, 30u, 35u, 50u, 75u, 125u, 190u,
                            220u, 255u, 285u, 340u, 415u, 600u})
        for (unsigned ms : {1000u / fps, 225u, 600u, 2000u})
          for (unsigned normal : {4u, 10u, 15u})
            if (!compare({fps, feedback, cost, ms, normal, false, true, true}))
              return false;
  std::cout << "lan_queue_models=" << trials << " faster_recovery=" << improved << "\n";
  return trials == 1680 && improved > 0 && improved < trials;
}
} // namespace

int main() {
  using namespace zeph;
  using namespace std::chrono_literals;
  if (!packetSendDelay())
    return 22;
  if (!controlWake())
    return 28;
  if (!windowSummary())
    return 24;
  if (!freshSenderSample())
    return 26;
  if (!inputTail())
    return 27;
  if (!localPressure())
    return 23;
  if (!isolatedRecovery())
    return 17;
  if (!scrollBurst())
    return 21;
  if (!nativeRetry())
    return 25;
  if (!cadence())
    return 12;
  if (!captureOrder())
    return 13;
  static_assert(firstKeyframeGap(true, 2, true, 2560u * 1440u) == 36ms);
  static_assert(firstKeyframeGap(false, 4, true, 1280u * 720u) == 60ms);
  static_assert(firstKeyframeGap(false, 2, false, 2560u * 1440u) == 0ms);
  static_assert(firstKeyframeGap(false, 2, true, 640u * 480u) == 0ms);
  static_assert(firstKeyframeGap(true, 1, true, 1920u * 1080u) == 0ms);
  static_assert(staggerFirstFrame(3, false, 2, false));
  static_assert(!staggerFirstFrame(3, false, 3, false));
  static_assert(!staggerFirstFrame(3, false, 2, true));
  static_assert(!staggerFirstFrame(3, true, 2, false));
  static_assert(!paceBackground(false, 4, false, 2));
  static_assert(paceBackground(false, 5, false, 2));
  static_assert(paceBackground(true, 2, false, 2));
  static_assert(!paceBackground(true, 1, false, 2));
  static_assert(!paceBackground(true, 4, true, 2));
  static_assert(!paceBackground(true, 4, false, 3));
  static_assert(senderMinimum(true, 12500, false) == 600000);
  static_assert(senderMinimum(true, 12500, true) == 120000);
  static_assert(senderMinimum(false, 4500, true) == 60000);
  static_assert(senderMinimum(false, 128, false) <= 128000);
  static_assert(relayStartDelay(128u * 128u) == 120ms);
  static_assert(relayStartDelay(1366u * 768u) == 260ms);
  static_assert(relayStartDelay(2560u * 1440u) == 400ms);
  constexpr auto area = 1362u * 1041u;
  if (backgroundStartDelay(true, 9, 60, 30000, false, area) != 40ms ||
      backgroundStartDelay(true, 9, 60, 30000, false, 1920u * 1080u) != 80ms ||
      backgroundStartDelay(true, 9, 60, 30000, true, area) != 80ms ||
      backgroundStartDelay(true, 4, 60, 30000, false, area) != 80ms ||
      backgroundStartDelay(true, 9, 60, 30000, false, 0) != 80ms ||
      backgroundStartDelay(true, 10, 60, 30000, false, area) != 80ms ||
      backgroundStartDelay(true, 9, 30, 30000, false, area) != 80ms ||
      backgroundStartDelay(true, 9, 60, 8500, false, area) != 80ms ||
      backgroundStartDelay(false, 9, 60, 30000, false, area) != 80ms)
    return 16;
  if (videoRepeatDelay(false, false, true) != 100ms ||
      videoRepeatDelay(false, false, false, true) != 160ms ||
      videoRepeatDelay(false, false, true, true) != 100ms ||
      videoRepeatDelay(false, true, false, true) != 700ms ||
      videoRepeatDelay(true, false, false, true) != 125ms ||
      videoRepeatDelay(true, true, false, true) != 300ms ||
      videoRepeatDelay(true, false, true) != 100ms ||
      videoRepeatDelay(false, false, false) != 700ms ||
      videoRepeatDelay(true, false, false) != 125ms)
    return 14;
  for (bool resumed : {false, true})
    if (videoRepeatDelay(true, true, resumed) != 300ms ||
        videoRepeatDelay(false, true, resumed) != 700ms)
      return 15;
  // Input at 0, changed WGC image at 30 ms, a missing preview and 25 ms
  // from the next submission to presentation. No new input or OS frames.
  const auto retry = firstVideoRepeat(false, false, false, true, true, false);
  if (retry <= 34ms || 30ms + retry + 25ms > 100ms ||
      firstVideoRepeat(false, true, false, true, true, false) != 700ms ||
      firstVideoRepeat(true, false, false, true, true, false) != 125ms ||
      firstVideoRepeat(false, false, true, true, true, false) != 100ms ||
      firstVideoRepeat(false, false, false, false, true, false) != 700ms ||
      firstVideoRepeat(false, false, false, true, false, true) != 160ms ||
      firstVideoRepeat(false, false, false, true, false, false) != 700ms) {
    std::cerr << "silent LAN tail retry=" << retry.count() << "ms\n";
    return 20;
  }
  FrameBacklog age;
  uint32_t rtp = UINT32_MAX - 17;
  int64_t now = 10;
  if (age.observe(rtp, now))
    return 1;
  for (int i = 0; i < 10000; ++i) {
    rtp += 2970;
    now += 33;
    if (age.observe(rtp, now))
      return 2;
  }
  // A frame delivered 400ms behind, then a burst of newer frames.
  auto lag = age.observe(rtp += 2970, now += 433);
  if (lag < 398 || lag > 400)
    return 3;
  if (age.observe(rtp, now + 5) != lag)
    return 4;
  for (int i = 0; i < 16; ++i)
    lag = age.observe(rtp += 2970, now += 2);
  if (lag || age.observe(rtp += 2970, now += 4000))
    return 5;
  if (age.observe(rtp += 90, now += 700) < 698 ||
      age.observe(rtp -= 90, now += 6))
    return 6;
  const FrameClock::time_point start = FrameClock::time_point{} + 10s;
  BacklogReport report;
  if (report.due(100, start) || report.due(0, start + 30ms) ||
      report.due(98, start + 40ms) || !report.due(100, start + 100ms) ||
      report.due(500, start + 270ms) || !report.due(500, start + 280ms))
    return 7;
  CapturePacing pace;
  pace.feedback(9000, start);
  if (pace.limit(60, start) != 60 || pace.competingHz(start))
    return 8;
  pace.feedback(400, start);
  if (pace.competingHz(start) != 2 || pace.competingHz(start + 500ms) != 3 ||
      pace.competingHz(start + 900ms) != 5 || pace.competingHz(start + 1s) ||
      pace.limit(60, start) != 8 || pace.limit(60, start + 500ms) != 15 ||
      pace.limit(60, start + 900ms) != 24 || pace.limit(60, start + 1s) != 60)
    return 9;
  for (unsigned i = 0; i < 240; ++i)
    if (pace.limit(i, start) > i || pace.limit(i, start + 500ms) > i ||
        pace.limit(i, start + 850ms) > i)
      return 10;
  auto normal = simulate(false, false), quiet = simulate(true, false);
  auto full = simulate(false, true), limited = simulate(true, true);
  std::cout << "model peak_ms=" << full.peak << " paced_ms=" << limited.peak
            << " full_sent=" << full.sent << " limited_sent=" << limited.sent
            << " reports=" << limited.messages << " tail=" << limited.tail
            << " clear_at=" << full.recovery
            << " paced_clear_at=" << limited.recovery << "\n";
  if (normal.sent != quiet.sent || quiet.messages || quiet.peak ||
      !limited.messages || limited.peak * 2 >= full.peak ||
      limited.recovery >= full.recovery || limited.tail + 1 < normal.tail ||
      limited.sent * 2 < normal.sent)
    return 11;
  std::cout << "RTP wrap, idle, bursts, pressure and recovery verified\n";
}
