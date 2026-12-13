#pragma once
#include "pointer-press.h"
#include <cstdint>

namespace zeph {
struct InputSurface {
  uint64_t epoch{}, source{}, track{}, geometry{}, version{};
  bool operator==(const InputSurface &) const = default;
  bool valid() const { return epoch && source && track && geometry && version; }
};

// A ribbon command can open an activating menu without disabling its owner.
// Only a new, directly owned foreground popup may claim that click. Keep the
// exact mapping while waiting for the first decoded frame on the viewer.
struct RibbonFollow {
  InputSurface owner;
  uint64_t seenThrough{}, pressedAt{};
  InputSurface menu;
  bool eligible(InputSurface parent, InputSurface child, uint64_t now) const {
    return owner.valid() && owner == parent && child.valid() &&
           child.epoch == owner.epoch && child.version == owner.version &&
           owner.source <= seenThrough && child.source > seenThrough &&
           now >= pressedAt && now - pressedAt <= 1000 &&
           (!menu.source || menu == child);
  }
  bool claim(InputSurface parent, InputSurface child, uint64_t now) {
    if (!eligible(parent, child, now))
      return false;
    menu = child;
    return true;
  }
  bool follows(InputSurface parent, InputSurface child, uint64_t now) const {
    return menu == child && eligible(parent, child, now);
  }
};

// Successful native cleanup can overtake the matching up on the wire.
// This is evidence for the status line only. It cannot authorize input,
// turn a rejection into success, or trigger a second native release.
struct ReleaseReceipt {
  InputSurface surface;
  uint64_t at{};
  PointerPresses presses;
  bool escape{};
  bool take(InputSurface target, uint64_t now, PointerEdge edge, bool esc) {
    if (!surface.valid() || target != surface || now < at || now - at > 1000)
      return false;
    if (esc ? !escape
            : (escape || !edge.gesture || edge.source != target.source ||
               edge.button || presses.size() != 1 || presses.local() ||
               !presses.matches(edge)))
      return false;
    *this = {};
    return true;
  }
};
} // namespace zeph
