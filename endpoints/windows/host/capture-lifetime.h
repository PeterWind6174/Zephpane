#pragma once
#include <atomic>

namespace zeph {
// The worker owns construction. A successful publication transfers the
// right to schedule destruction to the controller. If cancellation wins,
// the worker disposes of its own result without posting another callback.
class CaptureLifetime {
  enum Phase { Opening, Published, Retired };
  std::atomic<Phase> phase{Opening};

public:
  bool opening() const { return phase.load() == Opening; }
  bool ready() const { return phase.load() == Published; }
  bool publish() {
    Phase expected = Opening;
    return phase.compare_exchange_strong(expected, Published);
  }
  bool retire() { return phase.exchange(Retired) == Published; }
};
} // namespace zeph
