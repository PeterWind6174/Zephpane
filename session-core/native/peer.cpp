#ifdef _WIN32
#include <winsock2.h>
#endif
#include "api/audio_codecs/builtin_audio_decoder_factory.h"
#include "api/audio_codecs/builtin_audio_encoder_factory.h"
#include "api/create_modular_peer_connection_factory.h"
#include "api/enable_media.h"
#include "api/environment/environment_factory.h"
#include "api/field_trials_view.h"
#include "api/make_ref_counted.h"
#include "api/stats/rtc_stats_collector_callback.h"
#include "api/stats/rtc_stats_report.h"
#include "api/stats/rtcstats_objects.h"
#include "api/transport/bitrate_settings.h"
#include "api/video/i420_buffer.h"
#include "api/video/i010_buffer.h"
#include "api/video/i422_buffer.h"
#include "api/video/i444_buffer.h"
#ifdef _WIN32
#include "api/video/nv12_buffer.h"
#endif
#include "api/video_codecs/video_decoder_factory_template.h"
#include "api/video_codecs/video_decoder_factory_template_libvpx_vp8_adapter.h"
#include "api/video_codecs/video_encoder_factory_template.h"
#include "api/video_codecs/video_encoder_factory_template_libvpx_vp8_adapter.h"
#include "avc.h"
#include "chroma.h"
#include "compact-description.h"
#include "frame-pacing.h"
#include "ice-gathering.h"
#include "ice-routing.h"
#include "interactive.h"
#include "interactive-sctp.h"
#include "libyuv.h"
#include "media-sample.h"
#include "media/base/video_broadcaster.h"
#include "media/sctp/dcsctp_transport.h"
#include "media/sctp/sctp_transport_factory.h"
#include "modules/audio_device/include/audio_device_default.h"
#include "net/dcsctp/public/packet_observer.h"
#include "p2p/base/port.h"
#include "pc/video_track_source.h"
#include "peer.h"
#include "reception.h"
#ifdef __APPLE__
#include "rtc-sockets.h"
#endif
#include "rtc_base/network_constants.h"
#include "rtc_base/rtc_certificate_generator.h"
#include "rtc_base/ssl_adapter.h"
#include "rtc_base/ssl_fingerprint.h"
#include "rtc_base/time_utils.h"
#include "session.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>
#if defined(_M_X64)
#include <emmintrin.h>
#endif

