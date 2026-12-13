#pragma once
#include "catalog.h"
#include "uia/uia.h"
#include <functional>
#include <memory>

// The host owns the interaction loop, catalog and authority. Each job takes a
// snapshot of exactly one source. A reused HWND is never a sufficient match.
class Automation {
  struct Task;
  std::unique_ptr<Task> task;

public:
  using Json = zeph::uia::Json;
  using Reply = std::function<void(Json)>;
  struct Target {
    Source source;
    uint64_t id{}, geometry{}, epoch{};
    bool capture{}, canWrite{};
    zeph::uia::Content content{};
    uint64_t refreshActionsAt{};
  };
  Automation();
  ~Automation();
  uint64_t sourceId() const;
  bool writing() const;
  bool capturing() const;
  // No retries or queued writes. This also applies to a cancelled operation
  // which might already have reached the application's UIA provider.
  void cancel();
  void begin(uint64_t op, const Target &target, Json request,
             const Reply &reply);
  void poll(const Target *current, const Reply &reply);
  static Json failure(uint64_t op, const wchar_t *reason,
                      bool uncertain = false);
  static Json result(uint64_t op, Json value);
};
