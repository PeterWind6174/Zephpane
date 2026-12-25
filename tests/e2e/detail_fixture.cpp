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
// Control and lossless image data travel on different ordered channels.
// Let another window finish on the image channel before delivering the
// confirmation for the previous window on the control channel.
struct StillPipe : BadChannel {
  Delivery send(std::span<const uint8_t> bytes) override {
    if (!bad.empty())
      return Delivery::Busy;
    bad.assign(bytes.begin(), bytes.end());
    return Delivery::Queued;
  }
};
void checkInterleaved() {
  StillPipe pipe;
  StillPublisher host(pipe);
  StillReceiver viewer(pipe);
  host.profile(100, 4096);
  constexpr Image first{107, 59, 4}, second{111, 61, 5};
  auto permit = [&](auto track, int w, int h) {
    return (track == 1 && w == first.w && h == first.h) ||
           (track == 2 && w == second.w && h == second.h);
  };
  auto publish = [&](uint64_t id, Image img) {
    auto bytes = img.make();
    require(host.observe(id, img.w, img.h, bytes.data(), img.stride()),
            "publish pending image");
  };
  std::vector<StillId> confirms, resumes;
  auto deliver = [&](size_t total) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (confirms.size() < total) {
      require(std::chrono::steady_clock::now() < deadline, "pending timeout");
      require(host.tick([&](auto key) { resumes.push_back(key); }),
              "overlap publish");
      require(viewer.tick(permit,
                          [&](auto key) {
                            require(host.confirm(key), "overlap verify");
                            confirms.push_back(key);
                          }),
              "overlap receive");
      std::this_thread::sleep_for(1ms);
    }
  };
  // Exercise a sparse edit on padded rows and on contiguous pixels.
  // The normal commits below must still reproduce both original images.
  auto padded = first.make();
  const auto tail = size_t(first.h - 1) * first.stride();
  padded[tail] ^= 1;
  require(host.observe(1, first.w, first.h, padded.data(), first.stride()), "padded rows");
  padded.back() ^= 1;
  require(!host.observe(1, first.w, first.h, padded.data(), first.stride()), "ignore padding");
  publish(1, first);
  auto source = second.make();
  constexpr auto pitch = second.w * 4;
  Bytes packed(pitch * second.h);
  for (int y = 0; y < second.h; ++y)
    std::memcpy(packed.data() + pitch * y, source.data() + second.stride() * y, pitch);
  packed[packed.size() / 2] ^= 1;
  require(host.observe(2, second.w, second.h, packed.data(), pitch), "packed rows");
  packed[packed.size() / 2] ^= 1;
  require(host.observe(2, second.w, second.h, packed.data(), pitch), "packed update");
  deliver(2);
  require(confirms[0].track == 1 && confirms[1].track == 2 &&
              first.matches(viewer.commit(confirms[0], permit)),
          "another window discarded the first confirmation");
  require(second.matches(viewer.commit(confirms[1], permit)) &&
              !viewer.commit(confirms[0], permit).track,
          "overlap commit once");

  auto a = first, b = second;
  ++a.seed;
  ++b.seed;
  publish(1, a);
  publish(2, b);
  deliver(4);
  require(resumes.size() == 2 && resumes[0] == confirms[0] &&
              resumes[1] == confirms[1],
          "resumed generation");
  viewer.resume(resumes[0]);
  viewer.forget(2);
  require(a.matches(viewer.commit(confirms[2], permit)) &&
              !viewer.commit(confirms[3], permit).track,
          "late resume or retirement");

  publish(1, first);
  publish(2, second);
  deliver(6);
  viewer.resume(confirms[4]);
  require(!viewer.commit(confirms[4], permit).track &&
              !viewer.commit(confirms[5], [](auto, int, int) { return false; })
                   .track &&
              !viewer.commit(confirms[5], permit).track,
          "resume or revoke during confirmation");

  publish(1, a);
  publish(2, b);
  deliver(8);
  publish(1, first);
  deliver(9);
  require(!viewer.commit(confirms[6], permit).track &&
              b.matches(viewer.commit(confirms[7], permit)) &&
              first.matches(viewer.commit(confirms[8], permit)),
          "newer image for one window");
  publish(1, a);
  publish(2, second);
  deliver(11);
  viewer.clear();
  require(!viewer.commit(confirms[9], permit).track &&
              !viewer.commit(confirms[10], permit).track,
          "clear during confirmation");
  std::cout << "interleaved=11 windows=2 late_resume=1 retired=1 revoked=1\n";
}
// Acknowledgments can be delayed or lost per window. Do not let an
// unconfirmed background page stall another, or commit it after a change.
void checkPriority() {
  StillPipe pipe;
  StillPublisher host(pipe);
  StillReceiver viewer(pipe);
  host.profile(100, 4096);
  constexpr Image page{109, 63, 42};
  auto bytes = page.make();
  const auto permit = [](uint64_t id, int w, int h) {
    return id >= 1 && id <= 4 && w == page.w && h == page.h;
  };
  for (unsigned id = 1; id <= 4; ++id)
    require(host.observe(id, page.w, page.h, bytes.data(), page.stride()),
            "pending pages");
  std::this_thread::sleep_for(120ms);
  const auto deadline = std::chrono::steady_clock::now() + 3s;
  std::vector<StillId> pending;
  while (pending.size() < 4) {
    require(std::chrono::steady_clock::now() < deadline,
            "missing confirmation blocked another page");
    require(host.tick([](auto) {}, 3), "priority publish");
    require(viewer.tick(permit, [&](auto key) { pending.push_back(key); }),
            "priority receive");
    std::this_thread::sleep_for(1ms);
  }
  require(pending[0].track == 3 && pending[1].track == 1 &&
              pending[2].track == 2 && pending[3].track == 4,
          "incorrect foreground or FIFO order");
  host.forget(2);
  bytes[0] ^= 1;
  require(host.observe(4, page.w, page.h, bytes.data(), page.stride()),
          "replacement page");
  require(!host.confirm(pending[2]) && !host.confirm(pending[3]),
          "retired or revised page accepted");
  for (auto key : {pending[1], pending[0]}) {
    require(host.confirm(key) && !host.confirm(key), "out of order verify");
    require(page.matches(viewer.commit(key, permit)), "page changed");
  }
  host.refresh(3);
  require(!host.stats(3).held && host.stats(1).held, "refresh only focused page");
  StillId retired{};
  require(host.tick([&](StillId id) { retired = id; }, 3) && retired == pending[0],
          "held page did not release video on reconnect");
  require(!host.confirm(retired), "stale receipt after refresh");
  std::cout << "priority=3 pending=4 obsolete=2 commit=2\n";
}

