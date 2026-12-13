#include "pointer-press.h"
#include "pointer-trace.h"
#include "pointer.h"
#include <iostream>
#include <limits>

static bool presses() {
  using namespace zeph;
  PointerPresses buttons;
  unsigned released{};
  auto release = [&](unsigned i) { released |= 1U << i; };
  const PointerEdge title{17, 0, 81}, text{17, 0, 82};
  if (!buttons.press(title, true) || !buttons.local() ||
      buttons.press({17, 1, 1}) || buttons.press(text, true) ||
      buttons.lift({18, 0, 81}) || buttons.lift({17, 1, 81}) ||
      buttons.lift(text) || buttons.lift({17, 0, 0}) ||
      !buttons.matches(title) || !buttons.lift(title) || !buttons.empty())
    return false;
  buttons.press(title, true);
  buttons.reset(release); // local caption blur must never synthesize a click
  if (released || buttons.local() || !buttons.press(text) ||
      buttons.lift(title) || buttons.lift({17, 0, 0}) ||
      !buttons.matches(text) || !buttons.lift(text) || buttons.lift(text))
    return false;
  if (buttons.press({0, 0, 1}) || buttons.press({1, 5, 1}) ||
      buttons.press({9, 1, 8}, true) || !buttons.press({9, 0, 0}) ||
      buttons.lift({9, 0, 4}) || !buttons.lift({9, 0, 0}))
    return false;
  // Exhaust all button combinations, including matching gestures on
  // different buttons, release order, duplicate edges and stale sources.
  for (unsigned mask = 0; mask < 32; ++mask) {
    for (unsigned lift = 0; lift < 32; ++lift) {
      const auto gesture = 1000ULL + mask * 32 + lift;
      for (unsigned i = 0; i < 5; ++i) {
        if (!(mask & (1U << i)))
          continue;
        PointerEdge edge{6, i, gesture};
        if (!buttons.press(edge) || buttons.press(edge) ||
            buttons.press({7, i, gesture}) || buttons.press(title, true) ||
            buttons.lift({6, i, gesture - 1}) ||
            buttons.lift({7, i, gesture}) || !buttons.matches(edge))
          return false;
      }
      if (buttons.size() != std::popcount(mask))
        return false;
      for (int i = 4; i >= 0; --i)
        if ((lift & (1U << i)) &&
            buttons.lift({6, unsigned(i), gesture}) != bool(mask & (1U << i)))
          return false;
      if (buttons.size() != std::popcount(mask & ~lift))
        return false;
      released = 0;
      buttons.reset(release);
      if (released != (mask & ~lift) || !buttons.empty())
        return false;
      released = 0;
      buttons.reset(release);
      if (released)
        return false;
    }
  }
  return true;
}

// Synthetic records only. Never open windows, send input or read the desktop.
static int sample(bool host) {
  for (unsigned gesture : {7, 8}) {
    for (bool down : {true, false}) {
      zeph::PointerTrace t{1, 6, 17, 3, 2, gesture, 0, down};
      if (!host) {
        t.record("event");
        t.record("dispatch");
      }
      t.op = 2 * gesture + (down ? 0 : 1);
      if (host) {
        t.record("received");
        t.record(gesture == 7 ? "queued" : "caption");
        if (!down && gesture == 7) {
          t.record("same-child");
          t.record("push");
        }
      } else {
        t.record("sent");
        t.record("ack");
        t.op = 0;
        if (!down && gesture == 7)
          t.record("layer");
        if (down && gesture == 8)
          t.record("local-moved");
      }
    }
  }
  zeph::PointerTrace{}.record("no-gesture");
  return 0;
}

int main(int argc, char **argv) {
  using namespace zeph;
  if (argc == 2 && std::string_view(argv[1]) == "--trace-viewer")
    return sample(false);
  if (argc == 2 && std::string_view(argv[1]) == "--trace-host")
    return sample(true);
  if (argc != 1)
    return 7;
  if (!presses())
    return 8;
  using Shape = PointerShape;
  const auto active = pointerState(3, 42, 9, 1, Shape::Text, false, .3, .8);
  if (active.x || active.y || active.observing || active.id != 3 ||
      active.shape != Shape::Text)
    return 1;
  for (int i = 0; i < 10000; ++i) {
    const double position = i / 10000.;
    if (pointerState(3, 42, 9, 1, Shape::Text, false, position, position) !=
        active)
      return 2;
    const auto watch =
        pointerState(3, 42, 9, 2, Shape::Text, true, position, position);
    if (!watch.observing || watch.x != position || watch.y != position ||
        watch == active)
      return 3;
  }
  for (double bad : {-1., 1., std::numeric_limits<double>::infinity(),
                     std::numeric_limits<double>::quiet_NaN()})
    if (pointerState(3, 42, 9, 1, Shape::Arrow, true, bad, .2).id ||
        pointerState(3, 42, 9, 1, Shape::Arrow, false, .8, bad).id)
      return 4;
  for (auto state : {pointerState(0, 42, 9, 1, Shape::Arrow, true, .1, .2),
                     pointerState(3, 0, 9, 1, Shape::Arrow, true, .1, .2),
                     pointerState(3, 42, 0, 1, Shape::Arrow, true, .1, .2),
                     pointerState(3, 42, 9, 0, Shape::Arrow, true, .1, .2),
                     pointerState(3, 42, 9, 1, Shape::Count, true, .1, .2)})
    if (state != PointerState{})
      return 5;
  if (validPointerShape(-1) || validPointerShape(1234) ||
      !validPointerShape(int(Shape::Busy)))
    return 6;
  std::cout << "Active shape, observer positions, bounds and handover OK\n";
}
