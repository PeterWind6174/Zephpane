// Synthetic Windows host / Mac viewer. No window system, device input,
// clipboard, sound or desktop capture. Only generated pixels and counters.
#include "frame-pacing.h"
#include "input-pulse.h"
#include "peer.h"
#include "process_metrics.h"
#include "video-policy.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <map>
#include <sstream>
#include <thread>
using namespace std::chrono_literals;

namespace {
using Time = Clock::time_point;
void check(bool ok, const char *why) {
  if (!ok)
    throw std::runtime_error(why);
}
enum class ExitSide { Neither, Host, Viewer };
struct Profile {
  std::chrono::milliseconds period;
  unsigned phases;
  int width, height;
  unsigned focusRate, otherRate;
  bool simulate;
  bool bothDirections{};
  ExitSide abrupt{ExitSide::Neither};
  bool fifo{};
  bool office{};
  bool traceMarkers{};
};
int64_t utcMilliseconds() {
  // Only for correlating diagnostics with other processes. All timeouts
  // and latency measurements use the monotonic clock.
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}
struct Sample {
  std::vector<double> data;
  void add(Time a, Time b) { data.push_back(ms(b - a)); }
  void log(const char *label) {
    if (data.empty())
      return;
    std::sort(data.begin(), data.end());
    std::cout << " " << label << "_n=" << data.size() << " " << label
              << "_p50=" << data[data.size() / 2] << " " << label
              << "_p95=" << data[data.size() * 95 / 100] << " " << label
              << "_peak=" << data.back();
    data.clear();
  }
};

// The top four rows of tiles encode a track tag, a command tag, and
// their complements. Reject damaged tags before matching any response.
struct Window {
  uint64_t track{}, count{};
  bool configured{}, active{};
  int width{}, height{};
  bool avc{}, verified{}, shown{};
  zeph::CaptureCadence cadence;
  Time last{};
  std::vector<uint32_t> pixels;
  const uint8_t *draw(int w, int h, uint16_t tag) {
    if (pixels.empty())
      pixels.resize(w * h, 0xffeaf2f9);
    for (int row = 0; row < 4; ++row) {
      auto word = row < 2 ? uint16_t(track) : tag;
      for (int bit = 0; bit < 16; ++bit) {
        auto bright = ((word >> bit) ^ row) & 1;
        for (int y = 0; y < 16; ++y)
          std::fill_n(pixels.data() + w * (row * 16 + y) + 20 * bit, 20,
                      bright ? 0xfff8f8f8 : 0xff060606);
      }
    }
    for (int y = 80; y < h - 16; ++y) {
      auto *line = pixels.data() + y * w;
      const auto n = (13 * count + 17 * (y / 24)) % (w - 16);
      std::fill_n(line, n, y % 24 < 20 ? 0xff4b81d1 : 0xff336093);
      std::fill(line + n, line + w, 0xffeaf2f9);
    }
    return reinterpret_cast<const uint8_t *>(pixels.data());
  }
  static uint16_t read(const zeph::Frame &frame, int y) {
    uint16_t tag = 0;
    for (int bit = 0; bit < 16; ++bit) {
      auto index = ((y + 8) * frame.width + bit * 20 + 10) * 4;
      int a = frame.bgra[index], b = frame.bgra[index + 16 * frame.width * 4];
      check(std::abs(a - b) > 96, "damaged window tag");
      if (a > b)
        tag |= uint16_t(1u << bit);
    }
    return tag;
  }
};

struct Endpoint {
  bool host;
  Profile config;
  zeph::DeviceKey key;
  zeph::Peer peer;
  zeph::ControlGate gate;
  zeph::InputPulse pulse;
  zeph::ViewerPulse viewerPulse;
  std::array<Time, 64> sent{};
  std::vector<Window> windows;
  Sample echo, change, gap, queued, submitted;
  Sample avcChange, vp8Change;
  Time nextStats{};
  std::map<uint16_t, Time> commands;
  std::deque<std::string> delayed;
  Time start{}, since{}, thaw{};
  uint64_t serial{6100}, oldVersion{}, actions{}, accepted{}, rejected{},
      pauses{}, crossed{}, skipped{}, frames{};
  // Only the latest command is drawn on the next active-window frame.
  // Count each accepted command once even when its 16-bit picture tag wraps.
  uint64_t drawn{}, replaced{};
  bool awaitingDraw{};
  uint16_t tag{};
  unsigned phase{}, holds{}, recoveries{};
  unsigned beforeReady{};
  bool delayedDownlink{};
  Time lastReturn{}, holdStart{};
  Time lastTick{}, lastFrame{};
  unsigned timeoutMs{};
  bool paired{}, opening{true}, closing{}, done{}, retried{};
  double cpu{};
  Endpoint(bool h, Profile p, const std::string &address)
      : host(h), config(p), peer(host, address, key) {}
  void trace(const char *event, uint64_t id, Time now) const {
    if (!config.traceMarkers)
      return;
    // Only this short synthetic profile can use the picture tag as a unique
    // identifier. The eight and twelve hour profiles deliberately wrap it.
    check(id && id <= UINT16_MAX, "marker trace wrapped");
    std::cout << "mark=" << event << " id=" << id
              << " elapsed_ms=" << uint64_t(ms(now - start)) << '\n';
  }
  void monitor(Time &previous, Time now, const char *label, unsigned limit) {
    if (previous != Time{} &&
        now - previous >= std::chrono::milliseconds(limit))
      std::cout << "gap=" << label << " span_ms=" << ms(now - previous)
                << " end_utc_ms=" << utcMilliseconds() << " phase=" << phase
                << std::endl;
    previous = now;
  }
  void send(char code, uint64_t a = 0, uint64_t b = 0, uint64_t c = 0,
            uint64_t confirmed = 0, unsigned ttl = 0) {
    auto payload = std::string("{") + code + " " + std::to_string(a) + " " +
                   std::to_string(b) + " " + std::to_string(c) + " " +
                   std::to_string(confirmed) + " " + std::to_string(ttl) + "}";
    if (thaw != Time{}) {
      check(delayed.size() < 128, "delayed control bound");
      delayed.push_back(payload);
    } else
      check(peer.send(payload), "send control");
  }
  void inspectCodecs(Time now) {
    if (!config.office || now < nextStats)
      return;
    nextStats = now + 500ms;
    for (const auto &s : peer.statistics()) {
      if (!s.frames || s.codec.empty() || s.implementation.empty())
        continue;
      auto w = std::find_if(windows.begin(), windows.end(),
                            [&](auto &win) { return win.track == s.track; });
      if (w == windows.end())
        continue;
      check(w->avc ? s.codec == "video/H264" && s.efficient == 1 &&
                         s.implementation ==
                             (host ? "MediaFoundation" : "VideoToolbox")
                   : s.codec == "video/VP8" && s.implementation == "libvpx",
            "wrong window codec");
      if (!w->verified) {
        std::cout << "verified=" << w->track << " phase=" << phase
                  << " hz=" << config.focusRate << " width=" << w->width
                  << " height=" << w->height << " codec=" << s.codec
                  << " impl=" << s.implementation << std::endl;
        w->verified = true;
      }
    }
  }
  void report(Time now) {
    check(!windows.empty(), "missing phase");
    uint64_t count = 0, minimum = UINT64_MAX;
    for (auto &win : windows) {
      check(!config.office || win.verified, "missing codec confirmation");
      check(!host || win.configured, "missing sender parameter confirmation");
      count += win.count;
      minimum = std::min(minimum, win.count);
    }
    frames += count;
    std::cout << "phase=" << phase << " windows=" << windows.size()
              << " end_utc_ms=" << utcMilliseconds()
              << " seconds=" << ms(now - start) / 1000 << " count=" << count
              << " min=" << minimum << " total=" << frames
              << " stale=" << skipped << " accepted=" << accepted
              << " rejected=" << rejected << " obsolete=" << crossed
              << " pauses=" << pauses << " rss_kib=" << rssKiB()
              << " cpu_s=" << cpuSeconds() - cpu;
    echo.log("echo");
    change.log("decoded");
    if (config.office) {
      avcChange.log("avc");
      vp8Change.log("vp8");
    }
    gap.log("gap");
    if (host) {
      check(drawn + replaced + awaitingDraw == accepted, "marker accounting");
      std::cout << " mark_drawn=" << drawn << " mark_replaced=" << replaced
                << " mark_waiting=" << unsigned(awaitingDraw);
      std::cout << " order=" << (config.fifo ? "fifo" : "focus");
      queued.log("queued");
      submitted.log("submitted");
    }
    std::cout << std::endl;
    check(minimum >= 2, "starved track");
  }
  void advance(unsigned step, Time now) {
    if (!windows.empty()) {
      check(step == phase + 1, "wrong phase");
      report(now);
    } else
      check(step == 0, "initial phase");
    phase = step;
    since = now;
    if (phase >= 3) {
      auto &slot = windows[(phase - 3) % 9];
      if (host) {
        // Retire a publication with work still queued. Completion must not
        // apply to the replacement or keep the retired publication alive.
        peer.updateVideo(slot.track, 15, 1000, true);
        peer.remove(slot.track);
        check(!peer.updatingVideo(slot.track) &&
                  peer.updateVideo(slot.track, 15, 1000, true) == false, "retired sender");
      }
      slot = {};
    }
    windows.resize(phase == 0 ? 1 : phase == 1 ? 3 : 9);
    for (auto &win : windows) {
      win.count = 0;
      win.last = {};
      win.verified = false;
      if (win.track)
        continue;
      win.track = ++serial;
      const bool large = config.office && &win == &windows.front();
      win.width = large ? 1920 : config.width;
      win.height = large ? 1080 : config.height;
      win.avc = config.office &&
                zeph::preferAvc(zeph::CodecChoice::Automatic, win.width,
                                win.height, true, false, 0);
      if (host)
        check(peer.publish(win.track,
                           win.avc ? zeph::VideoCodec::HardwareAvc
                                   : zeph::VideoCodec::VP8,
                           true),
              "publish");
    }
    if (host)
      send('T', phase);
  }
  void link(Time now) {
    bool wasHeld = gate.waitingForLink();
    auto token = pulse.poll(gate, uint64_t(ms(now - start)));
    if (gate.waitingForLink() && !wasHeld) {
      holdStart = now;
      std::cout << "host_hold=1 utc_ms=" << utcMilliseconds() << std::endl;
    }
    if (!token)
      return;
    sent[token % sent.size()] = now;
    send('P', token, gate.version(), gate.waitingForLink(), pulse.confirmed(),
         pulse.timeoutMs());
  }
  void watch(Time now, uint64_t token = 0, uint64_t confirmed = 0,
             unsigned ttl = 0) {
    bool held = viewerPulse.waiting();
    auto stamp = uint64_t(ms(now - start));
    if (token)
      viewerPulse.observe(stamp, token, confirmed, ttl);
    else
      viewerPulse.poll(stamp);
    if (held != viewerPulse.waiting()) {
      if (!held)
        holdStart = now;
      if (held)
        ++recoveries;
      else
        ++holds;
      std::cout << "viewer_hold=" << !held << " elapsed_ms=" << stamp
                << " utc_ms=" << utcMilliseconds() << " remote_token=" << token
                << std::endl;
    }
  }
  void probe(uint64_t token, uint64_t version, bool held, Time now,
             uint64_t confirmed, unsigned ttl) {
    watch(now, token, confirmed, ttl);
    if (config.simulate && !oldVersion && token >= 5 && !held) {
      oldVersion = version;
      thaw = now + 3s; // queue only this fixture's outgoing control for 3s
    }
    send('E', token);
    if (held || viewerPulse.waiting()) {
      ++pauses;
      return;
    }
    // The viewer cannot click a surface before it has an image. Keep the
    // heartbeat live during codec startup, but never queue/replay input.
    if (config.office && !actions) {
      if (windows.empty() || !windows.front().shown) {
        ++beforeReady;
        return;
      }
      std::cout << "first_command_ms=" << ms(now - start)
                << " pre_video_pulses=" << beforeReady << std::endl;
    }
    if (oldVersion && !retried && version != oldVersion && thaw == Time{}) {
      // One additional obsolete action AFTER a fresh generation is visible.
      send('C', oldVersion, ++actions, 1);
      retried = true;
    }
    if (!uint16_t(++actions))
      ++actions;
    send('C', version, actions, thaw != Time{});
    if (thaw == Time{}) {
      trace("send", actions, now);
      commands[uint16_t(actions)] = now;
    }
    std::erase_if(commands,
                  [&](auto &item) { return now - item.second > 20s; });
  }
  void finish() {
    check(accepted > 0, "no fresh command");
    if (config.office && !host)
      for (const auto &[key, sentAt] : commands)
        std::cout << "pending=" << key << " issued_ms=" << ms(sentAt - start)
                  << std::endl;
    if (!host)
      check(decoded > 0 && (!config.simulate || afterRecovery > 0),
            "no matching decoded marker after recovery");
    if (config.simulate)
      check(crossed >= 2 && rejected >= crossed && pauses && retried,
            "missed stale-command or recovery check");
    if (config.simulate && !host)
      check(holds >= (config.bothDirections ? 2u : 1u) &&
                recoveries >= (config.bothDirections ? 2u : 1u),
            "missing viewer hold or recovery");
    if (!host) {
      const auto &stats = viewerPulse.stats();
      check(holds == stats.timeouts && recoveries == stats.recovered,
            "viewer timer accounting");
      std::cout << "timeouts=" << stats.timeouts
                << " recovered=" << stats.recovered
                << " longest_hold_ms=" << stats.longestHoldMs
                << " last_hold_ms=" << stats.lastHoldMs
                << " heartbeat_gap_ms=" << stats.maxGapMs << std::endl;
    }
    std::cout << "done=1 side=" << (host ? "host" : "viewer")
              << " phases=" << phase + 1 << " fresh=" << accepted
              << " discarded=" << crossed << " total=" << frames
              << " decoded=" << decoded << " after_recovery=" << afterRecovery
              << std::endl;
    done = true;
  }
  void control(const std::string &s, Time now) {
    check(!opening && s.size() <= 90, "bad control");
    std::istringstream in(s);
    char head, kind, tail;
    uint64_t a, b, c, confirmed;
    unsigned ttl;
    check((in >> head >> kind >> a >> b >> c >> confirmed >> ttl >> tail) &&
              head == '{' && tail == '}' && in.peek() == EOF,
          "control format");
    if (host) {
      if (kind == 'K' && closing) {
        finish();
        return;
      }
      if (!closing)
        link(now);
      if (kind == 'E') {
        bool wasHeld = gate.waitingForLink();
        if (pulse.echo(gate, a, uint64_t(ms(now - start)))) {
          if (wasHeld)
            std::cout << "host_hold=0 utc_ms=" << utcMilliseconds()
                      << std::endl;
          monitor(lastReturn, now, "echo", 800);
          timeoutMs = pulse.timeoutMs();
          echo.add(sent[a % sent.size()], now);
        }
      } else if (kind == 'C') {
        bool ok = gate.accepts(a);
        check(!c || !ok, "obsolete command crossed gate");
        if (ok) {
          check(uint16_t(b) != 0, "empty command tag");
          trace("accept", b, now);
          replaced += awaitingDraw;
          awaitingDraw = true;
          tag = uint16_t(b);
          ++accepted;
        } else {
          ++rejected;
          if (c) {
            ++crossed;
            if (!gate.paused())
              retried = true;
          }
        }
        if (gate.waitingForLink())
          ++pauses;
        if (!closing)
          send('A', ok, c);
      } else
        check(false, "unexpected host control");
    } else if (kind == 'T') {
      advance(unsigned(a), now);
    } else if (kind == 'P') {
      monitor(lastReturn, now, "heartbeat", 800);
      timeoutMs = ttl;
      probe(a, b, c != 0, now, confirmed, ttl);
    } else if (kind == 'A') {
      if (a)
        ++accepted;
      else
        ++rejected;
      crossed += b != 0;
    } else if (kind == 'D') {
      check(phase + 1 == config.phases && delayed.empty(), "early close");
      report(now);
      finish();
      check(peer.finish("{K 0 0 0 0 0}"), "close reply");
    } else
      check(false, "unexpected viewer control");
  }
  void publish(Time now) {
    if (closing)
      return;
    if (now - since >= config.period) {
      if (phase + 1 == config.phases) {
        report(now);
        // D is the host's final ordered message. Keep polling for K while
        // allowing the transport to drain on either side of the handshake.
        check(thaw == Time{} && delayed.empty(), "early host close");
        check(peer.finish("{D 0 0 0 0 0}"), "close request");
        closing = true;
        return;
      }
      advance(phase + 1, now);
    }
    link(now);
    const size_t front =
        (phase + size_t(ms(now - since) / 1800)) % windows.size();
    auto selected = windows.begin() + front;
    if (!selected->active)
      selected->cadence = {};
    const bool together =
        selected->cadence.due(now) &&
        std::any_of(windows.begin(), windows.end(), [&](const auto &win) {
          return &win != &*selected && win.cadence.due(now);
        });
    zeph::captureFirst(
        windows.begin(), windows.end(), config.fifo ? windows.end() : selected,
        [&](Window &win) {
          win.active = &win == &*selected;
          if (!win.cadence.due(now))
            return;
          if (together && win.active)
            queued.add(now, Clock::now());
          if (!win.configured && !peer.updatingVideo(win.track)) {
            const auto plan = zeph::chooseVideo(config.focusRate == 60 ? 2 : 0,
                                                true, false, 0, 0, false);
            win.configured = peer.updateVideo(win.track, config.focusRate,
                                               config.office ? plan.kbps : 2000,
                                               false).value_or(false);
          }
          auto w = win.width, h = win.height;
          peer.push(win.track, w, h, win.draw(w, h, win.active ? tag : 0),
                    w * 4);
          if (win.active && awaitingDraw) {
            trace("draw", tag, now);
            ++drawn;
            awaitingDraw = false;
          }
          if (together && win.active)
            submitted.add(now, Clock::now());
          monitor(lastFrame, now, "publish", 600);
          ++win.count;
          auto rate = win.active ? config.focusRate : config.otherRate;
          win.cadence.captured(now, rate);
        });
  }
  uint64_t decoded{}, afterRecovery{};
  bool exiting() const {
    return config.abrupt == (host ? ExitSide::Host : ExitSide::Viewer);
  }
  void lost(const std::string &why, Time now) {
    if (config.abrupt == ExitSide::Neither || exiting() ||
        (why != "ICE disconnected" && why != "peer closed"))
      throw std::runtime_error(why);
    check(accepted >= 5 && (host || decoded) && lastReturn != Time{} &&
              timeoutMs,
          "peer failed before exercise");
    const double silence = ms(now - lastReturn);
    const bool held = host ? gate.waitingForLink() : viewerPulse.waiting();
    check(silence <= timeoutMs + 250 ||
              (held && holdStart != Time{} &&
               ms(holdStart - lastReturn) <= timeoutMs + 250),
          "late hold after loss");
    check(!peer.send("{}") && peer.frames().empty() && peer.poll().empty(),
          "data available after terminal event");
    std::cout << "loss=observed side=" << (host ? "host" : "viewer")
              << " silent_ms=" << silence << " held=" << held
              << " hold_ms=" << (held ? ms(holdStart - lastReturn) : 0.)
              << " terminal=1 reason=" << why << std::endl;
    done = true;
  }
  void prepare(Time now) {
    monitor(lastTick, now, "event-loop", 150);
    if (!host)
      watch(now);
    if (config.abrupt != ExitSide::Neither) {
      check(now - start < 55s, "missing terminal event");
      if (exiting() && accepted >= 10 && (host || decoded >= 3)) {
        // Only this dedicated test process exits. No peer destructor, SCTP
        // close message, OS networking changes, or external kill command.
        std::cout << "loss=exit side=" << (host ? "host" : "viewer")
                  << " fresh=" << accepted << " decoded=" << decoded
                  << std::endl;
        std::_Exit(0);
      }
    }
    if (config.bothDirections && host && !delayedDownlink &&
        now - start >= 8s) {
      delayedDownlink = true;
      thaw = now + 3s;
    }
    if (thaw != Time{} && now >= thaw) {
      thaw = {};
      for (auto &row : delayed)
        check(peer.send(row), "flush delayed control");
      delayed.clear();
    }
  }
  void observe(Time now) {
    for (auto &frame : peer.frames()) {
      auto match = std::find_if(windows.begin(), windows.end(), [&](auto &w) {
        return frame.track == w.track;
      });
      if (match == windows.end()) {
        ++skipped;
        continue;
      }
      check(frame.width == match->width && frame.height == match->height &&
                frame.bgra.size() == size_t(frame.width * frame.height * 4),
            "frame geometry");
      check(Window::read(frame, 0) == frame.track, "wrong track image");
      if (config.office && !match->shown) {
        match->shown = true;
        std::cout << "first_image=" << frame.track << " phase=" << phase
                  << " since_open_ms=" << ms(now - start)
                  << " since_phase_ms=" << ms(now - since) << std::endl;
      }
      monitor(lastFrame, now, "decode", 600);
      if (match->last != Time{})
        gap.add(match->last, now);
      match->last = now;
      ++match->count;
      auto item = commands.find(Window::read(frame, 32));
      if (item != commands.end()) {
        trace("seen", item->first, now);
        ++decoded;
        if (retried && item->second >= since && phase >= 2)
          ++afterRecovery;
        change.add(item->second, now);
        if (config.office)
          (match->avc ? avcChange : vp8Change).add(item->second, now);
        commands.erase(item);
      }
    }
  }
  void tick() {
    if (done)
      return;
    if (!opening)
      prepare(Clock::now());
    for (auto &event : peer.poll()) {
      if (done)
        return;
      auto now = Clock::now();
      if (event.kind == zeph::Event::Fault) {
        lost(event.text, now);
        return;
      }
      if (event.kind == zeph::Event::Route)
        std::cout << "ice=" << event.text.substr(0, event.text.find(' '))
                  << std::endl;
      if (event.kind == zeph::Event::Pair)
        paired = !event.text.empty();
      if (event.kind == zeph::Event::Open) {
        check(paired && opening && !peer.remoteKey().empty(), "device proof");
        std::cout << "local=" << key.publicId()
                  << " accepted=" << peer.remoteKey() << std::endl;
        if (config.traceMarkers)
          std::cout << "trace=markers phases=" << config.phases << std::endl;
        opening = false;
        start = now;
        cpu = cpuSeconds();
        if (host) {
          advance(0, now);
          pulse.begin(peer.localNetwork(), 0);
        }
      }
      if (event.kind == zeph::Event::Control)
        control(event.text, now);
    }
    if (!opening && !done) {
      inspectCodecs(Clock::now());
      if (host)
        publish(Clock::now());
      else
        observe(Clock::now());
    }
  }
};
} // namespace