void checkMissingReceipt() {
  StillPipe pipe;
  StillPublisher host(pipe);
  StillReceiver viewer(pipe);
  constexpr Image page{109, 63, 42};
  auto data = page.make();
  const auto permit = [](auto id, int w, int h) {
    return id == 1 && w == page.w && h == page.h;
  };
  auto offer = [&] {
    return host.observe(1, page.w, page.h, data.data(), page.stride());
  };
  using Clock = std::chrono::steady_clock;
  auto now = Clock::now() + 1s;
  auto receive = [&] {
    StillId receipt{};
    const auto until = Clock::now() + 1s;
    while (!receipt.track) {
      require(Clock::now() < until, "unchanged foreground never recovered");
      require(host.tick([](auto) {}, 1, now) &&
                  viewer.tick(permit, [&](auto key) { receipt = key; }),
              "receipt channel");
      now += 1ms;
      std::this_thread::sleep_for(1ms);
    }
    return receipt;
  };
  require(offer() && !host.uncover({1, 0}), "uncover before first still");
  auto first = receive();
  now += 6s;
  require(!host.confirm(first, now) && !offer(), "expired receipt or duplicate");
  require(host.tick([](auto) {}, 0, now) && host.stats(1).retries == 0,
          "background retry");
  auto retry = receive();
  require(host.stats(1).retries == 1 && retry.revision > first.revision &&
              !host.confirm(first, now) &&
              host.confirm(retry, now) && page.matches(viewer.commit(retry, permit)),
          "confirmation did not match the fresh image");
  require(host.uncover(retry) && host.stats(1).held && !offer(),
          "uncover replaced an exact still with video");
  require(!host.uncover(first) && !host.stats(1).held && !offer(),
          "old receipt kept video paused or discarded WGC pixels");
  auto renewed = receive();
  require(renewed.revision > retry.revision && host.confirm(renewed, now) &&
              page.matches(viewer.commit(renewed, permit)),
          "no new capture should be needed when uncovered");
  data[0] ^= 1;
  require(offer(), "new pixels should resume video");
  receive();
  now += 6s;
  auto last = receive();
  now += 6s;
  const auto sent = host.stats(1).bytes;
  for (int i = 0; i < 5; ++i) {
    require(host.tick([](auto) {}, 1, now), "after retry");
    std::this_thread::sleep_for(1ms);
  }
  require(!host.confirm(last, now) && !host.stats(1).held &&
              host.stats(1).retries == 2 && host.stats(1).bytes == sent,
          "retry loop");
  host.forget(1);
  require(!host.uncover(last) && !host.stats(1).bytes, "revived hidden track");
  std::cout << "late_receipt=expired fresh_exact=1 retry_limit=1\n";
}

