#pragma once
#include <cstdint>

namespace zeph {
// AppKit delivers key-window changes and application activation independently.
// A window selected via the viewer already has a Windows receipt. The matching
// AppKit notification must never start a new Windows selection.
class ActivationIntent {
public:
  struct Target {
    int64_t id{}, epoch{}, track{};
    bool operator==(const Target &) const = default;
  };

private:
  Target target_{};
  int64_t op_{};
  bool awaitingApp_{};

public:
  void begin(Target target, int64_t op, bool alreadyActive) {
    target_ = target;
    op_ = op; // Negative values are local-only presentations.
    awaitingApp_ = !alreadyActive;
  }
  void cancel() { *this = {}; }
  bool concerns(int64_t id) const { return id && target_.id == id; }
  bool waiting() const { return awaitingApp_; }
  bool pending(int64_t op) const { return op && op == op_; }

  // A click or Dock selection has its own input path. It supersedes any
  // previous receipt, including when the application is still coming forward.
  void select(Target target, bool active) { begin(target, 0, active); }
  void invalidate(Target current) {
    if (concerns(current.id) && current != target_)
      cancel();
  }
  bool consumeActivation() {
    const bool expected = awaitingApp_;
    awaitingApp_ = false;
    return expected;
  }
  // A diagnostic deadline is only an observation. Either callback can be
  // arbitrarily late. Report success once, and only for the actual key surface.
  int64_t observe(Target current, bool key, bool active) {
    if (!op_ || current != target_ || !key || !active)
      return 0;
    const auto result = op_;
    op_ = 0;
    return result;
  }
};
} // namespace zeph
