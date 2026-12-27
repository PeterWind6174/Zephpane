#include "exchange.h"
#include "filecopy.h"
#include "packet.h"
#include "policy.h"
#include "transfer.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <limits>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>

namespace zeph {
namespace {
using namespace std::chrono_literals;
using namespace wire;
using Time = std::chrono::steady_clock;
using File = std::unique_ptr<ZpTransfer, decltype(&zp_file_free)>;
enum Tag : uint8_t {
  List = 1,
  Get,
  Put,
  Mkdir,
  Row,
  ListDone,
  Offer,
  Ack,
  Block,
  Flush,
  Commit,
  Complete,
  Error,
  Cancel,
  Manifest,
  Restore,
  Restoring,
  PreviewBin,
  StoreBin,
  UndoBin,
  CreateFolder,
  DropFile,
  DropFolder,
  RestoreCopy,
  UndoBinCopy
};
struct Problem {
  int code;
  bool disconnected{};
};
void check(int status) {
  if (status < 0)
    throw Problem{status};
}
void requireRight(uint32_t rights, uint32_t need) {
  if (!granted(rights, need))
    throw Problem{ZP_FILE_DENIED};
}
bool valid(const std::string &path) {
  return path.find('\0') == path.npos && zp_file_valid(path.c_str());
}
void pathCheck(const std::string &path) {
  if (!valid(path))
    throw Problem{ZP_FILE_UNSAFE};
}
constexpr size_t blockSize = DataPort::maxPacket - 128;
constexpr unsigned window = DataPort::Burst{}.blocks;
constexpr size_t maxEntries = 16384;
constexpr size_t maxNames = 4 * 1024 * 1024;
constexpr uint64_t maxSize = uint64_t{1} << 42;
struct Listing {
  std::vector<FileEntry> entries;
  size_t bytes = 0;
  bool full = false;
  static bool visit(void *p, const char *path, bool directory,
                    uint64_t size) noexcept {
    auto &list = *static_cast<Listing *>(p);
    try {
      list.bytes += std::char_traits<char>::length(path);
      if (list.entries.size() < maxEntries && list.bytes <= maxNames) {
        list.entries.push_back({path, directory, size});
        return true;
      }
    } catch (...) {
    }
    list.full = true;
    return false;
  }
};
constexpr bool isBin(FileOp op) {
  return op == FileOp::PreviewRecycle || op == FileOp::Recycle ||
         op == FileOp::UndoRecycle;
}
constexpr bool isBrowse(FileOp op) {
  return op == FileOp::LocalList || op == FileOp::RemoteList;
}
constexpr bool isList(FileOp op) {
  return isBrowse(op) || op == FileOp::Compare;
}
bool digest(const std::string &hash) {
  return hash.size() == 64 &&
         hash.find_first_not_of("0123456789abcdef") == std::string::npos;
}
} // namespace
struct Exchange::Impl {
  DataPort &wire;
  const bool host;
  const uint32_t rights;
  const bool writeback, recycle;
  const std::function<void(const std::string &)> created;
  std::vector<std::string> locations;
  std::unique_ptr<ZpFiles, decltype(&zp_files_free)> root{nullptr,
                                                          zp_files_free};
  mutable std::mutex lock;
  std::condition_variable wake;
  std::deque<std::pair<uint64_t, FileJob>> pending;
  std::vector<FileResult> finished;
  std::shared_ptr<ZpFiles> usingSelection;
  struct Receipt {
    std::string name, digest;
    Time::time_point expires;
  };
  std::deque<Receipt> receipts;
  std::string pasteTicket;
  struct Drop {
    std::string ticket;
    std::shared_ptr<ZpFiles> directory;
    std::vector<FileEntry> items;
    // Root names as actually created. Nested paths can only go below a new
    // folder in this map, never into a pre-existing directory of that name.
    std::map<std::string, std::string> names;
    std::string singleDigest;
  } drop;
  void cancelDrop() {
    Drop old;
    {
      std::lock_guard guard(lock);
      old = std::exchange(drop, Drop{});
    }
    if (old.directory)
      zp_files_revoke(old.directory.get());
  }
  struct Recovery {
    std::string path;
    std::unique_ptr<ZpRecycle, decltype(&zp_recycle_free)> item{
        nullptr, zp_recycle_free};
    Time::time_point expires;
  };
  // File worker only. A newer preview invalidates the previous one.
  Recovery preview;
  std::deque<Recovery> archived;
  FileProgress report;
  std::string reportDigest;
  uint64_t next = 0;
  std::atomic<bool> stopped{}, paused{}, cancelled{};
  std::atomic<unsigned> rate{};
  std::thread thread;
  // The following state is only accessed by the file worker.
  uint64_t serial = 0;
  Time::time_point pace{};
  FileResult current;
  bool inTransaction = false;
  Impl(DataPort &endpoint, bool server, uint32_t bits, const std::string &dir,
       bool edits, bool canRecycle, const FileRoots &places,
       std::function<void(const std::string &)> onCreate)
      : wire(endpoint), host(server), rights(sanitize(bits)), writeback(edits),
        recycle(canRecycle && granted(rights, fileRights)), created(std::move(onCreate)) {
    if (!(rights & (FileSend | FileReceive)) || dir.find('\0') != dir.npos)
      throw std::invalid_argument("file grant");
    uint32_t scope = ZP_FILE_READ | ZP_FILE_CREATE;
    if (host)
      scope = ((rights & FileSend) ? ZP_FILE_READ : 0) |
              ((rights & FileReceive) ? ZP_FILE_CREATE : 0);
    if (edits && (scope & ZP_FILE_CREATE))
      scope |= ZP_FILE_WRITEBACK;
    if (host && recycle)
      scope |= ZP_FILE_RECYCLE;
    root.reset(zp_files_new(dir.c_str(), scope));
    if (!root || (!places.empty() && (!host || !granted(rights, fileRights | Input))))
      throw std::invalid_argument("file locations");
    for (const auto &[id, path] : places) {
      if (id.find('\0') == id.npos && path.find('\0') == path.npos &&
          zp_files_mount(root.get(), id.c_str(), path.c_str()))
        locations.push_back(id);
    }
    if (!wire.begin())
      throw std::invalid_argument("exchange folder unavailable");
    try {
      thread = std::thread([this] { run(); });
    } catch (...) {
      wire.end();
      throw;
    }
  }
  ~Impl() {
    stop();
    if (thread.joinable())
      thread.join();
  }
  void stop() {
    if (!stopped.exchange(true)) {
      wire.end();
      wake.notify_all();
      zp_files_revoke(root.get());
      cancelDrop();
      std::shared_ptr<ZpFiles> other;
      {
        std::lock_guard guard(lock);
        other = usingSelection;
        receipts.clear();
      }
      if (other)
        zp_files_revoke(other.get());
    }
  }
  void checkpoint() {
    if (stopped)
      throw Problem{ZP_FILE_DENIED};
    if (paused && !host) {
      std::unique_lock guard(lock);
      wake.wait(guard, [&] { return stopped || !paused || cancelled; });
    }
    if (stopped)
      throw Problem{ZP_FILE_DENIED};
    if (cancelled)
      throw Problem{ZP_FILE_STOPPED};
  }
  void throttle(size_t n) {
    auto cap = rate.load();
    if (!cap)
      return;
    auto now = Time::now();
    pace = std::max(pace, now - 100ms) +
           std::chrono::microseconds(n * 1000000ULL / (1024ULL * cap));
    while (Time::now() < pace && cap == rate) {
      checkpoint();
      std::unique_lock guard(lock);
      wake.wait_until(guard, pace, [&] {
        return stopped || paused || cancelled || cap != rate;
      });
    }
  }
  void publish() {
    if (host)
      return;
    std::lock_guard guard(lock);
    report = current.progress;
    if (report.payload && !current.job.directory && reportDigest.empty())
      reportDigest = current.digest;
  }
  Packet packet(Tag t) const {
    Packet p(t);
    p.number(serial);
    return p;
  }
  void send(const Packet &p, bool cleanup = false) {
    auto due = Time::now() + (cleanup ? 3s : 60s);
    while (!stopped) {
      if (!cleanup)
        checkpoint();
      auto status = wire.send(p.data);
      if (status == Delivery::Queued)
        return;
      if (status == Delivery::Closed)
        throw Problem{ZP_FILE_IO, true};
      if (Time::now() > due)
        break;
      std::this_thread::sleep_for(2ms);
    }
    throw Problem{ZP_FILE_IO};
  }
  std::pair<Tag, Cursor> receive(bool start = false) {
    for (;;) {
      checkpoint();
      auto data = wire.take(30ms);
      if (data.empty()) {
        if (!wire.online())
          throw Problem{ZP_FILE_IO, true};
        continue;
      }
      Cursor cursor(std::move(data));
      auto t = static_cast<Tag>(cursor.tag());
      auto id = cursor.number();
      if (start) {
        if (id <= serial)
          continue; // in-flight blocks from an aborted job
        expect(host && ((t >= List && t <= Mkdir) || t == Manifest ||
                        t == Restore || t == PreviewBin || t == StoreBin ||
                        t == UndoBin || t == CreateFolder ||
                        t == DropFile || t == DropFolder ||
                        t == RestoreCopy || t == UndoBinCopy));
        serial = id;
      } else if (id < serial)
        continue;
      else
        expect(id == serial);
      if (t == Error) {
        int code = -int(cursor.tag());
        cursor.done();
        expect(code < 0 && code >= ZP_FILE_FULL);
        inTransaction = false;
        throw Problem{code};
      }
      if (t == Cancel) {
        cursor.done();
        expect(host);
        inTransaction = false;
        cancelled = true;
        throw Problem{ZP_FILE_STOPPED};
      }
      return {t, std::move(cursor)};
    }
  }
  Cursor read(Tag want) {
    auto [t, c] = receive();
    expect(t == want);
    return std::move(c);
  }
  void start(Packet p) {
    checkpoint();
    send(p);
    inTransaction = true;
  }
  void fail(int code) {
    if (inTransaction && !stopped) {
      if (!host && cancelled)
        send(packet(Cancel), true);
      else
        send(packet(Error).number(uint8_t(-code), 1), true);
    }
    inTransaction = false;
  }
  ZpFiles *selectedOrRoot() const {
    return current.job.selection ? current.job.selection.get() : root.get();
  }
  std::vector<FileEntry> scan(const std::string &path, bool recursive) {
    Listing list;
    auto result = zp_files_list(selectedOrRoot(), path.c_str(), recursive,
                                Listing::visit, &list);
    check(list.full ? ZP_FILE_LIMIT : result);
    return std::move(list.entries);
  }
  void fingerprint(FileEntry &entry) {
    checkpoint();
    if (entry.directory)
      return;
    ZpTransfer *opened = nullptr;
    check(zp_file_send(root.get(), entry.path.c_str(), &opened));
    File snapshot(opened, zp_file_free);
    if (entry.size > maxSize)
      throw Problem{ZP_FILE_LIMIT};
    if (entry.size != zp_file_size(opened))
      throw Problem{ZP_FILE_CHANGED};
    entry.digest = zp_file_sha256(opened);
  }
  void serveList(Cursor &request, bool hashes) {
    requireRight(rights, FileSend);
    auto dir = request.text();
    auto recursive = request.flag();
    request.done();
    if (hashes && !recursive)
      throw Problem{ZP_FILE_INVALID};
    auto entries = scan(dir, recursive);
    size_t i = 0;
    while (i < entries.size()) {
      Packet p = packet(Row);
      while (i < entries.size()) {
        auto &e = entries[i];
        if (p.data.size() + e.path.size() + 11 + (hashes ? 66 : 0) >
            DataPort::maxPacket)
          break;
        p.text(e.path).number(e.directory, 1).number(e.size);
        if (hashes) {
          fingerprint(e);
          p.text(e.digest);
        }
        ++i;
      }
      send(p);
      read(Ack).done();
    }
    send(packet(ListDone));
  }
  std::vector<FileEntry> remoteList(const std::string &dir, bool recursive,
                                    bool hashes = false) {
    requireRight(rights, FileSend);
    ++serial;
    start(packet(hashes ? Manifest : List).text(dir).number(recursive, 1));
    Listing list;
    std::set<std::string> seen;
    auto prefix = dir.empty() ? dir : dir + "/";
    for (;;) {
      auto [t, c] = receive();
      if (t == ListDone) {
        c.done();
        inTransaction = false;
        return std::move(list.entries);
      }
      expect(t == Row && !c.tail().empty());
      while (!c.tail().empty()) {
        auto name = c.text();
        auto folder = c.flag();
        auto size = c.number();
        if (size > maxSize)
          throw Problem{ZP_FILE_LIMIT};
        pathCheck(name);
        expect(name.starts_with(prefix) &&
               (recursive || name.find('/', prefix.size()) == name.npos));
        expect(seen.insert(name).second);
        if (!Listing::visit(&list, name.c_str(), folder, size))
          throw Problem{ZP_FILE_LIMIT};
        if (hashes) {
          auto sha = c.text();
          expect(folder ? sha.empty() : digest(sha));
          list.entries.back().digest = std::move(sha);
        }
      }
      send(packet(Ack));
    }
  }