void checkForegroundBudget() {
  StillPipe pipe;
  constexpr Image page{109, 63, 42};
  auto bytes = page.make();
  StillPublisher host(pipe, size_t(page.w) * page.h * 4);
  StillReceiver viewer(pipe);
  host.profile(100, 8192);
  const auto permit = [](auto id, int w, int h) {
    return id == 1 && w == page.w && h == page.h;
  };
  auto observe = [&](uint64_t id, bool front, bool *resume = nullptr) {
    return host.observe(id, page.w, page.h, bytes.data(), page.stride(), resume,
                        front);
  };
  require(observe(1, false), "initial resident");
  const auto deadline = std::chrono::steady_clock::now() + 2s;
  StillId receipt{};
  while (!receipt.track) {
    require(std::chrono::steady_clock::now() < deadline, "resident verification");
    require(host.tick([](auto) {}) &&
                viewer.tick(permit, [&](auto id) { receipt = id; }),
            "resident publication");
    std::this_thread::sleep_for(1ms);
  }
  require(host.confirm(receipt) && page.matches(viewer.commit(receipt, permit)),
          "verify resident");
  require(observe(2, false) && host.stats(2).changes == 0 && !observe(1, false),
          "background takeover");
  require(observe(2, true) && !observe(2, true) && host.stats(1).held,
          "foreground could not use the budget");
  int releases = 0;
  auto release = [&](StillId id) {
    require(id == receipt, "released wrong still");
    viewer.resume(id);
    ++releases;
  };
  require(host.tick(release) && !releases, "premature release");
  bool resumed = false;
  bytes[0] ^= 1;
  require(observe(1, false, &resumed) && resumed && host.tick(release) &&
              !host.confirm(receipt) && host.tick(release) && releases == 1 &&
              host.stats(2).changes == 1, "evicted page did not resume once");
  host.forget(2);
  require(observe(1, false) && !observe(1, false), "lost capacity on release");
}