int main(int argc, char **argv) try {
  std::string mode = argc == 4 ? argv[3] : argc == 2 ? argv[1] : "";
  bool both = argc == 2 && (mode == "--loopback" || mode == "--duplex");
  Profile p{2400ms, 4, 320, 180, 15, 5, true};
  if (mode == "--duplex")
    p = {6s, 3, 320, 180, 15, 5, true, true};
  if (!both) {
    if (argc != 4)
      return 2;
    if (mode == "--matrix" || mode == "--matrix-fifo") {
      p = {20s, 4, 960, 540, 30, 12, false};
      p.fifo = mode == "--matrix-fifo";
    } else if (mode == "--office30" || mode == "--office60") {
      p = {20s, 4, 960, 540, mode == "--office30" ? 30u : 60u, 12, false};
      p.office = true;
    } else if (mode == "--trace30") {
      p = {120s, 15, 320, 180, 8, 2, true};
      p.traceMarkers = true;
    } else if (mode == "--soak" || mode == "--workday")
      p = {120s, mode == "--workday" ? 240u : 360u, 320, 180, 8, 2, true};
    else if (mode == "--lose-host" || mode == "--lose-viewer")
      p = {60s,
           1,
           320,
           180,
           12,
           2,
           false,
           false,
           mode == "--lose-host" ? ExitSide::Host : ExitSide::Viewer};
    else if (mode != "--stall" && mode != "--duplex")
      return 2;
  }
  std::string address = both ? "127.0.0.1:48775" : argv[1];
  std::string side = both ? "both" : argv[2];
  if (!both && side != "host" && side != "viewer")
    return 2;
  auto deadline = Clock::now() + p.period * p.phases + 45s;
  std::unique_ptr<Endpoint> host, viewer;
  if (side != "viewer")
    host = std::make_unique<Endpoint>(true, p, address);
  if (side != "host")
    viewer = std::make_unique<Endpoint>(false, p, address);
  while ((host && !host->done) || (viewer && !viewer->done)) {
    check(Clock::now() < deadline, "session timeout");
    if (host)
      host->tick();
    if (viewer)
      viewer->tick();
    std::this_thread::sleep_for(p.period >= 120s ? 6ms : 2ms);
  }
  if (both)
    check(host->peer.remoteKey() == viewer->key.publicId() &&
              viewer->peer.remoteKey() == host->key.publicId(),
          "device mismatch");
  return 0;
} catch (const std::exception &e) {
  std::cerr << "stream check failed: " << e.what() << std::endl;
  return 1;
}