  void sender(const std::string &path) {
    ZpTransfer *opened = nullptr;
    check(zp_file_send(selectedOrRoot(), path.c_str(), &opened));
    File file(opened, zp_file_free);
    auto size = zp_file_size(opened);
    if (size > maxSize)
      throw Problem{ZP_FILE_LIMIT};
    current.digest = zp_file_sha256(opened);
    if (!current.job.expected.empty() && current.digest != current.job.expected)
      throw Problem{ZP_FILE_CHANGED};
    if (!current.job.directory) {
      current.progress.total = size;
      publish(); // Preserve identity even if the offer gets no reply.
    }
    const auto offeredAt = Time::now();
    send(packet(Offer).number(size).text(current.digest));
    auto first = read(Ack);
    auto round = Time::now();
    FileWindow credit(std::chrono::duration_cast<std::chrono::milliseconds>(round - offeredAt));
    auto offset = first.number();
    first.done();
    expect(offset <= size);
    current.progress.resumed += offset;
    current.progress.bytes += offset;
    publish();
    std::array<uint8_t, blockSize> block{};
    uint64_t credited = offset;
    unsigned unacked = 0;
    for (;;) {
      checkpoint();
      char hash[ZP_FILE_DIGEST]{};
      const auto budget = wire.fileBurst();
      const auto chunk = std::clamp(budget.packet, size_t{1024}, DataPort::maxPacket) - 128;
      auto n = zp_file_read(opened, offset, block.data(), chunk, hash);
      check(n);
      if (!n)
        break;
      bool flush = ++unacked >= credit.limit(budget) || offset + n == size;
      throttle(n);
      send(packet(flush ? Flush : Block)
               .number(offset)
               .text(hash)
               .bytes(std::span<const uint8_t>(block.data(), size_t(n))));
      offset += n;
      if (flush) {
        auto ack = read(Ack);
        expect(ack.number() == offset);
        ack.done();
        const auto now = Time::now();
        if (!rate.load(std::memory_order_relaxed))
          credit.confirmed(unacked, std::chrono::duration_cast<std::chrono::milliseconds>(now - round));
        round = now;
        unacked = 0;
        current.progress.bytes += offset - credited;
        credited = offset;
        publish();
      }
    }
    check(zp_file_finish(file.get()));
    if (!host && !current.job.directory) {
      current.progress.committing = true;
      publish();
    }
    send(packet(Commit));
    auto reply = read(Complete);
    current.actual = reply.text();
    current.backup = reply.text();
    current.conflict = reply.flag();
    reply.done();
    pathCheck(current.actual);
    if (!current.backup.empty())
      pathCheck(current.backup);
  }
  void receiver(const std::string &path, const std::string &base,
                const std::string &dropName = {}) {
    if (!base.empty() && !writeback)
      throw Problem{ZP_FILE_DENIED};
    if (!base.empty() && !digest(base))
      throw Problem{ZP_FILE_INVALID};
    auto offer = read(Offer);
    auto size = offer.number();
    current.digest = offer.text();
    offer.done();
    expect(digest(current.digest));
    if (!current.job.expected.empty() && current.digest != current.job.expected)
      throw Problem{ZP_FILE_CHANGED};
    const auto &budget = current.job.clipboardBudget;
    // Directory entries are estimates. Charge the actual offer once, before
    // creating the staged file, even if it changed after the listing.
    if (size > maxSize || (budget && !budget->charge(size)))
      throw Problem{ZP_FILE_LIMIT};
    ZpTransfer *opened = nullptr;
    check(zp_file_receive(selectedOrRoot(), path.c_str(), size,
                          current.digest.c_str(),
                          base.empty() ? nullptr : base.c_str(), &opened));
    File file(opened, zp_file_free);
    auto offset = zp_file_offset(opened);
    current.progress.resumed += offset;
    current.progress.bytes += offset;
    if (!current.job.directory)
      current.progress.total = size;
    publish();
    try {
      send(packet(Ack).number(offset));
      unsigned unacked = 0;
      while (offset < size) {
        auto [t, c] = receive();
        expect((t == Block || t == Flush) && c.number() == offset);
        auto hash = c.text();
        auto bytes = c.tail();
        expect(digest(hash) && !bytes.empty() && bytes.size() <= blockSize &&
               bytes.size() <= size - offset && ++unacked <= window);
        throttle(bytes.size());
        checkpoint();
        check(zp_file_write(opened, offset, bytes.data(), bytes.size(),
                            hash.c_str()));
        offset += bytes.size();
        current.progress.bytes += bytes.size();
        if (t == Flush) {
          send(packet(Ack).number(offset));
          publish();
          unacked = 0;
        }
      }
      expect(!unacked);
      read(Commit).done();
      checkpoint();
      if (!host && !current.job.directory) {
        current.progress.committing = true;
        publish();
      }
      check(zp_file_finish(opened));
    } catch (...) {
      if (cancelled && !stopped)
        check(zp_file_cancel(opened));
      throw;
    }
    current.actual = zp_file_path(opened);
    current.backup = zp_file_backup(opened);
    current.conflict = zp_file_conflict(opened);
    if (host && !current.job.dropTicket.empty()) {
      if (!dropName.empty()) {
        std::lock_guard guard(lock);
        if (drop.directory != current.job.selection)
          throw Problem{ZP_FILE_DENIED};
        drop.names.emplace(dropName, current.actual);
        if (drop.items.size() == 1 && !drop.items.front().directory)
          drop.singleDigest = current.digest;
      }
    } else if (host && !stopped && base.empty()) {
      // Notify only after a successful create, using the actual name after
      // collision resolution. The callback is local to the file worker.
      if (created && !current.conflict) created(current.actual);
      std::lock_guard guard(lock);
      if (receipts.size() >= 128)
        receipts.pop_front();
      receipts.push_back({current.actual, current.digest, Time::now() + 5min});
    }
    send(packet(Complete)
             .text(current.actual)
             .text(current.backup)
             .number(current.conflict, 1),
         true);
  }

