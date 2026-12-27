#pragma once
#include "port.h"
#include "transfer.h"
#include <map>
#include <memory>
#include <functional>
#include <vector>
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
  RestoreRemote,
  PublishLocal,
  PreviewRecycle,
  Recycle,
  UndoRecycle
};
// One local Finder gesture can enqueue a mix of files and folders. Only
// their single Exchange worker consults this allowance, including for every
// nested file. It is never serialized or supplied by the other endpoint.
class ClipboardBudget {
  uint64_t available{512ull * 1024 * 1024};
public:
  bool fits(uint64_t size) const { return size <= available; }
  bool charge(uint64_t size) {
    if (!fits(size))
      return false;
    available -= size;
    return true;
  }
};
struct FileJob {
  FileOp op{};
  std::string source, target;
  bool directory{};
  // Original digest for explicitly authorized writeback only. Empty means copy.
  std::string base;
  // For previewed operations, bind the sender to the reviewed source bytes.
  std::string expected;
  // Only created by the local caller, never decoded from the wire. A
  // selected download writes a fresh copy at the root of a private staging
  // directory for an outgoing file promise. It cannot replace a file.
  std::shared_ptr<ZpFiles> selection;
  // Opaque, host-generated, limited to a single file within one session.
  std::string recycleKey;
  bool newFolder{};
  // An intentional copy to Finder may discover item type on the worker.
  // Bound the entire staged item, including nested directories.
  std::shared_ptr<ClipboardBudget> clipboardBudget;
  // Set only by a real window drop. The remote root is never a peer path.
  std::string dropTicket;
  // Version 7 recovery only. The destination picks an unused name.
  bool asCopy{};
};
struct FileProgress {
  uint64_t id{}, bytes{}, total{}, resumed{}, files{};
  unsigned pending{};
  bool paused{};
  bool down{};
  std::string name;
  // Pane refreshes also run on the file worker. Keep their raw request
  // IDs for cancellation but don't count them as user transfers.
  unsigned queuedTransfers{};
  bool listing{}, awaitingResult{};
  bool payload{}; // Upload/download only. Folder creation and undo have no byte stream.
  bool committing{}; // A lost reply can leave a fully written copy at the destination.
  bool transferring() const { return id && !listing; }
  bool hasWork() const {
    return transferring() || queuedTransfers || awaitingResult;
  }
};
// A point-in-time view of outstanding payloads. No handles, paths, tickets,
// or completed jobs can escape the exchange through this snapshot.
struct InterruptedCopy {
  uint64_t id{}, bytes{}, total{};
  std::string digest;
  bool committing{};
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
// Host-local paths never go on the wire. Only aliases successfully pinned
// before the file worker starts can be advertised to this peer.
using FileRoots = std::map<std::string, std::string>;
class Exchange {
  struct Impl;
  std::unique_ptr<Impl> p;

public:
  static constexpr unsigned maxQueued = 512;
  // Grant is host-relative: FileSend=Windows to Mac. Viewer requests only.
  Exchange(DataPort &wire, bool host, uint32_t rights, const std::string &root,
           bool allowWriteback = false, bool allowRecycle = false,
           const FileRoots &locations = {},
           std::function<void(const std::string &)> created = {});
  const std::vector<std::string> &locations() const;
  ~Exchange();
  Exchange(const Exchange &) = delete;
  Exchange &operator=(const Exchange &) = delete;
  uint64_t submit(FileJob job);
  // A drop is a one-shot create-only destination resolved by the host. A
  // normal upload, list, writeback or download cannot refer to this grant.
  bool beginDrop(const std::string &ticket, const std::string &directory,
                 const std::vector<FileEntry> &items);
  std::vector<std::string> takeDrop(const std::string &ticket, std::string *singleDigest = nullptr);
  void cancelDrop();
  // A paste is confined to a fresh host-created subdirectory. Return only
  // direct children that match the complete, authenticated batch.
  bool beginPaste(const std::string &ticket);
  std::vector<std::string> takePaste(const std::string &ticket,
                                     const std::vector<std::string> &names);
  // One-shot host proof that this session just uploaded the named document.
  bool claimUpload(const std::string &path, const std::string &sha256);
  void pause(bool);
  void cancel(uint64_t id);
  void limit(unsigned kibPerSecond);
  FileProgress progress() const;
  std::vector<InterruptedCopy> interruptedCopies() const;
  std::vector<FileResult> results();
  void revoke();
  bool active() const;
};
} // namespace zeph