namespace zeph {
namespace w = webrtc;
using PC = w::PeerConnectionInterface;
namespace {
// Both pinned builds expose FieldTrialsView; the Windows archive omits the
// non-exported string parser. Keep this immutable list local to our factory.
class DesktopTrials final : public w::FieldTrialsView {
public:
  std::string Lookup(absl::string_view name) const override {
    if (name == "WebRTC-Pacer-FastRetransmissions" ||
        name == "WebRTC-Pacer-KeyframeFlushing")
      return "Enabled";
    return {};
  }
  std::unique_ptr<w::FieldTrialsView> CreateCopy() const override {
    return std::make_unique<DesktopTrials>();
  }
};
// Observe arrival before SCTP reassembly. No packet inspection, logging,
// new messages, timers, locks or callbacks to the UI on the network thread.
class ReceptionObserver final : public dcsctp::PacketObserver {
  std::shared_ptr<Reception> timing;
  std::unique_ptr<dcsctp::PacketObserver> next;
public:
  ReceptionObserver(std::shared_ptr<Reception> t, std::unique_ptr<dcsctp::PacketObserver> n)
      : timing(std::move(t)), next(std::move(n)) {}
  void OnSentPacket(dcsctp::TimeMs t, w::ArrayView<const uint8_t> data) override {
    if (next)
      next->OnSentPacket(t, data);
  }
  void OnReceivedPacket(dcsctp::TimeMs t, w::ArrayView<const uint8_t> data) override {
    timing->note(Reception::Packet);
    if (next)
      next->OnReceivedPacket(t, data);
  }
};
// Inject timing at the socket factory, leaving the pinned WebRTC transport,
// congestion control and reliable delivery intact on LAN, P2P and TURN.
class InteractiveSocketFactory final : public dcsctp::DcSctpSocketFactory {
  bool external;
  std::shared_ptr<Reception> timing;
public:
  InteractiveSocketFactory(bool service, std::shared_ptr<Reception> t)
      : external(service), timing(std::move(t)) {}
  std::unique_ptr<dcsctp::DcSctpSocketInterface> Create(
      absl::string_view name, dcsctp::DcSctpSocketCallbacks &callbacks,
      std::unique_ptr<dcsctp::PacketObserver> observer,
      const dcsctp::DcSctpOptions &defaults) override {
    const auto options = interactiveSctpOptions(defaults, external);
    if (timing)
      observer = std::make_unique<ReceptionObserver>(timing, std::move(observer));
    if (std::getenv("ZP_TRACE"))
      std::cerr << (external ? "service" : "direct")
                << " SCTP RTO floor " << *defaults.rto_min << " -> "
                << *options.rto_min << " ms, ACK " << *defaults.delayed_ack_max_timeout
                << " -> " << *options.delayed_ack_max_timeout << " ms\n";
    return DcSctpSocketFactory::Create(name, callbacks, std::move(observer), options);
  }
};
class InteractiveTransportFactory final : public w::SctpTransportFactory {
  w::Thread *network;
  bool external;
  std::shared_ptr<Reception> timing;
public:
  InteractiveTransportFactory(w::Thread *thread, bool service, std::shared_ptr<Reception> t)
      : SctpTransportFactory(thread), network(thread), external(service), timing(std::move(t)) {}
  std::unique_ptr<w::SctpTransportInternal> CreateSctpTransport(
      const w::Environment &env, w::DtlsTransportInternal *channel) override {
    return std::make_unique<w::DcSctpTransport>(
        env, network, channel, std::make_unique<InteractiveSocketFactory>(external, timing));
  }
};
bool readySsl() {
  static const bool ok = w::InitializeSSL();
  return ok;
}
} // namespace
std::vector<w::SdpVideoFormat> Hevc::SupportedFormats() {
  const auto caps = videoCapabilities();
  std::vector<w::SdpVideoFormat> formats;
  for (bool ten : {false, true})
    if (ten ? caps.main10 : caps.hevc)
      formats.emplace_back("H265", w::CodecParameterMap{
          {"profile-id", ten ? "2" : "1"}, {"tier-flag", "0"},
          {"level-id", "156"}, {"tx-mode", "SRST"}});
  return formats;
}
struct MediaIdentity::Impl {
  w::scoped_refptr<w::RTCCertificate> cert;
  Bytes32 hash{};
};
MediaIdentity::MediaIdentity() : p(std::make_shared<Impl>()) {
  if (!readySsl())
    throw std::runtime_error("SSL unavailable");
  p->cert = w::RTCCertificateGenerator::GenerateCertificate(
      w::KeyParams::ECDSA(), std::nullopt);
  if (!p->cert)
    throw std::runtime_error("certificate generation failed");
  auto fp = w::SSLFingerprint::Create("sha-256", p->cert->GetSSLCertificate());
  if (!fp || fp->digest.size() != p->hash.size())
    throw std::runtime_error("certificate fingerprint unavailable");
  std::copy_n(fp->digest.data(), fp->digest.size(), p->hash.data());
}
Bytes32 MediaIdentity::fingerprint() const { return p->hash; }
static void configureService(PC::RTCConfiguration &cfg,
                             const ServiceRoute &route) {
  if (route.realm == Bytes32{} || route.remoteDevice == Bytes32{} ||
      route.remoteFingerprint == Bytes32{} ||
      route.remoteFingerprint == route.local.fingerprint() ||
      route.servers.size() > 12 || route.username.size() > 512 ||
      route.password.size() > 512)
    throw std::invalid_argument("incomplete authorization");
  if (route.mode == RouteMode::Direct &&
      (!route.servers.empty() || !route.username.empty() ||
       !route.password.empty()))
    throw std::invalid_argument("unexpected relay configuration");
  bool haveRelay = false;
  for (auto &url : route.servers) {
    bool turn = url.starts_with("turn:") || url.starts_with("turns:");
    if (url.size() > 1024 || url.find('@') != url.npos ||
        std::any_of(url.begin(), url.end(),
                    [](unsigned char c) { return c <= 32 || c >= 127; }) ||
        !(turn ||
          (url.starts_with("stun:") && route.mode == RouteMode::Automatic)))
      throw std::invalid_argument("invalid ICE address");
    PC::IceServer server;
    server.urls = {url};
    if (turn) {
      if (route.username.empty() || route.password.empty())
        throw std::invalid_argument("missing TURN credentials");
      haveRelay = true;
      server.username = route.username;
      server.password = route.password;
    }
    cfg.servers.push_back(std::move(server));
  }
  if (route.mode == RouteMode::Relay) {
    if (!haveRelay)
      throw std::invalid_argument("relay required");
    cfg.type = PC::kRelay;
  }
}
class CaptureSource : public w::VideoTrackSource {
public:
  CaptureSource() : VideoTrackSource(false) { SetState(kLive); }
  bool is_screencast() const override { return true; }
  w::VideoBroadcaster broadcaster;
  w::scoped_refptr<w::VideoFrameBuffer> last;

protected:
  w::VideoSourceInterface<w::VideoFrame> *source() override {
    return &broadcaster;
  }
};
struct Inbox {
  std::shared_ptr<Reception> reception;
  std::mutex mutex;
  std::condition_variable ended;
  bool terminal{};
  struct Entry {
    char type;
    std::string data;
    uint64_t arrivalMs = Reception::now();
  };
  std::deque<Entry> queue;
  std::map<uint64_t, Frame> latest;
  std::atomic_bool native{};
  std::function<void()> controlReady, videoReady;
  ControlWake controlWake;
  void put(char type, std::string data = {}) {
    std::unique_lock lock(mutex);
    if (type == '!') {
      terminal = true;
      ended.notify_all();
    }
    if (queue.size() < 512) {
      queue.emplace_back(type, std::move(data));
      if (type == 'C' && controlReady && controlWake.due(FrameClock::now())) {
        // The callback is immutable once installed. Never signal the
        // platform's event with the control and video mutex held.
        lock.unlock();
        controlReady();
      }
    } else if (queue.back().type != '!')
      queue.emplace_back('!', "control queue overflow");
  }
};
struct Sink : w::VideoSinkInterface<w::VideoFrame> {
  uint64_t id;
  FrameBacklog backlog;
  std::shared_ptr<Inbox> inbox;
  w::scoped_refptr<w::VideoTrackInterface> track;
  Sink(uint64_t id, std::shared_ptr<Inbox> q, w::VideoTrackInterface *t)
      : id(id), inbox(q), track(t) {
    track->AddOrUpdateSink(this, {});
  }
  ~Sink() { track->RemoveSink(this); }
  void OnFrame(const w::VideoFrame &video) override {
    const auto buffer = video.video_frame_buffer();
    if (!buffer || buffer->width() <= 0 || buffer->height() <= 0 ||
        int64_t(buffer->width()) * buffer->height() > 16777216)
      return;
    Frame f{id, buffer->width(), buffer->height(), {}};
    const auto type = buffer->type();
    const bool planar = inbox->native.load() && !((f.width | f.height) & 1);
    using Type = w::VideoFrameBuffer::Type;
    if (planar && type == Type::kNV12)
      f.layout = PixelLayout::NV12;
    if (planar && type == Type::kI010)
      f.layout = PixelLayout::P010;
    f.bgra.resize(f.byteCount());
    if (f.layout == PixelLayout::NV12) {
      auto nv = buffer->GetNV12();
      if (libyuv::NV12Copy(nv->DataY(), nv->StrideY(), nv->DataUV(), nv->StrideUV(),
                            f.bgra.data(), f.width, f.bgra.data() + f.width * f.height,
                            f.width, f.width, f.height))
        return;
    } else if (f.layout == PixelLayout::P010) {
      auto hi = buffer->GetI010();
      auto words = reinterpret_cast<uint16_t *>(f.bgra.data());
      if (libyuv::I010ToP010(hi->DataY(), hi->StrideY(), hi->DataU(), hi->StrideU(),
                            hi->DataV(), hi->StrideV(), words, f.width,
                            words + f.width * f.height, f.width, f.width, f.height))
        return;
    } else if (type == Type::kI444 || type == Type::kI422) {
      f.chroma = type == Type::kI444 ? 444 : 422;
      const w::PlanarYuv8Buffer *yuv = type == Type::kI444
          ? static_cast<const w::PlanarYuv8Buffer *>(buffer->GetI444())
          : static_cast<const w::PlanarYuv8Buffer *>(buffer->GetI422());
      auto convert = type == Type::kI444 ? libyuv::I444ToARGB : libyuv::I422ToARGB;
      if (!yuv || convert(yuv->DataY(), yuv->StrideY(), yuv->DataU(), yuv->StrideU(),
                          yuv->DataV(), yuv->StrideV(), f.bgra.data(), f.width * 4,
                          f.width, f.height))
        return;
    } else if (type == Type::kNV12) {
      const auto *nv = buffer->GetNV12();
      if (libyuv::NV12ToARGB(nv->DataY(), nv->StrideY(), nv->DataUV(),
                             nv->StrideUV(), f.bgra.data(), f.width * 4,
                             f.width, f.height))
        return;
    } else {
      auto yuv = buffer->ToI420();
      if (!yuv || yuv->width() != f.width || yuv->height() != f.height ||
          libyuv::I420ToARGB(yuv->DataY(), yuv->StrideY(), yuv->DataU(),
                             yuv->StrideU(), yuv->DataV(), yuv->StrideV(),
                             f.bgra.data(), f.width * 4, f.width, f.height))
        return;
    }
    if (inbox->reception)
      inbox->reception->note(Reception::Picture);
    std::unique_lock lock(inbox->mutex);
    const bool wake = inbox->latest.empty() && bool(inbox->videoReady);
    f.backlogMs = backlog.observe(video.rtp_timestamp(), w::TimeMillis());
    // Release superseded pixels and notify the viewer outside the control
    // mutex. The callback is immutable after registration.
    std::swap(inbox->latest[id], f);
    lock.unlock();
    if (wake)
      inbox->videoReady();
  }
};
class LocalDone : public w::SetLocalDescriptionObserverInterface {
public:
  explicit LocalDone(std::shared_ptr<Inbox> q) : q(q) {}
  void OnSetLocalDescriptionComplete(w::RTCError e) override {
    q->put(e.ok() ? 'L' : '!', e.message());
  }

private:
  std::shared_ptr<Inbox> q;
};
class RemoteDone : public w::SetRemoteDescriptionObserverInterface {
public:
  explicit RemoteDone(std::shared_ptr<Inbox> q) : q(q) {}
  void OnSetRemoteDescriptionComplete(w::RTCError e) override {
    q->put(e.ok() ? 'R' : '!', e.message());
  }

private:
  std::shared_ptr<Inbox> q;
};
// One bounded inbox per negotiated stream. Observers never perform file I/O,
// acquire endpoint locks or send on a WebRTC callback stack.
struct BinaryPort final : DataPort, w::DataChannelObserver {
  w::scoped_refptr<w::DataChannelInterface> wire;
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<Bytes> packets;
  std::atomic<bool> accepting{}, broken{};
  bool realtime = false;
  size_t queued = 0, maxBuffered = 256 * 1024;
  std::atomic<int64_t> inputUntil{};
  std::atomic<int64_t> slowUntil{};
  std::atomic<bool> localInput{};
  Burst fileBurst() const override {
    const auto slow = slowUntil.load(std::memory_order_relaxed);
    if (slow && w::TimeMillis() < slow)
      return {maxPacket / 2, 4, 24 * 1024};
    const auto until = inputUntil.load(std::memory_order_relaxed);
    return until && w::TimeMillis() < until
               ? inputBurst(localInput.load(std::memory_order_relaxed)) : Burst{};
  }
  void create(PC &pc, Stream feature) {
    w::DataChannelInit init;
    init.negotiated = true;
    init.id = 2 + 2 * static_cast<int>(feature);
    realtime = feature == Stream::Audio;
    if (realtime) {
      init.ordered = false;
      init.maxRetransmits = 0;
      maxBuffered = 12 * 1024;
    } else if (feature == Stream::Artwork) {
      maxBuffered = 24 * 1024;
    }
    const auto priority =
        realtime ? w::Priority::kHigh
        : feature == Stream::Files || feature == Stream::Detail || feature == Stream::Artwork
            ? w::Priority::kVeryLow
            : w::Priority::kLow;
    init.priority = w::PriorityValue(priority);
    auto dc = pc.CreateDataChannelOrError(
        "zephpane/stream/1/" + std::to_string(init.id), &init);
    if (!dc.ok())
      throw std::runtime_error(dc.error().message());
    wire = dc.MoveValue();
    wire->RegisterObserver(this);
  }
  void detach() {
    if (wire) {
      end();
      wire->UnregisterObserver();
      wire = nullptr;
    }
  }
  ~BinaryPort() override { detach(); }
  bool begin() override {
    std::lock_guard lock(mutex);
    if (broken || accepting || !wire)
      return false;
    accepting = true;
    return true;
  }
  void end() override {
    std::lock_guard lock(mutex);
    accepting = false;
    packets.clear();
    queued = 0;
    wake.notify_all();
  }
  void OnStateChange() override {
    // state() is checked by the consumer outside the callback.
    wake.notify_all();
  }
  void OnMessage(const w::DataBuffer &b) override {
    if (!accepting)
      return;
    std::lock_guard lock(mutex);
    if (!accepting || broken)
      return;
    if (realtime && packets.size() >= 12) {
      queued -= packets.front().size();
      packets.pop_front();
    }
    if (!b.binary || b.size() == 0 || b.size() > maxPacket ||
        packets.size() >= 2048 || queued + b.size() > 4 * 1024 * 1024) {
      broken = true;
      packets.clear();
      queued = 0;
      wake.notify_all();
      return;
    }
    auto p = b.data.data();
    packets.emplace_back(p, p + b.size());
    queued += b.size();
    wake.notify_one();
  }
  bool online() const override {
    return accepting && !broken &&
           wire->state() == w::DataChannelInterface::kOpen;
  }
  Delivery send(std::span<const uint8_t> bytes) override {
    if (!accepting || broken || bytes.empty() || bytes.size() > maxPacket)
      return Delivery::Closed;
    auto st = wire->state();
    if (st == w::DataChannelInterface::kConnecting)
      return Delivery::Busy;
    if (st != w::DataChannelInterface::kOpen)
      return Delivery::Closed;
    if (wire->buffered_amount() >= std::min(maxBuffered, fileBurst().buffered))
      return Delivery::Busy;
    if (accepting &&
        wire->Send(w::DataBuffer(
            w::CopyOnWriteBuffer(bytes.data(), bytes.size()), true)))
      return Delivery::Queued;
    return Delivery::Closed;
  }
  Bytes take(std::chrono::milliseconds timeout) override {
    std::unique_lock lock(mutex);
    if (timeout.count() > 0 && packets.empty())
      wake.wait_for(lock, timeout,
                    [&] { return !accepting || broken || !packets.empty(); });
    if (packets.empty())
      return {};
    auto data = std::move(packets.front());
    packets.pop_front();
    queued -= data.size();
    return data;
  }
};
class StatsReport : public w::RTCStatsCollectorCallback {
  std::shared_ptr<MediaSample> data;
  bool sending;
  std::map<std::string, uint64_t> mids;
  uint64_t id(std::string_view track,
              const std::optional<std::string> &mid) const {
    if (!track.empty()) {
      uint64_t result{};
      auto parsed =
          std::from_chars(track.data(), track.data() + track.size(), result);
      if (parsed.ec == std::errc() && parsed.ptr == track.data() + track.size())
        return result;
    }
    return mid && mids.contains(*mid) ? mids.at(*mid) : 0;
  }

public:
  StatsReport(std::shared_ptr<MediaSample> data, bool outgoing,
              std::map<std::string, uint64_t> mids)
      : data(std::move(data)), sending(outgoing), mids(std::move(mids)) {}
  void OnStatsDelivered(
      const w::scoped_refptr<const w::RTCStatsReport> &report) override {
    std::vector<StreamStats> result;
    auto codec = [&](const auto &row) {
      if (row.codec_id)
        if (auto c = report->GetAs<w::RTCCodecStats>(*row.codec_id))
          return c->mime_type.value_or("");
      return std::string{};
    };
    if (sending) {
      const auto sampled = FrameClock::now();
      for (auto *s : report->GetStatsOfType<w::RTCOutboundRtpStreamStats>()) {
        if (s->kind != "video")
          continue;
        StreamStats st;
        st.sampled = sampled;
        auto *source =
            s->media_source_id
                ? report->GetAs<w::RTCVideoSourceStats>(*s->media_source_id)
                : nullptr;
        st.track =
            id(source ? source->track_identifier.value_or("") : "", s->mid);
        if (!st.track)
          continue;
        st.frames = s->frames_encoded.value_or(0);
        st.delivered = s->frames_sent.value_or(0);
        st.bytes = s->bytes_sent.value_or(0);
        st.packets = s->packets_sent.value_or(0);
        if (s->key_frames_encoded)
          st.keyFrames = *s->key_frames_encoded;
        if (s->huge_frames_sent)
          st.hugeFrames = *s->huge_frames_sent;
        if (s->total_packet_send_delay)
          st.packetDelayMs = *s->total_packet_send_delay * 1000.;
        if (s->target_bitrate)
          st.targetKbps = *s->target_bitrate / 1000.;
        st.width = s->frame_width.value_or(0);
        st.height = s->frame_height.value_or(0);
        st.frameRate = s->frames_per_second.value_or(-1);
        st.implementation = s->encoder_implementation.value_or("");
        st.limited = s->quality_limitation_reason.value_or("");
        if (s->power_efficient_encoder)
          st.efficient = *s->power_efficient_encoder;
        if (s->total_encode_time && st.frames)
          st.codecMs = *s->total_encode_time * 1000. / st.frames;
        st.codec = codec(*s);
        if (s->remote_id)
          if (auto remote = report->GetAs<w::RTCRemoteInboundRtpStreamStats>(
                  *s->remote_id)) {
            if (remote->round_trip_time)
              st.rttMs = *remote->round_trip_time * 1000;
            if (remote->fraction_lost)
              st.lost = *remote->fraction_lost;
          }
        result.push_back(std::move(st));
      }
    } else {
      for (auto *s : report->GetStatsOfType<w::RTCInboundRtpStreamStats>()) {
        if (s->kind != "video")
          continue;
        StreamStats st;
        st.track = id(s->track_identifier.value_or(""), s->mid);
        if (!st.track)
          continue;
        st.frames = s->frames_decoded.value_or(0);
        st.delivered = s->frames_received.value_or(0);
        st.bytes = s->bytes_received.value_or(0);
        st.width = s->frame_width.value_or(0);
        st.height = s->frame_height.value_or(0);
        st.frameRate = s->frames_per_second.value_or(-1);
        if (s->total_decode_time && st.frames)
          st.codecMs = *s->total_decode_time * 1000. / st.frames;
        if (s->jitter_buffer_delay &&
            s->jitter_buffer_emitted_count.value_or(0))
          st.bufferMs =
              1000. * *s->jitter_buffer_delay / *s->jitter_buffer_emitted_count;
        if (s->total_processing_delay && st.frames)
          st.processingMs = 1000. * *s->total_processing_delay / st.frames;
        st.implementation = s->decoder_implementation.value_or("");
        if (s->power_efficient_decoder)
          st.efficient = *s->power_efficient_decoder;
        st.codec = codec(*s);
        result.push_back(std::move(st));
      }
    }
    data->delivered(std::move(result), sending);
  }
};
// Both mid() and GetStats() go through signaling-thread proxies. Resolve
// them there in one turn instead of making the input loop wait once per
// window. The owner snapshots ref-counted handles, never the live map.
struct StatsRequest {
  w::scoped_refptr<PC> connection;
  std::shared_ptr<MediaSample> data;
  bool sending{};
  std::vector<std::pair<uint64_t, w::scoped_refptr<w::RtpTransceiverInterface>>> tracks;

