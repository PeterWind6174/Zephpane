#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>

namespace zeph {
// Word can change its selection and reattach an IME after processing
// WM_LBUTTONUP. A successful SendInput only means the up was queued.
// PowerPoint can receive a complete drag before its selection enters
// the drop loop. Retain the original records in order in both cases.
// Never re-press an input or block the local stop/pause message loop.
template <class Record> class SelectionInput {
  using Clock = std::chrono::steady_clock;
  using Time = Clock::time_point;
  using Ms = std::chrono::milliseconds;
  Time anchor{}, first{}, quiet{};
  uintptr_t child{};
  enum class Kind { Letter, FirstMove, Target, Drop };
  Kind kind{};
  bool clicked{}, sampled{}, extended{};
  std::deque<Record> records;

public:
  enum class Step { Wait, Dispatch, Cancel };

  void released(Time now) {
    anchor = now;
    clicked = true;
  }
  void forget() { clicked = false; }
  bool candidate(Time now) {
    return std::exchange(clicked, false) && now >= anchor &&
           now - anchor < Ms(48);
  }
  bool letter(Time now, uint64_t key, bool down, bool unmodified) {
    return candidate(now) && down && unmodified && key >= 'A' && key <= 'Z';
  }
  void start(Time now, Record record) {
    kind = Kind::Letter;
    extended = false;
    first = now;
    sampled = false;
    child = 0;
    records.push_back(std::move(record));
  }
  bool waiting() const { return !records.empty(); }
  bool starting() const { return waiting() && kind == Kind::FirstMove; }
  bool targeting() const { return waiting() && kind == Kind::Target; }
  bool dropping() const { return waiting() && kind == Kind::Drop; }
  bool staged() const { return waiting() && extended; }
  // Coalesced remote input can put a long drag into the same queue turn
  // as its down. Give PowerPoint time to handle the down at the origin.
  static bool rapidStart(Time press, Time now) {
    return press != Time{} && now >= press && now - press < Ms(24);
  }
  void startDrag(Time press, Time now, Record record) {
    clicked = false;
    anchor = press;
    start(now, std::move(record));
    kind = Kind::FirstMove;
  }
  // Only the initial threshold crossing matters. Do not pad normal drags,
  // or restart the wait on each new position.
  static bool rapidDrag(Time press, Time crossing, Time now) {
    return crossing >= press && now >= crossing && now - press < Ms(64) &&
           now - crossing < Ms(36);
  }
  void startDrop(Time crossing, Time now, Record record) {
    clicked = false;
    anchor = crossing;
    start(now, std::move(record));
    kind = Kind::Drop;
  }
  // A complete burst either has a single move (the first leg was
  // interpolated) or two moves (keep the real second move for the target).
  // Advance only after sending the preceding leg. Delay the release from
  // the actual target, not its scheduled time, even if a poll was late.
  void crossed(Time now) {
    records.pop_front();
    anchor = first = now;
    kind = Kind::Target;
    extended = true;
  }
  void arrived(Time now, bool consumedMove) {
    if (consumedMove)
      records.pop_front();
    anchor = first = now;
    kind = Kind::Drop;
  }
  bool room(std::size_t bytes) const {
    return records.size() < 48 && bytes <= 4096;
  }
  void append(Record record) { records.push_back(std::move(record)); }
  Step sample(Time now, bool allowed, uintptr_t focus, bool captured) {
    if (!allowed || now < first)
      return Step::Cancel;
    if (extended) {
      const auto hold = targeting() ? Ms(64) : Ms(81);
      if (now - anchor >= hold + Ms(40))
        return Step::Cancel;
      return now - anchor >= hold ? Step::Dispatch : Step::Wait;
    }
    if (now - anchor >= Ms(80))
      return Step::Cancel;
    if (starting()) {
      if (now - anchor >= Ms(44))
        return Step::Cancel;
      return now - anchor >= Ms(24) ? Step::Dispatch : Step::Wait;
    }
    if (dropping())
      return now - anchor >= Ms(36) ? Step::Dispatch : Step::Wait;
    // Enter only for a just-released click and the first unmodified
    // physical letter. Ignore transitions with no usable focus. A move
    // to another control, pause, stale target or timeout cancels the burst.
    if (child && focus && child != focus)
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
    return now - anchor >= Ms(36) && now - quiet >= Ms(5) ? Step::Dispatch
                                                          : Step::Wait;
  }
  auto gapMs() const {
    return std::chrono::duration_cast<Ms>(first - anchor).count();
  }
  auto heldMs(Time now) const {
    return std::chrono::duration_cast<Ms>(now - first).count();
  }
  const Record &front() const { return records.front(); }
  const Record *following(std::size_t index = 1) const {
    return records.size() > index ? &records[index] : nullptr;
  }
  std::deque<Record> take() {
    std::deque<Record> batch;
    batch.swap(records);
    return batch;
  }
};
} // namespace zeph
