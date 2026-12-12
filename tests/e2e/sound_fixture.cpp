#include "peer.h"
#include "policy.h"
#include "sound.h"
#include <chrono>
#include <cmath>
#include <deque>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace zeph;
using namespace std::chrono_literals;
namespace {
void verify(bool ok, const char *reason) {
  if (!ok)
    throw std::runtime_error(reason);
}
struct Wire : DataPort {
  bool active = false;
  std::deque<Bytes> queue;
  bool begin() override {
    active = true;
    return true;
  }
  void end() override {
    active = false;
    queue.clear();
  }
  bool online() const override { return active; }
  Delivery send(std::span<const uint8_t> data) override {
    queue.emplace_back(data.begin(), data.end());
    return Delivery::Queued;
  }
  Bytes take(std::chrono::milliseconds) override {
    if (queue.empty())
      return {};
    auto next = std::move(queue.front());
    queue.pop_front();
    return next;
  }
};
Stereo signalFor(int frame, int pitch) {
  Stereo samples;
  for (int i = 0; i < 960; i++)
    samples[2 * i] = samples[2 * i + 1] =
        int16_t(9600. * std::sin((frame * 960 + i) * 6.283185307179586 * pitch /
                                 48000.));
  return samples;
}
void lifecycle() {
  verify(audioAllowed(Audio | Desktop, false, true, 0, false) &&
             !audioAllowed(Audio | Fusion, true, true, 0, true) &&
             !audioAllowed(standard | Audio, true, true, 0, true) &&
             !audioAllowed(standard | Audio, true, false, 0, true) &&
             !audioAllowed(standard | Audio, true, false, 1, false) &&
             !audioAllowed(standard | Audio, false, true, 1, true) &&
             !audioAllowed(standard, true, false, 1, true) &&
             audioAllowed(Audio | Fusion, true, false, 1, true),
         "audio source scope");
  Wire wire;
  bool rejected = false;
  try {
    SoundBus denied(wire, false, Input);
  } catch (const std::invalid_argument &) {
    rejected = true;
  }
  verify(rejected && !wire.active, "permission");
  SoundBus out(wire, true, Audio), in(wire, false, Audio);
  verify(!out.add(0) && out.add(20) && !out.add(20) && in.add(20), "token");
  for (int i = 0; i != 4; i++)
    verify(out.push(20, signalFor(i, 700)), "push");
  std::swap(wire.queue[1], wire.queue[2]);
  int played = 0;
  auto play = [&](auto, const auto &) { ++played; };
  verify(in.poll(play) && played == 4 && in.stats(20).skipped == 2 &&
             in.stats(20).frames == 3,
         "late and lost");
  verify(out.push(20, {}) && in.remove(20) && in.add(21) && in.poll(play) &&
             played == 4,
         "old subscription");
  wire.queue.push_back({1, 2, 3});
  verify(!in.poll(play) && !in.add(22) && !wire.active, "malformed");
}
} // namespace
int soundFixture(std::string address, const std::string &role) try {
  lifecycle();
  std::unique_ptr<Peer> host, viewer;
  if (role != "viewer")
    host = std::make_unique<Peer>(true, address);
  if (role != "host")
    viewer = std::make_unique<Peer>(false, address);
  std::unique_ptr<SoundBus> out, in;
  auto now = std::chrono::steady_clock::now();
  auto until = now + 22s, next = now;
  bool ready = false, acked = false, done = false, revoked = false,
       finish = false;
  int sent = 0, high = 0, low = 0;
  while (std::chrono::steady_clock::now() < until) {
    for (auto *peer : {host.get(), viewer.get()})
      if (peer)
        for (auto &e : peer->poll()) {
          if (e.kind == Event::Fault)
            throw std::runtime_error(e.text);
          if (e.kind == Event::Route)
            std::cout << "ice=" << e.text.substr(0, e.text.find(' '))
                      << std::endl;
          if (e.kind == Event::Open && peer == host.get()) {
            out = std::make_unique<SoundBus>(peer->port(Stream::Audio), true,
                                             Audio);
            verify(out->add(4) && out->add(6, true) &&
                       peer->send("{\"streams\":2}"),
                   "host init");
          } else if (e.kind == Event::Control) {
            if (peer == viewer.get() && e.text == "{\"streams\":2}") {
              in = std::make_unique<SoundBus>(peer->port(Stream::Audio), false,
                                              Audio);
              verify(in->add(4) && in->add(6) && peer->send("{\"ready\":1}"),
                     "viewer init");
            } else if (peer == host.get() && e.text == "{\"ready\":1}") {
              ready = true;
              next = std::chrono::steady_clock::now();
            } else if (peer == host.get() && e.text == "{\"stop\":1}") {
              std::cout << "encoded=" << sent
                        << " bytes=" << out->stats(4).bytes
                        << " low=" << out->stats(6).bytes << std::endl;
              out->revoke();
              revoked = true;
              verify(!out->push(4, {}) && !out->add(5) &&
                         peer->send("{\"off\":1}"),
                     "revoked");
            } else if (peer == viewer.get() && e.text == "{\"off\":1}") {
              in->revoke();
              verify(!in->poll({}) && peer->send("{\"end\":1}"),
                     "disable playback");
              finish = true;
            } else if (peer == host.get() && e.text == "{\"end\":1}")
              acked = true;
          }
        }
    if (ready && !revoked && std::chrono::steady_clock::now() >= next) {
      verify(out->push(4, signalFor(sent, 500)) &&
                 out->push(6, signalFor(sent, 1000)),
             "encode");
      ++sent;
      next += 20ms;
    }
    if (in && !done && !finish) {
      verify(in->poll([&](auto token, const Stereo &s) {
        int peaks = 0;
        for (int j = 2; j < 1920; j += 2)
          if (s[j - 2] < 0 && s[j] >= 0)
            ++peaks;
        if (token == 4 && peaks >= 8 && peaks <= 12)
          ++high;
        if (token == 6 && peaks >= 18 && peaks <= 22)
          ++low;
      }),
             "decode");
      if (high >= 50 && low >= 50 && in->stats(4).frames >= 53 &&
          in->stats(6).frames >= 53) {
        auto a = in->stats(4), b = in->stats(6);
        std::cout << "500Hz=" << high << " 1000Hz=" << low
                  << " decoded=" << a.frames << "," << b.frames
                  << " full=" << a.bytes << " low=" << b.bytes << std::endl;
        verify(a.bytes > b.bytes && viewer->send("{\"stop\":1}"), "quality");
        done = true;
      }
    }
    if ((!host || (revoked && acked)) && (!viewer || finish)) {
      std::this_thread::sleep_for(160ms);
      std::cout << "Opus stereo 48kHz, 20ms, per-source, revoke ok"
                << std::endl;
      return 0;
    }
    std::this_thread::sleep_for(2ms);
  }
  throw std::runtime_error("sound timeout");
} catch (const std::exception &e) {
  std::cerr << e.what() << std::endl;
  return 1;
}
