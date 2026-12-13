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
  // Only names inside Exchange. The transfer center requests file contents
  // after Paste, never because a file was copied.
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
struct ClipboardStatus {
  uint32_t epoch{}, rights{}, mode{};
  bool rich{}, ready{};
  uint64_t sent{}, received{}, skipped{};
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
  std::optional<Clip> take();
  void skip();
};

class ClipboardDevice {
public:
  virtual ~ClipboardDevice() = default;
  virtual uint64_t sequence() const = 0;
  virtual std::optional<Clip> read(uint32_t rights, bool rich) = 0;
  virtual bool write(const Clip &clip) = 0;
  // Only for an intentional drag of our last delivered text/image on the
  // receiving machine. Never substitute the general clipboard reader.
  virtual std::optional<Clip> readDelivery() { return {}; }
};
class ClipboardSync {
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
  bool poll(ClipboardDevice &device);
  bool submitDrop(ClipboardDevice &device, Clip clip, uint32_t expectedEpoch);
  bool hasDelivery(const ClipboardDevice &device) const;
  std::optional<Clip> dragDelivery(ClipboardDevice &device);
  bool configure(unsigned mode, uint32_t formats, bool rich = false);
  ClipboardStatus status() const { return channel.status(); }
  void revoke() {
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