  void restoreHere() {
    requireRight(rights, fileRights);
    if (!writeback)
      throw Problem{ZP_FILE_DENIED};
    if (!validRestore(current.job))
      throw Problem{ZP_FILE_INVALID};
    uint64_t notified = 0;
    check(copyVersion(
        selectedOrRoot(), selectedOrRoot(), current,
        [&](const FileProgress &p, bool ready) {
          checkpoint();
          if (host && (ready || p.bytes - notified >= 2 * 1024 * 1024)) {
            send(packet(Restoring).number(p.total).number(p.bytes).number(ready,
                                                                          1));
            read(Ack).done();
            notified = p.bytes;
          } else if (!host)
            publish();
          return true;
        }));
  }
  void restoreRemote() {
    requireRight(rights, fileRights);
    auto &j = current.job;
    if (!writeback)
      throw Problem{ZP_FILE_DENIED};
    if (!validRestore(j))
      throw Problem{ZP_FILE_INVALID};
    ++serial;
    start(packet(j.asCopy ? RestoreCopy : Restore)
              .text(j.source).text(j.target).text(j.base).text(j.expected));
    auto &p = current.progress;
    for (;;) {
      auto c = read(Restoring);
      auto size = c.number(), bytes = c.number();
      auto ready = c.flag();
      c.done();
      expect(size <= maxSize && bytes <= size &&
             (!p.total || size == p.total) &&
             (ready ? bytes == size : bytes > p.bytes));
      p.total = size;
      p.bytes = bytes;
      publish();
      checkpoint();
      send(packet(Ack));
      if (ready)
        break;
    }
    auto c = read(Complete);
    current.actual = c.text();
    current.backup = c.text();
    current.conflict = c.flag();
    c.done();
    pathCheck(current.actual);
    if (!current.backup.empty())
      pathCheck(current.backup);
    expect(current.conflict || current.actual == j.target);
    current.digest = j.expected;
    current.progress.files = 1;
    inTransaction = false;
  }
  void serveBin(Tag t, Cursor &request) {
    requireRight(rights, fileRights);
    if (!recycle)
      throw Problem{ZP_FILE_DENIED};
    const auto path = request.text();
    pathCheck(path);
    if (t == PreviewBin) {
      request.done();
      preview = {};
      ZpRecycle *item = nullptr;
      check(zp_recycle_prepare(root.get(), path.c_str(), &item));
      preview.item.reset(item);
      preview.path = path;
      preview.expires = Time::now() + 5min;
      send(packet(Complete)
               .text(zp_recycle_key(item))
               .text(zp_recycle_sha256(item))
               .number(zp_recycle_size(item)));
      return;
    }
    const auto key = request.text(), hash = request.text();
    request.done();
    if (!digest(key) || !digest(hash))
      throw Problem{ZP_FILE_INVALID};
    auto matches = [&](const Recovery &r) {
      return r.item && r.path == path && key == zp_recycle_key(r.item.get()) &&
             hash == zp_recycle_sha256(r.item.get());
    };
    if (t == StoreBin) {
      if (!matches(preview) || Time::now() >= preview.expires)
        throw Problem{ZP_FILE_CHANGED};
      checkpoint();
      check(zp_recycle_apply(preview.item.get(), false));
      archived.emplace_back(std::move(preview));
      if (archived.size() > 64)
        archived.pop_front();
      // A restored file does not revive permission to open it as a new upload.
      std::lock_guard guard(lock);
      std::erase_if(receipts, [&](const Receipt &r) { return r.name == path; });
    } else {
      auto row = std::ranges::find_if(archived, matches);
      if (row == archived.end())
        throw Problem{ZP_FILE_CHANGED};
      checkpoint();
      if (t == UndoBinCopy) {
        check(zp_recycle_copy(row->item.get()));
        auto answer = packet(Complete).text(zp_recycle_actual(row->item.get()));
        archived.erase(row);
        send(answer, true);
        return;
      }
      check(zp_recycle_apply(row->item.get(), true));
      archived.erase(row);
    }
    send(packet(Complete), true);
  }
  void requestBin() {
    auto &job = current.job;
    requireRight(rights, fileRights);
    if (!recycle)
      throw Problem{ZP_FILE_DENIED};
    ++serial;
    if (job.op == FileOp::PreviewRecycle) {
      start(packet(PreviewBin).text(job.source));
      auto c = read(Complete);
      job.recycleKey = c.text();
      job.expected = c.text();
      current.progress.total = c.number();
      c.done();
      expect(digest(job.recycleKey) && digest(job.expected) &&
             current.progress.total <= maxSize);
    } else {
      start(packet(job.op == FileOp::Recycle ? StoreBin : job.asCopy ? UndoBinCopy : UndoBin)
                .text(job.source)
                .text(job.recycleKey)
                .text(job.expected));
      auto reply = read(Complete);
      if (job.op == FileOp::UndoRecycle && job.asCopy) {
        current.actual = reply.text();
        pathCheck(current.actual);
        auto folderOf = [](const std::string &s) { return s.substr(0, s.rfind('/') + 1); };
        expect(current.actual != job.source && folderOf(current.actual) == folderOf(job.source));
        current.conflict = true;
      }
      reply.done();
      current.progress.files = 1;
    }
    if (current.actual.empty())
      current.actual = job.source;
    current.digest = job.expected;
    inTransaction = false;
  }
  void serveDrop(Tag tag, Cursor &request) {
    requireRight(rights, Input | Fusion | FileReceive);
    const auto ticket = request.text();
    auto path = request.text();
    request.done();
    pathCheck(path);
    const auto slash = path.find('/');
    const auto top = path.substr(0, slash);
    const bool folder = tag == DropFolder;
    {
      std::lock_guard guard(lock);
      if (!drop.directory || ticket.empty() || drop.ticket != ticket)
        throw Problem{ZP_FILE_DENIED};
      auto item = std::find_if(drop.items.begin(), drop.items.end(),
                              [&](const FileEntry &row) { return row.path == top; });
      const bool nested = slash != path.npos;
      if (item == drop.items.end() || item->directory != (nested || folder) ||
          nested != drop.names.contains(top))
        throw Problem{ZP_FILE_DENIED};
      current.job.selection = drop.directory;
      current.job.dropTicket = ticket;
      if (nested)
        path = drop.names.at(top) + path.substr(slash);
    }
    if (!folder) {
      receiver(path, {}, slash == path.npos ? top : std::string{});
      return;
    }
    int status = zp_files_create_folder(selectedOrRoot(), path.c_str());
    if (slash == path.npos) {
      for (int i = 2; status == ZP_FILE_BUSY && i <= 256; ++i) {
        path = top + " (" + std::to_string(i) + ")";
        status = zp_files_create_folder(selectedOrRoot(), path.c_str());
      }
      check(status);
      std::lock_guard guard(lock);
      if (drop.directory != current.job.selection)
        throw Problem{ZP_FILE_DENIED};
      drop.names.emplace(top, path);
    } else {
      check(status);
    }
    send(packet(Complete));
  }
  void serve() {
    auto [t, request] = receive(true);
    inTransaction = true;
    if (t == DropFile || t == DropFolder)
      serveDrop(t, request);
    else if (t == PreviewBin || t == StoreBin || t == UndoBin || t == UndoBinCopy)
      serveBin(t, request);
    else if (t == List || t == Manifest)
      serveList(request, t == Manifest);
    else if (t == Restore || t == RestoreCopy) {
      current.job = {FileOp::RestoreRemote, request.text(),
                     request.text(),        false,
                     request.text(),        request.text()};
      current.job.asCopy = t == RestoreCopy;
      request.done();
      restoreHere();
      send(packet(Complete)
               .text(current.actual)
               .text(current.backup)
               .number(current.conflict, 1),
           true);
    } else {
      auto path = request.text();
      pathCheck(path);
      requireRight(rights, t == Get ? FileSend : FileReceive);
      if (t == Get) {
        request.done();
        sender(path);
      } else if (t == Put) {
        auto base = request.text();
        request.done();
        receiver(path, base);
      } else {
        expect(t == Mkdir || t == CreateFolder);
        request.done();
        check(t == CreateFolder
                  ? zp_files_create_folder(root.get(), path.c_str())
                  : zp_files_mkdir(root.get(), path.c_str()));
        send(packet(Complete));
      }
    }
    inTransaction = false;
  }
  void copy(bool download, bool folder, const std::string &source,
            const std::string &target) {
    checkpoint();
    pathCheck(source);
    pathCheck(target);
    current.progress.name = source;
    publish();
    if (folder && download) {
      check(current.job.newFolder
                ? zp_files_create_folder(selectedOrRoot(), target.c_str())
                : zp_files_mkdir(selectedOrRoot(), target.c_str()));
      return;
    }
    ++serial;
    if (!current.job.dropTicket.empty()) {
      start(packet(folder ? DropFolder : DropFile).text(current.job.dropTicket).text(target));
      if (folder)
        read(Complete).done();
      else {
        sender(source);
        current.progress.files++;
      }
    } else if (folder) {
      start(packet(current.job.newFolder ? CreateFolder : Mkdir).text(target));
      read(Complete).done();
    } else {
      if (download) {
        start(packet(Get).text(source));
        receiver(target, current.job.base);
      } else {
        start(packet(Put).text(target).text(current.job.base));
        sender(source);
      }
      current.progress.files++;
    }
    inTransaction = false;
    publish();
  }
  void request() {
    auto &job = current.job;
    if (job.clipboardBudget) {
      requireRight(rights, FileSend);
      auto slash = job.source.rfind('/');
      const auto dir = slash == job.source.npos ? "" : job.source.substr(0, slash);
      const auto rows = remoteList(dir, false);
      auto row = std::ranges::find(rows, job.source, &FileEntry::path);
      if (row == rows.end())
        throw Problem{ZP_FILE_MISSING};
      if (!job.clipboardBudget->fits(row->size))
        throw Problem{ZP_FILE_LIMIT};
      job.directory = row->directory;
    }
    if (isBin(job.op))
      return requestBin();
    if (job.op == FileOp::PublishLocal) {
      requireRight(rights, fileRights);
      if (!writeback || !job.selection)
        throw Problem{ZP_FILE_DENIED};
      check(copyVersion(root.get(), job.selection.get(), current,
                        [&](const FileProgress &, bool) {
                          checkpoint();
                          publish();
                          return true;
                        }));
      return;
    }
    if (job.op == FileOp::RestoreRemote)
      return restoreRemote();
    if (job.op == FileOp::RestoreLocal)
      return restoreHere();
    if (job.op == FileOp::Compare) {
      requireRight(rights, FileSend);
      current.entries = scan(job.source, true);
      for (auto &entry : current.entries)
        fingerprint(entry);
      current.remote = remoteList(job.target, true, true);
      return;
    }
    if (job.op == FileOp::LocalFolder || job.op == FileOp::RemoteFolder) {
      const bool local = job.op == FileOp::LocalFolder;
      requireRight(rights, local ? FileSend : FileReceive);
      copy(local, true, job.source, job.target);
      current.actual = job.target;
      return;
    }
    if (isList(job.op)) {
      current.entries = job.op == FileOp::RemoteList
                            ? remoteList(job.source, false)
                            : scan(job.source, false);
      return;
    }
    bool down = job.op == FileOp::Download;
    requireRight(rights, down ? FileSend : FileReceive);
    if (!job.directory) {
      copy(down, false, job.source, job.target);
      return;
    }
    auto entries = down ? remoteList(job.source, true) : scan(job.source, true);
    for (const auto &entry : entries) {
      if (!entry.directory) {
        if (entry.size > maxSize - current.progress.total)
          throw Problem{ZP_FILE_LIMIT};
        current.progress.total += entry.size;
      }
    }
    if (job.clipboardBudget && (!job.clipboardBudget->fits(current.progress.total) ||
                                entries.size() > 4096))
      throw Problem{ZP_FILE_LIMIT};
    copy(down, true, job.source, job.target);
    for (auto &entry : entries)
      copy(down, entry.directory, entry.path,
           job.target + entry.path.substr(job.source.size()));
    current.actual = job.target;
    current.digest.clear();
  }
  bool pop() {
    std::unique_lock guard(lock);
    wake.wait(guard, [&] { return stopped || (!paused && !pending.empty()); });
    if (stopped)
      return false;
    current.id = pending.front().first;
    current.job = std::move(pending.front().second);
    usingSelection = current.job.selection;
    pending.pop_front();
    current.progress.id = current.id;
    current.progress.listing = isBrowse(current.job.op);
    current.progress.payload = current.job.op == FileOp::Upload ||
                               current.job.op == FileOp::Download;
    current.progress.down = current.job.op == FileOp::Download ||
                            current.job.op == FileOp::LocalFolder ||
                            current.job.op == FileOp::RestoreLocal ||
                            current.job.op == FileOp::PublishLocal;
    current.progress.name = current.job.source;
    report = current.progress;
    reportDigest.clear();
    pace = Time::now();
    return true;
  }
  void run() noexcept {
    try {
      // A window accepts one gesture at a time. Stop the rest of a failed
      // selection here, before the UI polls for results and cancels it.
      std::string failedDrop;
      auto due = Time::now() + 10s;
      while (!wire.online() && !stopped && Time::now() < due)
        std::this_thread::sleep_for(5ms);
      while (!stopped && wire.online()) {
        current = {};
        cancelled = false;
        if (!host && !pop())
          break;
        try {
          if (host)
            serve();
          else if (!failedDrop.empty() && current.job.dropTicket == failedDrop)
            current.status = ZP_FILE_STOPPED;
          else
            request();
        } catch (const Problem &p) {
          // Keep the in-flight report for explicit recovery only when the
          // channel was lost. Ordinary disk I/O errors are final results.
          if (p.disconnected)
            break;
          current.status = p.code;
          fail(p.code);
        } catch (const Malformed &) {
          current.status = ZP_FILE_INVALID;
          fail(current.status);
          if (host)
            break;
        }
        if (!host) {
          if (current.status && !current.job.dropTicket.empty())
            failedDrop = current.job.dropTicket;
          std::lock_guard guard(lock);
          report = {};
          usingSelection.reset();
          finished.emplace_back(std::move(current));
        }
      }
    } catch (...) {
    }
    stop();
  }
};
Exchange::Exchange(DataPort &wire, bool host, uint32_t rights,
                   const std::string &root, bool edits, bool recycle,
                   const FileRoots &locations, std::function<void(const std::string &)> created)
    : p(std::make_unique<Impl>(wire, host, rights, root, edits, recycle,
                               locations, std::move(created))) {}
const std::vector<std::string> &Exchange::locations() const {
  return p->locations;
}
Exchange::~Exchange() = default;
uint64_t Exchange::submit(FileJob job) {
  if (p->host || p->stopped)
    return 0;
  if (job.clipboardBudget && (job.op != FileOp::Download || !job.selection))
    return 0;
  if (!job.dropTicket.empty() &&
      (job.dropTicket.size() != 32 ||
       job.dropTicket.find_first_not_of("0123456789abcdef") != job.dropTicket.npos ||
       !job.selection || job.op != FileOp::Upload || !job.base.empty() ||
       job.target.find('/') != job.target.npos ||
       !granted(p->rights, FileReceive)))
    return 0;
  if (job.newFolder && job.op != FileOp::RemoteFolder &&
      job.op != FileOp::LocalFolder)
    return 0;
  if (isBin(job.op)) {
    if (!p->recycle || !valid(job.source) || !job.target.empty() ||
        job.directory || job.selection || !job.base.empty())
      return 0;
    if (job.op == FileOp::PreviewRecycle
            ? !job.recycleKey.empty() || !job.expected.empty()
            : !digest(job.recycleKey) || !digest(job.expected))
      return 0;
  } else if (!job.recycleKey.empty())
    return 0;
  if (job.selection) {
    const bool upload = job.op == FileOp::Upload &&
                        job.source.find('/') == job.source.npos &&
                        job.base.empty();
    const bool local =
        (job.op == FileOp::PublishLocal || job.op == FileOp::RestoreLocal) &&
        job.target.find('/') == job.target.npos;
    const bool staged = job.op == FileOp::Download && !job.target.empty() &&
                        job.target.find('/') == job.target.npos &&
                        job.target == job.source.substr(job.source.rfind('/') + 1) &&
                        job.base.empty() && job.expected.empty();
    if (!upload && !local && !staged)
      return 0;
  }
  if (job.op == FileOp::PublishLocal &&
      (!job.selection || job.directory || !p->writeback ||
       !granted(p->rights, fileRights) || !digest(job.base) ||
       !digest(job.expected)))
    return 0;
  if ((job.op == FileOp::RestoreLocal || job.op == FileOp::RestoreRemote) &&
      (!p->writeback || !granted(p->rights, fileRights) || !validRestore(job)))
    return 0;
  if (!job.source.empty() && !valid(job.source))
    return 0;
  if (job.op == FileOp::Compare && (!job.target.empty() && !valid(job.target)))
    return 0;
  if ((job.op == FileOp::LocalFolder || job.op == FileOp::RemoteFolder) &&
      !job.directory)
    return 0;
  if (!isList(job.op) && !isBin(job.op) &&
      (job.source.empty() || !valid(job.target) ||
       (!job.base.empty() && (!digest(job.base) || job.directory)) ||
       (!job.expected.empty() && (!digest(job.expected) || job.directory))))
    return 0;
  if (job.op != FileOp::LocalList &&
      !granted(p->rights,
               job.op == FileOp::Upload || job.op == FileOp::RemoteFolder
                   ? FileReceive
                   : FileSend))
    return 0;
  std::lock_guard guard(p->lock);
  if (p->pending.size() + p->finished.size() >= maxQueued || p->stopped)
    return 0;
  if (isList(job.op)) {
    // Do not keep hundreds of full directory snapshots if the UI is absent.
    if (std::ranges::any_of(p->finished, [&](const FileResult &r) {
          return r.job.op == job.op;
        }))
      return 0;
    if (std::ranges::any_of(
            p->pending, [&](const auto &r) { return r.second.op == job.op; }))
      return 0;
  }
  p->pending.emplace_back(++p->next, std::move(job));
  p->wake.notify_all();
  return p->next;
}
bool Exchange::beginDrop(const std::string &ticket, const std::string &directory,
                         const std::vector<FileEntry> &items) {
  if (!p->host || p->stopped || !granted(p->rights, Input | Fusion | FileReceive) ||
      ticket.size() != 32 || ticket.find_first_not_of("0123456789abcdef") != ticket.npos ||
      items.empty() || items.size() > 32 || directory.find('\0') != directory.npos)
    return false;
  std::set<std::string> seen;
  for (const auto &item : items)
    if (!valid(item.path) || item.path.find('/') != item.path.npos || !seen.insert(item.path).second)
      return false;
  auto grant = std::shared_ptr<ZpFiles>(zp_files_new(directory.c_str(), ZP_FILE_CREATE), zp_files_free);
  if (!grant)
    return false;
  std::lock_guard guard(p->lock);
  if (p->stopped || p->drop.directory)
    return false;
  p->drop = {ticket, std::move(grant), items, {}, {}};
  return true;
}
std::vector<std::string> Exchange::takeDrop(const std::string &ticket,
                                            std::string *singleDigest) {
  if (singleDigest)
    singleDigest->clear();
  std::lock_guard guard(p->lock);
  if (p->stopped || !p->drop.directory || ticket != p->drop.ticket)
    return {};
  auto finished = std::exchange(p->drop, Impl::Drop{});
  zp_files_revoke(finished.directory.get());
  std::vector<std::string> names;
  for (const auto &item : finished.items) {
    auto n = finished.names.find(item.path);
    if (n == finished.names.end() || !valid(n->second) || n->second.find('/') != n->second.npos)
      return {};
    names.push_back(n->second);
  }
  if (singleDigest)
    *singleDigest = std::move(finished.singleDigest);
  return names;
}
void Exchange::cancelDrop() { p->cancelDrop(); }
bool Exchange::beginPaste(const std::string &ticket) {
  if (!p->host || p->stopped || !granted(p->rights, Input | ClipFile | fileRights) ||
      ticket.size() != 32 || ticket.find_first_not_of("0123456789abcdef") != ticket.npos)
    return false;
  std::lock_guard guard(p->lock);
  p->pasteTicket.clear();
  if (zp_files_mkdir(p->root.get(), "Clipboard") ||
      zp_files_create_folder(p->root.get(), ("Clipboard/" + ticket).c_str()))
    return false;
  p->pasteTicket = ticket;
  return !p->stopped;
}
std::vector<std::string> Exchange::takePaste(
    const std::string &ticket, const std::vector<std::string> &names) {
  if (!p->host || p->stopped || names.empty() || names.size() > 32)
    return {};
  std::lock_guard guard(p->lock);
  if (ticket.empty() || ticket != p->pasteTicket)
    return {};
  p->pasteTicket.clear();
  const auto parent = "Clipboard/" + ticket;
  Listing listing;
  if (zp_files_list(p->root.get(), parent.c_str(), false, Listing::visit, &listing) ||
      listing.full || names.size() != listing.entries.size())
    return {};
  std::set<std::string> actual;
  for (auto &e : listing.entries)
    actual.insert(e.path);
  std::vector<std::string> paths;
  for (const auto &name : names) {
    if (!valid(name) || name.find('/') != name.npos ||
        !actual.erase(parent + "/" + name))
      return {};
    paths.push_back(parent + "/" + name);
  }
  return p->stopped ? std::vector<std::string>{} : paths;
}
bool Exchange::claimUpload(const std::string &path, const std::string &sha256) {
  if (!p->host || !digest(sha256) || !valid(path))
    return false;
  std::lock_guard guard(p->lock);
  if (p->stopped)
    return false;
  auto it = std::ranges::find_if(p->receipts, [&](const auto &r) {
    return r.name == path && r.digest == sha256 && r.expires > Time::now();
  });
  if (it == p->receipts.end())
    return false;
  p->receipts.erase(it);
  return true;
}
void Exchange::pause(bool value) {
  if (p->host)
    return;
  std::lock_guard guard(p->lock);
  p->paused = value;
  p->wake.notify_all();
}
void Exchange::cancel(uint64_t id) {
  if (p->host || !id)
    return;
  std::lock_guard guard(p->lock);
  if (id == p->report.id)
    p->cancelled = true;
  auto found = std::ranges::find_if(
      p->pending, [id](const auto &e) { return e.first == id; });
  if (found != p->pending.end()) {
    FileResult result;
    result.id = id;
    result.job = std::move(found->second);
    result.status = ZP_FILE_STOPPED;
    p->finished.emplace_back(std::move(result));
    p->pending.erase(found);
  }
  p->wake.notify_all();
}
void Exchange::limit(unsigned kib) {
  p->rate = std::min(1024u * 1024u, kib);
  p->wake.notify_all();
}
FileProgress Exchange::progress() const {
  std::lock_guard guard(p->lock);
  auto state = p->report;
  state.pending = static_cast<unsigned>(p->pending.size());
  state.queuedTransfers = static_cast<unsigned>(std::ranges::count_if(
      p->pending, [](const auto &r) { return !isBrowse(r.second.op); }));
  // Do not drop a completed transfer in the interval before the UI has
  // received its result (including a conflict, backup or undo receipt).
  state.awaitingResult = std::ranges::any_of(
      p->finished, [](const auto &r) { return !isBrowse(r.job.op); });
  state.paused = p->paused;
  return state;
}
std::vector<InterruptedCopy> Exchange::interruptedCopies() const {
  std::lock_guard guard(p->lock);
  std::vector<InterruptedCopy> out;
  if (p->host)
    return out;
  const auto &r = p->report;
  if (r.payload && !p->cancelled)
    out.push_back({r.id, r.bytes, r.total, p->reportDigest, r.committing});
  for (const auto &[id, job] : p->pending)
    if (job.op == FileOp::Upload || job.op == FileOp::Download)
      out.push_back({id, 0, 0, job.expected});
  return out;
}
std::vector<FileResult> Exchange::results() {
  std::lock_guard guard(p->lock);
  std::vector<FileResult> out;
  out.swap(p->finished);
  return out;
}
void Exchange::revoke() { p->stop(); }
bool Exchange::active() const { return !p->stopped; }
} // namespace zeph