  void collect() {
    std::map<std::string, uint64_t> ids;
    for (auto &[track, transceiver] : tracks)
      if (auto mid = transceiver->mid())
        ids[*mid] = track;
    tracks.clear();
    connection->GetStats(
        w::make_ref_counted<StatsReport>(std::move(data), sending, std::move(ids)).get());
    connection = nullptr;
  }
};
struct SenderLimits {
  unsigned fps, kbps;
  bool lan, background;
  bool operator==(const SenderLimits &) const = default;
  bool valid() const {
    return fps && fps <= 1000 && kbps >= 128 && kbps <= 64000;
  }
  bool apply(w::RtpParameters &params) const {
    if (params.encodings.empty())
      return false;
    for (auto &en : params.encodings) {
      en.min_bitrate_bps = senderMinimum(lan, kbps, background);
      en.bitrate_priority = background ? .5 : 1.;
      en.max_bitrate_bps = int(kbps * 1000);
      en.max_framerate = fps;
    }
    // Retain text detail across pointer bursts and brief Wi-Fi jitter.
    params.degradation_preference = w::DegradationPreference::MAINTAIN_RESOLUTION;
    return true;
  }
};
struct SenderUpdate {
  SenderLimits limits;
  w::scoped_refptr<w::RtpTransceiverInterface> transceiver;
  enum State { Pending, Applied, Failed };
  std::atomic<State> state{Pending};
};
struct Peer::Impl : w::PeerConnectionObserver, w::DataChannelObserver {
#ifdef _WIN32
  // Never depend on Rust's optional TCP signaling socket to start Winsock.
  // Keep this first so cleanup follows destruction of WebRTC network threads.
  struct SocketRuntime {
    SocketRuntime() {
      WSADATA data{};
      if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
        throw std::runtime_error("Winsock unavailable");
    }
    ~SocketRuntime() { WSACleanup(); }
  } sockets;
  std::optional<Avc::Runtime> avcRuntime;
#endif
  std::shared_ptr<Inbox> q = std::make_shared<Inbox>();
#ifdef __APPLE__
  std::unique_ptr<w::Thread> network =
      std::make_unique<w::Thread>(std::make_unique<RtcSockets>());
#else
  std::unique_ptr<w::Thread> network = w::Thread::CreateWithSocketServer();
#endif
  std::unique_ptr<w::Thread> worker = w::Thread::Create(),
                             signaling = w::Thread::Create();
  w::scoped_refptr<w::PeerConnectionFactoryInterface> factory;
  w::scoped_refptr<PC> pc;
  w::scoped_refptr<w::DataChannelInterface> channel;
  std::array<BinaryPort, static_cast<size_t>(Stream::Count)> ports;
  std::unique_ptr<Signal, decltype(&zp_signal_free)> signal{nullptr,
                                                            zp_signal_free};
  struct Publication {
    w::scoped_refptr<CaptureSource> source;
    w::scoped_refptr<w::RtpTransceiverInterface> transceiver;
    VideoCodec codec{};
    bool offered{}, answered{};
    std::shared_ptr<SenderUpdate> update;
  };
  Handshake auth;
  bool failed = false;
  std::atomic<bool> finishing{};
  std::map<uint64_t, Publication> publications;
  std::shared_ptr<MediaSample> media = std::make_shared<MediaSample>();
  std::shared_ptr<StatsRequest> statsRequest;
  std::map<std::string, std::unique_ptr<Sink>> sinks; // signaling thread
  bool host, initial = true, waiting = false, dirty = false;
  using Clock = std::chrono::steady_clock;
  Clock::time_point connectBy = Clock::time_point::max();
  ice::Gathering gathering;
  ice::Interruption interruption;
  bool linkRecovery{};
  bool compactDescriptions{}, receivedCompact{};
  NegotiationStats negotiation;
  PeerStartup startup;
  bool localPair = false, streamRelay = false, udpRelay = false, directUdp = false;
  bool external = false, receivedSignal = false, forcedRelay = false;
  Bytes32 remoteHash{};
  std::string expectedDevice;
  std::vector<uint8_t> signalBuffer = std::vector<uint8_t>(256 * 1024);
  explicit Impl(bool isHost, const std::string &address,
                const DeviceKey &device, const Bytes32 &realm,
                const ServiceRoute *route = nullptr)
      : auth(isHost, device, realm), host(isHost) {
    PC::RTCConfiguration cfg;
    if (route) {
      configureService(cfg, *route);
      cfg.certificates = {route->local.p->cert};
      external = true;
      forcedRelay = route->mode == RouteMode::Relay;
      remoteHash = route->remoteFingerprint;
      expectedDevice =
          hex(route->remoteDevice.data(), route->remoteDevice.size());
      if (expectedDevice == device.publicId())
        throw std::invalid_argument("same device");
    }
    if (!readySsl() || !network->Start() || !worker->Start() ||
        !signaling->Start())
      throw std::runtime_error("WebRTC thread initialization failed");
    w::PeerConnectionFactoryDependencies deps;
    deps.network_thread = network.get();
    deps.worker_thread = worker.get();
    deps.signaling_thread = signaling.get();
    deps.socket_factory = network->socketserver();
    if (!host)
      q->reception = std::make_shared<Reception>();
    deps.sctp_factory = std::make_unique<InteractiveTransportFactory>(network.get(), external, q->reception);
    // These two pacer trials are registered in both pinned libraries. Limit
    // them to this factory. Leave FEC negotiation and bandwidth policy alone.
    deps.env = w::CreateEnvironment(std::make_unique<DesktopTrials>());
    using Vp8Encode = Interactive<w::LibvpxVp8EncoderTemplateAdapter>;
    using Vp8Decode = w::LibvpxVp8DecoderTemplateAdapter;
#ifdef _WIN32
    using Encoders =
        w::VideoEncoderFactoryTemplate<Vp8Encode, Interactive<Avc>, Interactive<Hevc>, Interactive<Chroma>>;
#else
    using Encoders = w::VideoEncoderFactoryTemplate<Vp8Encode, Interactive<Chroma>>;
#endif
#ifdef __APPLE__
    using Decoders = w::VideoDecoderFactoryTemplate<Vp8Decode, Avc, Hevc, Chroma>;
#else
    using Decoders = w::VideoDecoderFactoryTemplate<Vp8Decode, Chroma>;
#endif
    deps.video_encoder_factory = std::make_unique<Encoders>();
    deps.video_decoder_factory = std::make_unique<Decoders>();
    deps.audio_encoder_factory = w::CreateBuiltinAudioEncoderFactory();
    deps.audio_decoder_factory = w::CreateBuiltinAudioDecoderFactory();
    // Phase one negotiates video and SCTP only. Keep the device backend
    // inert even when the peer runs in a Windows session without audio.
    deps.adm = w::make_ref_counted<
        w::webrtc_impl::AudioDeviceModuleDefault<w::AudioDeviceModule>>();
    w::EnableMedia(deps);
    factory = w::CreateModularPeerConnectionFactory(std::move(deps));
    if (!factory)
      throw std::runtime_error("WebRTC factory unavailable");
    if (address.starts_with("127.") || (route && route->allowLoopback)) {
      w::PeerConnectionFactoryInterface::Options options;
      options.network_ignore_mask =
          (route && route->allowLoopback && forcedRelay)
              ? ~int(w::ADAPTER_TYPE_LOOPBACK)
              : 0;
      factory->SetOptions(options);
    }
    cfg.sdp_semantics = w::SdpSemantics::kUnifiedPlan;
    cfg.bundle_policy = PC::kBundlePolicyMaxBundle;
    w::PeerConnectionDependencies connection(this);
    if (route && route->mode == RouteMode::Automatic) {
      cfg.enable_ice_renomination = true;
      connection.ice_transport_factory = std::make_unique<ice::Factory>();
    }
    auto result =
        factory->CreatePeerConnectionOrError(cfg, std::move(connection));
    if (!result.ok())
      throw std::runtime_error(result.error().message());
    pc = result.MoveValue();
    w::DataChannelInit init;
    init.negotiated = true;
    init.id = 0;
    init.priority = w::PriorityValue(w::Priority::kHigh);
    auto dc = pc->CreateDataChannelOrError("zephpane/1", &init);
    if (!dc.ok())
      throw std::runtime_error(dc.error().message());
    channel = dc.MoveValue();
    if (!external) {
      signal.reset(zp_signal_new(host, address.c_str()));
      if (!signal) {
        pc->Close();
        throw std::runtime_error("Enter a local IPv4 address and port");
      }
    }
    for (size_t i = 0; i < ports.size(); i++)
      ports[i].create(*pc, static_cast<Stream>(i));
    channel->RegisterObserver(this);
    if (host)
      setLocal();
  }
  ~Impl() {
    // Cancel a queued request before Close. An already running request
    // owns its handles and finishes on the same thread as Close.
    statsRequest.reset();
    for (auto &[_, pub] : publications)
      pub.update.reset();
    if (finishing) {
      // No event pumping or nested UI dispatch during shutdown. The observer
      // lives on WebRTC's signaling thread. Never hold this mutex in Close().
      std::unique_lock guard(q->mutex);
      q->ended.wait_for(guard, std::chrono::milliseconds(250),
                        [&] { return q->terminal; });
    }
    for (auto &port : ports)
      port.detach();
    channel->UnregisterObserver();
    pc->Close();
    signaling->BlockingCall([this] { sinks.clear(); });
    publications.clear();
    channel = nullptr;
    pc = nullptr;
    factory = nullptr;
#ifdef _WIN32
    if (avcRuntime)
      worker->BlockingCall([this] { avcRuntime.reset(); });
#endif
  }
  void paceTransfers() {
    const auto until = w::TimeMillis() + 400;
    for (auto stream : {Stream::Files, Stream::Detail}) {
      auto &port = ports[static_cast<size_t>(stream)];
      port.localInput.store(stream == Stream::Files && localPair && directUdp,
                            std::memory_order_relaxed);
      port.inputUntil.store(until, std::memory_order_relaxed);
    }
  }
  void setLocal() {
    const auto now = Clock::now();
    if (initial)
      startup.mark(startup.gather);
    else
      paceTransfers();
    gathering.begin(initial, forcedRelay,
                    now + std::chrono::seconds(external ? 8 : 5));
    if (initial && external)
      connectBy = now + std::chrono::seconds(35);
    waiting = host;
    pc->SetLocalDescription(w::make_ref_counted<LocalDone>(q));
  }
  void remote(const std::string &sdp) {
    startup.mark(startup.remote);
    if (initial)
      connectBy = Clock::now() + std::chrono::seconds(35);
    auto desc = w::CreateSessionDescription(
        host ? w::SdpType::kAnswer : w::SdpType::kOffer, sdp);
    if (!desc) {
      q->put('!', "invalid remote SDP");
      return;
    }
    pc->SetRemoteDescription(std::move(desc),
                             w::make_ref_counted<RemoteDone>(q));
  }
  void OnSignalingChange(PC::SignalingState) override {}
  void OnDataChannel(w::scoped_refptr<w::DataChannelInterface>) override {}
  void OnIceCandidate(const w::IceCandidate *c) override {
    if (std::string_view(c->candidate().type_name()) == "relay")
      q->put(c->candidate().relay_protocol() == "udp" ? 'U' : 'T');
    if (std::getenv("ZP_TRACE"))
      std::cerr << "candidate " << c->candidate().address().ToString() << " "
                << c->candidate().protocol() << "\n";
  }
  void OnIceGatheringChange(PC::IceGatheringState s) override {
    if (s == PC::kIceGatheringComplete)
      q->put('G');
  }
  void OnConnectionChange(PC::PeerConnectionState s) override {
    if (std::getenv("ZP_TRACE"))
      std::cerr << "connection state " << int(s) << "\n";
    if (s == PC::PeerConnectionState::kFailed)
      q->put('!', "ICE disconnected");
    else if (s == PC::PeerConnectionState::kDisconnected)
      q->put('-');
    else if (s == PC::PeerConnectionState::kConnected)
      q->put('+');
  }
  void OnIceSelectedCandidatePairChanged(
      const w::CandidatePairChangeEvent &e) override {
    auto &pair = e.selected_candidate_pair;
    const bool local = std::string_view(pair.local.type_name()) == "host" &&
                       std::string_view(pair.remote.type_name()) == "host" &&
                       pair.local.address().IsPrivateIP() &&
                       pair.remote.address().IsPrivateIP();
    bool relay = std::string_view(pair.local.type_name()) == "relay";
    bool remoteRelay = std::string_view(pair.remote.type_name()) == "relay";
    if (forcedRelay && !relay) {
      q->put('!', "relay route not selected");
      return;
    }
    const auto path = ice::path(
        relay || remoteRelay, false, false,
        relay ? pair.local.relay_protocol() : pair.remote.relay_protocol());
    const bool direct = ice::directUdp(
        pair.local.type_name(), pair.remote.type_name(),
        pair.local.protocol(), pair.remote.protocol());
    // Neither a public host pair nor an address learned from STUN grants
    // the high LAN bitrate. Both can use interactive encoding on direct UDP.
    q->put('B', local ? (direct ? "lan-udp" : "lan")
                      : ice::streamRelay(path) ? "stream-relay"
                      : path == ice::Path::TurnUdp ? "udp-relay"
                      : direct ? "udp-direct" : "network");
    auto transport = relay && !pair.local.relay_protocol().empty()
                         ? pair.local.relay_protocol()
                         : pair.local.protocol();
    auto kind = std::string(pair.local.type_name());
    if (remoteRelay != relay || std::string_view(pair.local.type_name()) !=
                                    std::string_view(pair.remote.type_name()))
      kind += "+" + std::string(pair.remote.type_name());
    q->put('P', kind + "/" + transport + " " + pair.local.address().ToString() +
                    " -> " + pair.remote.address().ToString());
  }
  void OnStateChange() override {
    if (channel->state() == w::DataChannelInterface::kOpen)
      q->put('O');
    if (channel->state() == w::DataChannelInterface::kClosed) {
      auto err = channel->error();
      if (!err.ok() && !(finishing && err.sctp_cause_code() == 12))
        std::cerr << (host ? "host" : "viewer")
                  << " channel error=" << int(err.type())
                  << " detail=" << int(err.error_detail())
                  << " sctp=" << err.sctp_cause_code().value_or(0) << "\n";
      q->put('!', "peer closed");
    }
  }
  void OnMessage(const w::DataBuffer &b) override {
    if (!b.data.size() || b.data.size() > 256 * 1024) {
      q->put('!', "invalid message size");
      return;
    }
    std::string s(reinterpret_cast<const char *>(b.data.data()), b.data.size());
    if (s[0] == 'H' || s[0] == 'V')
      q->put('A', std::move(s));
    else if (s[0] == 'S')
      q->put('S', s.substr(1));
    else if (s[0] == 'Z' && b.binary)
      q->put('Z', std::move(s));
    else if (s[0] == '{')
      q->put('C', std::move(s));
    else
      q->put('!', "unsupported protocol message");
  }
  void OnTrack(w::scoped_refptr<w::RtpTransceiverInterface> t) override {
    if (host)
      return;
    auto track = t->receiver()->track();
    if (track->kind() != "video")
      return;
    t->receiver()->SetJitterBufferMinimumDelay(0.0);
    auto label = track->id();
    uint64_t id{};
    auto parsed =
        std::from_chars(label.data(), label.data() + label.size(), id);
    if (parsed.ec != std::errc() || parsed.ptr != label.data() + label.size() ||
        !id)
      return;
    sinks[t->receiver()->id()] = std::make_unique<Sink>(
        id, q, static_cast<w::VideoTrackInterface *>(track.get()));
  }
  void OnRemoveTrack(w::scoped_refptr<w::RtpReceiverInterface> r) override {
    sinks.erase(r->id());
  }
  bool send(const std::string &s, bool binary = false) {
    if (s.size() <= 256 * 1024 &&
        channel->state() == w::DataChannelInterface::kOpen &&
        channel->Send(binary ? w::DataBuffer(w::CopyOnWriteBuffer(s.data(), s.size()), true)
                             : w::DataBuffer(s)))
      return true;
    std::cerr << "control channel send-failed state=" << int(channel->state())
              << " bytes=" << s.size()
              << " buffered=" << channel->buffered_amount()
              << " sdp=" << (s.starts_with("S") || binary) << "\n";
    return false;
  }
  void countDescription(size_t plain, size_t wire, bool compact) {
    ++negotiation.messages;
    negotiation.compact += compact;
    negotiation.plainBytes += plain + 1;
    negotiation.wireBytes += wire;
  }
  bool sendDescription(const std::string &sdp) {
    // Only the host makes offers. An old host ignores the viewer capability
    // and must continue to receive ordinary text answers.
    auto msg = description::encode(sdp, compactDescriptions && (host || receivedCompact));
    if (msg.empty() || !send(msg, msg.front() == 'Z'))
      return false;
    countDescription(sdp.size(), msg.size(), msg.front() == 'Z');
    return true;
  }
  std::chrono::steady_clock::time_point proofDeadline =
      std::chrono::steady_clock::time_point::max();
  std::vector<Event> poll() {
    std::vector<Event> events;
    auto fail = [this](std::string cause) {
      failed = true;
      return std::vector<Event>{{Event::Fault, std::move(cause)}};
    };
    if (failed)
      return {};
    if (interruption.expired(Clock::now()))
      return fail("ICE disconnected");
    if (signal) {
      int n = zp_signal_poll(signal.get(), signalBuffer.data(),
                             signalBuffer.size());
      if (n < 0)
        events.push_back({Event::Fault, std::string(signalBuffer.begin(),
                                                    signalBuffer.begin() - n)});
      if (n > 0 && std::getenv("ZP_TRACE"))
        std::cerr << "received initial SDP bytes=" << n << "\n";
      if (n > 0)
        remote(std::string(signalBuffer.begin(), signalBuffer.begin() + n));
    }
    decltype(q->queue) items;
    {
      std::lock_guard lock(q->mutex);
      items.swap(q->queue);
      q->controlWake.drained();
    }
    if (gathering.due(Clock::now()))
      items.emplace_back('D', std::string{});
    for (auto &[type, s, arrivalMs] : items) {
      if (std::getenv("ZP_TRACE"))
        std::cerr << (host ? "host " : "viewer ") << type
                  << " bytes=" << s.size()
                  << " gather=" << pc->ice_gathering_state()
                  << " pending=" << gathering.pending() << "\n";
      if (type == '!') {
        if (s == "peer closed" && auth.complete()) {
          failed = true;
          // Preserve any ordered goodbye already delivered by the channel.
          events.push_back({Event::Fault, s});
          return events;
        }
        return fail(s);
      }
      if (type == '-' || type == '+') {
        using Result = ice::Interruption::Result;
        switch (interruption.update(type == '+', linkRecovery && auth.complete(),
                                    Clock::now())) {
        case Result::Hold:
          events.push_back({Event::Interrupted, {}});
          break;
        case Result::Rejoined:
          events.push_back({Event::Rejoined, {}});
          break;
        case Result::Terminate:
          return fail("ICE disconnected");
        case Result::Unchanged:
          break;
        }
        continue;
      }
      if ((type == 'C' || type == 'S' || type == 'Z') && !auth.complete())
        return fail("premature data");
      if (type == 'Z' || type == 'S') {
        const bool zipped = type == 'Z';
        const auto wireSize = s.size() + (zipped ? 0 : 1);
        if (zipped) {
          if (initial || !compactDescriptions)
            return fail("unexpected compressed SDP");
          s = description::decodeCompact(s);
          if (s.empty())
            return fail("invalid compressed SDP");
          type = 'S';
          receivedCompact = true;
        }
        if (!auth.sameCertificate(s))
          return fail("certificate changed");
        countDescription(s.size(), wireSize, zipped);
      }
      if (type == 'T' || type == 'U')
        startup.mark(startup.relay);
      if (type == 'P') {
        startup.mark(startup.route);
        events.push_back({Event::Route, s});
      }
      // Both ends consume the selected path. The viewer uses it to send
      // backlog reports, while only the host sets outgoing video rates.
      if (type == 'B') {
        localPair = s == "lan" || s == "lan-udp";
        streamRelay = s == "stream-relay";
        udpRelay = s == "udp-relay";
        directUdp = s == "udp-direct" || s == "lan-udp";
      }
      if (type == 'B' && host) {
        // The default camera ramp-up starves the last of several simultaneous
        // display senders. Apply the LAN start rate only to two host candidates
        // on private addresses. The congestion controller still adapts it.
        w::BitrateSettings settings;
        settings.start_bitrate_bps = localPair ? 18000000 : 4500000;
        settings.min_bitrate_bps = localPair ? 1200000 : 64000;
        settings.max_bitrate_bps = localPair ? 64000000 : 12000000;
        if (!pc->SetBitrate(settings).ok())
          std::cerr << "WebRTC using default send rate\n";
      }
      if (type == 'C') {
        negotiation.largestControl =
            std::max<uint64_t>(negotiation.largestControl, s.size());
        events.push_back({Event::Control, std::move(s), arrivalMs});
      }
      if (type == 'S' && !initial)
        remote(s);
      if (type == 'R') {
        if (host) {
          waiting = false;
          // Another window can be added while this answer is in flight.
          // Only release the sources present in the corresponding offer.
          for (auto &[id, pub] : publications)
            pub.answered = pub.offered;
        } else
          setLocal();
      }
      const auto result = gathering.observe(type, Clock::now());
      if (result == ice::Gathering::Result::MissingRelay)
        return fail("TURN unavailable");
      if (result == ice::Gathering::Result::MissingLocal)
        return fail("local SDP unavailable");
      if (result == ice::Gathering::Result::Publish) {
        startup.mark(startup.local);
        std::string desc;
        signaling->BlockingCall([&] {
          if (auto *local = pc->local_description())
            local->ToString(&desc);
        });
        if (external && initial) {
          if (desc.empty() || desc.size() > 256 * 1024)
            return fail("invalid external SDP");
          events.push_back({Event::Signal, std::move(desc)});
          continue;
        }
        bool ok =
            initial
                ? zp_signal_send(signal.get(),
                                 reinterpret_cast<const uint8_t *>(desc.data()),
                                 desc.size())
                : sendDescription(desc);
        if (!ok)
          events.push_back({Event::Fault, "SDP delivery failed"});
      }
      if (type == 'O') {
        startup.mark(startup.channel);
        // The answerer may get channel-open before the next poll. Initial SDP
        // has already left.
        auto hello = signaling->BlockingCall([this] {
          std::string l, r;
          if (!pc->local_description() || !pc->remote_description())
            return std::string{};
          pc->local_description()->ToString(&l);
          pc->remote_description()->ToString(&r);
          return auth.start(l, r);
        });
        if (hello.empty() || !send(hello))
          return fail("device greeting failed");
        signal.reset();
        connectBy = Clock::time_point::max();
        proofDeadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(15);
      }
      if (type == 'A') {
        std::string reply;
        if (!auth.receive(s, reply) || (!reply.empty() && !send(reply)))
          return fail("device proof failed");
        if (auth.complete()) {
          if (external && expectedDevice != auth.peerKey())
            return fail("wrong device for session");
          startup.mark(startup.verified);
          initial = false;
          events.push_back({Event::Pair, auth.pairCode()});
          events.push_back({Event::Open, {}});
        }
      }
    }
    if (initial && Clock::now() > connectBy)
      return fail("connection timed out");
    if (initial && std::chrono::steady_clock::now() > proofDeadline)
      return fail("device proof timed out");
    if (!initial && host && dirty && !waiting) {
      dirty = false;
      for (auto &[id, pub] : publications)
        pub.offered = true;
      setLocal();
    }
    return events;
  }
};
Peer::Peer(bool h, const std::string &a) : Peer(h, a, DeviceKey{}) {}
Peer::Peer(bool h, const std::string &a, const DeviceKey &device,
           const Bytes32 &realm)
    : p(std::make_unique<Impl>(h, a, device, realm)) {}
Peer::Peer(bool h, const DeviceKey &device, const ServiceRoute &route)
    : p(std::make_unique<Impl>(h, "", device, route.realm, &route)) {}
DataPort &Peer::port(Stream s) { return p->ports.at(static_cast<size_t>(s)); }
bool Peer::acceptSignal(const std::string &sdp) {
  if (!p->external || p->failed || !p->initial || p->receivedSignal)
    return false;
  p->receivedSignal = true;
  Bytes32 hash{};
  if (sdp.size() > 256 * 1024 || sdp.find('\0') != sdp.npos ||
      !certificate(sdp, hash) || hash != p->remoteHash) {
    p->q->put('!', "SDP fingerprint mismatch");
    return false;
  }
  p->remote(sdp);
  return true;
}
const std::string &Peer::remoteKey() const { return p->auth.peerKey(); }
Peer::~Peer() = default;
bool Peer::controlPending() const {
  std::lock_guard lock(p->q->mutex);
  return !p->q->queue.empty();
}
void Peer::noteInteraction() { p->paceTransfers(); }
void Peer::noteDelayedControl() {
  p->ports[static_cast<size_t>(Stream::Files)].slowUntil.store(
      w::TimeMillis() + 1500, std::memory_order_relaxed);
}
bool Peer::onControlReady(std::function<void()> wake) {
  if (!wake || p->failed || !p->auth.complete())
    return false;
  std::lock_guard lock(p->q->mutex);
  if (p->q->controlReady)
    return false;
  p->q->controlReady = std::move(wake);
  return true;
}
std::vector<Event> Peer::poll() { return p->poll(); }
bool Peer::send(const std::string &s) {
  return !p->finishing && !p->failed && p->auth.complete() && !s.empty() &&
         s.front() == '{' && p->send(s);
}
bool Peer::finish(const std::string &s) {
  if (!send(s))
    return false;
  p->finishing = true;
  return true;
}
bool Peer::onVideoReady(std::function<void()> wake) {
  if (!wake || p->host || p->failed || !p->auth.complete())
    return false;
  std::lock_guard lock(p->q->mutex);
  if (p->q->videoReady)
    return false;
  p->q->videoReady = std::move(wake);
  return true;
}
std::vector<Frame> Peer::frames() {
  if (p->failed || !p->auth.complete())
    return {};
  std::map<uint64_t, Frame> latest;
  {
    std::lock_guard lock(p->q->mutex);
    latest.swap(p->q->latest);
  }
  std::vector<Frame> result;
  result.reserve(latest.size());
  for (auto &[id, f] : latest)
    result.push_back(std::move(f));
  return result;
}
void Peer::discardFrame(uint64_t track) {
  decltype(p->q->latest)::node_type discarded;
  {
    std::lock_guard lock(p->q->mutex);
    discarded = p->q->latest.extract(track);
  }
}
void Peer::allowLinkRecovery() { p->linkRecovery = true; }
void Peer::allowCompactDescription() { p->compactDescriptions = true; }
const NegotiationStats &Peer::negotiationStats() const { return p->negotiation; }
bool Peer::localNetwork() const { return p->localPair; }
bool Peer::streamRelay() const { return p->streamRelay; }
bool Peer::udpRelay() const { return p->udpRelay; }
bool Peer::udpPath() const { return p->directUdp || p->udpRelay; }
bool Peer::nonLocalUdp() const { return !localNetwork() && udpPath(); }
const PeerStartup &Peer::startup() const { return p->startup; }
uint64_t Peer::controlBuffered() const { return p->channel->buffered_amount(); }
std::optional<unsigned> Peer::receptionDuring(uint64_t begin, uint64_t end) const {
  const auto &timing = p->q->reception;
  return timing ? timing->during(begin, end) : std::nullopt;
}
bool Peer::configureVideo(uint64_t track, unsigned fps, unsigned kbps,
                          bool sharp, bool background) {
  auto it = p->publications.find(track);
  const SenderLimits limits{fps, kbps, p->localPair, background};
  if (it == p->publications.end() || !limits.valid())
    return false;
  auto sender = it->second.transceiver->sender();
  if (!sender)
    return false;
  auto params = sender->GetParameters();
  return limits.apply(params) && sender->SetParameters(params).ok();
}
bool Peer::updatingVideo(uint64_t track) const {
  auto it = p->publications.find(track);
  return it != p->publications.end() && it->second.update &&
         it->second.update->state.load() == SenderUpdate::Pending;
}
std::optional<bool> Peer::updateVideo(uint64_t track, unsigned fps, unsigned kbps,
                                      bool background) {
  const SenderLimits limits{fps, kbps, p->localPair, background};
  auto it = p->publications.find(track);
  if (p->failed || !limits.valid() || it == p->publications.end())
    return false;
  auto &update = it->second.update;
  if (update) {
    auto result = update->state.load();
    if (result == SenderUpdate::Pending)
      return std::nullopt;
    auto completed = std::exchange(update, {});
    if (completed->limits == limits)
      return result == SenderUpdate::Applied;
    // The focus or display changed in flight. Only submit the newest plan.
  }
  update = std::make_shared<SenderUpdate>();
  update->limits = limits;
  update->transceiver = it->second.transceiver;
  // GetParameters is a signaling proxy too. Keep its transaction together
  // with SetParametersAsync, with no references to the host or live map.
  p->signaling->PostTask([weak = std::weak_ptr(update)] {
    auto job = weak.lock();
    if (!job)
      return;
    auto sender = job->transceiver->sender();
    auto params = sender ? sender->GetParameters() : w::RtpParameters{};
    if (!sender || !job->limits.apply(params)) {
      job->state = SenderUpdate::Failed;
      return;
    }
    sender->SetParametersAsync(params, [weak](w::RTCError result) {
      if (auto done = weak.lock())
        done->state = result.ok() ? SenderUpdate::Applied : SenderUpdate::Failed;
    });
  });
  return std::nullopt;
}
double Peer::takeSendDelay(uint64_t track, SendWindow &window,
                           FrameClock::time_point now) {
  return p->media->takeDelay(track, window, now);
}
std::vector<StreamStats> Peer::statistics(bool snapshot) {
  if (p->failed || !p->auth.complete())
    return {};
  std::vector<StreamStats> result;
  if (!p->media->request(snapshot ? &result : nullptr))
    return result;
  auto request = std::make_shared<StatsRequest>();
  request->connection = p->pc;
  request->data = p->media;
  request->sending = p->host;
  request->tracks.reserve(p->publications.size());
  for (const auto &[track, pub] : p->publications)
    request->tracks.emplace_back(track, pub.transceiver);
  p->statsRequest = request;
  p->signaling->PostTask([weak = std::weak_ptr(request)] {
    if (auto queued = weak.lock())
      queued->collect();
  });
  return result;
}
bool Peer::publish(uint64_t id, VideoCodec codec, bool interactive) {
  if (p->failed || !p->host || !id || p->initial ||
      p->publications.contains(id))
    return false;
  auto source = w::make_ref_counted<CaptureSource>();
  auto track = p->factory->CreateVideoTrack(source, std::to_string(id));
  // Screen detail already has an exact, out-of-band refresh. Avoid the
  // screencast cadence queue when real-time control is the priority.
  if (interactive && (p->localPair || nonLocalUdp()))
    track->set_content_hint(w::VideoTrackInterface::ContentHint::kFluid);
  w::RtpTransceiverInit init;
  init.direction = w::RtpTransceiverDirection::kSendOnly;
  init.stream_ids = {"zephpane"};
  w::RtpEncodingParameters encoding;
  encoding.min_bitrate_bps = p->localPair ? 220000 : 50000;
  encoding.max_bitrate_bps = p->localPair ? 16000000 : 7500000;
  encoding.max_framerate = wideChroma(codec) ? 60 : 120;
  init.send_encodings.push_back(encoding);
  auto t = p->pc->AddTransceiver(track, init);
  if (!t.ok())
    return false;
  auto transceiver = t.MoveValue();
  if (codec != VideoCodec::VP8) {
    auto codecs =
        p->factory->GetRtpSenderCapabilities(w::MediaType::VIDEO).codecs;
    auto found = std::find_if(codecs.begin(), codecs.end(), [codec](const auto &c) {
      if (codec == VideoCodec::HardwareAvc)
        return c.name == "H264";
      if (wideChroma(codec))
        return c.name == "VP9" && c.parameters.contains("profile-id") &&
               c.parameters.at("profile-id") == "1";
      return c.name == "H265" && c.parameters.contains("profile-id") &&
             c.parameters.at("profile-id") == (codec == VideoCodec::Hevc10 ? "2" : "1");
    });
    if (found == codecs.end()) {
      transceiver->StopStandard();
      return false;
    }
    std::rotate(codecs.begin(), found, found + 1);
    auto set = transceiver->SetCodecPreferences(codecs);
    if (!set.ok()) {
      std::cerr << "video preference rejected: " << set.message() << "\n";
      transceiver->StopStandard();
      return false;
    }
#ifdef _WIN32
    // Keep only the platform runtime warm between two sizes. Use the
    // existing WebRTC thread, never an MF callback or the UI apartment.
    if (hardwareVideo(codec) && !p->avcRuntime)
      p->worker->BlockingCall([this] { p->avcRuntime.emplace(); });
#endif
  }
  p->publications.emplace(id, Impl::Publication{
      source, transceiver, codec});
  p->dirty = true;
  return true;
}
bool Peer::videoReady(uint64_t id) const {
  auto it = p->publications.find(id);
  return it != p->publications.end() && it->second.answered &&
         it->second.source->broadcaster.frame_wanted();
}
void Peer::remove(uint64_t id) {
  auto i = p->publications.find(id);
  if (i == p->publications.end())
    return;
  i->second.update.reset();
  i->second.transceiver->StopStandard();
  p->publications.erase(i);
  p->dirty = true;
}
// Full-resolution BT.601 studio range. Keep each pixel's own chroma. The
// packaged win-x64 ARGBToI444 path corrupts subsequent caller state on the
// test machine, including when transfer is already complete.
static int fullChroma(const uint8_t *src, int pitch, uint8_t *luma, int sy,
                      uint8_t *blue, int su, uint8_t *red, int sv, int width, int height) {
  for (int y = 0; y < height; ++y) {
    const auto *p = src + size_t(y) * pitch;
    int x = 0;
#if defined(_M_X64)
    // Process eight BGRA pixels at a time. BT.601 sums including the
    // offsets are in [4224, 61456]. The low 16 bits and a logical shift
    // therefore exactly match the scalar path, including negative terms.
    for (; x + 8 <= width; x += 8) {
      auto lo = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p + 4 * x));
      auto hi = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p + 4 * x + 16));
      auto channel = [](__m128i a, __m128i b) {
        const auto mask = _mm_set1_epi32(255);
        return _mm_packs_epi32(_mm_and_si128(a, mask), _mm_and_si128(b, mask));
      };
      const auto b = channel(lo, hi);
      const auto g = channel(_mm_srli_epi32(lo, 8), _mm_srli_epi32(hi, 8));
      const auto r = channel(_mm_srli_epi32(lo, 16), _mm_srli_epi32(hi, 16));
      auto plane = [&](uint8_t *dst, short cr, short cg, short cb, unsigned bias) {
        auto sum = _mm_add_epi16(_mm_mullo_epi16(r, _mm_set1_epi16(cr)),
                                 _mm_mullo_epi16(g, _mm_set1_epi16(cg)));
        sum = _mm_add_epi16(sum, _mm_mullo_epi16(b, _mm_set1_epi16(cb)));
        sum = _mm_add_epi16(sum, _mm_set1_epi16(static_cast<short>(bias)));
        auto bytes = _mm_packus_epi16(_mm_srli_epi16(sum, 8), _mm_setzero_si128());
        _mm_storel_epi64(reinterpret_cast<__m128i *>(dst + x), bytes);
      };
      plane(luma, 66, 129, 25, 4224);
      plane(blue, -38, -74, 112, 32896);
      plane(red, 112, -94, -18, 32896);
    }
