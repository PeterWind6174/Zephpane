#pragma once
#include "video_transfer.h"
#ifdef _WIN32
#include "../../endpoints/windows/host/media-scheduling.h"
#include <optional>
#endif
#include <cstdlib>
// Included by load_test.cpp to reuse monotonic and per-process counters.
namespace video_test {
using namespace zeph;
constexpr int width = 1920, height = 1080;
class Chart {
  std::vector<uint32_t> image;

public:
  Chart() : image(width * height, 0xffe8e8e8) {
    for (int y = 112; y < height; ++y)
      for (int x = 0; x < width; ++x) {
        unsigned tile = (x / 128 + 7 * (y / 108)) % 8;
        image[y * width + x] =
            (y % 23 == 0 || x % 128 == 0) ? 0xff908890
            : y % 23 < 10 && (x / 4 + y / 23) % 9 < 6 && x % 128 > 26
                ? 0xff20406a + tile * 0x060200
                : 0xffe0e7ef + tile * 0x020101;
      }
  }
  const uint8_t *draw(unsigned sequence, int marker) {
    for (int i = 0; i < 11; ++i)
      for (int y = 10; y < 76; ++y)
        std::fill_n(&image[y * width + 32 + 112 * i], 88,
                    sequence & (1u << i) ? 0xfffafafa : 0xff050505);
    // Separate from the frame counter. The complement rejects damaged tags.
    if (marker >= 0)
      for (int i = 0; i < 16; ++i)
        for (int y = 80; y < 108; ++y)
          std::fill_n(&image[y * width + 32 + 112 * i], 88,
                      ((marker >> (i % 8)) & 1) != (i >= 8) ? 0xfffafafa
                                                            : 0xff050505);
    // Advancing chart embedded in the same synthetic text page.
    for (int y = 224; y < 864; ++y) {
      auto line = &image[width * y + 300];
      auto bar = 100 + (sequence * 13 + 19 * ((y - 224) / 32)) % 1088;
      std::fill_n(line, bar, (y % 32 < 27) ? 0xff378ad0 : 0xff123751);
      std::fill(line + bar, line + 1216, 0xff263451);
    }
    return reinterpret_cast<const uint8_t *>(image.data());
  }
  static int read(const Frame &frame, bool marker = false) {
    if (frame.width != width || frame.height != height ||
        frame.bgra.size() != width * height * 4)
      return -1;
    int value = 0;
    for (int i = 0; i < (marker ? 16 : 11); ++i) {
      auto b = frame.bgra[4 * ((marker ? 94 : 42) * width + 72 + 112 * i)];
      if (b > 85 && b < 170)
        return -1;
      if (b >= 170)
        value |= 1 << i;
    }
    if (!marker)
      return value;
    return ((value & 255) ^ (value >> 8)) == 255 ? value & 255 : -1;
  }
  // This strip of the chart never changes. Include both sides of a
  // one-pixel line and distribute the remaining points over text and paper.
  // Sample after measuring each response, before any display scaling.
  struct Errors {
    uint64_t pixels{}, absolute{}, squared{}, over15{};
  };
  void compareStrip(const Frame &frame, Errors &sum) const {
    auto original = reinterpret_cast<const uint8_t *>(image.data());
    for (int row = 0; row < 64; ++row) {
      const int y = 112 + 14 * row;
      for (int column = 0; column < 24; ++column) {
        const int x = column < 3 ? 127 + column : (17 * column + 7 * row) % 296;
        const auto offset = 4 * (width * y + x);
        int peak = 0;
        for (int c = 0; c < 3; ++c) {
          const int d =
              std::abs(int(original[offset + c]) - frame.bgra[offset + c]);
          peak = std::max(peak, d);
          sum.absolute += d;
          sum.squared += d * d;
        }
        ++sum.pixels;
        sum.over15 += peak > 15;
      }
    }
  }
};
// Active runs use the same content hint as a controlling viewer. A synthetic
// command changes the next chart. Measure both the echo and that first changed
// image with the viewer's clock, without capturing a desktop or injecting
// input.
int compare(bool host, const std::string &address, bool hardware, bool active,
            int hz, bool paced, CopyTest copy) try {
  const int frames = hz * 30;
  DeviceKey key;
  Peer p(host, address, key);
  VideoTransfer traffic(host, copy);
#ifdef _WIN32
  std::optional<zeph::MediaSession> scheduling;
#endif
  const uint64_t track = 9603;
  const auto format = hardware ? VideoCodec::HardwareAvc : VideoCodec::VP8;
  auto fail = [](const std::string &s) { throw std::runtime_error(s); };
  auto send = [&](const std::string &s) {
    if (!p.send(s))
      fail("control");
  };
  std::unique_ptr<Chart> chart;
  if (host || paced)
    chart = std::make_unique<Chart>();
  Chart::Errors errors{};
  auto begin = Clock::now(), deadline = begin + 60s;
  auto warmup = begin, first = begin, prev = begin, next = begin,
       statsAt = begin;
  bool opened = false, configured = false, armed = false, running = false,
       stopped = false, complete = false;
  int count = 0, last = 0, ticks = 0, invalid = 0, backwards = 0;
  double cpu = 0;
  long long high = 0;
  StreamStats current{}, baseline{};
  std::vector<double> spacing;
  std::vector<unsigned> backlog;
  BacklogReport alerts;
  CapturePacing pacing;
  int messages = 0, submitted = 0, previous = -1000;
  std::vector<Clock::time_point> requested;
  std::vector<double> echoes, responses;
  std::vector<bool> measured;
  std::vector<double> windowEcho, windowDecode;
  // Only store local durations and chart indices. Joining the two logs
  // must not depend on the machines' wall clocks being synchronized.
  struct Push {
    int probe, frame;
    double waitMs, submitMs;
  };
  struct Seen {
    int probe, frame;
    unsigned extraMs;
  };
  std::vector<Push> pushes;
  std::vector<Seen> seen;
  auto receivedAt = begin;
  bool completeInterval = true;
  int marker = active ? 0 : -1, observed = 0, damaged = 0;
  auto probeAt = begin;
  auto launch = [&] {
    first = prev = Clock::now();
    probeAt = first + 250ms;
    cpu = cpuSeconds();
    running = true;
    baseline = current;
  };
  auto update = [&] {
    for (const auto &s : p.statistics())
      if (s.track == track)
        current = s;
    auto resident = rssKiB();
    high = std::max(high, resident);
  };
  auto report = [&] {
    auto duration = ms(Clock::now() - first) / 1000;
    auto time = cpuSeconds() - cpu;
    std::sort(spacing.begin(), spacing.end());
    std::cout << "result side=" << (host ? "host" : "viewer")
              << " codec=" << current.codec
              << " impl=" << current.implementation
              << " hardware=" << current.efficient
              << " submitted_or_unique=" << (host ? submitted : count)
              << " last=" << last << " invalid=" << invalid
              << " backwards=" << backwards << " elapsed_s=" << duration
              << " cpu_s=" << time << " cpu_pct=" << time * 100 / duration
              << " peak_kib=" << high
              << " rtc_frames=" << current.frames - baseline.frames
              << " avg_codec_ms=" << current.codecMs
              << " rtp_bytes=" << current.bytes - baseline.bytes
              << " frame_p95_ms="
              << (spacing.empty() ? 0. : spacing[spacing.size() * 95 / 100])
              << " longest_ms=" << (spacing.empty() ? 0. : spacing.back())
              << " hz=" << hz << " active=" << active << std::endl;
    std::sort(backlog.begin(), backlog.end());
    if (!host && paced)
      std::cout << "quality=strip pixels=" << errors.pixels
                << " absolute=" << errors.absolute
                << " squared=" << errors.squared << " over15=" << errors.over15
                << '\n';
    std::cout << "pacing active=" << paced << " messages=" << messages
              << " submitted=" << submitted << " backlog_p95="
              << (backlog.empty() ? 0 : backlog[backlog.size() * 95 / 100])
              << " backlog_peak=" << (backlog.empty() ? 0 : backlog.back())
              << std::endl;
    // Keep stdout off the measurement path. Print points before sorting
    // the per-probe vectors for the existing quantile summaries.
    if (paced && host) {
      for (const auto &point : pushes)
        std::cout << "point=host id=" << point.probe << " frame=" << point.frame
                  << " wait_ms=" << point.waitMs
                  << " submit_ms=" << point.submitMs << '\n';
    } else if (paced && echoes.size() == requested.size() &&
               seen.size() == requested.size()) {
      for (size_t i = 0; i < seen.size(); ++i)
        std::cout << "point=viewer id=" << seen[i].probe
                  << " frame=" << seen[i].frame
                  << " extra_ms=" << seen[i].extraMs
                  << " interval=" << measured[i] << " echo_ms=" << echoes[i]
                  << " decode_ms=" << responses[i] << '\n';
    }
    if (active && !host) {
      auto summarize = [&](const char *which, std::vector<double> &samples) {
        std::sort(samples.begin(), samples.end());
        auto pctl = [&](int percent) {
          return samples.empty() ? 0. : samples[samples.size() * percent / 100];
        };
        std::cout << "response kind=" << which << " issued=" << requested.size()
                  << " seen=" << samples.size()
                  << " missed=" << requested.size() - samples.size()
                  << " p50_ms=" << pctl(50) << " p95_ms=" << pctl(95)
                  << " p99_ms=" << pctl(99) << " damaged=" << damaged
                  << " rtt_ms=" << current.rttMs
                  << " buffer_ms=" << current.bufferMs
                  << " processing_ms=" << current.processingMs
                  << " lost=" << current.lost << std::endl;
      };
      summarize("echo", echoes);
      summarize("decode", responses);
      if (paced) {
        auto window = [&](const char *which, std::vector<double> &samples) {
          const auto n = std::count(measured.begin(), measured.end(), true);
          if (n < 30 || n != int(samples.size())) {
            completeInterval = false;
            return;
          }
          std::sort(samples.begin(), samples.end());
          std::cout << "interval=" << which << " begin_ms=4000 end_ms=18000"
                    << " seen=" << n << " p50_ms=" << samples[n / 2]
                    << " p95_ms=" << samples[n * 95 / 100]
                    << " p99_ms=" << samples[n * 99 / 100] << std::endl;
        };
        window("echo", windowEcho);
        window("decode", windowDecode);
      }
      // Let both peers finish the ordered shutdown so the sender does not
      // report a transport failure merely because the charts missed a probe.
    }
    if (count < frames / 2 || invalid || backwards || last < frames - 12 ||
        (host && count != frames))
      fail("frame sequence");
    if (current.codec != (hardware ? "video/H264" : "video/VP8") ||
        (hardware && (current.efficient != 1 ||
                      current.implementation !=
                          (host ? "MediaFoundation" : "VideoToolbox"))) ||
        (!hardware && current.implementation != "libvpx"))
      fail("unexpected codec path");
  };
  while (Clock::now() < deadline) {
    for (auto &e : p.poll()) {
      if (e.kind == Event::Fault)
        fail(e.text);
      if (e.kind == Event::Route)
        std::cout << "ice=" << e.text.substr(0, e.text.find(' ')) << std::endl;
      if (e.kind == Event::Open) {
        std::cout << "local=" << key.publicId() << " accepted=" << p.remoteKey()
                  << std::endl;
        traffic.open(p);
      }
      if (e.kind == Event::Open && host) {
#ifdef _WIN32
        scheduling.emplace();
#endif
        if (!p.publish(track, format, active))
          fail("publish");
        opened = true;
        warmup = Clock::now();
      }
      if (e.kind == Event::Control) {
        if (host && e.text == "{go}" && !running) {
          launch();
        } else if (active && running && host && marker < 255 &&
                   e.text == "{probe-" + std::to_string(marker + 1) + "}") {
          receivedAt = Clock::now();
          send("{echo-" + std::to_string(++marker) + "}");
        } else if (paced && running && host && e.text.starts_with("{lag-") &&
                   e.text.ends_with("}")) {
          unsigned lag{};
          auto end = e.text.data() + e.text.size() - 1;
          auto parsed = std::from_chars(e.text.data() + 5, end, lag);
          if (parsed.ec != std::errc{} || parsed.ptr != end || lag > 5000)
            fail("delay feedback");
          pacing.feedback(lag, Clock::now());
          ++messages;
        } else if (active && running && !host &&
                   echoes.size() < requested.size() &&
                   e.text ==
                       "{echo-" + std::to_string(echoes.size() + 1) + "}") {
          echoes.push_back(ms(Clock::now() - requested[echoes.size()]));
          if (measured[echoes.size() - 1])
            windowEcho.push_back(echoes.back());
        } else if (host && e.text == "{done}" && stopped) {
          traffic.verify();
          if (!p.finish("{ok}"))
            fail("finish host");
          return 0;
        } else if (!host && e.text == "{stop}" && running) {
          stopped = true;
          warmup = Clock::now();
        } else if (!host && e.text == "{ok}" && complete) {
          if (active &&
              (requested.size() < 60 || echoes.size() != requested.size() ||
               responses.size() != requested.size() || damaged ||
               !completeInterval))
            fail("probe coverage");
          return 0;
        } else
          fail("unexpected control");
      }
    }
    auto now = Clock::now();
    if (now >= statsAt) {
      update();
      statsAt = now + 250ms;
      if (running && !stopped && ms(now - first) >= 1000 * (ticks + 1)) {
        ++ticks;
        std::cout << "second=" << ticks << " count=" << count
                  << " cpu_s=" << cpuSeconds() - cpu << " rss_kib=" << rssKiB()
                  << " frames=" << current.frames << " bytes=" << current.bytes
                  << " codec=" << current.codec
                  << " impl=" << current.implementation
                  << " power=" << current.efficient << std::endl;
      }
    }
    if (host && opened && !running) {
      if (!configured)
        configured = p.configureVideo(track, hz, 12000, true);
      if (now - warmup > 12s)
        fail("no negotiated keyframe");
      if (now >= next) {
        p.push(track, width, height, chart->draw(0, marker), width * 4);
        next = now + 66ms;
      }
    }
    if (host && running && !stopped) {
      if (!configured)
        fail("encoding parameters");
      if (count < frames && ms(now - first) >= 1000. * count / hz) {
        last = ++count;
        if (!paced || count == frames ||
            (count - previous) * int(pacing.limit(hz, now)) >= hz) {
          const auto started = Clock::now();
          p.push(track, width, height, chart->draw(count, marker), width * 4);
          if (paced && marker &&
              (pushes.empty() || pushes.back().probe != marker))
            pushes.push_back({marker, count, ms(started - receivedAt),
                              ms(Clock::now() - started)});
          previous = count;
          ++submitted;
        }
      }
      if (count == frames && now >= first + 30s) {
        stopped = true;
        report();
        send("{stop}");
      }
    }
    if (!host) {
      if (running && !stopped)
        traffic.tick(ms(now - first));
      if (active && running && !stopped && now >= probeAt &&
          now < first + 28s) {
        measured.push_back(paced && now >= first + 4s && now < first + 18s);
        if (measured.back())
          traffic.probe();
        requested.push_back(Clock::now());
        send("{probe-" + std::to_string(requested.size()) + "}");
        probeAt = now + 397ms;
      }
      for (auto &frame : p.frames()) {
        if (frame.track != track)
          fail("track");
        auto n = Chart::read(frame);
        if (!armed) {
          if (!n && !current.implementation.empty()) {
            armed = true;
            send("{go}");
          }
          continue;
        }
        if (n < 0 || n > frames) {
          ++invalid;
          continue;
        }
        if (n < last)
          ++backwards;
        if (n <= last)
          continue;
        if (!running)
          launch();
        backlog.push_back(frame.backlogMs);
        if (paced && !stopped && alerts.due(frame.backlogMs, now)) {
          send("{lag-" + std::to_string(frame.backlogMs) + "}");
          ++messages;
        }
        if (active) {
          int visible = Chart::read(frame, true);
          if (visible < observed || visible > int(requested.size()))
            ++damaged;
          else if (visible > observed) {
            observed = visible;
            responses.push_back(ms(Clock::now() - requested[visible - 1]));
            if (paced)
              seen.push_back({visible, n, frame.backlogMs});
            if (measured[visible - 1])
              windowDecode.push_back(responses.back());
          }
        }
        if (paced)
          chart->compareStrip(frame, errors);
        if (count)
          spacing.push_back(ms(now - prev));
        ++count;
        prev = now;
        last = n;
      }
      if (stopped && !complete && now >= warmup + 300ms) {
        report();
        traffic.verify();
        complete = true;
        if (!p.finish("{done}"))
          fail("finish viewer");
      }
    }
    if (!host && now - begin > 24s && !armed)
      fail("no valid frame");
    std::this_thread::sleep_for(1ms);
  }
  fail("comparison timeout");
  return 2;
} catch (const std::exception &e) {
  std::cerr << "comparison failed: " << e.what() << std::endl;
  return 1;
}
} // namespace video_test
