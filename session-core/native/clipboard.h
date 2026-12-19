#pragma once
#include "policy.h"
#include "port.h"
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace zeph {
constexpr uint32_t clipboardRights = ClipText | ClipImage | ClipFile;
constexpr size_t maxTextBytes = 1024 * 1024;
constexpr size_t maxImagePixels = 4096 * 2160;
struct Clip {
  std::string text, html, rtf;
  uint32_t width{}, height{};
  Bytes bgra;
  // Wire names are grant-relative, including any negotiated volume aliases.
  // Only the local device adapter deals in native filesystem paths.
  std::vector<std::string> files;
  uint32_t right() const;
  bool valid() const;
};
enum ClipboardMode : unsigned {
  ClipboardOff = 0,
  ToHost = 1,
  ToViewer = 2,
  BothWays = 3
};
enum class ClipboardDelivery { None, Waiting, Written, Replaced, Failed };
struct ClipboardStatus {
  uint32_t epoch{}, rights{}, mode{};
  bool rich{}, ready{};
  uint64_t sent{}, received{}, skipped{};
  uint64_t written{};
  ClipboardDelivery delivery{};
  bool operator==(const ClipboardStatus &) const = default;
};
class ClipboardLink {
  struct Impl;
  std::unique_ptr<Impl> p;

public:
  ClipboardLink(DataPort &, bool host, uint32_t rights);
  ~ClipboardLink();
  void revoke();
  bool configure(unsigned direction, uint32_t formats, bool rich = false);
  bool publish(Clip clip);
  bool poll();
  bool sends() const;
  bool receives() const;
  ClipboardStatus status() const;
  uint32_t incomingId() const;
  std::optional<Clip> take();
  void skip();
};

class ClipboardDevice {
public:
  virtual ~ClipboardDevice() = default;
  virtual uint64_t sequence() const = 0;
  virtual std::optional<Clip> read(uint32_t rights, bool rich) = 0;
  // Check the expected revision immediately before committing. Only a
  // failed open before any mutation may be retried.
  virtual bool write(const Clip &clip, uint64_t expected) = 0;
  virtual bool busy() const { return false; }
  // Already staged local paths only. Never interpret a peer-supplied name as
  // an absolute path or write native file URLs via write(Clip).
  virtual bool writePaths(const std::vector<std::string> &, uint64_t) {
    return false;
  }
  // Only for an intentional drag of our last delivered text/image on the
  // receiving machine. Never substitute the general clipboard reader.
  virtual std::optional<Clip> readDelivery() { return {}; }
};
class ClipboardSync {
  using Clock = std::chrono::steady_clock;
  struct Attempt {
    Clock::time_point until{}, next{};
    bool waiting() const { return until != Clock::time_point{}; }
    bool expired(Clock::time_point now) const {
      return waiting() && now >= until;
    }
    void retry(Clock::time_point now) {
      if (!waiting())
        until = now + std::chrono::milliseconds(250);
      next = now + std::chrono::milliseconds(16);
    }
  } reading, writing;
  std::optional<Clip> incoming;
  uint32_t currentTransfer{};
  uint64_t originalRevision{};
  ClipboardDelivery delivery{};
  uint64_t written{};
  void clearPending();
  uint64_t seen{}, delivered{};
  uint32_t epoch{};
  bool host;
  ClipboardLink channel;
  std::vector<std::string> offered;
  bool remote = false;
  // Some clipboard bridges strip origin markers and write the same item
  // straight back. Never keep a copy of user data to detect these echoes.
  struct Stamp {
    uint32_t kind{}, width{}, height{};
    size_t length{}, content{}, html{}, rtf{};
    std::chrono::steady_clock::time_point until{};
    static Stamp of(const Clip &clip, bool rich);
    bool matches(const Stamp &next) const;
  } recent;

public:
  ClipboardSync(DataPort &port, bool isHost, uint32_t rights)
      : host(isHost), channel(port, isHost, rights) {}
  bool poll(ClipboardDevice &device, Clock::time_point now = Clock::now());
  bool submitDrop(ClipboardDevice &device, Clip clip, uint32_t expectedEpoch);
  bool hasDelivery(const ClipboardDevice &device) const;
  std::optional<Clip> dragDelivery(ClipboardDevice &device);
  bool configure(unsigned mode, uint32_t formats, bool rich = false);
  ClipboardStatus status() const {
    auto result = channel.status();
    result.written = written;
    result.delivery = delivery;
    return result;
  }
  void revoke() {
    clearPending();
    offered.clear();
    delivered = 0;
    recent = {};
    channel.revoke();
  }
  const std::vector<std::string> &files() const { return offered; }
  bool fromHost() const { return remote; }
  void clearFiles() { offered.clear(); }
};
// Normalize rich clipboard fragments. Do not import active objects,
// attachments, source addresses, links or resource references.
bool portableHtml(const std::string &fragment);
bool portableRtf(const std::string &fragment);
std::string windowsHtml(const std::string &fragment);
std::string htmlFragment(std::string_view windows);
} // namespace zeph
