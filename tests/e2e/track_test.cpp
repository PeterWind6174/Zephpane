// Concurrent WebRTC window publications, including successive resizes of
// a single window while all other windows remain subscribed.
#include "peer.h"
#include <chrono>
#include <iostream>
#include <set>
#include <thread>
using namespace std::chrono_literals;

int main() {
  zeph::Peer host(true, "127.0.0.1:48769"), viewer(false, "127.0.0.1:48769");
  constexpr unsigned windows = 15, swaps = 40;
  std::set<uint64_t> live, received;
  std::vector<uint8_t> pixels(96 * 64 * 4, 230);
  unsigned phase = 0;
  bool ack = false;
  auto end = std::chrono::steady_clock::now() + 45s;
  while (std::chrono::steady_clock::now() < end) {
    for (auto *p : {&host, &viewer}) {
      for (auto &e : p->poll()) {
        if (e.kind == zeph::Event::Fault) {
          std::cerr << (p == &host ? "host" : "viewer") << " phase=" << phase
                    << " " << e.text << "\n";
          return 2;
        }
        if (e.kind == zeph::Event::Open && p == &host) {
          for (uint64_t i = 1; i <= windows; i++) {
            if (!host.publish(i))
              return 3;
            live.insert(i);
          }
        }
        if (e.kind == zeph::Event::Control) {
          if (e.text != "{\"phase\":" + std::to_string(phase) + "}")
            return 4;
          if (p == &host)
            ack = true;
          else if (!viewer.send(e.text))
            return 5;
        }
      }
    }
    for (auto &f : viewer.frames()) {
      if (!live.contains(f.track))
        continue;
      if (f.width != 96 || f.height != 64 || f.bgra[0] < 180)
        return 6;
      received.insert(f.track);
    }
    if (live.size() == windows && live == received && (phase == 0 || ack)) {
      if (phase == swaps) {
        if (!viewer.finish("{\"end\":true}") || viewer.send("{}") ||
            viewer.finish("{}"))
          return 9;
        bool finished = false;
        const auto until = std::chrono::steady_clock::now() + 2s;
        while (!finished && std::chrono::steady_clock::now() < until) {
          for (auto &endEvent : host.poll())
            if (endEvent.kind == zeph::Event::Control &&
                endEvent.text == "{\"end\":true}")
              finished = true;
          std::this_thread::sleep_for(4ms);
        }
        if (!finished)
          return 10;
        std::cout << "windows=" << windows << " swaps=" << phase
                  << " control=ok\n";
        return 0;
      }
      const uint64_t old = windows + phase;
      host.remove(old);
      live.erase(old);
      received.erase(old);
      ++phase;
      if (!host.publish(old + 1) ||
          !host.send("{\"phase\":" + std::to_string(phase) + "}"))
        return 7;
      ack = false;
      live.insert(old + 1);
    }
    for (auto id : live)
      if (!received.contains(id))
        host.push(id, 96, 64, pixels.data(), 96 * 4);
    std::this_thread::sleep_for(16ms);
  }
  std::cerr << "phase=" << phase << " received=" << received.size()
            << " ack=" << ack << "\n";
  return 8;
}
