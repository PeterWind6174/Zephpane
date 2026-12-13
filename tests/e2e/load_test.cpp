// Two processes, one machine clock per metric. Codec tests use only generated
// pixels. The no-flag Windows fixture creates dedicated test windows.
#include "frame-pacing.h"
#include "peer.h"
#include "process_metrics.h"
#ifdef _WIN32
#include "capture_fixture.h"
#endif
#include <algorithm>
#include <charconv>
#include <chrono>
#include <ctime>
#include <iostream>
#include <map>
#include <set>
#include <thread>
using namespace std::chrono_literals;
#include "video_comparison.h"
int main(int argc, char **argv) {
  if (argc == 4 &&
      (std::string(argv[2]) == "host" || std::string(argv[2]) == "viewer")) {
    std::string mode(argv[3]);
    video_test::CopyTest copy;
    if (mode.ends_with("-512") || mode.ends_with("-2048")) {
      copy.rate = mode.ends_with("-512") ? 512 : 2048;
      mode.resize(mode.rfind('-'));
    }
    if (mode.ends_with("-upload") || mode.ends_with("-download")) {
      copy.direction = mode.ends_with("-upload") ? video_test::Copy::Upload
                                                 : video_test::Copy::Download;
      mode.resize(mode.rfind('-'));
      if (mode.find("-paced") == std::string::npos)
        return 2;
    } else if (copy.rate != 768)
      return 2;
    for (std::string codec : {"--avc", "--vp8"})
      if (mode == codec || mode == codec + "-active30" ||
          mode == codec + "-active60" || mode == codec + "-paced30" ||
          mode == codec + "-paced60")
        return video_test::compare(std::string(argv[2]) == "host", argv[1],
                                   codec == "--avc", mode != codec,
                                   mode.ends_with("60") ? 60 : 30,
                                   mode.starts_with(codec + "-paced"), copy);
  }
  if (argc != 3)
    return 2;
  bool host = std::string(argv[2]) == "host";
#ifndef _WIN32
  if (host)
    return 2;
#endif
  zeph::Peer peer(host, argv[1]);
  int phase = -1, count = 0, active = 0;
  int counts[] = {1, 3, 9};
  uint64_t frames = 0;
  std::set<uint64_t> received;
  Clock::time_point start{}, lastTick{}, ping{}, end = Clock::now() + 100s;
  double cpu = 0;
  int tick = 0;
  bool running = false, pending = false, finished = false;
  std::vector<double> latency;
  uint64_t pingId = 0;
#ifdef _WIN32
  std::vector<std::unique_ptr<CaptureFixture>> windows;
#endif
  auto begin = [&] {
    count = counts[phase];
    active = std::min(3, count);
    frames = 0;
    received.clear();
    latency.clear();
    running = true;
    pending = false;
    tick = 0;
    start = Clock::now();
    cpu = cpuSeconds();
    lastTick = {};
  };
  auto report = [&] {
    auto seconds = ms(Clock::now() - start) / 1000;
    std::sort(latency.begin(), latency.end());
    auto percentile = [&](double q) {
      return latency.empty() ? -1.
                             : latency[std::min(latency.size() - 1,
                                                size_t(q * latency.size()))];
    };
    std::cout << "load=" << count << " active=" << active << " s=" << seconds
              << " frames=" << frames << " tracks=" << received.size()
              << " cpu_one_core_pct=" << 100 * (cpuSeconds() - cpu) / seconds
              << " rss_kib=" << rssKiB() << " rtt_samples=" << latency.size()
              << " rtt_p50_ms=" << percentile(.5)
              << " rtt_p95_ms=" << percentile(.95) << std::endl;
  };
  while (Clock::now() < end) {
    for (auto &e : peer.poll()) {
      if (e.kind == zeph::Event::Fault) {
        std::cerr << e.text << std::endl;
        return 2;
      }
      if (e.kind == zeph::Event::Route)
        std::cout << "ICE " << e.text << std::endl;
      if (e.kind == zeph::Event::Open && host) {
        phase = 0;
        begin();
        peer.send("{phase:0}");
      }
      if (e.kind != zeph::Event::Control)
        continue;
      if (!host && e.text.starts_with("{phase:")) {
        phase = std::stoi(e.text.substr(7));
        begin();
      }
      if (host && e.text.starts_with("{ping:"))
        peer.send("{pong:" + e.text.substr(6));
      if (!host && e.text == "{pong:" + std::to_string(pingId) + "}" &&
          pending) {
        latency.push_back(ms(Clock::now() - ping));
        pending = false;
      }
      if (!host && e.text == "{done}") {
        report();
        if (int(received.size()) != count || latency.size() < 5)
          return 3;
        running = false;
        peer.send("{advance}");
      }
      if (host && e.text == "{advance}") {
        for (int i = 0; i < count; i++)
          peer.remove(100 * (phase + 1) + i + 1);
#ifdef _WIN32
        windows.clear();
#endif
        if (++phase == 3) {
          peer.send("{finished}");
          finished = true;
          start = Clock::now();
        } else {
          begin();
          peer.send("{phase:" + std::to_string(phase) + "}");
        }
      }
      if (!host && e.text == "{finished}") {
        peer.send("{bye}");
        std::this_thread::sleep_for(300ms);
        std::cout << "released_rss_kib=" << rssKiB() << std::endl;
        return 0;
      }
      if (host && finished && e.text == "{bye}") {
        std::cout << "released_rss_kib=" << rssKiB() << std::endl;
        return 0;
      }
    }
    if (running && host) {
#ifdef _WIN32
      if (windows.empty()) {
        for (int i = 0; i < count; i++) {
          windows.push_back(std::make_unique<CaptureFixture>());
          if (!peer.publish(100 * (phase + 1) + i + 1))
            return 4;
        }
      }
      if (Clock::now() - lastTick > 65ms) {
        lastTick = Clock::now();
        ++tick;
        for (int i = 0; i < count; i++) {
          auto track = 100 * (phase + 1) + i + 1;
          if (i < active || tick < 12) {
            if (tick % 15 == 0)
              windows[i]->color((tick / 15) % 2);
            windows[i]->poll([&](int w, int h, const uint8_t *p, int pitch) {
              peer.push(track, w, h, p, pitch);
              ++frames;
              received.insert(track);
            });
          } else if (tick % 8 == 0)
            peer.repeat(track);
        }
      }
#endif
      if (Clock::now() - start > 8s) {
        report();
        running = false;
        peer.send("{done}");
      }
    }
    if (!host) {
      for (auto &f : peer.frames())
        if (running && f.track / 100 == uint64_t(phase + 1)) {
          ++frames;
          received.insert(f.track);
        }
      if (running && !pending && Clock::now() - ping > 200ms) {
        ping = Clock::now();
        pending = true;
        peer.send("{ping:" + std::to_string(++pingId) + "}");
      }
    }
    std::this_thread::sleep_for(5ms);
  }
  return 5;
}
