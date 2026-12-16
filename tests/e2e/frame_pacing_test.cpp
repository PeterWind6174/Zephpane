#include "frame-pacing.h"
#include <deque>
#include <iostream>

namespace {
bool captureOrder() {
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
  if (reduced(start + 145ms))
    return false;
  const auto at = start + 160ms;
  scroll.input(true, at);
  if (!reduced(at) || !reduced(at + 259ms) || reduced(at + 260ms) ||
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
  return !reduced(at + 360ms);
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
  unsigned peak{}, sent{}, messages{}, recovery{}, tail{};
};
// A 60 fps capture source with a temporary 33 fps service limit. Run a
// deterministic, FIFO path with an 8 ms control return. This is a model of a
// saturated queue, not a measurement of WebRTC on a particular network.
Result simulate(bool enabled, bool congestion) {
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
  unsigned last{}, nextUs{1000000};
  for (unsigned t = 1000; t < 11000; ++t) {
    auto now = FrameClock::time_point{} + milliseconds(t);
    while (!control.empty() && control.front().ready <= t) {
      pace.feedback(control.front().value, now);
      control.pop_front();
    }
    if (t * 1000 >= nextUs) {
      nextUs += 1000000 / pace.limit(60, now);
      unsigned cost = congestion && t >= 2000 && t < 4000 ? 30 : 11;
      last = std::max(last, t) + cost;
      frames.push_back({last, t});
      ++result.sent;
      if (t >= 10000)
        ++result.tail;
    }
    while (!frames.empty() && frames.front().ready <= t) {
      auto lag = measure.observe(frames.front().value * 90, t);
      frames.pop_front();
      result.peak = std::max(result.peak, lag);
      if (lag > 95)
        result.recovery = t;
      if (enabled && report.due(lag, now)) {
        control.push_back({t + 8, lag});
        ++result.messages;
      }
    }
  }
  return result;
}
} // namespace

int main() {
  using namespace zeph;
  using namespace std::chrono_literals;
  if (!scrollBurst())
    return 21;
  if (!cadence())
    return 12;
  if (!captureOrder())
    return 13;
  static_assert(!paceBackground(false, 4, false, 2));
  static_assert(paceBackground(false, 5, false, 2));
  static_assert(paceBackground(true, 2, false, 2));
  static_assert(!paceBackground(true, 1, false, 2));
  static_assert(!paceBackground(true, 4, true, 2));
  static_assert(!paceBackground(true, 4, false, 3));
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
  if (pace.limit(60, start) != 60)
    return 8;
  pace.feedback(400, start);
  if (pace.limit(60, start) != 8 || pace.limit(60, start + 500ms) != 15 ||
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