void checkYield() {
  StillPipe pipe;
  StillPublisher host(pipe);
  StillReceiver viewer(pipe);
  host.profile(100, 128);
  // Incompressible data ensures this is still being sent when 2 settles.
  constexpr int w = 416, h = 300;
  Bytes background(w * h * 4);
  uint32_t state = 321;
  for (auto &byte : background) {
    state = state * 1664525u + 1013904223u;
    byte = uint8_t(state >> 24);
  }
  constexpr Image front{166, 98, 7};
  const auto small = front.make();
  require(host.observe(1, w, h, background.data(), w * 4), "background");
  auto allow = [](uint64_t id, int width, int height) {
    return (id == 1 && width == w && height == h) ||
           (id == 2 && width == front.w && height == front.h);
  };
  const auto deadline = std::chrono::steady_clock::now() + 4s;
  StillId partial{};
  unsigned commits = 0;
  while (commits < 2) {
    require(std::chrono::steady_clock::now() < deadline, "yield timeout");
    require(host.tick([](auto) {}, 2), "yield publish");
    if (!partial.track && !pipe.bad.empty()) {
      wire::Cursor packet(pipe.bad);
      packet.tag();
      partial = {packet.number(), packet.number()};
      require(partial.track == 1 && !host.confirm(partial),
              "premature confirmation");
      require(host.observe(2, front.w, front.h, small.data(), front.stride()),
              "new foreground");
    }
    require(viewer.tick(allow, [&](StillId key) {
              require(!host.confirm(partial) && host.confirm(key),
                      "partial image accepted or final rejected");
              auto frame = viewer.commit(key, allow);
              if (!commits) {
                require(key.track == 2 && front.matches(frame),
                        "foreground had to wait for large page");
                host.profile(100, 4096);
              } else {
                require(key.track == 1 && key.revision > partial.revision &&
                            frame.bgra == background,
                        "background did not restart cleanly");
              }
              ++commits;
            }), "yield receive");
    std::this_thread::sleep_for(1ms);
  }
  std::cout << "yield=1 clean_restart=1\n";
}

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
void checkPendingLimit() {
  StillPipe pipe;
  StillPublisher host(pipe);
  StillReceiver viewer(pipe);
  host.profile(100, 4096);
  constexpr Image small{19, 13, 45};
  const auto data = small.make();
  auto publish = [&](int id) {
    require(host.observe(id, small.w, small.h, data.data(), small.stride()),
            "publish many");
  };
  auto permit = [&](auto track, int w, int h) {
    return track > 0 && track <= 49 && w == small.w && h == small.h;
  };
  for (int id = 1; id <= 48; ++id)
    publish(id);
  std::vector<StillId> verified;
  const auto deadline = std::chrono::steady_clock::now() + 12s;
  while (verified.size() < 49) {
    require(std::chrono::steady_clock::now() < deadline,
            "many windows timeout");
    require(host.tick([](auto) {}), "many windows sender");
    require(viewer.tick(permit,
                        [&](auto id) {
                          require(host.confirm(id), "many windows verify");
                          verified.push_back(id);
                          if (verified.size() == 48) {
                            // Drop the first track at the sender. Delay
                            // delivery of the retirement, so the receiver must
                            // enforce its own bound.
                            host.forget(verified.front().track);
                            publish(49);
                          }
                        }),
            "many windows receiver");
    std::this_thread::sleep_for(1ms);
  }
  require(!viewer.commit(verified.front(), permit).track,
          "pending window limit");
  for (size_t k = verified.size(); k > 1; --k)
    require(small.matches(viewer.commit(verified[k - 1], permit)),
            "premature pending eviction");
  std::cout << "pending=49 retained=48\n";
}
} // namespace
int detailFixture(std::string address, const std::string &role) try {
  checkLimits();
  checkPriority();
  checkMissingReceipt();
  checkForegroundBudget();
  checkYield();
  checkInterleaved();
  checkPendingLimit();
  DeviceKey hostIdentity, viewerIdentity;
  std::unique_ptr<Peer> host, viewer;
  if (role != "viewer")
    host = std::make_unique<Peer>(true, address, hostIdentity);
  if (role != "host")
    viewer = std::make_unique<Peer>(false, address, viewerIdentity);
  std::unique_ptr<StillPublisher> out;
  std::unique_ptr<StillReceiver> in;
  bool start = false, changed = false, done = false, finished = false;
  uint64_t step = 0, seen = 0, bytes = 0, delivered = 0;
  std::array<StillId, cases.size()> verified{};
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
          if (ev.kind == Event::Open)
            std::cout << "local="
                      << (peer == host.get() ? hostIdentity : viewerIdentity)
                             .publicId()
                      << " accepted=" << peer->remoteKey() << std::endl;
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
            require(seen == cases.size() && viewer->finish("{bye}"), "finish");
            finished = true;
          } else if (ev.text == "{bye}") {
            done = true;
          } else {
            char tag = ev.text.at(1);
            StillId key;
            std::istringstream line(ev.text.substr(2));
            require(bool(line >> key.track >> key.revision) && key.track &&
                        key.track <= cases.size() && key.revision,
                    "key");
            if (tag == 'a') {
              if (!changed) {
                publish(1, cases[0]);
                require(!out->confirm(key), "committed stale frame");
                changed = true;
              } else {
                require(out->confirm(key) && !out->confirm(key),
                        "confirm once");
                require(key.track == step, "verified track");
                verified[step - 1] = key;
                if (step == 1) {
                  // Decode window 2 before the confirmation of window 1.
                  publish(++step, cases[1]);
                } else {
                  if (step == 2) {
                    require(host->send(code('c', verified[0])),
                            "delayed commit");
                    std::cout << "delayed_commit=1 verified=2\n";
                  }
                  require(host->send(code('c', key)), "send commit");
                }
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
              require(key.track == ++delivered &&
                          verified[key.track - 1] == key,
                      "delivery does not match verification");
              auto stats = out->stats(key.track);
              require(stats.held && stats.commits == 1 &&
                          stats.repeats == stats.changes && stats.bytes > 0,
                      "stats");
              bytes += stats.bytes;
              std::cout << "detail=" << key.track << " sent=" << stats.bytes
                        << " duplicate=" << stats.repeats << std::endl;
              out->forget(key.track);
              require(!out->confirm(key), "retired");
              if (key.track < step)
                continue;
              if (step < cases.size()) {
                ++step;
                publish(step, cases[step - 1]);
              } else {
                require(host->finish("{done}"), "done");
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
      std::cout << "lossless=" << role << " cases=" << cases.size()
                << " sent=" << bytes << " time-ms="
                << std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::steady_clock::now() - begin)
                       .count()
                << std::endl;
      return 0;
    }
    std::this_thread::sleep_for(2ms);
  }
  throw std::runtime_error("lossless timeout");
} catch (const std::exception &e) {
  std::cerr << e.what() << std::endl;
  return 1;
}
