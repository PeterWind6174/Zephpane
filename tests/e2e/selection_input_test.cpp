#include "policy.h"
#include "selection-input.h"
#include <iostream>

using namespace std::chrono_literals;
using Time = std::chrono::steady_clock::time_point;
using Queue = zeph::SelectionInput<int>;
using Step = Queue::Step;

int main() {
  Queue q;
  const Time up{1s};
  if (q.waiting() || q.candidate(up))
    return 1;
  q.released(up);
  q.forget();
  if (q.candidate(up))
    return 2;
  q.released(up);
  if (q.candidate(up + 48ms) || q.candidate(up))
    return 3;
  q.released(up);
  if (!q.candidate(up + 4ms) || q.candidate(up + 5ms))
    return 4;
  // A physical key-pair and a pulse arrive while the old selection still
  // has mouse capture. Preserve exactly one of each, in order.
  q.start(up + 4ms, 70);
  q.append(71);
  q.append(72);
  if (!q.waiting() || q.front() != 70 ||
      q.sample(up + 4ms, true, 55, true) != Step::Wait ||
      q.sample(up + 35ms, true, 55, true) != Step::Wait ||
      q.sample(up + 37ms, true, 55, false) != Step::Wait ||
      q.sample(up + 41ms, true, 55, false) != Step::Wait ||
      q.sample(up + 42ms, true, 55, false) != Step::Dispatch ||
      q.gapMs() != 4 || q.heldMs(up + 42ms) != 38 ||
      q.take() != std::deque<int>{70, 71, 72} || q.waiting() ||
      !q.take().empty())
    return 5;
  // Model native delivery between arbitrary poll boundaries.
  for (int gap = 0; gap < 48; ++gap) {
    q.released(up);
    const auto first = up + std::chrono::milliseconds(gap);
    if (!q.candidate(first))
      return 6;
    q.start(first, 901);
    int dispatches = 0;
    for (int i = gap; i < 90 && q.waiting(); i += 3) {
      const auto t = up + std::chrono::milliseconds(i);
      auto step = q.sample(t, true, 11, false);
      if (step == Step::Cancel)
        return 7;
      if (step == Step::Dispatch) {
        if (i < 36 || i > 55 || q.take().size() != 1)
          return 8;
        ++dispatches;
      }
    }
    if (dispatches != 1)
      return 9;
  }
  // A different child of the same root is still a different target.
  q.released(up);
  q.start(up, 1);
  if (q.sample(up, true, 12, false) != Step::Wait ||
      q.sample(up + 37ms, true, 13, false) != Step::Cancel)
    return 10;
  q.take();
  q.released(up);
  q.start(up, 2);
  if (q.sample(up + 79ms, true, 0, false) != Step::Wait ||
      q.sample(up + 80ms, true, 12, false) != Step::Cancel)
    return 11;
  q.take();
  q.released(up);
  q.start(up, 3);
  if (q.room(4097) || !q.room(4096))
    return 12;
  for (int i = 1; i < 48; ++i)
    q.append(i + 3);
  if (q.room(1))
    return 13;
  zeph::ControlGate gate;
  const auto original = gate.version();
  gate.activity(2000, true);
  if (q.sample(up + 38ms, gate.accepts(original), 12, false) != Step::Cancel ||
      q.take().size() != 48)
    return 14;
  gate.tick(6000);
  if (q.waiting() || gate.accepts(original))
    return 15;
  for (unsigned key = 1; key <= 254; ++key) {
    for (bool down : {true, false}) {
      for (bool plain : {true, false}) {
        q.released(up);
        if (q.letter(up + 5ms, key, down, plain) !=
                (down && plain && key >= 'A' && key <= 'Z') ||
            q.letter(up + 6ms, 'A', true, true))
          return 16;
      }
    }
  }
  q.released(up);
  q.start(up, 4);
  if (q.sample(up, true, 33, true) != Step::Wait ||
      q.sample(up + 10ms, true, 34, false) != Step::Cancel)
    return 17;
  q.take();
  if (Queue::rapidDrag(up, {}, up + 1ms) ||
      Queue::rapidDrag(up, up + 5ms, up + 4ms) ||
      Queue::rapidDrag(up, up + 6ms, up + 42ms) ||
      Queue::rapidDrag(up, up + 63ms, up + 64ms))
    return 18;
  for (int gap = 0; gap < 36; ++gap) {
    const auto moved = up + 4ms;
    const auto received = moved + std::chrono::milliseconds(gap);
    if (!Queue::rapidDrag(up, moved, received))
      return 19;
    q.startDrop(moved, received, 101);
    q.append(102);
    if (!q.dropping() || q.sample(received, true, 0, true) != Step::Wait ||
        q.sample(moved + 35ms, true, 0, true) != Step::Wait ||
        q.sample(moved + 36ms, true, 0, true) != Step::Dispatch ||
        q.take() != std::deque<int>{101, 102} || q.dropping() || q.waiting() ||
        q.candidate(moved + 38ms))
      return 20;
  }
  for (auto lost : {true, false}) {
    q.startDrop(up, up + 2ms, 70);
    if (q.sample(up + (lost ? 9ms : 80ms), !lost, 0, false) != Step::Cancel ||
        q.take().size() != 1)
      return 21;
  }
  q.released(up);
  q.start(up + 3ms, 100);
  if (q.dropping() || q.sample(up + 40ms, true, 11, true) != Step::Wait ||
      q.sample(up + 43ms, true, 11, false) != Step::Wait ||
      q.sample(up + 48ms, true, 11, false) != Step::Dispatch ||
      q.take().size() != 1)
    return 22;
  if (Queue::rapidStart({}, up) || Queue::rapidStart(up, up - 1ms) ||
      Queue::rapidStart(up, up + 24ms))
    return 23;
  for (int gap = 0; gap < 24; ++gap) {
    const auto received = up + std::chrono::milliseconds(gap);
    if (!Queue::rapidStart(up, received))
      return 24;
    q.startDrag(up, received, 103);
    q.append(104);
    q.append(105);
    if (!q.starting() || q.dropping() || q.gapMs() != gap ||
        q.sample(up + 23ms, true, 0, true) != Step::Wait ||
        q.sample(up + 24ms, true, 0, true) != Step::Dispatch ||
        q.take() != std::deque<int>{103, 104, 105} || q.starting())
      return 25;
    q.startDrop(up + 24ms, up + 24ms, 104);
    q.append(105);
    if (q.starting() || !q.dropping() ||
        q.sample(up + 59ms, true, 0, true) != Step::Wait ||
        q.sample(up + 60ms, true, 0, true) != Step::Dispatch ||
        q.take() != std::deque<int>{104, 105})
      return 26;
  }
  for (bool valid : {false, true}) {
    q.startDrag(up, up + 2ms, 200);
    if (q.sample(up + (valid ? 44ms : 5ms), valid, 0, false) != Step::Cancel ||
        q.take().size() != 1)
      return 27;
  }
  for (bool extra : {false, true}) {
    q.startDrag(up, up + 1ms, 301);
    q.append(302);
    if (extra)
      q.append(303);
    q.append(304);
    if (!q.following() || *q.following() != 302 || !q.following(2) ||
        q.following(4) || q.staged())
      return 28;
    q.crossed(up + 26ms);
    if (q.front() != 302 || !q.staged() || !q.targeting() || q.starting() ||
        q.sample(up + 89ms, true, 0, true) != Step::Wait ||
        q.sample(up + 90ms, true, 0, true) != Step::Dispatch ||
        q.sample(up + 130ms, true, 0, true) != Step::Cancel ||
        q.sample(up + 90ms, false, 0, true) != Step::Cancel)
      return 29;
    q.arrived(up + 94ms, extra);
    if (!q.dropping() || q.targeting() ||
        q.sample(up + 174ms, true, 0, true) != Step::Wait ||
        q.sample(up + 175ms, true, 0, true) != Step::Dispatch ||
        q.sample(up + 175ms, false, 0, true) != Step::Cancel ||
        q.sample(up + 215ms, true, 0, true) != Step::Cancel ||
        q.take() != std::deque<int>{extra ? 303 : 302, 304} || q.staged())
      return 30;
  }
  std::cout << "selection timing, focus changes, timeout, local input and "
               "ordered keys OK\n";
}
