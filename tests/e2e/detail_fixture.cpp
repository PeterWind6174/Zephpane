#include "detail.h"
#include "packet.h"
#include "video-policy.h"
#include <array>
#include <chrono>
#include <cstring>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <thread>
using namespace zeph;
using namespace std::chrono_literals;
namespace {
void require(bool ok, const char *what) {
  if (!ok)
    throw std::runtime_error(what);
}
struct Image {
  int w, h;
  unsigned char seed;
  int stride() const { return w * 4 + 12; }
  Bytes make() const {
    Bytes b(size_t(stride()) * h, 255);
    for (int y = 0; y < h; y++) {
      auto row = b.data() + size_t(y) * stride();
      for (int x = 0; x < w; x++) {
        row[4 * x] = uint8_t((x / 14 + y / 12) % 9 * 28);
        row[4 * x + 1] = uint8_t((x + y) % 61 ? seed : 7);
        row[4 * x + 2] = uint8_t(x % 22 < 2 ? 200 : 33);
      }
    }
    return b;
  }
  bool matches(const Frame &f) const {
    if (f.width != w || f.height != h || f.bgra.size() != size_t(w) * h * 4)
      return false;
    auto expected = make();
    for (int y = 0; y < h; y++)
      if (std::memcmp(expected.data() + size_t(y) * stride(),
                      f.bgra.data() + size_t(y) * w * 4, w * 4))
        return false;
    return true;
  }
};
constexpr std::array<Image, 4> cases{
    {{939, 473, 122}, {1920, 1080, 195}, {3024, 1964, 88}, {5120, 2880, 130}}};
std::string code(char tag, StillId id) {
  return std::string("{") + tag + " " + std::to_string(id.track) + " " +
         std::to_string(id.revision) + "}";
}
struct BadChannel : DataPort {
  Bytes bad;
  bool enabled{};
  bool begin() override { return enabled = true; }
  void end() override { enabled = false; }
  bool online() const override { return enabled; }
  Delivery send(std::span<const uint8_t>) override { return Delivery::Closed; }
  Bytes take(std::chrono::milliseconds) override {
    return std::exchange(bad, Bytes{});
  }
};
void checkLimits() {
  auto speed = chooseVideo(2, true, false, 0, 0, true);
  auto power = chooseVideo(6, true, true, 0, 0, true);
  auto custom = chooseVideo(5, false, false, 999, 90000, true);
  require(power.hz == 15 && speed.hz == 60 && speed.foreground(0, true) == 0 &&
              speed.foreground(1, true) == 3 &&
              speed.foreground(2, false) == 12 &&
              speed.foreground(3, false) == 60 && custom.hz == 240 &&
              custom.kbps == 12000 && custom.stillDelay > 0,
          "video policy");
  for (int mode = 0; mode < 3; mode++) {
    BadChannel bad;
    StillReceiver receiver(bad);
    bad.bad = wire::Packet(1)
                  .number(1)
                  .number(1)
                  .number(mode ? 10 : 65535, 2)
                  .number(mode ? 10 : 65535, 2)
                  .number(mode == 1 ? 0xffffffffu : 1, 4)
                  .number(mode == 2 ? 4 : 0, 4)
                  .number(0, 1)
                  .data;
    require(!receiver.tick(
                [](auto, int, int) { return true; },
                [](auto) { throw std::runtime_error("unsafe image"); }) &&
                !bad.online(),
            "unbounded still");
  }
}
} // namespace
int detailFixture(std::string address, const std::string &role) try {
  checkLimits();
  std::unique_ptr<Peer> host, viewer;
  if (role != "viewer")
    host = std::make_unique<Peer>(true, address);
  if (role != "host")
    viewer = std::make_unique<Peer>(false, address);
  std::unique_ptr<StillPublisher> out;
  std::unique_ptr<StillReceiver> in;
  bool start = false, changed = false, done = false, finished = false;
  uint64_t step = 0, seen = 0, bytes = 0;
  auto begin = std::chrono::steady_clock::now(), until = begin + 60s;
  auto permit = [&](auto id, int w, int h) {
    return id && id <= cases.size() && cases[id - 1].w == w &&
           cases[id - 1].h == h;
  };
  auto publish = [&](uint64_t id, Image image) {
    auto bytes = image.make();
    require(out->observe(id, image.w, image.h, bytes.data(), image.stride()),
            "missing change");
    bytes[image.stride() - 1] = 28;
    require(!out->observe(id, image.w, image.h, bytes.data(), image.stride()),
            "padding considered");
    require(!out->confirm({id, 9999}), "unknown serial");
  };
  while (std::chrono::steady_clock::now() < until) {
    for (auto *peer : {host.get(), viewer.get()})
      if (peer)
        for (auto &ev : peer->poll()) {
          if (ev.kind == Event::Fault)
            throw std::runtime_error(ev.text);
          if (ev.kind == Event::Route)
            std::cout << "ice=" << ev.text.substr(0, ev.text.find(' '))
                      << std::endl;
          if (ev.kind == Event::Open && peer == host.get()) {
            out = std::make_unique<StillPublisher>(peer->port(Stream::Detail));
            out->profile(105, 7000);
            require(host->send("{offer}"), "announce");
          }
          if (ev.kind != Event::Control)
            continue;
          if (ev.text == "{offer}") {
            in = std::make_unique<StillReceiver>(peer->port(Stream::Detail));
            require(viewer->send("{ready}"), "ready");
          } else if (ev.text == "{ready}") {
            Image initial = cases[0];
            initial.seed++;
            publish(++step, initial);
            start = true;
          } else if (ev.text == "{done}") {
            require(seen == cases.size() && viewer->send("{bye}"), "finish");
            finished = true;
          } else if (ev.text == "{bye}") {
            done = true;
          } else {
            char tag = ev.text.at(1);
            StillId key;
            std::istringstream line(ev.text.substr(2));
            require(bool(line >> key.track >> key.revision), "key");
            if (tag == 'a') {
              if (!changed) {
                publish(1, cases[0]);
                require(!out->confirm(key), "committed stale frame");
                changed = true;
              } else {
                require(out->confirm(key) && !out->confirm(key),
                        "confirm once");
                require(host->send(code('c', key)), "send commit");
              }
            } else if (tag == 'c') {
              auto frame = in->commit(key, permit);
              require(key.track == ++seen && frame.track == seen &&
                          cases[seen - 1].matches(frame),
                      "different pixel");
              require(!in->commit(key, permit).track, "replayed");
              std::cout << "exact=" << frame.width << "x" << frame.height
                        << " bytes=" << frame.bgra.size() << std::endl;
              require(viewer->send(code('v', key)), "confirm delivery");
            } else if (tag == 'v') {
              auto stats = out->stats(step);
              require(stats.held && stats.commits == 1 &&
                          stats.repeats == stats.changes && stats.bytes > 0,
                      "stats");
              bytes += stats.bytes;
              std::cout << "detail sent=" << stats.bytes
                        << " duplicate=" << stats.repeats << std::endl;
              out->forget(step);
              require(!out->confirm(key), "retired");
              if (step < cases.size()) {
                ++step;
                publish(step, cases[step - 1]);
              } else {
                require(host->send("{done}"), "done");
                start = false;
              }
            } else
              throw std::runtime_error("unexpected reply");
          }
        }
    if (start)
      require(out->tick([](auto) {}), "publisher");
    if (in && !finished)
      require(in->tick(permit,
                       [&](auto key) {
                         require(viewer->send(code('a', key)), "verify");
                       }),
              "receiver");
    if ((!viewer || finished) && (!host || done)) {
      std::cout << "lossless cases=" << cases.size() << " sent=" << bytes
                << " time-ms="
                << std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::steady_clock::now() - begin)
                       .count()
                << std::endl;
      std::this_thread::sleep_for(150ms);
      return 0;
    }
    std::this_thread::sleep_for(2ms);
  }
  throw std::runtime_error("lossless timeout");
} catch (const std::exception &e) {
  std::cerr << e.what() << std::endl;
  return 1;
}
