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
  bool occupied{}, replacedDuringWrite{}, failed{}, preparing{};
  ImageReady prepareImage(std::shared_ptr<const Clip>) override {
    return preparing ? ImageReady([this] { return !preparing; }) : ImageReady{};
  }
  unsigned attempts{};
  bool busy() const override { return occupied; }
  Clip item{"before"};
  void copy(Clip c, bool hidden = false) {
    sensitive = hidden;
    item = std::move(c);
    ++revision;
  }
  uint64_t sequence() const override { return revision; }
  std::optional<Clip> read(uint32_t, bool) override {
    if (sensitive || occupied)
      return {};
    ++reads;
    return item;
  }
  std::optional<Clip> readDelivery() override {
    if (!sensitive && writes)
      return item;
    return {};
  }
  bool write(const Clip &c, uint64_t expected) override {
    ++attempts;
    if (replacedDuringWrite) {
      replacedDuringWrite = false;
      copy(Clip{"new local"});
    }
    if (occupied || failed || expected != revision)
      return false;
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
    size_t transferred{};
    bool begin() override { return true; }
    void end() override { inbox.clear(); }
    bool online() const override { return true; }
    Delivery send(std::span<const uint8_t> data) override {
      transferred += data.size();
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
  // No system clipboard. Advance a monotonic clock while the fake OS owner
  // holds the clipboard, then release, replace, expire or revoke the offer.
  check(mac.configure(ToViewer, ClipImage), "image only");
  pump();
  auto now = std::chrono::steady_clock::now();
  auto tick = [&](std::chrono::milliseconds delay = 0ms, int loops = 8) {
    now += delay;
    for (int i = 0; i < loops; ++i)
      check(win.poll(w, now) && mac.poll(m, now), "locked wire");
  };
  const auto sent = win.status().sent;
  auto written = m.writes;
  w.occupied = true;
  ++image.bgra[0];
  w.copy(image);
  tick();
  check(win.status().sent == sent, "read still busy");
  w.occupied = false;
  tick(16ms);
  ++written;
  check(win.status().sent == sent + 1 && m.item.bgra == image.bgra &&
            m.writes == written &&
            mac.status().delivery == ClipboardDelivery::Written,
        "retry once on open");
  m.copy(image);
  tick();
  check(!mac.hasDelivery(m) &&
            mac.status().delivery == ClipboardDelivery::Replaced &&
            m.writes == written,
        "local mirror kept");
  m.occupied = true;
  auto before = m.attempts;
  ++image.bgra[0];
  w.copy(image);
  tick();
  tick(15ms);
  check(m.attempts == before + 1 && m.writes == written &&
            mac.status().delivery == ClipboardDelivery::Waiting,
        "nonblocking retry interval");
  m.occupied = false;
  tick(1ms);
  ++written;
  check(m.attempts == before + 2 && m.writes == written && mac.hasDelivery(m) &&
            m.item.bgra == image.bgra,
        "write after lock release");
  m.occupied = true;
  ++image.bgra[0];
  w.copy(image);
  tick();
  m.copy(Clip{"keep"});
  m.occupied = false;
  tick(17ms);
  check(m.item.text == "keep" && m.writes == written && !mac.hasDelivery(m) &&
            mac.status().delivery == ClipboardDelivery::Replaced,
        "local wins retry race");
  m.replacedDuringWrite = true;
  ++image.bgra[0];
  w.copy(image);
  tick(20ms);
  check(m.item.text == "new local" && m.writes == written &&
            !mac.hasDelivery(m),
        "revision checked at write");
  m.occupied = true;
  ++image.bgra[0];
  w.copy(image);
  tick();
  m.occupied = false;
  tick(251ms);
  check(m.writes == written &&
            mac.status().delivery == ClipboardDelivery::Failed,
        "busy expiry");
  m.failed = true;
  before = m.attempts;
  ++image.bgra[0];
  w.copy(image);
  tick();
  m.failed = false;
  tick(50ms);
  check(m.writes == written && m.attempts == before + 1,
        "never retry partial writes");
  m.preparing = true;
  ++image.bgra[0];
  w.copy(image);
  tick();
  tick(400ms);
  check(m.writes == written && mac.status().delivery == ClipboardDelivery::Waiting,
        "preparing an image does not use the OS busy timeout");
  m.copy(Clip{"keep newer"});
  m.preparing = false;
  tick();
  check(m.writes == written && m.item.text == "keep newer", "abandon obsolete conversion");
  m.preparing = true;
  ++image.bgra[0];
  w.copy(image);
  tick();
  m.preparing = false;
  tick(5100ms);
  check(m.writes == written && mac.status().delivery == ClipboardDelivery::Failed,
        "stale conversion cannot claim clipboard");
  auto received = mac.status().received;
  w.copy(picture());
  // The first tick queues a local copy. The second pumps a partial window
  // to the viewer and puts the first receipts in the host inbox.
  tick(0ms, 2);
  check(!b.inbox.empty() && mac.status().received == received,
        "image transfer must be in flight");
  m.copy(Clip{"during download"});
  tick(20ms, 40);
  check(m.writes == written && m.item.text == "during download" &&
            mac.status().received == received + 1,
        "do not overwrite newer copy during large transfer");
  m.occupied = true;
  ++image.bgra[0];
  w.copy(image);
  tick();
  ++image.bgra[0];
  w.copy(image);
  tick(30ms);
  m.occupied = false;
  tick(20ms);
  ++written;
  check(m.writes == written && m.item.bgra == image.bgra &&
            mac.status().written == m.writes,
        "newest waiting image wins");
  m.occupied = true;
  ++image.bgra[0];
  w.copy(image);
  tick();
  check(mac.configure(ClipboardOff, 0), "revoke during retry");
  m.occupied = false;
  tick(20ms);
  check(m.writes == written && !mac.hasDelivery(m) &&
            mac.status().delivery == ClipboardDelivery::None,
        "permission change invalidates retry");

  Wire c, d;
  c.other = &d;
  d.other = &c;
  MemoryClipboard source, destination;
  ClipboardSync from(c, false, ClipImage, ClipboardProtocol::Images), to(d, true, ClipImage);
  source.copy(image);
  check(from.configure(ToHost, ClipImage), "v2 configure");
  auto exchange = [&] {
    for (int i = 0; i < 6; ++i)
      check(from.poll(source) && to.poll(destination), "v2 wire");
  };
  exchange();
  check(from.status().confirms(ClipImage) && to.status().confirms(ClipImage) &&
        !from.status().confirms(ClipText), "v2 agreement");
  check(from.status().unsentRevision == source.revision && !from.status().sent &&
            !destination.writes, "pre-existing image stays local");
  auto screenshot = picture();
  source.copy(screenshot);
  destination.occupied = true;
  const auto until = std::chrono::steady_clock::now() + 2s;
  do {
    exchange();
    std::this_thread::sleep_for(1ms);
  } while ((!from.status().sent || to.status().delivery != ClipboardDelivery::Waiting) &&
           std::chrono::steady_clock::now() < until);
  check(from.status().sent && to.status().delivery == ClipboardDelivery::Waiting &&
            !destination.writes && c.transferred < screenshot.bgra.size() / 2 &&
            from.status().pasteResult == ClipboardDelivery::Waiting,
        "compressed bytes received before system write");
  destination.occupied = false;
  std::this_thread::sleep_for(20ms);
  exchange();
  check(destination.writes == 1 && destination.item.bgra == screenshot.bgra &&
            from.status().pasteRevision == source.revision &&
            from.status().pasteResult == ClipboardDelivery::Written, "image applied");
  destination.copy(Clip{"replacement"});
  exchange();
  check(from.status().pasteResult == ClipboardDelivery::Replaced, "remote clipboard replaced");
  destination.failed = true;
  source.copy(image);
  exchange();
  check(from.status().pasteResult == ClipboardDelivery::Failed, "remote write failed");
  destination.failed = false;
  source.copy(screenshot);
  exchange();
  source.copy(image);
  exchange();
  check(from.status().pasteRevision == source.revision &&
            from.status().pasteResult == ClipboardDelivery::Written &&
            destination.item.bgra == image.bgra, "superseded image never wins");
  check(!from.status().unsentRevision &&
            from.submitDrop(source, image, from.status().epoch), "image drop");
  exchange();
  check(from.status().unsentRevision == source.revision &&
            !from.status().pasteRevision, "drop cannot authorize paste");
  source.copy(image);
  exchange();
  check(from.status().pasteRevision == source.revision && !from.status().unsentRevision &&
            from.status().pasteResult == ClipboardDelivery::Written,
        "fresh copy after an identical image drop");
  // Stop at the transport receipt, before polling the decoder a second time.
  auto sendScreenshot = [&] {
    auto sent = from.status().sent;
    ++screenshot.bgra[0];
    source.copy(screenshot);
    auto limit = std::chrono::steady_clock::now() + 2s;
    while (std::chrono::steady_clock::now() < limit) {
      check(from.poll(source), "send screenshot");
      if (from.status().sent > sent)
        return;
      check(to.poll(destination), "receive screenshot");
      std::this_thread::sleep_for(1ms);
    }
    check(false, "transport receipt");
  };
  const auto writes = destination.writes;
  sendScreenshot();
  destination.copy(Clip{"newer local text"});
  auto finish = std::chrono::steady_clock::now() + 2s;
  do {
    exchange();
    std::this_thread::sleep_for(1ms);
  } while (from.status().pasteResult == ClipboardDelivery::Waiting &&
           std::chrono::steady_clock::now() < finish);
  check(from.status().pasteResult == ClipboardDelivery::Failed &&
            destination.writes == writes && destination.item.text == "newer local text",
        "local copy during decode wins");
  sendScreenshot();
  check(from.configure(ClipboardOff, 0), "image sync disabled");
  exchange();
  check(!from.status().pasteRevision && !to.status().confirms(ClipImage) &&
            destination.writes == writes, "disable during decode retires image");

  Wire e, f;
  e.other = &f;
  f.other = &e;
  MemoryClipboard local, remote;
  ClipboardSync sender(e, false, ClipText | ClipImage, ClipboardProtocol::Content);
  ClipboardSync receiver(f, true, ClipText | ClipImage);
  auto transfer = [&] {
    for (int i = 0; i < 6; ++i)
      check(sender.poll(local) && receiver.poll(remote), "v3 wire");
  };
  check(sender.configure(ToHost, ClipText | ClipImage, true), "v3 configure");
  transfer();
  check(sender.status().confirms(ClipText) && sender.status().confirms(ClipImage) &&
            sender.status().unsentRevision == local.revision && !remote.writes, "v3 agreement");
  remote.occupied = true;
  local.copy(sample());
  transfer();
  check(sender.status().sent && !remote.writes &&
            sender.status().pasteResult == ClipboardDelivery::Waiting, "text waits for write");
  remote.occupied = false;
  std::this_thread::sleep_for(20ms);
  transfer();
  check(sender.status().pasteRevision == local.revision && remote.item.text == sample().text &&
            sender.status().pasteResult == ClipboardDelivery::Written, "text applied");
  remote.copy(Clip{"replacement"});
  transfer();
  check(sender.status().pasteResult == ClipboardDelivery::Replaced, "text replaced");
  remote.failed = true;
  local.copy(sample());
  transfer();
  check(sender.status().pasteResult == ClipboardDelivery::Failed, "text re-copy needs new write");
  check(sender.configure(ToHost, ClipImage), "v3 to v2");
  transfer();
  check(!sender.status().confirms(ClipText) && !sender.status().pasteRevision &&
            sender.status().confirms(ClipImage), "text receipt retired");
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
          check(peer.finish("{\"ok\":1}"), "host finish");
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
        check(peer.finish("{\"end\":1}"), "viewer finish");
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
