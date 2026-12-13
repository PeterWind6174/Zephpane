#include "clipboard.h"
#include "peer.h"
#include <chrono>
#include <deque>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace zeph;
using namespace std::chrono_literals;

namespace {
void check(bool value, const char *where) {
  if (!value)
    throw std::runtime_error(where);
}
struct MemoryClipboard final : ClipboardDevice {
  uint64_t revision = 1;
  unsigned reads = 0, writes = 0;
  bool sensitive = false;
  Clip item{"before"};
  void copy(Clip c, bool hidden = false) {
    sensitive = hidden;
    item = std::move(c);
    ++revision;
  }
  uint64_t sequence() const override { return revision; }
  std::optional<Clip> read(uint32_t, bool) override {
    if (sensitive)
      return {};
    ++reads;
    return item;
  }
  std::optional<Clip> readDelivery() override {
    if (!sensitive && writes)
      return item;
    return {};
  }
  bool write(const Clip &c) override {
    ++writes;
    copy(c);
    return true;
  }
};
Clip sample() {
  return {"Zephpane\n\xe6\xb5\x8b\xe8\xaf\x95 \xf0\x9f\x8c\x88",
          "<b>Test</b><br>line", "{\\rtf1\\ansi\\b Test\\b0 2}"};
}
Clip picture() {
  Clip image;
  image.width = 1024;
  image.height = 640;
  image.bgra.resize(1024 * 640 * 4);
  for (size_t i = 0; i < image.bgra.size(); i++)
    image.bgra[i] = uint8_t(i * 31 + unsigned(i / 512));
  return image;
}
// Some remote-desktop tools re-publish the current clipboard without the
// origin marker. Exercise both OS revision counters, including the case
// where only the sender notices the third-party re-publication.
void clipboardEchoCheck() {
  struct Wire : DataPort {
    Wire *other{};
    std::deque<Bytes> inbox;
    bool begin() override { return true; }
    void end() override { inbox.clear(); }
    bool online() const override { return true; }
    Delivery send(std::span<const uint8_t> data) override {
      other->inbox.emplace_back(data.begin(), data.end());
      return Delivery::Queued;
    }
    Bytes take(std::chrono::milliseconds) override {
      if (inbox.empty())
        return {};
      auto value = std::move(inbox.front());
      inbox.pop_front();
      return value;
    }
  } a, b;
  a.other = &b;
  b.other = &a;
  ClipboardSync mac(a, false, clipboardRights | fileRights);
  ClipboardSync win(b, true, clipboardRights | fileRights);
  MemoryClipboard m, w;
  auto pump = [&] {
    for (int i = 0; i < 8; ++i)
      check(mac.poll(m) && win.poll(w), "echo wire");
  };
  check(mac.configure(ToHost, ClipText), "echo mode");
  pump();
  m.copy(sample());
  pump();
  check(w.writes == 1 && mac.status().sent == 1, "first copy");
  for (int i = 0; i < 30; i++) {
    m.copy(Clip{sample().text});
    pump();
  }
  check(mac.status().sent == 1 && w.writes == 1, "repeated same text was sent");
  m.copy(Clip{"new"});
  pump();
  m.copy(sample());
  pump();
  check(mac.status().sent == 3 && w.writes == 3,
        "deliberate change and return");
  check(mac.configure(BothWays, ClipText | ClipImage, true), "echo both");
  pump();
  m.copy(sample());
  pump();
  check(w.writes == 4 && !w.item.rtf.empty(), "new negotiation");
  w.copy(Clip{sample().text});
  pump();
  check(!m.writes && !win.status().sent, "plain reflection of rich text");
  auto change = sample();
  change.html = "<u>new formatting</u>";
  w.copy(change);
  pump();
  check(m.writes == 1 && m.item.html == change.html, "new formatting");
  Clip image;
  image.width = 1;
  image.height = 1;
  image.bgra = {3, 7, 41, 255};
  w.copy(image);
  pump();
  m.copy(image);
  pump();
  check(m.writes == 2 && w.writes == 4 && !mac.hasDelivery(m),
        "image reflection");
  image.bgra[0]++;
  m.copy(image);
  pump();
  check(w.writes == 5 && w.item.bgra == image.bgra, "new pixel");
  check(mac.submitDrop(m, image, mac.status().epoch), "explicit repeat");
  pump();
  check(w.writes == 6, "explicit drop must deliver");
}
struct Side {
  bool host;
  Peer peer;
  MemoryClipboard board;
  std::unique_ptr<ClipboardSync> clipboard;
  unsigned stage = 0;
  bool finished = false, requested = false;
  Side(bool host, const std::string &address)
      : host(host), peer(host, address) {}
  void signal(const char *msg) { check(peer.send(msg), "control channel"); }
  void poll() {
    for (auto &e : peer.poll()) {
      if (e.kind == Event::Fault) {
        if (!finished)
          throw std::runtime_error(e.text);
      }
      if (e.kind == Event::Route)
        std::cout << "ice=" << e.text.substr(0, e.text.find(' ')) << std::endl;
      if (e.kind == Event::Open) {
        clipboard = std::make_unique<ClipboardSync>(
            peer.port(Stream::Clipboard), host, clipboardRights | fileRights);
        check(!clipboard->configure(BothWays, Input), "invalid rights");
        if (host)
          signal("{\"ready\":1}");
      }
      if (e.kind == Event::Control) {
        if (!host && e.text == "{\"ready\":1}") {
          check(stage == 0 &&
                    clipboard->configure(BothWays, clipboardRights, true),
                "negotiate");
          stage = 1;
        } else if (host && e.text == "{\"list\":1}") {
          check(stage == 1, "list request");
          Clip offer;
          offer.files = {"folder/item.txt", "folder/sub"};
          board.copy(offer);
          stage = 2;
        } else if (!host && e.text == "{\"one\":1}") {
          check(stage == 4 && board.writes == 1, "unidirectional");
          requested = true;
        } else if (!host && e.text == "{\"drop\":1}") {
          check(stage == 5 && board.writes == 1, "one-way drop");
          const auto n = board.revision;
          check(!clipboard->submitDrop(board, Clip{"old"}, 1) &&
                    !clipboard->submitDrop(board, picture(), 2) &&
                    clipboard->submitDrop(board, Clip{"explicit drop"}, 2) &&
                    board.revision == n && board.item.text == sample().text,
                "explicit drop");
          stage = 8;
        } else if (!host && e.text == "{\"stop\":1}") {
          check(stage == 8 && board.writes == 1, "no echo");
          check(clipboard->configure(ClipboardOff, 0), "off");
          stage = 6;
        } else if (host && e.text == "{\"end\":1}") {
          check(stage == 4 && board.writes == 3, "host writes");
          clipboard->revoke();
          check(!clipboard->configure(BothWays, ClipText) &&
                    !clipboard->poll(board),
                "revoked");
          finished = true;
          signal("{\"ok\":1}");
          return;
        } else if (!host && e.text == "{\"ok\":1}") {
          check(stage == 7, "viewer writes");
          finished = true;
          return;
        } else
          throw std::runtime_error("unknown control");
      }
    }
    if (!clipboard || finished)
      return;
    check(clipboard->poll(board), "link");
    auto s = clipboard->status();
    if (!s.ready)
      return;
    if (host) {
      if (stage == 0 && board.writes) {
        auto expected = sample();
        check(board.writes == 1 && board.item.text == expected.text &&
                  board.item.html == expected.html &&
                  board.item.rtf == expected.rtf,
              "rich");
        board.copy(picture());
        stage = 1;
      } else if (stage == 2 && s.epoch == 2) {
        check(s.mode == ToHost && s.received == 1 && s.sent == 2, "echo");
        auto n = board.reads;
        board.copy(Clip{"private"});
        check(clipboard->poll(board) && board.reads == n, "host direction");
        signal("{\"one\":1}");
        stage = 3;
      } else if (stage == 3 && board.writes == 2) {
        check(board.item.html.empty() && board.item.rtf.empty() &&
                  board.item.text == sample().text,
              "plain");
        signal("{\"drop\":1}");
        stage = 8;
      } else if (stage == 8 && board.writes == 3) {
        check(board.item.text == "explicit drop" &&
                  !clipboard->submitDrop(board, Clip{"not viewer"}, 2),
              "delivered drop");
        signal("{\"stop\":1}");
        stage = 4;
      }
    } else {
      if (stage == 1) {
        check(board.reads == 0 && s.received == 0, "ambient");
        board.copy(Clip{"sensitive"}, true);
        check(clipboard->poll(board) && board.reads == 0 &&
                  clipboard->status().skipped == 1,
              "sensitive");
        board.copy(sample());
        stage = 2;
      } else if (stage == 2 && board.writes) {
        check(board.item.bgra == picture().bgra && board.item.width == 1024 &&
                  s.sent == 1,
              "image");
        const auto last = clipboard->dragDelivery(board);
        check(last && last->bgra == board.item.bgra && board.writes == 1,
              "received drag offer");
        signal("{\"list\":1}");
        stage = 3;
      } else if (stage == 3 && !clipboard->files().empty()) {
        check(!clipboard->hasDelivery(board) &&
                  !clipboard->dragDelivery(board) &&
                  clipboard->files().size() == 2 && clipboard->fromHost() &&
                  board.writes == 1,
              "offer");
        check(clipboard->configure(ToHost, ClipText) &&
                  clipboard->files().empty(),
              "direction");
        stage = 4;
      } else if (stage == 4 && requested && s.epoch == 2 && s.mode == ToHost) {
        // The control message and the clipboard acceptance use separate
        // SCTP streams. A copy before acceptance is intentionally ignored.
        board.copy(sample());
        stage = 5;
      } else if (stage == 6 && s.epoch == 3) {
        auto n = board.reads;
        board.copy(Clip{"off"});
        check(clipboard->poll(board) && board.reads == n && s.mode == 0 &&
                  !clipboard->submitDrop(board, Clip{"off"}, 3),
              "disabled");
        signal("{\"end\":1}");
        stage = 7;
      }
    }
  }
};
} // namespace
int clipboardFixture(std::string address, const std::string &role) try {
  clipboardEchoCheck();
  check(sample().valid() &&
            htmlFragment(windowsHtml(sample().html)) == sample().html,
        "CF_HTML");
  check(!portableHtml("<b onload=x>") && !portableHtml("<img>") &&
            !portableRtf("{\\rtf1\\object x}"),
        "unsafe formats");
  check(htmlFragment("StartFragment:1\nEndFragment:999").empty(), "offset");
  check(!Clip{"\xc0\x80"}.valid() && !Clip{std::string("a\0b", 3)}.valid(),
        "utf8");
  auto bad = picture();
  bad.width = 1;
  check(!bad.valid(), "image extent");
  bad = {};
  bad.files = {"../bad"};
  check(!bad.valid(), "unsafe file");
  std::unique_ptr<Side> host, viewer;
  if (role != "viewer")
    host = std::make_unique<Side>(true, address);
  if (role != "host")
    viewer = std::make_unique<Side>(false, address);
  auto until = std::chrono::steady_clock::now() + 40s;
  while (std::chrono::steady_clock::now() < until) {
    for (auto *s : {host.get(), viewer.get()})
      if (s)
        s->poll();
    if ((!viewer || viewer->finished) && (!host || host->finished)) {
      if (!viewer)
        std::this_thread::sleep_for(250ms);
      std::cout << "clipboard ok: memory-only, no ambient read, rich, image, "
                   "file offers, explicit drop, drag-out, direction, off and "
                   "revocation\n";
      return 0;
    }
    std::this_thread::sleep_for(3ms);
  }
  std::cerr << "timeout " << (viewer ? viewer->stage : 99) << " "
            << (host ? host->stage : 99) << "\n";
  return 1;
} catch (const std::exception &e) {
  std::cerr << e.what() << "\n";
  return 1;
}
