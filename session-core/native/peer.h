#pragma once
#include "identity.h"
#include "port.h"
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>
namespace zeph {
class SendWindow;
enum class PixelLayout { BGRA, NV12, P010 };
struct Frame {
  uint64_t track{};
  int width{}, height{};
  std::vector<uint8_t> bgra;
  unsigned backlogMs{};
  // In native mode the existing vector carries contiguous video-range planes.
  PixelLayout layout{PixelLayout::BGRA};
  unsigned chroma{420};
  size_t byteCount() const {
    size_t pixels = size_t(width) * height;
    return layout == PixelLayout::P010 ? pixels * 3 :
           layout == PixelLayout::NV12 ? pixels * 3 / 2 : pixels * 4;
  }
};
struct StreamStats {
  uint64_t track{}, frames{}, bytes{}, delivered{};
  int width{}, height{};
  double frameRate{-1}, codecMs{-1}, rttMs{-1}, lost{-1}, bufferMs{-1},
      processingMs{-1};
  std::string codec, implementation, limited;
  int efficient{-1};
  // Outbound RTP totals. Divide differences across reports for the same
  // track, never the lifetime delay by the last second's packet count.
  uint64_t packets{};
  int64_t keyFrames{-1}, hugeFrames{-1};
  double packetDelayMs{-1}, targetKbps{-1};
  // Host-local receipt of the asynchronous report. Not sent on the wire.
  std::chrono::steady_clock::time_point sampled{};
};
struct Event {
  enum Kind { Pair, Open, Control, Route, Signal, ServiceStatus, Fault,
              Interrupted, Rejoined } kind;
  std::string text;
  uint64_t arrivalMs{}; // Local steady clock at WebRTC delivery, for diagnostics only.
};
// Only the fingerprint is available outside the native WebRTC implementation.
// Create the certificate before requesting a signed grant from a service.
class MediaIdentity {
  struct Impl;
  std::shared_ptr<Impl> p;
  friend class Peer;

public:
  MediaIdentity();
  Bytes32 fingerprint() const;
};
enum class VideoCodec { VP8, HardwareAvc, Hevc, Hevc10, Vp9_422, Vp9_444 };
constexpr bool wideChroma(VideoCodec c) {
  return c == VideoCodec::Vp9_422 || c == VideoCodec::Vp9_444;
}
constexpr bool hardwareVideo(VideoCodec c) {
  return c == VideoCodec::HardwareAvc || c == VideoCodec::Hevc || c == VideoCodec::Hevc10;
}
struct VideoCapabilities {
  bool hevc{}, main10{}, chroma{}, avc{};
};
VideoCapabilities videoCapabilities();
enum class RouteMode { Direct, Automatic, Relay };
// Local monotonic offsets, recorded once on the thread pumping Peer.
// They intentionally have no IP, SDP, token or device identifiers. Never
// subtract one endpoint's clock from the other endpoint's clock.
struct PeerStartup {
  using Clock = std::chrono::steady_clock;
  const Clock::time_point start = Clock::now();
  int gather{-1}, relay{-1}, local{-1}, remote{-1}, route{-1}, channel{-1},
      verified{-1};
  int elapsed() const {
    return int(std::chrono::duration_cast<std::chrono::milliseconds>(
                   Clock::now() - start)
                   .count());
  }
  void mark(int &slot) const {
    if (slot < 0)
      slot = elapsed();
  }
};
// Counters from the pump thread, excluding the initial handshake.
struct NegotiationStats {
  uint64_t messages{}, compact{}, plainBytes{}, wireBytes{}, largestControl{};
};
struct ServiceRoute {
  Bytes32 realm{}, remoteDevice{}, remoteFingerprint{};
  MediaIdentity local;
  RouteMode mode{RouteMode::Direct};
  std::vector<std::string> servers;
  std::string username, password;
  // Local test harness only. Does not disable verification.
  bool allowLoopback{};
};
class Peer {
public:
  Peer(bool host, const std::string &address);
  Peer(bool host, const std::string &address, const DeviceKey &device,
       const Bytes32 &realm = {});
  Peer(bool host, const DeviceKey &device, const ServiceRoute &route);
  // The first offer / answer can be received once from the authenticated
  // external channel. All subsequent negotiation stays inside DTLS.
  bool acceptSignal(const std::string &sdp);
  const std::string &remoteKey() const;
  void allowLinkRecovery();
  void allowCompactDescription();
  const NegotiationStats &negotiationStats() const;
  ~Peer();
  // Install once per authenticated peer. The callback runs on WebRTC's
  // thread and must only signal a wakeup. Notifications may be coalesced.
  // Continue polling normally to check authorization and process messages.
  bool onControlReady(std::function<void()> wake);
  bool controlPending() const;
  void noteInteraction();
  // File flow control only. Does not change heartbeat deadlines or grants.
  void noteDelayedControl();
  // Viewer only. The first decoded frame in an empty batch signals the
  // normal event loop. Never access the peer from the decoder callback.
  bool onVideoReady(std::function<void()> wake);
  std::vector<Event> poll();
  std::vector<Frame> frames();
  void discardFrame(uint64_t track);
  bool send(const std::string &json);
  // Send the final ordered message. Destruction gives the remote endpoint a
  // bounded chance to close before tearing down the SCTP association.
  bool finish(const std::string &json);
  DataPort &port(Stream);
  bool publish(uint64_t track, VideoCodec codec = VideoCodec::VP8,
               bool interactive = false);
  // Authoritative only for scheduling a first capture, never for access.
  bool videoReady(uint64_t track) const;
  bool configureVideo(uint64_t track, unsigned fps, unsigned kbps, bool sharp,
                      bool background = false);
  // Repeat with the latest desired limits until a result arrives. Pending
  // changes never count as applied and cannot survive removal of the track.
  std::optional<bool> updateVideo(uint64_t track, unsigned fps, unsigned kbps,
                                  bool background);
  bool updatingVideo(uint64_t track) const;
  // The foreground monitor can request a new report without copying the
  // previous full snapshot. Only takeSendDelay consumes a fresh sample.
  std::vector<StreamStats> statistics(bool snapshot = true);
  double takeSendDelay(uint64_t track, SendWindow &window,
                       std::chrono::steady_clock::time_point now);
  const PeerStartup &startup() const;
  bool localNetwork() const;
  bool streamRelay() const;
  bool udpRelay() const;
  // The actual direct or TURN transport, independently of LAN bitrate policy.
  bool udpPath() const;
  // Direct or TURN UDP outside the private-host policy. Retain WAN rates.
  bool nonLocalUdp() const;
  uint64_t controlBuffered() const;
  // Reception::Kind flags during a local interval, or no sample available.
  std::optional<unsigned> receptionDuring(uint64_t begin, uint64_t end) const;
  void nativeFrames(bool receive);
  bool pushP010(uint64_t track, int width, int height, const uint16_t *planes, int stride);
  void repeat(uint64_t track, bool preview = false);
  void idle(uint64_t track);
  void remove(uint64_t track);
  void push(uint64_t track, int width, int height, const uint8_t *bgra,
            int stride, bool preview = false);

private:
  struct Impl;
  std::unique_ptr<Impl> p;
};
} // namespace zeph
