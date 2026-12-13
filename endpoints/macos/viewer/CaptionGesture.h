#pragma once
#include <cstdint>

namespace zeph {
// A title hit-test and the physical mouse-up may arrive in either order.
// Start a live drag as soon as its hit-test returns. Buttons require both
// events so they cannot resize or hide the surface before the mouse-up.
enum class Caption { None, Move, Fit, Minimize };
class CaptionGesture {
  uint64_t gesture{};
  double deadline{};
  Caption button{Caption::None};

  Caption take(Caption kind, double travel) {
    *this = {};
    if (kind == Caption::Move)
      return travel >= 3. ? kind : Caption::None;
    return travel < 3. ? kind : Caption::None;
  }

public:
  void begin(uint64_t id) {
    *this = {};
    gesture = id;
  }
  Caption release(uint64_t id, double now, double travel) {
    if (!id || gesture != id || deadline)
      return Caption::None;
    if (button != Caption::None)
      return take(button, travel);
    deadline = now + .32;
    return Caption::None;
  }
  Caption receive(uint64_t id, Caption kind, double now, double travel) {
    if (!id || gesture != id || kind == Caption::None ||
        button != Caption::None)
      return Caption::None;
    if (deadline)
      return take(now < deadline ? kind : Caption::None, travel);
    if (kind == Caption::Move) {
      *this = {};
      return kind;
    }
    button = kind;
    return Caption::None;
  }
};
} // namespace zeph
