// A full-size synthetic page stops changing after a reduced VP8 preview.
// Exercise the real capture buffer, RTP encoder and decoder on loopback.
// No windows, OS input, capture devices, desktop session or external peer.
#include "frame-pacing.h"
#include "peer.h"
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace zeph;
using namespace std::chrono_literals;
constexpr int width = 2560, height = 1440;
constexpr int steps = 18;
constexpr uint64_t id = 6172;
void require(bool ok, const char *what) {
  if (!ok)
    throw std::runtime_error(what);
}
struct Page {
  Bytes pixels;
  Page() : pixels(size_t(width) * (height + steps * 5) * 4, 255) {
    for (int y = 0; y < height + steps * 5; ++y)
      for (int x = 0; x < width; ++x) {
        auto p = pixels.data() + (y * width + x) * 4;
        const bool ink = y % 38 < 15 && (x / 15 + y / 38) % 21 < 11;
        p[0] = ink ? 92 : 249;
        p[1] = ink ? 53 : 248;
        p[2] = ink ? 22 : 242;
      }
  }
  void send(Peer &peer, int step, bool preview) {
    auto page = pixels.data() + 5 * step * width * 4;
    // Every later page starts farther down, so the previous marker is
    // either overwritten or above the current viewport.
    for (int y = 0; y < 96; ++y)
      for (int x = 0; x < width; ++x) {
        const int bit = 16 * x / width;
        auto p = page + (y * width + x) * 4;
        p[0] = p[1] = p[2] =
            (((step >> (bit % 8)) & 1) != (bit >= 8)) ? 245 : 16;
      }
    peer.push(id, width, height, page, width * 4, preview);
  }
};
int marker(const Frame &frame) {
  require(frame.track == id && frame.width >= 640 && frame.height >= 360 &&
              frame.bgra.size() == size_t(frame.width) * frame.height * 4,
          "invalid frame");
  int value = 0;
  for (int bit = 0; bit < 16; ++bit) {
    const int x = (2 * bit + 1) * frame.width / 32;
    const int y = 48 * frame.height / height;
    value |= (frame.bgra[4 * (y * frame.width + x)] > 127) << bit;
  }
  require(((value >> 8) ^ (value & 255)) == 255, "unreadable marker");
  return value & 255;
}
} // namespace

void previewSession(Peer &sender, Peer &receiver, bool relay) {
  Page page;
  bool route[2]{};
  SendWindow queue;
  CapturePacing pacing;
  double rttMs = -1, peakMs = -1;
  auto opened = FrameClock::time_point{};
  bool early = false;
  bool published = false, configured = false, warm = false, encoded = false;
  auto start = FrameClock::now(), nextFrame = start, nextStats = start;
  auto submitted = start, nativeAt = start;
  int step = 0, previews = 0, attempts = 0, skipped = 0;
  bool closing = false, sentReply = false;
  ScrollBurst burst;
  while (FrameClock::now() - start < 12s) {
    for (auto *peer : {&sender, &receiver}) {
      for (const auto &e : peer->poll()) {
        if (e.kind == Event::Fault)
          throw std::runtime_error(e.text);
        if (e.kind == Event::Signal) {
          auto &other = peer == &sender ? receiver : sender;
          require(relay && other.acceptSignal(e.text), "invalid preview signal");
        }
        if (relay && e.kind == Event::Route) {
          require(e.text.substr(0, e.text.find(' ')) == "relay/udp",
                  "unexpected TURN preview route");
          route[peer == &sender] = true;
        }
        if (e.kind == Event::Control) {
          if (peer == &sender && closing && e.text == "{received}") {
            require(sender.finish("{bye}"), "sender finish");
            sentReply = true;
          } else if (peer == &receiver && sentReply && e.text == "{bye}") {
            if (relay) {
              require(route[0] && route[1] && sender.udpRelay() && receiver.udpRelay(),
                      "unconfirmed preview relay");
              std::cout << "preview=relay/udp rtt_ms=" << rttMs
                        << " short_send_peak_ms=" << peakMs << std::endl;
            }
            std::cout << "preview=closed" << std::endl;
            return;
          } else
            throw std::runtime_error("unexpected control");
        }
        if (peer == &sender && e.kind == Event::Open) {
          require(peer->publish(id, VideoCodec::VP8, true), "publish");
          published = true;
          opened = FrameClock::now();
        }
      }
    }
    if (closing) {
      std::this_thread::sleep_for(2ms);
      continue;
    }
    const auto now = FrameClock::now();
    if (published && !configured)
      configured = sender.configureVideo(id, 30, 4200, false);
    if (published && now >= nextStats) {
      for (auto &s : sender.statistics()) {
        if (s.track != id || !s.frames || s.implementation != "libvpx")
          continue;
        encoded = true;
        const auto mean = queue.observe(s.packets, s.packetDelayMs, s.sampled, now);
        pacing.sender(mean, now);
        peakMs = std::max(peakMs, mean);
        if (s.rttMs > 0)
          rttMs = s.rttMs;
      }
      nextStats = now + SendWindow::period;
    }
    const bool eligible = pacing.limit(30, now) == 30;
    const bool retry = burst.takeNativeRetry(now, eligible);
    if (published && (now >= nextFrame || retry)) {
      if (!warm || !configured || now - opened < 1700ms) {
        page.send(sender, 0, false);
        nextFrame = now + 100ms;
      } else if (step < steps) {
        // Use the non-local UDP presentation policy over an isolated path.
        // The first two changes are native. Nothing is captured after step 18.
        burst.input(true, now);
        page.send(sender, ++step, burst.reduce(now, width, height, true, false, false));
        submitted = now;
        nextFrame = now + 33ms;
      } else if (!burst.reduce(now, width, height, true, false, false)) {
        sender.repeat(id);
        if (++attempts == 1)
          nativeAt = now;
        if (attempts == 2)
          early = retry;
        burst.submitted(now, attempts == 1, eligible);
        nextFrame = now + videoRepeatDelay(false, false, false);
      }
    }
    for (const auto &frame : receiver.frames()) {
      const int seen = marker(frame);
      const bool full = frame.width == width && frame.height == height;
      if (seen == 0)
        warm |= full;
      if (!full) {
        if (seen == steps)
          ++previews;
        continue;
      }
      if (seen != steps)
        continue;
      const auto elapsed = std::chrono::duration<double, std::milli>(
          FrameClock::now() - submitted).count();
      require(previews && attempts, "missing final preview or native request");
      // Withhold exactly one output. This separates a dropped first redraw
      // from time spent encoding or transmitting the full-size frame.
      if (!skipped++) {
        std::cout << "preview=vp8 native_submit_ms="
                  << std::chrono::duration<double, std::milli>(nativeAt - submitted).count()
                  << " first_native_ms=" << elapsed << std::endl;
        continue;
      }
      require(encoded, "missing VP8 sender statistics");
      std::cout << "preview=vp8 native_after_drop_ms=" << elapsed
                << " attempts=" << attempts << " early=" << early
                << " marker=" << seen << std::endl;
      require(early || peakMs >= videoDelayThresholdMs, "missed uncongested retry");
      require(receiver.send("{received}"), "receiver acknowledgement");
      closing = true;
    }
    std::this_thread::sleep_for(2ms);
  }
  throw std::runtime_error("preview timeout");
}

int previewFixture(const std::string &address) try {
  require(address.starts_with("127.0.0.1:"), "loopback only");
  Peer sender(true, address), receiver(false, address);
  previewSession(sender, receiver, false);
  return 0;
} catch (const std::exception &e) {
  std::cerr << "preview failed: " << e.what() << std::endl;
  return 1;
}
