#pragma once
// Included by load_test.cpp to reuse monotonic and per-process counters.
namespace video_test {
using namespace zeph;
constexpr int width = 1920, height = 1080, hz = 30, frames = 900;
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
  const uint8_t *draw(unsigned sequence) {
    for (int i = 0; i < 10; ++i)
      for (int y = 10; y < 76; ++y)
        std::fill_n(&image[y * width + 32 + 112 * i], 88,
                    sequence & (1u << i) ? 0xfffafafa : 0xff050505);
    // Advancing chart embedded in the same synthetic text page.
    for (int y = 224; y < 864; ++y) {
      auto line = &image[width * y + 300];
      auto bar = 100 + (sequence * 13 + 19 * ((y - 224) / 32)) % 1088;
      std::fill_n(line, bar, (y % 32 < 27) ? 0xff378ad0 : 0xff123751);
      std::fill(line + bar, line + 1216, 0xff263451);
    }
    return reinterpret_cast<const uint8_t *>(image.data());
  }
  static int read(const Frame &frame) {
    if (frame.width != width || frame.height != height ||
        frame.bgra.size() != width * height * 4)
      return -1;
    int value = 0;
    for (int i = 0; i < 10; ++i) {
      auto b = frame.bgra[4 * (42 * width + 72 + 112 * i)];
      if (b > 85 && b < 170)
        return -1;
      if (b >= 170)
        value |= 1 << i;
    }
    return value;
  }
};
// Host sends the same 900 frames in both runs. Viewer waits for a zero marker
// to arm the measurement, then a fresh marker per submitted frame.
int compare(bool host, const std::string &address, bool hardware) try {
  Peer p(host, address);
  const uint64_t track = 9603;
  const auto format = hardware ? VideoCodec::HardwareAvc : VideoCodec::VP8;
  auto fail = [](const std::string &s) { throw std::runtime_error(s); };
  auto send = [&](const std::string &s) {
    if (!p.send(s))
      fail("control");
  };
  std::unique_ptr<Chart> chart;
  if (host)
    chart = std::make_unique<Chart>();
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
  auto launch = [&] {
    first = prev = Clock::now();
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
              << " submitted_or_unique=" << count << " last=" << last
              << " invalid=" << invalid << " backwards=" << backwards
              << " elapsed_s=" << duration << " cpu_s=" << time
              << " cpu_pct=" << time * 100 / duration << " peak_kib=" << high
              << " rtc_frames=" << current.frames - baseline.frames
              << " avg_codec_ms=" << current.codecMs
              << " rtp_bytes=" << current.bytes - baseline.bytes
              << " frame_p95_ms="
              << (spacing.empty() ? 0. : spacing[spacing.size() * 95 / 100])
              << " longest_ms=" << (spacing.empty() ? 0. : spacing.back())
              << std::endl;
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
      if (e.kind == Event::Open && host) {
        if (!p.publish(track, format))
          fail("publish");
        opened = true;
        warmup = Clock::now();
      }
      if (e.kind == Event::Control) {
        if (host && e.text == "{go}" && !running) {
          launch();
        } else if (host && e.text == "{done}" && stopped) {
          send("{ok}");
          std::this_thread::sleep_for(250ms);
          return 0;
        } else if (!host && e.text == "{stop}" && running) {
          stopped = true;
          warmup = Clock::now();
        } else if (!host && e.text == "{ok}" && complete)
          return 0;
        else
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
        p.push(track, width, height, chart->draw(0), width * 4);
        next = now + 66ms;
      }
    }
    if (host && running && !stopped) {
      if (!configured)
        fail("encoding parameters");
      if (count < frames && ms(now - first) >= 1000. * count / hz) {
        last = ++count;
        p.push(track, width, height, chart->draw(count), width * 4);
      }
      if (count == frames && now >= first + 30s) {
        stopped = true;
        report();
        send("{stop}");
      }
    }
    if (!host) {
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
        if (count)
          spacing.push_back(ms(now - prev));
        ++count;
        prev = now;
        last = n;
      }
      if (stopped && !complete && now >= warmup + 300ms) {
        report();
        complete = true;
        send("{done}");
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
