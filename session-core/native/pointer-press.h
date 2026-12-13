#pragma once
#include <array>
#include <bit>
#include <cstdint>

namespace zeph {
struct PointerEdge {
  uint64_t source{};
  unsigned button{};
  uint64_t gesture{};
};

// One physical pointer, up to five buttons. A caption drag owns the left
// press locally on the viewer and never sends a native down/up on the host.
// Older clients can pair two untagged edges but not close a tagged press.
class PointerPresses {
  std::array<uint64_t, 5> gestures{};
  uint64_t source{};
  unsigned bits{};
  bool caption{};

public:
  bool empty() const { return !bits; }
  int size() const { return std::popcount(bits); }
  bool local() const { return caption; }
  bool contains(unsigned button) const {
    return button < gestures.size() && (bits & (1U << button));
  }
  bool accepts(PointerEdge edge, bool local = false) const {
    return edge.source && edge.button < gestures.size() &&
           !contains(edge.button) && !caption &&
           (!local || (!edge.button && empty())) &&
           (empty() || edge.source == source);
  }
  bool press(PointerEdge edge, bool local = false) {
    if (!accepts(edge, local))
      return false;
    source = edge.source;
    bits |= (1U << edge.button);
    gestures[edge.button] = edge.gesture;
    caption = local;
    return true;
  }
  bool matches(PointerEdge edge) const {
    return source == edge.source && contains(edge.button) &&
           gestures[edge.button] == edge.gesture;
  }
  bool lift(PointerEdge edge) {
    if (!matches(edge))
      return false;
    bits &= ~(1U << edge.button);
    gestures[edge.button] = 0;
    if (empty()) {
      source = 0;
      caption = false;
    }
    return true;
  }
  // On focus loss release exactly those buttons that were injected. Clear
  // ownership before the callback, including for a local-only drag.
  template <class Release> void reset(Release release) {
    const auto old = *this;
    *this = {};
    if (!old.local())
      for (unsigned i = 0; i < old.gestures.size(); ++i)
        if (old.contains(i))
          release(i);
  }
};
} // namespace zeph
