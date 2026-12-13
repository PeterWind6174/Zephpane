#include "pointer.h"
#include <iostream>
#include <limits>

int main() {
  using namespace zeph;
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
