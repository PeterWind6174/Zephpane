#pragma once

#include <cstdint>

namespace zeph {
// One ticket per surface. The clock is the monotonic time used by AppKit.
// No node contents, UIA tokens or user text are stored here.
class AccessibilityRefresh {
public:
  enum class Kind { Tree, Caret, Action };

private:
  uint64_t serial_{};
  bool pending_{}, published_{};
  Kind kind_{Kind::Tree};
  double expires_{}, readUntil_{}, refreshAfter_{}, lastPublication_{};
  unsigned retries_{};

public:
  uint64_t serial() const { return serial_; }
  bool pending() const { return pending_; }
  bool expired(double now) const { return pending_ && now >= expires_; }
  void observe(double now) { readUntil_ = now + 15.; }
  bool observed(double now) const { return now < readUntil_; }
  bool shouldRead(double now) const {
    return !pending_ && now >= refreshAfter_;
  }
  bool actionable(double now) const {
    return published_ && now >= lastPublication_ &&
           now - lastPublication_ < 45.;
  }
  uint64_t start(Kind kind, double now) {
    if (pending_ || (kind == Kind::Tree && !shouldRead(now)) ||
        (kind == Kind::Action && !actionable(now)))
      return 0;
    kind_ = kind;
    pending_ = true;
    // Viewer has a 7.5 s timeout. If that reply is lost, a later read
    // may request a new tree. A write is never retried.
    expires_ = now + 8.;
    // Keep a recent snapshot available during passive revalidation.
    // Physical input, actions and access changes retire it immediately.
    if (kind == Kind::Action ||
        (kind == Kind::Tree && now - lastPublication_ >= 10.))
      published_ = false;
    return ++serial_;
  }
  bool published() const { return published_; }
  bool accept(uint64_t token, Kind kind, double now) {
    if (!pending_ || token != serial_ || kind != kind_ || expired(now))
      return false;
    pending_ = false;
    return true;
  }
  void publish(double now) {
    published_ = true;
    lastPublication_ = now;
    refreshAfter_ = now + 2.;
    retries_ = 0;
  }
  // The host may omit actions on an otherwise usable snapshot while a
  // person has priority. A timer only brings forward a fresh read, never
  // an action. A newer query, user input or revocation cancels the hint.
  bool refreshActions(uint64_t token, double now) {
    if (token != serial_ || pending_ || !published_ || !observed(now))
      return false;
    refreshAfter_ = now;
    return true;
  }
  // The single remote UIA worker can still be finishing a retired
  // request. Retry only reads on a recently observed surface, twice.
  double readFailure(bool busy, double now) {
    published_ = false;
    if (busy && observed(now) && retries_ < 2) {
      ++retries_;
      return retries_ == 1 ? .12 : .35;
    }
    refreshAfter_ = now + .35;
    return 0;
  }
  bool invalidate(double now) {
    ++serial_;
    pending_ = published_ = false;
    refreshAfter_ = 0;
    retries_ = 0;
    return observed(now);
  }
  void revoke() {
    readUntil_ = 0;
    invalidate(0);
  }
};
} // namespace zeph
