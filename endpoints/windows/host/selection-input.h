#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>

namespace zeph {
// Word can change its selection and reattach an IME after processing
// WM_LBUTTONUP. A successful SendInput only means the up was queued.
// Keep the original ordered control records, never synthesize a second
// keystroke or block capture and the local stop/pause message loop.
template <class Record> class SelectionInput {
  using Clock = std::chrono::steady_clock;
  using Time = Clock::time_point;
  using Ms = std::chrono::milliseconds;
  Time up{}, first{}, quiet{};
  uintptr_t child{};
  bool clicked{}, sampled{};
  std::deque<Record> records;

public:
  enum class Step { Wait, Dispatch, Cancel };

  void released(Time now) {
    up = now;
    clicked = true;
  }
  void forget() { clicked = false; }
  bool candidate(Time now) {
    return std::exchange(clicked, false) && now >= up && now - up < Ms(48);
  }
  bool letter(Time now, uint64_t key, bool down, bool unmodified) {
    return candidate(now) && down && unmodified && key >= 'A' && key <= 'Z';
  }
  void start(Time now, Record record) {
    first = now;
    sampled = false;
    child = 0;
    records.push_back(std::move(record));
  }
  bool waiting() const { return !records.empty(); }
  bool room(std::size_t bytes) const {
    return records.size() < 48 && bytes <= 4096;
  }
  void append(Record record) { records.push_back(std::move(record)); }
  Step sample(Time now, bool allowed, uintptr_t focus, bool captured) {
    // Enter only for a just-released click and the first unmodified
    // physical letter. Ignore transitions with no usable focus. A move
    // to another control, pause, stale target or timeout cancels the burst.
    if (!allowed || now < first || now - up >= Ms(80) ||
        (child && focus && child != focus))
      return Step::Cancel;
    if (focus)
      child = focus;
    if (!focus || captured) {
      sampled = false;
      return Step::Wait;
    }
    if (!sampled) {
      quiet = now;
      sampled = true;
    }
    return now - up >= Ms(36) && now - quiet >= Ms(5) ? Step::Dispatch
                                                      : Step::Wait;
  }
  auto gapMs() const {
    return std::chrono::duration_cast<Ms>(first - up).count();
  }
  auto heldMs(Time now) const {
    return std::chrono::duration_cast<Ms>(now - first).count();
  }
  const Record &front() const { return records.front(); }
  std::deque<Record> take() {
    std::deque<Record> batch;
    batch.swap(records);
    return batch;
  }
};
} // namespace zeph
