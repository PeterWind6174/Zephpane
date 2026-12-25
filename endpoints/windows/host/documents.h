#pragma once
#include "catalog.h"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>
#include <functional>
#include <memory>
#include <optional>
#include <string>

// Exists only while the local path and all of its components are locked.
struct CheckedDocument;
using DocumentLock = std::shared_ptr<CheckedDocument>;
DocumentLock verifyDocument(const std::filesystem::path &root,
                            const std::string &name, const std::string &digest);
bool supportsDocument(const App &app);
bool notepadText(const std::filesystem::path &name);
// Run on the caller's Shell STA. Recheck the live grant immediately before
// the single invocation of the registered application.
bool activateDocument(const App &app, const DocumentLock &doc,
                      const std::function<bool()> &authorize);

// The host is MTA, while Windows Shell handlers may require an STA. The
// worker resolves the exact handler then pauses until the interactive host
// rechecks the session, permissions, input version, app and foreground.
class DocumentOpening final {
public:
  DocumentOpening(App app, std::filesystem::path root, std::string name,
                  std::string digest);
  ~DocumentOpening();
  DocumentOpening(const DocumentOpening &) = delete;
  DocumentOpening &operator=(const DocumentOpening &) = delete;
  bool awaitingApproval() const;
  bool approve();
  void cancel();
  std::optional<bool> result();

private:
  enum class Stage { Checking, Waiting, Approved, Invoking, Canceled };
  std::atomic<Stage> stage{Stage::Checking};
  std::chrono::steady_clock::time_point deadline;
  std::future<bool> worker;
  bool authorized();
};
