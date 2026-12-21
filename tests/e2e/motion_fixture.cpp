// One change after the lossless image has settled, then no more dirty frames.
// Delay only the viewer's handling of every other return-to-video notice.
// No window, capture, clipboard, system input, or wall-clock subtraction.
#include "detail.h"
#include "frame-pacing.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <sstream>
#include <thread>
using namespace zeph;
using namespace std::chrono_literals;
namespace {
constexpr int width = 960, height = 540, turns = 8;
constexpr uint64_t track = 4201;
void check(bool ok, const char *reason) {
  if (!ok)
    throw std::runtime_error(reason);
}
Bytes picture(int step) {
  Bytes result(width * height * 4, 255);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      auto p = result.data() + 4 * (width * y + x);
      int bit = x / 60;
      if (y < 80)
        p[0] = p[1] = p[2] =
            (((step >> (bit % 8)) & 1) != (bit >= 8)) ? 240 : 10;
      else {
        const bool ink = y % 23 < 10 && (x / 6 + y / 23) % 9 < 5;
        p[0] = ink ? 157 : 248;
        p[1] = ink ? 52 : 237;
        p[2] = ink ? (x % 77) + step : 224;
      }
    }
  return result;
}
int marker(const Frame &f) {
  check(f.track == track && f.width == width && f.height == height &&
            f.bgra.size() == width * height * 4,
        "video dimensions");
  int bits = 0;
  for (int i = 0; i < 16; ++i)
    if (f.bgra[4 * (40 * width + 60 * i + 30)] > 127)
      bits |= 1 << i;
  check(((bits >> 8) ^ (bits & 255)) == 255, "invalid video marker");
  return bits & 255;
}
std::string control(char tag, StillId key) {
  return std::string("{") + tag + " " + std::to_string(key.track) + " " +
         std::to_string(key.revision) + "}";
}
StillId parse(const std::string &wire) {
  std::istringstream line(wire.substr(2));
  StillId key;
  check(bool(line >> key.track >> key.revision) && key.track == track &&
            key.revision,
        "wrong revision");
  return key;
}
struct Producer {
  Peer &peer;
  bool avc;
  std::unique_ptr<StillPublisher> out;
  int current{}, repeats{};
  bool configured{}, ready{}, done{};
  FrameClock::time_point opened{}, next{};
  Producer(Peer &peer, bool avc) : peer(peer), avc(avc) {}
  void receive(const Event &ev) {
    if (ev.kind == Event::Open) {
      check(peer.publish(track, avc ? VideoCodec::HardwareAvc : VideoCodec::VP8,
                         true),
            "publish");
      out = std::make_unique<StillPublisher>(peer.port(Stream::Detail));
      out->profile(600, 1700);
      opened = FrameClock::now();
    }
    if (ev.kind != Event::Control)
      return;
    if (ev.text == "{next}") {
      check(current < turns, "unexpected change");
      auto bytes = picture(++current);
      bool resumed = false;
      check(
          out->observe(track, width, height, bytes.data(), width * 4, &resumed),
          "no change");
      check(resumed == (current > 1), "incorrect resume");
      peer.push(track, width, height, bytes.data(), width * 4);
      // Use the LAN AVC scheduling policy on the first, non-resume change.
      // The loopback transport can run with libvpx on a single machine.
      next = FrameClock::now() +
             firstVideoRepeat(false, false, resumed, current == 1, true, false);
    } else if (ev.text.starts_with("{v ")) {
      auto key = parse(ev.text);
      check(out->confirm(key) && peer.send(control('c', key)), "confirm");
    } else if (ev.text == "{done}") {
      auto s = out->stats(track);
      check(current == turns && s.commits == turns && s.changes == turns &&
                s.held && repeats >= turns,
            "sender totals");
      check(peer.finish("{bye}"), "host close");
      std::cout << "motion=host changes=" << current << " repeats=" << repeats
                << " exact=" << s.commits << std::endl;
      done = true;
    } else
      throw std::runtime_error("unexpected host control");
  }
  void tick() {
    if (!out || done)
      return;
    auto now = FrameClock::now();
    if (!configured)
      configured = peer.configureVideo(track, 30, 12000, true);
    if (!current) {
      if (now >= next && peer.videoReady(track)) {
        if (next == FrameClock::time_point{})
          std::cout << "video_ready_ms="
                    << std::chrono::duration_cast<std::chrono::milliseconds>(
                           now - opened).count() << std::endl;
        auto bytes = picture(0);
        peer.push(track, width, height, bytes.data(), width * 4);
        next = now + 75ms;
      }
      if (!ready && configured && now - opened > 1700ms) {
        check(peer.videoReady(track), "negotiated video sink missing");
        check(peer.send("{ready}"), "warmup");
        ready = true;
      }
      return;
    }
    if (!out->stats(track).held && now >= next) {
      peer.repeat(track);
      ++repeats;
      next = now + videoRepeatDelay(false, false, false);
    }
    check(out->tick(
              [&](auto key) { check(peer.send(control('r', key)), "resume"); }),
          "still publisher");
  }
};
struct Consumer {
  Peer &peer;
  explicit Consumer(Peer &peer) : peer(peer) {}
  std::unique_ptr<StillReceiver> in;
  int step{}, video{}, blocked{}, firstBlocked{};
  bool warmed{}, ready{}, done{}, closing{};
  StillId held{}, resume{};
  FrameClock::time_point started{}, release{};
  double first{};
  static bool permit(uint64_t id, int w, int h) {
    return id == track && w == width && h == height;
  }
  double elapsed() const {
    return std::chrono::duration<double, std::milli>(FrameClock::now() -
                                                     started)
        .count();
  }
  void advance() {
    first = 0;
    firstBlocked = 0;
    ++step;
    started = FrameClock::now();
    check(peer.send("{next}"), "start change");
  }
  void receive(const Event &ev) {
    if (ev.kind == Event::Open)
      in = std::make_unique<StillReceiver>(peer.port(Stream::Detail));
    if (ev.kind != Event::Control)
      return;
    if (ev.text == "{ready}")
      ready = true;
    else if (ev.text.starts_with("{r ")) {
      resume = parse(ev.text);
      check(resume == held, "wrong resume");
      release = FrameClock::now() + (step % 2 ? 0ms : 65ms);
    } else if (ev.text.starts_with("{c ")) {
      auto key = parse(ev.text);
      auto clean = in->commit(key, permit);
      check(!held.track && clean.track == track && clean.bgra == picture(step),
            "wrong exact image");
      held = key;
      std::cout << "change=" << step << " delay=" << (step % 2 ? 0 : 65)
                << " blocked=" << firstBlocked << " first_ms=" << first
                << " exact_ms=" << elapsed() << std::endl;
      if (step == turns) {
        check(peer.finish("{done}"), "viewer close");
        closing = true;
      } else
        advance();
    } else if (ev.text == "{bye}" && closing) {
      std::cout << "motion=viewer changes=" << step << " video=" << video
                << " blocked=" << blocked << std::endl;
      check(video == turns, "first change visible only after still");
      done = true;
    } else
      throw std::runtime_error("unexpected viewer control");
  }
  void tick() {
    if (!in || closing)
      return;
    if (resume.track && FrameClock::now() >= release) {
      in->resume(resume);
      held = resume = {};
    }
    for (auto &f : peer.frames()) {
      int n = marker(f);
      if (!step && !n)
        warmed = true;
      check(n <= step, "future frame");
      if (!step || n != step)
        continue;
      // Simulate losing exactly the last preview before the source goes
      // silent. No second input, refresh, or subsequent dirty rectangle.
      if (step == 1 && !firstBlocked) {
        ++firstBlocked;
        continue;
      }
      if (held.track) {
        ++blocked;
        ++firstBlocked;
        continue;
      }
      if (!first) {
        first = elapsed();
        ++video;
      }
    }
    if (!step && ready && warmed)
      advance();
    if (step)
      check(in->tick(permit,
                     [&](auto key) {
                       check(peer.send(control('v', key)), "verify");
                     }),
            "still receiver");
  }
};
} // namespace
int motionFixture(std::string address, const std::string &role, bool avc) try {
  DeviceKey left, right;
  std::unique_ptr<Peer> host, viewer;
  std::unique_ptr<Producer> out;
  std::unique_ptr<Consumer> in;
  if (role != "viewer") {
    host = std::make_unique<Peer>(true, address, left);
    out = std::make_unique<Producer>(*host, avc);
  }
  if (role != "host") {
    viewer = std::make_unique<Peer>(false, address, right);
    in = std::make_unique<Consumer>(*viewer);
  }
  auto wakes = std::make_shared<std::atomic_uint>(0);
  auto controls = std::make_shared<std::atomic_uint>(0);
  bool encoded = !host, decoded = !viewer;
  auto nextStats = FrameClock::now();
  auto deadline = nextStats + 45s;
  while (FrameClock::now() < deadline) {
    const auto now = FrameClock::now();
    for (auto p : {host.get(), viewer.get()}) {
      if (!p)
        continue;
      const bool sending = p == host.get();
      if (sending ? out->done : in->done)
        continue;
      for (auto &ev : p->poll()) {
        if (ev.kind == Event::Fault)
          throw std::runtime_error(ev.text);
        if (ev.kind == Event::Route)
          std::cout << "ice=" << ev.text.substr(0, ev.text.find(' '))
                    << std::endl;
        if (ev.kind == Event::Open && !sending) {
          check(p->onVideoReady([wakes] { ++*wakes; }), "decoder notification");
          check(!p->onVideoReady([] {}), "single decoder observer");
          check(p->onControlReady([controls] { ++*controls; }), "control notification");
          check(!p->onControlReady([] {}), "single control observer");
        }
        if (ev.kind == Event::Open)
          std::cout << "local=" << (sending ? left : right).publicId()
                    << " accepted=" << p->remoteKey() << std::endl;
        if (sending)
          out->receive(ev);
        else
          in->receive(ev);
      }
      if (sending)
        out->tick();
      else
        in->tick();
      bool &seen = sending ? encoded : decoded;
      if (!seen && now >= nextStats) {
        for (auto &s : p->statistics()) {
          if (s.track != track || !s.frames || s.implementation.empty())
            continue;
          const auto expected =
              avc ? (sending ? "MediaFoundation" : "VideoToolbox") : "libvpx";
          check(s.implementation == expected && (!avc || s.efficient == 1),
                "unexpected codec");
          std::cout << "impl=" << s.implementation
                    << " hardware=" << s.efficient << std::endl;
          seen = true;
        }
      }
    }
    if (now >= nextStats)
      nextStats = now + 250ms;
    if ((!out || out->done) && (!in || in->done)) {
      check(encoded && decoded, "missing codec stats");
      if (viewer) {
        check(wakes->load() > 0, "missing decoder notifications");
        check(controls->load() > 0, "missing control notifications");
        std::cout << "decoder_wakes=" << wakes->load()
                  << " control_wakes=" << controls->load() << std::endl;
      }
      return 0;
    }
    std::this_thread::sleep_for(2ms);
  }
  throw std::runtime_error("motion timeout");
} catch (const std::exception &e) {
  std::cerr << "motion failed: " << e.what() << std::endl;
  return 1;
}
