// Two independent devices, platform image formats and a real WebRTC
// clipboard channel. Native adapters are an opt-in, isolated target.
#include "clipboard.h"
#include "peer.h"
#ifdef _WIN32
#include "win-clipboard.h"
#else
#include "ClipboardImage.h"
#endif
#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <thread>
#ifdef ZP_PRIVATE_IMAGE_TEST
#include "private-image-board.h"
#include <cstring>
#include <exception>
#endif

namespace {
using namespace zeph;
using namespace std::chrono_literals;
void require(bool value, const char *message) {
  if (!value)
    throw std::runtime_error(message);
}
struct Size {
  unsigned width, height;
  bool alpha;
};
constexpr std::array sizes{Size{120, 60, false},    Size{319, 197, false},
                           Size{1200, 600, false},  Size{241, 137, true},
                           Size{1920, 1080, false}, Size{4096, 2160, true}};

Clip sample(unsigned turn) {
  Clip c;
  auto [w, h, alpha] = sizes.at(turn / 2);
  c.width = w;
  c.height = h;
  c.bgra.resize(size_t(w) * h * 4);
  for (unsigned y = 0; y < h; ++y)
    for (unsigned x = 0; x < w; ++x) {
      auto *p = c.bgra.data() + (y * w + x) * 4;
      p[0] = uint8_t(3 * x + y * 13 + turn);
      p[1] = uint8_t(x + 5 * y + 41 * turn);
      p[2] = uint8_t(11 * x + y + 89 * turn);
      p[3] = alpha ? uint8_t(x + 37 * y) : 255;
    }
  return c;
}

// PNG decoding can round when converting to and from premultiplied RGBA.
// Compare coverage and the visible contribution of every channel, allowing
// one level only for translucent pixels. Opaque RGB must match exactly.
void verify(const Clip &actual, const Clip &expected, bool flattened = false) {
  require(actual.valid() && actual.width == expected.width &&
              actual.height == expected.height &&
              actual.bgra.size() == expected.bgra.size(),
          "image dimensions");
  for (size_t i = 0; i < actual.bgra.size(); i += 4) {
    const int alpha = expected.bgra[i + 3];
    require(actual.bgra[i + 3] == (flattened ? 255 : alpha), "image alpha");
    for (int k = 0; k < 3; ++k) {
      const int a = (actual.bgra[i + k] * actual.bgra[i + 3] + 127) / 255;
      const int b = (expected.bgra[i + k] * alpha + 127) / 255 +
                    (flattened ? 255 - alpha : 0);
      require(std::abs(a - b) <= (alpha && alpha < 255 ? 1 : 0),
              "pixel order or color");
    }
  }
}

#ifndef ZP_PRIVATE_IMAGE_TEST
#ifdef _WIN32
constexpr auto format = "DIBV5+DIB24";
Clip roundTrip(const Clip &c) {
  auto modern = readClipboardImage(dibClipboardImage(c));
  auto legacy = readClipboardImage(legacyClipboardImage(c));
  require(modern && modern->bgra == c.bgra && legacy, "DIB formats");
  verify(*legacy, c, true);
  return std::move(*modern);
}
#else
constexpr auto format = "PNG";
Clip roundTrip(const Clip &c) {
  @autoreleasepool {
    auto image = macImage::pixels(macImage::png(c));
    require(bool(image), "PNG format");
    verify(*image, c);
    return std::move(*image);
  }
}
#endif

struct Board final : ClipboardDevice {
  Clip item;
  uint64_t revision = 1;
  unsigned writes = 0, reads = 0;
  uint64_t sequence() const override { return revision; }
  void copy(unsigned turn) {
    item = roundTrip(sample(turn));
    ++revision;
  }
  std::optional<Clip> read(uint32_t rights, bool rich) override {
    require(rights == ClipImage && !rich && item.valid(),
            "ambient read or access");
    ++reads;
    return item;
  }
  bool write(const Clip &clip, uint64_t expected) override {
    require(expected == revision, "stale copy");
    item = roundTrip(clip);
    ++writes;
    ++revision;
    return true;
  }
  std::optional<Clip> readDelivery() override { return item; }
};
#else
#ifdef _WIN32
constexpr auto format = "private-DIBV5+DIB24";
constexpr bool flattenedFallback = true;
#else
constexpr auto format = "private-PNG+TIFF+NSTextView";
constexpr bool flattenedFallback = false;
#endif
struct Board final : ClipboardDevice, PrivateDevice {
  Clip item;
  unsigned writes = 0, reads = 0;
  ImageReady prepareImage(std::shared_ptr<const Clip> clip) override {
    return device->prepareImage(std::move(clip));
  }
  uint64_t sequence() const override {
    check();
    return device->sequence();
  }
  void copy(unsigned turn) {
    auto value = sample(turn);
    const auto prior = sequence();
    copyImage(value, turn);
    const auto now = sequence();
    require(now && now != prior, "unchanged native copy");
    require(!device->write(value, prior) && sequence() == now,
            "stale overwrite");
  }
  std::optional<Clip> read(uint32_t rights, bool rich) override {
    check();
    require(rights == ClipImage && !rich, "ambient read or access");
    auto value = device->read(rights, rich);
    require(value && value->valid() && value->right() == ClipImage,
            "native image read");
    ++reads;
    return value;
  }
  bool write(const Clip &value, uint64_t expected) override {
    require(sequence() == expected && device->write(value, expected) &&
                sequence() != expected,
            "native image write");
    item = pasted(false);
    verify(item, value);
    verify(pasted(true), value, flattenedFallback);
    check();
    require(!device->read(ClipImage, false), "native image echo");
    ++writes;
    return true;
  }
  std::optional<Clip> readDelivery() override {
    check();
    return device->readDelivery();
  }
};
int checkDevice() {
  Board board;
  const auto initial = board.sequence();
  require(initial && board.write(sample(1), initial) &&
              !board.device->write(sample(0), initial),
          "initial clipboard delivery");
  for (unsigned turn = 0; turn < 2 * sizes.size(); ++turn) {
    board.copy(turn);
    const auto seq = board.sequence();
    auto image = board.read(ClipImage, false);
    require(image && board.sequence() == seq, "copy changed on read");
    verify(*image, sample(turn));
    require(board.write(*image, seq), "isolated write");
    std::cout << "checked=" << turn << " format=" << format << std::endl;
  }
  return 0;
}
#endif

struct Side {
  bool host, goesFirst;
  Peer peer;
  Board board;
  std::unique_ptr<ClipboardSync> channel;
  unsigned turn = 0, count;
  bool ready = false, finished = false, sentEnd = false, sawEnd = false;
  Side(bool host, const std::string &address, unsigned pairs, bool reverse)
      : host(host), goesFirst(host != reverse), peer(host, address),
        count(pairs * 2) {}
  void signal(const char *message) { require(peer.send(message), "control"); }
  void poll() {
    for (auto &e : peer.poll()) {
      if (e.kind == Event::Fault && !finished)
        throw std::runtime_error(e.text);
      if (e.kind == Event::Route)
        std::cout << "ice=" << e.text.substr(0, e.text.find(' ')) << std::endl;
      if (e.kind == Event::Open) {
        channel = std::make_unique<ClipboardSync>(peer.port(Stream::Clipboard),
                                                  host, ClipImage, ClipboardProtocol::Images);
        if (host)
          signal("{\"open\":1}");
      }
      if (e.kind != Event::Control)
        continue;
      if (!host && e.text == "{\"open\":1}")
        require(channel && channel->configure(BothWays, ClipImage),
                "configure");
      else if (host && e.text == "{\"ready\":1}")
        ready = true;
      else if (!goesFirst && e.text == "{\"done\":1}") {
        require(turn == count && !sawEnd, "receiver completion");
        sawEnd = true;
      } else if (goesFirst && sentEnd && e.text == "{\"ack\":1}")
        finish();
      else
        throw std::runtime_error("unexpected control");
    }
    if (!channel || finished)
      return;
    require(channel->poll(board), "clipboard stream");
    const auto s = channel->status();
    if (!s.ready)
      return;
    if (s.skipped)
      std::cerr << "skip turn=" << turn << " sent=" << s.sent
                << " received=" << s.received << " written=" << s.written
                << " reads=" << board.reads << '\n';
    require(s.mode == BothWays && s.rights == ClipImage && !s.skipped,
            "permissions");
    if (!host && !ready) {
      signal("{\"ready\":1}");
      ready = true;
    }
    if (!ready)
      return;
    if (turn == count) {
      // The final receipt and the control message use different ordered
      // channels. Drain receipts before asserting counts on either side.
      if (s.sent == count / 2) {
        if (goesFirst && !sentEnd) {
          sentEnd = true;
          require(peer.finish("{\"done\":1}"), "final delivery");
        } else if (sawEnd) {
          finish();
          require(peer.finish("{\"ack\":1}"), "final acknowledgement");
        }
      }
      return;
    }
    if (goesFirst == (turn % 2 == 0)) {
      board.copy(turn++);
      return;
    }
    if (board.writes == turn / 2)
      return;
    require(board.writes == turn / 2 + 1 && s.written == board.writes &&
                s.delivery == ClipboardDelivery::Written,
            "missing or duplicate delivery");
    auto expected = sample(turn);
    verify(board.item, expected);
    if (!host) {
      auto drag = channel->dragDelivery(board);
      require(bool(drag), "no drag delivery");
      verify(*drag, expected);
    }
    std::cout << "received=" << turn << " format=" << format
              << " size=" << expected.width << 'x' << expected.height
              << " alpha=" << sizes[turn / 2].alpha
              << " bytes=" << expected.bgra.size() << std::endl;
    ++turn;
  }
  void finish() {
    auto s = channel->status();
    require(turn == count && s.written == count / 2 && s.sent == count / 2 &&
                s.received == count / 2 && !s.skipped &&
                board.reads == count / 2 && board.writes == count / 2,
            "image counts");
    channel->revoke();
    require(!channel->hasDelivery(board) && !channel->poll(board), "revoke");
    finished = true;
    std::cout << "ok role=" << (host ? "host" : "viewer")
              << " format=" << format << " sent=" << s.sent
              << " received=" << s.received << " written=" << s.written
              << " skipped=" << s.skipped << std::endl;
  }
};
} // namespace

