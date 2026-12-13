#include "pointer-trace.h"
#include "pointer.h"
#include <iostream>
#include <limits>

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
