#pragma once
#include <array>
#include <chrono>
#include <cstdint>

namespace zeph {
// The native request is asynchronous. Check only affected window grids
// until one changes. The normal 200 ms enumeration remains a backstop for
// a slow application, a resize rejected by the app, or a burst over capacity.
class WindowChange {
  using Time = std::chrono::steady_clock::time_point;
  using Ms = std::chrono::milliseconds;
  struct Watch {
    uint64_t id{}, geometry{};
    Time armed{}, next{};
    unsigned delay{};
  };
  std::array<Watch, 8> pending{};

public:
  void arm(uint64_t id, uint64_t geometry, Time now) {
    if (!id || !geometry)
      return;
    Watch *slot{};
    for (auto &w : pending) {
      if (w.id == id) {
        if (w.geometry == geometry && now - w.armed < Ms(180))
          return;
        slot = &w;
        break;
      }
      if (!slot && (!w.id || now - w.armed >= Ms(180)))
        slot = &w;
    }
    if (slot)
      *slot = {id, geometry, now, now + Ms(6), 6};
  }
  template <class Changed> bool poll(Time now, Changed changed) {
    bool refresh = false;
    for (auto &w : pending) {
      if (!w.id || now < w.next)
        continue;
      if (now - w.armed >= Ms(180)) {
        w = {};
      } else if (changed(w.id, w.geometry)) {
        w = {};
        refresh = true;
      } else {
        w.delay *= 2;
        w.next = now + Ms(w.delay);
      }
    }
    return refresh;
  }
};
} // namespace zeph
