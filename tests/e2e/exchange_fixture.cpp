#include "exchange.h"
#include "peer.h"
#include "policy.h"
#include "transfer.h"
#include "transfer_sample.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#include <share.h>
#else
#include <sys/file.h>
#endif
using namespace zeph;
using namespace std::chrono_literals;

namespace {
namespace fs = std::filesystem;
using Time = std::chrono::steady_clock;
using transfer_sample::pattern;
using transfer_sample::require;
using transfer_sample::Scratch;
using transfer_sample::utf8;
constexpr uint64_t GiB = 1ULL << 30;
constexpr char expected[] =
    "3cf98b7116fb7e80ae9440953378bea34ab7af64712274683d8328aec831f063";
std::string readFile(const fs::path &file) {
  std::ifstream in(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}
const std::string ready = R"({"files":"ready"})", finish = R"({"files":"end"})",
                  done = R"({"files":"ok"})", ping = R"({"files":"ping"})",
                  pong = R"({"files":"pong"})";
struct Fixture {
  bool asHost, asViewer;
  uint64_t size;
  Scratch windows, mac, profile, drive, dropFolder;
  const std::string dropTicket = std::string(32, 'c');
  std::unique_ptr<std::FILE, decltype(&std::fclose)> locked{nullptr,
                                                            std::fclose};
  DeviceKey hostKey, viewerKey;
  std::string firstMac, firstWin;
  fs::path unicode = fs::path(u8"sheet/工程/说明.txt");
  Fixture(const std::string &role, bool large)
      : asHost(role != "viewer"), asViewer(role != "host"),
        size(large ? GiB : 2 * 1024 * 1024), windows(asHost), mac(asViewer),
        profile(asHost), drive(asHost), dropFolder(asHost) {
    require(role == "both" || role == "viewer" || role == "host", "role");
    if (asHost) {
      fs::create_directory(profile.root / "Documents");
      std::ofstream(profile.root / "Documents/manual.txt") << "manual";
      std::ofstream(drive.root / "volume.txt") << "volume";
      std::ofstream(dropFolder.root / "manual.txt") << "keep";
      pattern(windows.root / "sample.bin", size, false);
      std::ofstream(windows.root / "kept.txt") << "original";
      auto inUse = windows.root / "in-use.txt";
      std::ofstream(inUse) << "original";
#ifdef _WIN32
      locked.reset(_wfsopen(inUse.c_str(), L"rb", _SH_DENYRW));
      require(locked != nullptr, "exclusive sharing");
#else
      locked.reset(std::fopen(inUse.c_str(), "rb"));
      require(locked && flock(fileno(locked.get()), LOCK_EX | LOCK_NB) == 0,
              "exclusive lock");
#endif
    }
    if (asViewer) {
      fs::create_directories((mac.root / unicode).parent_path());
      fs::create_directory(mac.root / "sheet" / "empty");
      std::ofstream(mac.root / unicode, std::ios::binary) << "integration";
      std::ofstream(mac.root / "sheet" / "zero");
      std::ofstream(mac.root / "edit.txt") << "update";
    }
  }
  void round(std::string address, int pass) {
    std::unique_ptr<Peer> host, viewer;
    if (asHost)
      host = std::make_unique<Peer>(true, address, hostKey);
    if (asViewer)
      viewer = std::make_unique<Peer>(false, address, viewerKey);
    std::unique_ptr<Exchange> shared, local;
    std::string a, b;
    bool allowed = false, closing = false, ack = false, serverDone = false,
         paused = false;
    uint64_t current = 0, forbidden = 0;
    FileJob recycleJob;
    std::vector<double> times;
    auto start = Time::now(), timer = start + 10s,
         stop = start + (size == GiB ? 3600s : 40s);
    auto pingAt = start, pausedAt = start, connected = start;
    bool waiting = false;
    int step = 0;
    std::string original, backup, beforeEdit, edited;
    unsigned frames = 0;
    std::vector<uint8_t> pixels(192 * 108 * 4);
    auto publish = start;
    while (Time::now() < stop) {
      auto now = Time::now();
      for (auto *peer : {host.get(), viewer.get()})
        if (peer)
          for (auto &e : peer->poll()) {
            if (e.kind == Event::Fault) {
              if (serverDone && !asViewer)
                return;
              throw std::runtime_error(e.text);
            }
            if (e.kind == Event::Route)
              std::cout << "ice=" << e.text.substr(0, e.text.find(' ')) << "\n";
            if (e.kind == Event::Pair)
              (peer == host.get() ? a : b) = e.text;
            if (e.kind == Event::Open) {
              auto &old = (peer == host.get() ? firstMac : firstWin);
              require(!peer->remoteKey().empty() &&
                          (!pass || old == peer->remoteKey()),
                      "wrong device");
              old = peer->remoteKey();
              if (peer == host.get()) {
                FileRoots places;
                if (pass)
                  places = {{"@home", utf8(profile.root)},
                            {"@disk-Q", utf8(drive.root)}, {"@unknown", utf8(drive.root)}};
                shared = std::make_unique<Exchange>(
                    host->port(Stream::Files), true,
                    fileRights | (pass ? uint32_t(Input | ClipFile | Fusion) : 0u),
                    utf8(windows.root), true, pass != 0, places);
                require(shared->locations().size() == (pass ? 2u : 0u),
                        "pinned personal locations");
                // A resolved window folder is independent of the Exchange roots.
                require(shared->beginDrop(dropTicket, utf8(dropFolder.root),
                                          {{"manual.txt"}, {"sheet", true}}) == bool(pass),
                        "window drop permissions");
                require(!shared->beginPaste("../forbidden"), "ticket accepted");
                const std::string ticket(32, 'd');
                require(shared->beginPaste(ticket) == bool(pass), "paste authority");
                if (pass) {
                  auto base = windows.root / "Clipboard" / ticket;
                  std::ofstream(base / "Note.txt") << "queued";
                  fs::create_directory(base / "Folder");
                  require(!shared->takePaste(std::string(32, 'e'), {"Note.txt"}).size(),
                          "paste token confusion");
                  require(shared->takePaste(ticket, {"Note.txt", "Folder"}).size() == 2 &&
                              shared->takePaste(ticket, {"Note.txt", "Folder"}).empty() &&
                              !shared->beginPaste(ticket), "paste replay");
                  const std::string other(32, 'a');
                  require(shared->beginPaste(other) &&
                              shared->takePaste(other, {"../Note.txt"}).empty(),
                          "paste containment");
                  // Keep the original fixture's manifest counts independent.
                  fs::remove(base / "Note.txt");
                  fs::remove(base / "Folder");
                  fs::remove(base);
                  fs::remove(windows.root / "Clipboard" / other);
                  fs::remove(windows.root / "Clipboard");
                }
                require(host->send(ready) && host->publish(315), "host ready");
              }
            }
            if (e.kind == Event::Control) {
              if (peer == host.get()) {
                if (e.text == ping)
                  require(host->send(pong), "pong");
                else {
                  require(e.text == finish, "unexpected control");
                  if (pass) {
                    auto names = shared->takeDrop(dropTicket);
                    require(names.size() == 2 && names[0] != "manual.txt" && names[1] == "sheet" &&
                                readFile(dropFolder.root / "manual.txt") == "keep" &&
                                readFile(dropFolder.root / names[0]) == "manual" &&
                                readFile(dropFolder.root / unicode) == "integration" &&
                                fs::is_directory(dropFolder.root / "sheet/empty") &&
                                shared->takeDrop(dropTicket).empty(),
                            "window drop content, collision or duplicate receipt");
                    std::cout << "window-drop=ok original=preserved nested=verified\n";
                  }
                  shared->revoke();
                  if (pass) {
                    locked.reset();
                    require(readFile(windows.root / "in-use.txt") == "original",
                            "locked file changed");
                    std::cout << "in-use-original=preserved\n";
                  }
                  require(host->finish(done) && !host->send(pong), "done");
                  serverDone = true;
                }
              } else if (e.text == ready)
                allowed = true;
              else if (e.text == done)
                ack = true;
              else if (e.text == pong && waiting) {
                times.push_back(
                    std::chrono::duration<double, std::milli>(now - pingAt)
                        .count());
                waiting = false;
              } else
                throw std::runtime_error("unexpected command");
            }
          }
      if (shared && !serverDone && now >= publish) {
        publish = now + 64ms;
        pixels[1]++;
        host->push(315, 192, 108, pixels.data(), 768);
      }
      if (viewer)
        for (auto &f : viewer->frames())
          if (f.track == 315 && f.width == 192 && f.height == 108)
            ++frames;
      if (allowed && !local) {
        require(!b.empty() && (!asHost || a == b), "pair mismatch");
        connected = now;
        local = std::make_unique<Exchange>(viewer->port(Stream::Files), false,
                                           FileSend | FileReceive,
                                           utf8(mac.root), true, true);
        // Pause before enqueueing to cover both pane refreshes, a mixed
        // queue and the time between cancellation and collecting a result.
        local->pause(true);
        const auto left = local->submit({FileOp::LocalList});
        const auto right = local->submit({FileOp::RemoteList});
        auto state = local->progress();
        require(left && right && state.pending == 2 && !state.hasWork(),
                "pane refresh counted as transfer");
        const auto compare = local->submit({FileOp::Compare});
        const auto copy =
            local->submit({FileOp::Download, "sample.bin", "unused.bin"});
        state = local->progress();
        require(compare && copy && state.pending == 4 &&
                    state.queuedTransfers == 2 && state.hasWork(),
                "paused jobs not retained");
        const auto queued = local->interruptedCopies();
        require(queued.size() == 1 && queued.front().id == copy,
                "listing or comparison leak");
        for (const auto id : {left, right, compare, copy})
          local->cancel(id);
        state = local->progress();
        require(!state.pending && state.hasWork() && state.awaitingResult,
                "uncollected results not retained");
        require(local->interruptedCopies().empty(), "cancelled copy offered");
        const auto cancelled = local->results();
        require(cancelled.size() == 4 &&
                    std::ranges::all_of(cancelled,
                                        [](const auto &result) {
                                          return result.status ==
                                                 ZP_FILE_STOPPED;
                                        }) &&
                    !local->progress().hasWork(),
                "finished jobs not released");
        local->pause(false);
        require(!local->submit({FileOp::Download, "../sample.bin", "test"}) &&
                    !local->submit(
                        {FileOp::Upload, "sheet/zero", std::string("x\0y", 3)}),
                "invalid path");
        if (!pass) {
          // Pretend the client has the extra permission. The independent
          // host decision must still block even a read-only preview.
          forbidden = local->submit({FileOp::PreviewRecycle, "kept.txt"});
          require(forbidden, "deny preview submit");
          local->limit(1536);
        }
        current = local->submit({FileOp::Download, "sample.bin", "sample.bin"});
        require(current, "download submit");
        if (!pass) {
          host->noteInteraction();
          require(host->port(Stream::Files).fileBurst().blocks < DataPort::Burst{}.blocks,
                  "input did not shorten file bursts");
          require(host->port(Stream::Audio).fileBurst().blocks == DataPort::Burst{}.blocks,
                  "file pacing leaked to audio");
          host->noteDelayedControl();
          const auto slow = host->port(Stream::Files).fileBurst();
          require(slow.blocks < DataPort::inputBurst(false).blocks &&
                      host->port(Stream::Audio).fileBurst().packet == DataPort::maxPacket,
                  "delayed control pacing");
          FileWindow credit(7ms);
          credit.confirmed(8, 182ms);
          require(credit.limit({}) < 8 && credit.limit(slow) <= slow.blocks,
                  "slow acknowledgement did not reduce the next burst");
          for (unsigned i = 0; i < 10; ++i)
            credit.confirmed(credit.limit({}), 17ms);
          require(credit.limit({}) == DataPort::Burst{}.blocks, "no recovery");
          FileWindow abroad(110ms);
          abroad.confirmed(8, 160ms);
          require(abroad.limit({}) >= 8, "healthy wide area path penalized");
        }
      }
      if (local && !closing) {
        auto status = local->progress();
        if (!waiting && now > pingAt + 120ms) {
          require(viewer->send(ping), "ping");
          pingAt = now;
          waiting = true;
        }
        if (now > timer) {
          std::cout << "seconds="
                    << std::chrono::duration<double>(now - connected).count()
                    << " bytes=" << status.bytes
                    << " resumed=" << status.resumed << " frames=" << frames
                    << " replies=" << times.size() << "\n";
          timer = now + 10s;
        }
        if (!pass &&
            status.bytes >= (size == GiB ? 4 * 1024 * 1024 : 256 * 1024)) {
          if (!paused) {
            local->pause(true);
            const auto interrupted = local->interruptedCopies();
            require(interrupted.size() == 1 && interrupted.front().id == status.id &&
                        interrupted.front().bytes >= status.bytes &&
                        interrupted.front().digest.size() == 64,
                    "missing interrupted copy digest");
            pausedAt = now;
            paused = true;
          } else if (now > pausedAt + 250ms && frames && !times.empty()) {
            require(!forbidden && local->progress().paused &&
                        !fs::exists(mac.root / "sample.bin"),
                    "premature delivery");
            local->revoke();
            require(!local->active() && !local->submit({FileOp::RemoteList}),
                    "revocation");
            std::cout << "revoked-at=" << status.bytes << " complete=0\n";
            closing = true;
          }
        }
        for (auto &r : local->results()) {
          if (!pass && r.id == forbidden) {
            require(r.status == ZP_FILE_DENIED, "recycle without grant");
            forbidden = 0;
            continue;
          }
          require(r.id == current && pass, "job order");
          if (r.status != 0)
            std::cout << "step=" << step << " status=" << r.status << "\n";
          auto submit = [&](FileJob job) {
            const bool browsing =
                job.op == FileOp::LocalList || job.op == FileOp::RemoteList;
            current = local->submit(std::move(job));
            require(current, "queue");
            require(local->progress().hasWork() == !browsing,
                    "wrong session retention");
          };
          auto drop = [&](std::string name, bool folder) {
            FileJob job{FileOp::Upload, name, name, folder};
            job.selection.reset(zp_files_new(utf8(mac.root).c_str(), ZP_FILE_READ), zp_files_free);
            job.dropTicket = dropTicket;
            submit(std::move(job));
          };
          switch (step++) {
          case 0: {
            require(!r.status && r.progress.resumed > 0 &&
                        r.progress.bytes == size &&
                        (size != GiB || r.digest == expected),
                    "resume");
            auto seconds =
                std::chrono::duration<double>(now - connected).count();
            std::cout << "received=" << size
                      << " resumed=" << r.progress.resumed
                      << " seconds=" << seconds << " Mbps="
                      << (size - r.progress.resumed) * 8 / 1e6 / seconds
                      << " sha256=" << r.digest << "\n";
            pattern(mac.root / "sample.bin", size, true);
            submit({FileOp::RemoteList});
            break;
          }
          case 1:
            require(!r.status && r.entries.size() == 3, "remote list");
            submit({FileOp::Upload, "sheet", "sheet", true});
            break;
          case 2:
            require(!r.status && r.progress.files == 2, "send folder");
            submit({FileOp::Download, "sheet", "returned", true});
            break;
          case 3:
            require(!r.status && r.progress.files == 2 &&
                        fs::is_directory(mac.root / "returned" / "empty") &&
                        fs::file_size(mac.root / "returned" / "zero") == 0 &&
                        readFile(mac.root / "returned" /
                                 unicode.lexically_relative("sheet")) ==
                            "integration",
                    "receive folder");
            submit({FileOp::Download, "kept.txt", "copy.txt"});
            break;
          case 4:
            require(!r.status && readFile(mac.root / "copy.txt") == "original",
                    "original");
            original = r.digest;
            submit({FileOp::Upload, "edit.txt", "kept.txt"});
            break;
          case 5:
            require(!r.status && r.actual != "kept.txt", "collision");
            submit({FileOp::Upload, "edit.txt", "kept.txt", false, original});
            break;
          case 6:
            require(!r.status && !r.backup.empty() && !r.conflict, "backup");
            backup = r.backup;
            beforeEdit = original;
            edited = r.digest;
            require(
                !local->submit({FileOp::RestoreRemote, "other.txt", "kept.txt",
                                false, edited, original}) &&
                    !local->submit({FileOp::RestoreLocal, backup,
                                    "sheet/kept.txt", false, edited, original}),
                "restore path binding");
            submit({FileOp::Upload, "edit.txt", "kept.txt", false, original});
            break;
          case 7:
            require(!r.status && r.conflict && r.actual != "kept.txt",
                    "write conflict");
            submit({FileOp::Download, "missing", "unused"});
            break;
          case 8:
            require(r.status == ZP_FILE_MISSING, "missing");
            submit({FileOp::LocalList});
            break;
          case 9:
            require(!r.status && r.entries.size() >= 4, "local list");
            local->limit(1024);
            submit({FileOp::Upload, "sample.bin", "cancel.bin"});
            break;
          case 10:
            require(r.status == ZP_FILE_STOPPED, "cancel status");
            submit({FileOp::RemoteList});
            break;
          case 11:
            require(!r.status && std::ranges::none_of(r.entries,
                                                      [](const FileEntry &i) {
                                                        return i.path ==
                                                               "cancel.bin";
                                                      }),
                    "cancelled published");
            require(!local->submit({FileOp::Compare, "sheet", "../bad"}) &&
                        !local->submit(
                            {FileOp::RemoteFolder, "sheet", "..", true}) &&
                        !local->submit({FileOp::Upload, "sheet/zero", "dst",
                                        false, "", "invalid"}),
                    "invalid preview");
            submit({FileOp::Compare, "sheet", "sheet"});
            break;
          case 12: {
            require(!r.status && r.entries.size() == 4 && r.remote.size() == 4,
                    "manifest sizes");
            for (const auto &row : r.entries) {
              auto matching =
                  std::ranges::find(r.remote, row.path, &FileEntry::path);
              require(matching != r.remote.end() &&
                          row.directory == matching->directory &&
                          row.size == matching->size &&
                          row.digest == matching->digest &&
                          (row.directory ? row.digest.empty()
                                         : row.digest.size() == 64),
                      "manifest mismatch");
              if (row.path == "sheet/zero")
                original = row.digest;
            }
            std::ofstream(mac.root / "sheet" / "zero")
                << "edited after preview";
            submit({FileOp::Upload, "sheet/zero", "stale.bin", false, "",
                    original});
            break;
          }
          case 13:
            require(r.status == ZP_FILE_CHANGED,
                    "changed upload after preview");
            submit({FileOp::Download, "kept.txt", "stale.bin", false, "",
                    original});
            break;
          case 14:
            require(r.status == ZP_FILE_CHANGED &&
                        !fs::exists(mac.root / "stale.bin"),
                    "unexpected sender");
            submit({FileOp::RemoteFolder, "stage", "stage/empty", true});
            break;
          case 15:
            require(!r.status, "empty remote folder");
            submit({FileOp::LocalFolder, "stage", "stage/empty", true});
            break;
          case 16:
            require(!r.status && fs::is_directory(mac.root / "stage" / "empty"),
                    "empty local folder");
            submit({FileOp::Compare, "stage", "stage"});
            break;
          case 17:
            require(!r.status && r.entries.size() == 1 &&
                        r.remote.size() == 1 && r.remote.front().directory &&
                        r.remote.front().path == "stage/empty",
                    "empty directories");
            submit({FileOp::RemoteList});
            break;
          case 18:
            require(!r.status && std::ranges::none_of(r.entries,
                                                      [](const auto &i) {
                                                        return i.path ==
                                                               "stale.bin";
                                                      }),
                    "stale upload published");
            submit({FileOp::RestoreRemote, backup, "kept.txt", false, edited,
                    edited});
            break;
          case 19:
            require(r.status == ZP_FILE_CHANGED, "backup digest mismatch");
            submit({FileOp::RestoreRemote, backup, "kept.txt", false, edited,
                    beforeEdit});
            break;
          case 20:
            require(!r.status && !r.conflict && !r.backup.empty() &&
                        r.digest == beforeEdit,
                    "remote restore");
            submit({FileOp::Download, "kept.txt", "restored.txt"});
            break;
          case 21:
            require(!r.status &&
                        readFile(mac.root / "restored.txt") == "original",
                    "verify restored");
            submit({FileOp::RestoreRemote, backup, "kept.txt", false, edited,
                    beforeEdit});
            break;
          case 22:
            require(!r.status && r.conflict && r.actual != "kept.txt",
                    "stale restore must not overwrite");
            std::cout << "sync-preview=verified edited-after-preview=blocked "
                         "folder-pair=verified restore=verified "
                         "stale-restore=preserved\n";
            require(!local->submit({FileOp::Recycle, "kept.txt"}) &&
                        !local->submit(
                            {FileOp::PreviewRecycle, "kept.txt", "other.txt"}),
                    "reject missing ticket or user target");
            submit({FileOp::PreviewRecycle, "kept.txt"});
            break;
          case 23: {
            require(!r.status && r.digest == beforeEdit &&
                        r.job.recycleKey.size() == 64 && r.progress.total == 8,
                    "recycle preview");
            recycleJob = r.job;
            recycleJob.op = FileOp::Recycle;
            auto stale = recycleJob;
            stale.source = "sample.bin";
            submit(stale);
            break;
          }
          case 24:
            require(r.status == ZP_FILE_CHANGED, "receipt for other file");
            submit(recycleJob);
            break;
          case 25:
            require(!r.status && r.actual == "kept.txt", "store approved file");
            submit(recycleJob);
            break;
          case 26:
            require(r.status == ZP_FILE_CHANGED, "replay store");
            submit({FileOp::RemoteList});
            break;
          case 27:
            require(!r.status &&
                        std::ranges::none_of(r.entries,
                                             [](const auto &i) {
                                               return i.path == "kept.txt" ||
                                                      i.path.starts_with(
                                                          ".zephpane-bin-");
                                             }),
                    "recovery exposed");
            recycleJob.op = FileOp::UndoRecycle;
            submit(recycleJob);
            break;
          case 28:
            require(!r.status && r.actual == "kept.txt",
                    "recover approved file");
            submit(recycleJob);
            break;
          case 29:
            require(r.status == ZP_FILE_CHANGED, "replay recovery");
            submit({FileOp::Download, "kept.txt", "recovered.txt"});
            break;
          case 30: {
            require(!r.status &&
                        readFile(mac.root / "recovered.txt") == "original",
                    "wrong recovered contents");
            std::cout << "recycle=verified undo=verified unauthorized=blocked "
                         "replay=blocked\n";
            FileJob folder{FileOp::RemoteFolder, "stage/New", "stage/New",
                           true};
            folder.newFolder = true;
            submit(folder);
            break;
          }
          case 31:
            require(!r.status && r.actual == "stage/New", "new folder");
            r.job.source = r.job.target = "stage/new";
            submit(r.job);
            break;
          case 32:
            require(r.status == ZP_FILE_BUSY, "conflicting folder");
            r.job.source = r.job.target = "missing/child";
            submit(r.job);
            break;
          case 33:
            require(r.status == ZP_FILE_MISSING, "stale parent");
            std::cout
                << "mkdir=verified duplicate=blocked missing-parent=blocked\n";
            submit({FileOp::Download, "in-use.txt", "unavailable.txt"});
            break;
          case 34:
            require(r.status == ZP_FILE_BUSY &&
                        !fs::exists(mac.root / "unavailable.txt"),
                    "locked download");
            submit({FileOp::Upload, "edit.txt", "in-use.txt", false, original});
            break;
          case 35:
            require(!r.status && r.conflict && !r.actual.empty() &&
                        r.actual != "in-use.txt" && r.backup.empty(),
                    "locked writeback");
            submit({FileOp::Download, r.actual, "separate.txt"});
            break;
          case 36:
            require(!r.status &&
                        readFile(mac.root / "separate.txt") == "update",
                    "wrong separate copy");
            std::cout << "in-use-read=blocked writeback=separate verified=1\n";
            submit({FileOp::RemoteList, "@home"});
            break;
          case 37:
            require(!r.status && r.entries.size() == 1 &&
                        r.entries.front().path == "@home/Documents",
                    "profile listing");
            submit({FileOp::Download, "@home/Documents/manual.txt", "manual.txt"});
            break;
          case 38:
            require(!r.status && readFile(mac.root / "manual.txt") == "manual",
                    "profile download");
            submit({FileOp::Upload, "manual.txt", "@disk-Q/manual.txt"});
            break;
          case 39:
            require(!r.status && r.actual == "@disk-Q/manual.txt", "volume upload");
            submit({FileOp::Download, r.actual, "roundtrip.txt"});
            break;
          case 40:
            require(!r.status && readFile(mac.root / "roundtrip.txt") == "manual",
                    "volume download");
            submit({FileOp::RemoteList, "@disk-Q/Windows"});
            break;
          case 41:
            require(r.status == ZP_FILE_DENIED, "system directory isolation");
            std::cout << "locations=profile,disk transfer=bidirectional protected=blocked\n";
            drop("manual.txt", false);
            break;
          case 42:
            require(!r.status && r.progress.files == 1, "window drop file");
            drop("sheet", true);
            break;
          case 43:
            require(!r.status && r.progress.files == 2, "window drop folder");
            closing = true;
            break;
          default:
            throw std::runtime_error("step");
          }
        }
        if (step == 10 && status.id == current && status.bytes > 0)
          local->cancel(current);
        if (closing) {
          local->revoke();
          require(viewer->finish(finish) && !viewer->send(ping), "finish");
        }
      }
      if (ack) {
        require(!times.empty() && frames > 0, "concurrent data");
        std::sort(times.begin(), times.end());
        std::cout << "pass=" << pass << " frames=" << frames
                  << " pings=" << times.size()
                  << " control_p50=" << times[times.size() / 2]
                  << " p95=" << times[times.size() * 95 / 100]
                  << " p99=" << times[times.size() * 99 / 100] << "\n";
        return;
      }
      std::this_thread::sleep_for(3ms);
    }
    throw std::runtime_error("fixture timeout");
  }
};
} // namespace
int exchangeFixture(std::string address, const std::string &role,
                    bool large) try {
  std::cout << std::unitbuf;
  Fixture fixture(role, large);
  fixture.round(address, 0);
  auto colon = address.rfind(':');
  require(colon != address.npos, "address");
  address = address.substr(0, colon + 1) +
            std::to_string(1 + std::stoi(address.substr(colon + 1)));
  std::this_thread::sleep_for(role == "host" ? 750ms : 100ms);
  fixture.round(address, 1);
  std::cout << "files ok\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << "\n";
  return 1;
}
