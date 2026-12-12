// Local video and control-plane soak. No screen capture or input.
#include "peer.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <mach/mach.h>
#include <string_view>
#include <thread>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
static long long rssKiB() {
  mach_task_basic_info_data_t info{};
  mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
  return task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info,
                   &count) == KERN_SUCCESS
             ? info.resident_size / 1024
             : -1;
}

int main(int argc, char **argv) {
  if (argc != 3)
    return 1;
  int hours = 0, interval = 0;
  auto read = [](std::string_view s, int &n) {
    auto r = std::from_chars(s.data(), s.data() + s.size(), n);
    return r.ec == std::errc{} && r.ptr == s.data() + s.size();
  };
  if (!read(argv[1], hours) || !read(argv[2], interval) || hours < 0 ||
      hours > 72 || interval < 3 || interval > 3600)
    return 1;
  const auto runtime =
      hours ? std::chrono::seconds(hours * 3600) : std::chrono::seconds(14);
  const auto step = std::chrono::seconds(interval);
  setvbuf(stdout, nullptr, _IOLBF, 0);
  const auto start = Clock::now();
  zeph::Peer host(true, "127.0.0.1:48744"), viewer(false, "127.0.0.1:48744");
  bool connected = false;
  std::string a, b, waiting;
  uint64_t track = 128;
  int received = 0, stale = 0, pings = 0, seen = 0, swaps = 0, pushed = 0;
  auto since = start, paint = start, ping = start, last = start, report = start;
  const int w = 320, h = 180;
  std::vector<uint8_t> pixels(w * h * 4);
  std::vector<double> samples;
  double worst{};
  auto stats = [&](bool done) {
    auto elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    std::sort(samples.begin(), samples.end());
    auto percentile = [&](double x) {
      return samples.empty() ? -1.
                             : samples[std::min(samples.size() - 1,
                                                size_t(samples.size() * x))];
    };
    std::printf(
        "done=%d seconds=%.3f swaps=%d sent=%d received=%d stale=%d pings=%d "
        "rss_kib=%lld cpu_s=%.3f p50=%.3f p95=%.3f p99=%.3f worst_ms=%.3f\n",
        done, elapsed, swaps, pushed, received, stale, pings, rssKiB(),
        double(clock()) / CLOCKS_PER_SEC, percentile(.50), percentile(.95),
        percentile(.99), worst);
    samples.clear();
  };
  auto restart = [&] {
    since = Clock::now();
    seen = 0;
    for (size_t i = 0; i < pixels.size(); i += 4) {
      pixels[i] = (track % 2) ? 0 : 230;
      pixels[i + 2] = (track % 2) ? 230 : 0;
      pixels[i + 3] = 255;
    }
    return host.publish(track);
  };
  while (true) {
    auto now = Clock::now();
    for (auto peer : {&host, &viewer})
      for (auto e : peer->poll()) {
        if (e.kind == zeph::Event::Pair)
          (peer == &host ? a : b) = e.text;
        if (e.kind == zeph::Event::Fault) {
          std::puts("peer fault");
          return 2;
        }
        if (e.kind == zeph::Event::Open && peer == &host) {
          if (connected || !restart())
            return 3;
          connected = true;
        }
        if (e.kind != zeph::Event::Control)
          continue;
        if (peer == &host) {
          if (!host.send(e.text))
            return 4;
          continue;
        }
        if (waiting.empty() || e.text != waiting)
          return 5;
        double value =
            std::chrono::duration<double, std::milli>(Clock::now() - ping)
                .count();
        samples.push_back(value);
        worst = std::max(worst, value);
        ++pings;
        waiting.clear();
      }
    if (connected && now - paint >= 250ms) {
      paint = now;
      ++pushed;
      for (size_t i = 1; i < pixels.size(); i += 4)
        pixels[i] = (pushed % 2) * 62;
      host.push(track, w, h, pixels.data(), 4 * w);
    }
    for (const auto &frame : viewer.frames()) {
      if (frame.track != track) {
        ++stale;
        continue;
      }
      if (frame.width != w || frame.height != h ||
          frame.bgra.at(track % 2 ? 2 : 0) < 155)
        return 6;
      ++seen;
      ++received;
      last = now;
    }
    if (connected && waiting.empty() && now - ping >= 500ms) {
      waiting = "{\"ping\":" + std::to_string(pings + 1) + "}";
      ping = now;
      if (!viewer.send(waiting))
        return 7;
    }
    if (now - start >= 10s && (a.empty() || a != b || !pings ||
                               now - last >= 10s || now - ping >= 10s)) {
      stats(false);
      return 8;
    }
    if (now - start >= runtime && seen)
      break;
    if (now - start > runtime + 12s)
      return 9;
    if (connected && seen && now - since >= step &&
        now + 1s < start + runtime) {
      host.remove(track++);
      ++swaps;
      if (!restart())
        return 10;
    }
    if ((report == start && seen && pings) || now - report >= 60s) {
      stats(false);
      report = now;
    }
    std::this_thread::sleep_for(15ms);
  }
  stats(true);
  return received && pings && a == b &&
                 swaps >= int(runtime.count() / interval) - 1
             ? 0
             : 11;
}