#endif
    for (; x < width; ++x) {
      const int b = p[4*x], g = p[4*x + 1], r = p[4*x + 2];
      luma[x] = uint8_t((66 * r + 129 * g + 25 * b + 4224) >> 8);
      blue[x] = uint8_t((112 * b - 74 * g - 38 * r + 32896) >> 8);
      red[x] = uint8_t((112 * r - 94 * g - 18 * b + 32896) >> 8);
    }
    luma += sy;
    blue += su;
    red += sv;
  }
  return 0;
}
void Peer::push(uint64_t id, int width, int height, const uint8_t *bgra,
                int stride, bool preview) {
  auto i = p->publications.find(id);
  if (i == p->publications.end() || !bgra || width < 1 || height < 1 ||
      stride < width * 4)
    return;
  if (wideChroma(i->second.codec)) {
    auto encode = [&](auto b, auto convert) {
      if (convert(bgra, stride, b->MutableDataY(), b->StrideY(), b->MutableDataU(),
                  b->StrideU(), b->MutableDataV(), b->StrideV(), width, height))
        return;
      i->second.source->last = b;
      repeat(id, false);
    };
    if (i->second.codec == VideoCodec::Vp9_444)
      encode(w::I444Buffer::Create(width, height), fullChroma);
    else
      encode(w::I422Buffer::Create(width, height), libyuv::ARGBToI422);
    return;
  }
#ifdef _WIN32
  // An odd-sized window still uses the full source, including the last
  // column. I420 already rounds both chroma planes up. Extend only luma,
  // directly in the encoder buffer, never into the borrowed WGC surface.
  if (hardwareVideo(i->second.codec) && ((width | height) & 1) &&
      width <= 4096 && height <= 4096) {
    const auto w2 = width + (width & 1), h2 = height + (height & 1);
    auto b = w::I420Buffer::Create(w2, h2);
    auto *y = b->MutableDataY();
    if (libyuv::ARGBToI420(bgra, stride, y, b->StrideY(), b->MutableDataU(),
                           b->StrideU(), b->MutableDataV(), b->StrideV(), width, height))
      return;
    if (width != w2)
      for (int row = 0; row < height; ++row) {
        const int end = row * b->StrideY() + width;
        y[end] = y[end - 1];
      }
    if (height != h2)
      std::copy_n(y + (height - 1) * b->StrideY(), w2, y + height * b->StrideY());
    i->second.source->last = std::move(b);
    repeat(id, preview);
    return;
  }
  // MF consumes NV12. Keep the fallback and reduced previews on I420.
  if (hardwareVideo(i->second.codec) && !preview && !((width | height) & 1)) {
    auto b = w::NV12Buffer::Create(width, height);
    if (!libyuv::ARGBToNV12(bgra, stride, b->MutableDataY(), b->StrideY(),
                            b->MutableDataUV(), b->StrideUV(), width, height)) {
      i->second.source->last = std::move(b);
      repeat(id, false);
      return;
    }
  }
#endif
  auto b = w::I420Buffer::Create(width, height);
  if (libyuv::ARGBToI420(bgra, stride, b->MutableDataY(), b->StrideY(),
                         b->MutableDataU(), b->StrideU(), b->MutableDataV(),
                         b->StrideV(), width, height))
    return;
  i->second.source->last = b;
  repeat(id, preview);
}
void Peer::nativeFrames(bool receive) { p->q->native.store(receive); }
bool Peer::pushP010(uint64_t id, int width, int height, const uint16_t *planes, int stride) {
  auto i = p->publications.find(id);
  if (i == p->publications.end() || i->second.codec != VideoCodec::Hevc10 ||
      !planes || width < 2 || height < 2 || stride < width || ((width | height) & 1))
    return false;
  auto b = w::I010Buffer::Create(width, height);
  if (libyuv::P010ToI010(planes, stride, planes + size_t(stride) * height, stride,
                         b->MutableDataY(), b->StrideY(), b->MutableDataU(), b->StrideU(),
                         b->MutableDataV(), b->StrideV(), width, height))
    return false;
  i->second.source->last = b;
  repeat(id, false);
  return true;
}
void Peer::idle(uint64_t id) {
  auto i = p->publications.find(id);
  if (i != p->publications.end())
    i->second.source->last = nullptr;
}
void Peer::repeat(uint64_t id, bool preview) {
  auto i = p->publications.find(id);
  if (i == p->publications.end() || !i->second.source->last)
    return;
  auto frame = i->second.source->last;
  if (preview && !wideChroma(i->second.codec) && i->second.codec != VideoCodec::Hevc10 &&
      frame->width() >= 4 && frame->height() >= 4) {
    const int divisor = scrollDivisor(frame->width(), frame->height());
    auto scaled = w::I420Buffer::Create((frame->width() / divisor) & ~1,
                                        (frame->height() / divisor) & ~1);
    const auto source = frame->ToI420();
    if (!source)
      return;
    scaled->ScaleFrom(*source);
    frame = std::move(scaled);
  }
  i->second.source->broadcaster.OnFrame(
      w::VideoFrame::Builder()
          .set_video_frame_buffer(frame)
          .set_timestamp_us(w::TimeMicros())
          .build());
}
} // namespace zeph
