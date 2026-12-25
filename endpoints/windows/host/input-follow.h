#pragma once
#include "pointer-press.h"
#include <bitset>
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

// A non-activating menu can disappear on Escape without a foreground
// change. AppKit's key window and the surface handling the click can then
// differ. Use this association for the cleanup receipt only.
struct MenuDismissal {
  InputSurface keyboard, popup;
  bool matches(InputSurface held) const {
    return keyboard.valid() && popup.valid() && popup == held &&
           keyboard.epoch == held.epoch && keyboard.version == held.version;
  }
};

// Successful native cleanup can overtake the matching up on the wire.
// This is evidence for the status line only. It cannot authorize input,
// turn a rejection into success, or trigger a second native release.
struct ReleaseReceipt {
  InputSurface surface;
  uint64_t at{};
  PointerPresses presses;
  std::bitset<256> keys{};
  bool matches(InputSurface target, uint64_t now) const {
    return surface.valid() && target == surface && now >= at && now - at <= 1000;
  }
  bool takeKey(InputSurface target, uint64_t now, uint64_t key) {
    if (!matches(target, now) || !key || key >= 255 || !keys.test(key))
      return false;
    keys.reset(key);
    return true;
  }
  bool take(InputSurface target, uint64_t now, PointerEdge edge) {
    if (!matches(target, now) || !edge.gesture || edge.source != target.source ||
        edge.button || presses.size() != 1 || presses.local() ||
        !presses.matches(edge))
      return false;
    *this = {};
    return true;
  }
};
} // namespace zeph
