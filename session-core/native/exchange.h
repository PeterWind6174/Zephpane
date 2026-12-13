#pragma once
#include "port.h"
#include <memory>
#include <string>

namespace zeph {
struct FileEntry {
  std::string path;
  bool directory{};
  uint64_t size{};
  std::string digest;
};
enum class FileOp {
  LocalList,
  RemoteList,
  Download,
  Upload,
  Compare,
  LocalFolder,
  RemoteFolder,
  RestoreLocal,
  RestoreRemote
};
struct FileJob {
  FileOp op{};
  std::string source, target;
  bool directory{};
  // Original digest for explicitly authorized writeback only. Empty means copy.
  std::string base;
  // For previewed operations, bind the sender to the reviewed source bytes.
  std::string expected;
};
struct FileProgress {
  uint64_t id{}, bytes{}, total{}, resumed{}, files{};
  unsigned pending{};
  bool paused{};
  std::string name;
};
struct FileResult {
  uint64_t id{};
  FileJob job;
  int status{};
  FileProgress progress;
  std::vector<FileEntry> entries, remote;
  std::string actual, backup, digest;
  bool conflict{};
};
class Exchange {
  struct Impl;
  std::unique_ptr<Impl> p;

public:
  // Grant is host-relative: FileSend=Windows to Mac. Viewer requests only.
  Exchange(DataPort &wire, bool host, uint32_t rights, const std::string &root,
           bool allowWriteback = false);
  ~Exchange();
  Exchange(const Exchange &) = delete;
  Exchange &operator=(const Exchange &) = delete;
  uint64_t submit(FileJob job);
  void pause(bool);
  void cancel(uint64_t id);
  void limit(unsigned kibPerSecond);
  FileProgress progress() const;
  std::vector<FileResult> results();
  void revoke();
  bool active() const;
};
} // namespace zeph