static int run(int argc, char **argv) {
  if (argc != 3 && argc != 4)
    return 2;
  const std::string role = argv[2];
  const bool reverse = argc == 4 && std::string(argv[3]) == "--large-reverse";
  if ((role != "both" && role != "viewer" && role != "host") ||
      (argc == 4 && !reverse && std::string(argv[3]) != "--large"))
    return 2;
  const auto pairs = argc == 4 ? unsigned(sizes.size()) : 4u;
  std::unique_ptr<Side> host, viewer;
  if (role != "viewer")
    host = std::make_unique<Side>(true, argv[1], pairs, reverse);
  if (role != "host")
    viewer = std::make_unique<Side>(false, argv[1], pairs, reverse);
  const auto deadline =
      std::chrono::steady_clock::now() + (argc == 4 ? 180s : 60s);
  while (std::chrono::steady_clock::now() < deadline) {
    for (auto *side : {host.get(), viewer.get()})
      if (side && !side->finished)
        side->poll();
    if ((!host || host->finished) && (!viewer || viewer->finished))
      return 0;
    std::this_thread::sleep_for(2ms);
  }
  std::cerr << "clipboard timeout host=" << (host ? host->turn : 99)
            << " viewer=" << (viewer ? viewer->turn : 99) << '\n';
  return 1;
}

int main(int argc, char **argv) try {
#ifdef ZP_PRIVATE_IMAGE_TEST
  if (argc == 2 && std::string(argv[1]) == "--check")
    return withPrivateBoard(checkDevice);
#ifdef _WIN32
  constexpr auto role = "host";
#else
  constexpr auto role = "viewer";
#endif
  if ((argc != 3 && argc != 4) || std::string(argv[2]) != role ||
      (argc == 4 && std::string(argv[3]) != "--large" &&
       std::string(argv[3]) != "--large-reverse"))
    return 2;
  return withPrivateBoard([&] { return run(argc, argv); });
#else
  return run(argc, argv);
#endif
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
