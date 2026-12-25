#include "peer.h"
#include "compact-description.h"
#ifdef _WIN32
#include "capture_fixture.h"
#endif
#include <chrono>
#include <iostream>
#include <thread>
using namespace std::chrono_literals;
int detailFixture(std::string, const std::string &);
int previewFixture(const std::string &);
int motionFixture(std::string, const std::string &, bool);
int windowFixture(std::string, bool, std::string);
int soundFixture(std::string, const std::string &);
int forwardingFixture(std::string, const std::string &);
int clipboardFixture(std::string, const std::string &);
int exchangeFixture(std::string, const std::string &, bool);
int main(int argc, char **argv) {
  const bool compact = argc == 1;
  if (compact) {
    using namespace zeph::description;
    const std::string plain(maxWire - 1, 'a');
    const auto wire = encode(plain, true);
    if (!wire.starts_with('Z') || wire.size() >= plain.size() ||
        decodeCompact(wire) != plain || encode(plain, false) != "S" + plain ||
        encode("v=0", true) != "Sv=0" || !encode(plain + "a", true).empty() ||
        !decodeCompact(wire + "a").empty() ||
        !decodeCompact(wire.substr(0, wire.size() - 1)).empty())
      return 22;
    auto corrupt = wire;
    corrupt[4] = 127;
    if (!decodeCompact(corrupt).empty())
      return 23;
  }
  const std::string address = argc > 1 ? argv[1] : "127.0.0.1:48731";
  // The optional roles exercise the same test across physical machines.
  std::string role = argc > 2 ? argv[2] : "both";
  if (argc == 4 && (std::string(argv[3]) == "--files" ||
                    std::string(argv[3]) == "--files-large"))
    return exchangeFixture(address, role,
                           std::string(argv[3]) == "--files-large");
  if (argc == 4 && std::string(argv[3]) == "--clipboard")
    return clipboardFixture(address, role);
  if (argc == 4 && std::string(argv[3]) == "--sound")
    return soundFixture(address, role);
  if (argc == 4 && role == "both" && std::string(argv[3]) == "--preview")
    return previewFixture(address);
  if (argc == 4 && std::string(argv[3]) == "--detail")
    return detailFixture(address, role);
  if (argc == 4 && (std::string(argv[3]) == "--motion" ||
                    std::string(argv[3]) == "--motion-avc"))
    return motionFixture(address, role, std::string(argv[3]) == "--motion-avc");
  if (argc == 4 && role == "both" && std::string(argv[3]) == "--personal-tcp")
    return forwardingFixture(address, "personal");
  if (argc == 4 && std::string(argv[3]) == "--tcp")
    return forwardingFixture(address, role);
  using Codec = zeph::VideoCodec;
  const std::string option = argc == 4 ? argv[3] : "";
  if (option.starts_with("--window-") && (role == "viewer" || role == "host"))
    return windowFixture(address, role == "host", option.substr(9));
  const bool odd = option == "--picture-hevc-odd";
  const auto codec = (option == "--picture-hevc" || odd) ? Codec::Hevc :
                     option == "--picture-main10" ? Codec::Hevc10 :
                     option == "--picture-422" ? Codec::Vp9_422 :
                     option == "--picture-444" ? Codec::Vp9_444 : Codec::VP8;
  const bool picture = codec != Codec::VP8;
  constexpr unsigned width = 960, height = 540;
  std::vector<uint8_t> sample;
  std::vector<uint16_t> pq;
  if (picture) {
    const auto caps = zeph::videoCapabilities();
    std::cout << option << " caps HEVC=" << caps.hevc << " Main10=" << caps.main10
              << " VP9-prof1=" << caps.chroma << std::endl;
    // A static, offscreen grayscale ramp exercises native planes and sampling.
    sample.resize(width * height * 4, 255);
    pq.resize(width * height * 3 / 2, 512 << 6);
    for (size_t i = 0; i < width * height; ++i) {
      for (int j = 0; j < 3; ++j)
        sample[4 * i + j] = uint8_t((i % width) * 255 / width);
      pq[i] = uint16_t((64 + (i % width) * 876 / width) << 6);
    }
  }
  std::unique_ptr<zeph::Peer> host, viewer;
  zeph::DeviceKey localHostKey, localViewerKey;
  if (role != "viewer")
    host = std::make_unique<zeph::Peer>(true, address, localHostKey);
  if (role != "host")
    viewer = std::make_unique<zeph::Peer>(false, address, localViewerKey);
  if (picture && viewer)
    viewer->nativeFrames(true);
  if (viewer && (viewer->send("{}") || !viewer->remoteKey().empty()))
    return 11;
  if (host && host->publish(719))
    return 12;
  // Explicit test for an otherwise idle, stable LAN with UDP available.
  const bool idle = argc == 4 && std::string(argv[3]) == "--idle-udp";
  auto publishAt = std::chrono::steady_clock::time_point::max();
  bool udp[2]{};
  bool uiFixture = argc > 3 && std::string(argv[3]) == "--viewer-fixture";
  bool wgc = uiFixture || (argc > 3 && std::string(argv[3]) == "--wgc");
  bool confirmed = false;
  uint64_t outgoingTrack = 719;
  bool redSeen = false;
#ifdef _WIN32
  extern bool hdrPixels();
  if (codec == Codec::Hevc10 && host && !hdrPixels())
    return 23;
  std::unique_ptr<CaptureFixture> capture;
  if (wgc && host)
    capture = std::make_unique<CaptureFixture>();
#endif
  std::string a, b;
  bool published = false, ack = false, frame = false;
  std::vector<uint8_t> red(96 * 64 * 4);
  for (size_t i = 2; i < red.size(); i += 4)
    red[i] = 255;
  auto end = std::chrono::steady_clock::now() + (picture ? 11s : 40s);
  while (std::chrono::steady_clock::now() < end) {
    for (auto *peer : {host.get(), viewer.get()}) {
      if (!peer)
        continue;
      for (auto &e : peer->poll()) {
        if (compact && e.kind == zeph::Event::Open)
          peer->allowCompactDescription();
        if (e.kind == zeph::Event::Fault) {
          if (uiFixture && confirmed) {
            std::cout << "Viewer confirmed both modes and disconnected\n";
            return 0;
          }
          std::cerr << e.text << "\n";
          return 2;
        }
        if (e.kind == zeph::Event::Pair)
          (peer == host.get() ? a : b) = e.text;
        if (e.kind == zeph::Event::Route) {
          std::cout << e.text << "\n";
          if (idle && !e.text.starts_with("host/udp ")) {
            std::cerr << "unexpected idle route\n";
            return 13;
          }
          udp[peer == host.get()] = e.text.starts_with("host/udp ");
        }
        if (e.kind == zeph::Event::Open && peer == host.get()) {
          if (idle) {
            publishAt = std::chrono::steady_clock::now() + 15s;
            continue;
          }
          published = peer->publish(outgoingTrack, codec);
          if (picture && published &&
              !peer->configureVideo(outgoingTrack, 15, 6000, true, true))
            return 21;
          if (picture && (!published || !peer->configureVideo(outgoingTrack,
                    codec == Codec::Hevc ? 120 : codec == Codec::Hevc10 ? 60 : 30, 6000, true)))
            return 20;
          if (uiFixture) {
            peer->send(
                R"({"type":"reset","epoch":1,"revision":1,"mode":"desktop","device":"{BBD2F840-0000-0000-0000-000000000001}","rights":3})");
            peer->send(
                R"({"type":"source","epoch":1,"revision":2,"id":1,"app":"","title":"WGC test desktop","track":719,"geometry":1,"width":192,"height":128,"dpi":96})");
          }
        }
        if (uiFixture && e.kind == zeph::Event::Control) {
          if (e.text.find(R"("action":"mode")") != std::string::npos &&
              outgoingTrack == 719) {
            peer->remove(719);
            outgoingTrack = 720;
            published = peer->publish(outgoingTrack);
            peer->send(
                R"({"type":"reset","epoch":2,"revision":3,"mode":"fusion","device":"{BBD2F840-0000-0000-0000-000000000001}","rights":3})");
            peer->send(
                R"({"type":"app","epoch":2,"revision":4,"app":"fixture","title":"WGC fixture","launchable":false})");
            peer->send(
                R"({"type":"source","epoch":2,"revision":5,"id":2,"app":"fixture","title":"WGC test window","track":720,"geometry":1,"width":192,"height":128,"dpi":96})");
          }
          if (e.text.find(R"("action":"fixtureDone")") != std::string::npos)
            confirmed = true;
        }
#ifdef _WIN32
        if (capture && e.kind == zeph::Event::Control &&
            e.text == "{\"paint\":2}")
          capture->green();
#endif
        if (e.kind == zeph::Event::Control && peer == host.get() &&
            e.text == "{\"received\":719}") {
          if (idle) {
            if (ack || !peer->finish("{\"ack\":719}"))
              return 16;
            ack = true;
          } else
            ack = peer->send("{\"ack\":719}");
        }
        if (e.kind == zeph::Event::Control && peer == viewer.get() &&
            e.text == "{\"ack\":719}")
          frame = true;
      }
    }
    if (idle && host && !published &&
        std::chrono::steady_clock::now() >= publishAt) {
      std::cout << "idle-before-publication=15s\n";
      if (!udp[1] || !host->publish(outgoingTrack))
        return 14;
      published = true;
    }
#ifdef _WIN32
    if (published && capture)
      capture->poll([&](int w, int h, const uint8_t *pixels, int stride) {
        host->push(outgoingTrack, w, h, pixels, stride);
      });
    else
#endif
    if (published) {
      if (codec == Codec::Hevc10)
        host->pushP010(719, width, height, pq.data(), width);
      else if (picture)
        host->push(719, width - odd, height - odd, sample.data(), width * 4);
      else
        host->push(719, 96, 64, red.data(), 96 * 4);
    }
    if (viewer)
      for (const auto &f : viewer->frames()) {
        if (f.track != 719)
          return 3;
        if (picture) {
          using Layout = zeph::PixelLayout;
          const auto layout = codec == Codec::Hevc10 ? Layout::P010 :
                              codec == Codec::Hevc ? Layout::NV12 : Layout::BGRA;
          const unsigned sampling = codec == Codec::Vp9_422 ? 422u : codec == Codec::Vp9_444 ? 444u : 420u;
          if (f.width != width || f.height != height || layout != f.layout ||
              sampling != f.chroma || f.bgra.size() != f.byteCount()) {
            std::cerr << "unexpected layout=" << int(f.layout) << " sampling=" << f.chroma << "\n";
            return 21;
          }
          auto y = [&](int x) {
            return layout == Layout::P010 ? f.bgra[2 * x + 1] :
                   layout == Layout::BGRA ? f.bgra[4 * x] : f.bgra[x];
          };
          if (y(80) > 65 || y(875) < 190 ||
              (odd && (y(width - 1) < 190 || y(width * height - 1) < 190)))
            return 22;
        } else if (wgc) {
          if (f.width != 192 || f.height != 128)
            return 3;
          auto pixel = f.bgra.data() + 4 * (64 * f.width + 42);
          if (pixel[0] > 80) {
            std::cerr << "occluder appeared in WGC frame\n";
            return 3;
          }
          if (pixel[2] > 200 && pixel[1] < 60) {
            redSeen = true;
            viewer->send("{\"paint\":2}");
            continue;
          }
          if (!redSeen || pixel[1] < 200)
            continue;
        } else if (f.width != 96 || f.height != 64 || f.bgra[2] < 200 ||
                   f.bgra[0] > 50)
          return 3;
        if (idle && !redSeen) {
          if (!viewer->finish("{\"received\":719}"))
            return 17;
          redSeen = true;
        } else if (!idle)
          viewer->send("{\"received\":719}");
      }
    if ((!host || ack) && (!viewer || frame)) {
      if (idle && ((host && !udp[1]) || (viewer && !udp[0])))
        return 15;
      if (idle && ((host && !host->localNetwork()) ||
                   (viewer && !viewer->localNetwork()))) {
        std::cerr << "LAN route not applied after idle pairing\n";
        return 18;
      }
      if ((host && udp[1] && !host->udpPath()) ||
          (viewer && udp[0] && !viewer->udpPath())) {
        std::cerr << "host/udp did not enable backlog recovery\n";
        return 19;
      }
      if (host && viewer && udp[0] && udp[1] &&
          host->localNetwork() != viewer->localNetwork()) {
        std::cerr << "different host/udp classification: sender="
                  << host->localNetwork()
                  << " viewer=" << viewer->localNetwork() << "\n";
        return 19;
      }
      if (host && viewer &&
          (a.size() != 49 || a != b ||
           host->remoteKey() != localViewerKey.publicId() ||
           viewer->remoteKey() != localHostKey.publicId()))
        return 4;
      if (wgc)
        std::cout << "WGC fixture red -> green; occluder absent at sample\n";
      if (compact) {
        const auto &a = host->negotiationStats(), &b = viewer->negotiationStats();
        if (a.compact < 2 || a.compact != b.compact || a.plainBytes != b.plainBytes ||
            a.wireBytes != b.wireBytes || a.wireBytes >= a.plainBytes)
          return 24;
        std::cout << "Renegotiation " << a.plainBytes << " -> " << a.wireBytes
                  << " bytes across " << a.messages << " messages\n";
      }
      std::cout << (picture ? option : "VP8") << " track 719 and DTLS control acknowledgment OK\n";
      if (host && viewer) {
        host.reset();
        auto until = std::chrono::steady_clock::now() + 5s;
        while (std::chrono::steady_clock::now() < until) {
          for (const auto &event : viewer->poll())
            if (event.kind == zeph::Event::Fault) {
              std::cout << "Peer shutdown observed\n";
              return 0;
            }
          std::this_thread::sleep_for(10ms);
        }
        std::cerr << "Peer shutdown missing\n";
        return 5;
      }
      std::this_thread::sleep_for(250ms);
      return 0;
    }
    std::this_thread::sleep_for(20ms);
  }
  std::cerr << "timed out awaiting video and control\n";
  return 1;
}
