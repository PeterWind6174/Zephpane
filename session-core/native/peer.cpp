#include "peer.h"
#include "api/audio_codecs/builtin_audio_decoder_factory.h"
#include "api/audio_codecs/builtin_audio_encoder_factory.h"
#include "api/create_modular_peer_connection_factory.h"
#include "api/enable_media.h"
#include "api/make_ref_counted.h"
#include "api/transport/bitrate_settings.h"
#include "api/video/i420_buffer.h"
#include "api/video_codecs/video_decoder_factory_template.h"
#include "api/video_codecs/video_decoder_factory_template_libvpx_vp8_adapter.h"
#include "api/video_codecs/video_encoder_factory_template.h"
#include "api/video_codecs/video_encoder_factory_template_libvpx_vp8_adapter.h"
#include "libyuv.h"
#include "media/base/video_broadcaster.h"
#include "modules/audio_device/include/audio_device_default.h"
#include "p2p/base/port.h"
#include "pc/video_track_source.h"
#include "rtc_base/ssl_adapter.h"
#include "rtc_base/time_utils.h"
#include "session.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <map>
#include <mutex>
#include <stdexcept>

namespace zeph {
namespace w = webrtc;
using PC = w::PeerConnectionInterface;
class CaptureSource : public w::VideoTrackSource {
public:
  CaptureSource() : VideoTrackSource(false) { SetState(kLive); }
  bool is_screencast() const override { return true; }
  w::VideoBroadcaster broadcaster;
  w::scoped_refptr<w::I420Buffer> last;

protected:
  w::VideoSourceInterface<w::VideoFrame> *source() override {
    return &broadcaster;
  }
};
struct Inbox {
  std::mutex mutex;
  std::deque<std::pair<char, std::string>> queue;
  std::map<uint64_t, Frame> latest;
  void put(char type, std::string data = {}) {
    std::lock_guard lock(mutex);
    if (queue.size() < 512)
      queue.emplace_back(type, std::move(data));
    else if (queue.back().first != '!')
      queue.emplace_back('!', "control queue overflow");
  }
};
struct Sink : w::VideoSinkInterface<w::VideoFrame> {
  uint64_t id;
  std::shared_ptr<Inbox> inbox;
  w::scoped_refptr<w::VideoTrackInterface> track;
  Sink(uint64_t id, std::shared_ptr<Inbox> q, w::VideoTrackInterface *t)
      : id(id), inbox(q), track(t) {
    track->AddOrUpdateSink(this, {});
  }
  ~Sink() { track->RemoveSink(this); }
  void OnFrame(const w::VideoFrame &video) override {
    auto yuv = video.video_frame_buffer()->ToI420();
    if (!yuv || yuv->width() <= 0 || yuv->height() <= 0 ||
        int64_t(yuv->width()) * yuv->height() > 16777216)
      return;
    Frame f{id, yuv->width(), yuv->height(), {}};
    f.bgra.resize(size_t(f.width) * f.height * 4);
    libyuv::I420ToARGB(yuv->DataY(), yuv->StrideY(), yuv->DataU(),
                       yuv->StrideU(), yuv->DataV(), yuv->StrideV(),
                       f.bgra.data(), f.width * 4, f.width, f.height);
    std::lock_guard lock(inbox->mutex);
    inbox->latest[id] = std::move(f);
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
struct Peer::Impl : w::PeerConnectionObserver, w::DataChannelObserver {
  std::shared_ptr<Inbox> q = std::make_shared<Inbox>();
  std::unique_ptr<w::Thread> network = w::Thread::CreateWithSocketServer(),
                             worker = w::Thread::Create(),
                             signaling = w::Thread::Create();
  w::scoped_refptr<w::PeerConnectionFactoryInterface> factory;
  w::scoped_refptr<PC> pc;
  w::scoped_refptr<w::DataChannelInterface> channel;
  std::unique_ptr<Signal, decltype(&zp_signal_free)> signal{nullptr,
                                                            zp_signal_free};
  struct Publication {
    w::scoped_refptr<CaptureSource> source;
    w::scoped_refptr<w::RtpTransceiverInterface> transceiver;
  };
  Handshake auth;
  bool failed = false;
  std::map<uint64_t, Publication> publications;
  std::map<std::string, std::unique_ptr<Sink>> sinks; // signaling thread
  bool host, initial = true, waiting = false, dirty = false,
             localPending = false;
  bool localPair = false;
  std::vector<uint8_t> signalBuffer = std::vector<uint8_t>(256 * 1024);
  explicit Impl(bool isHost, const std::string &address,
                const DeviceKey &device, const Bytes32 &realm)
      : auth(isHost, device, realm), host(isHost) {
    static const bool ssl = w::InitializeSSL();
    if (!ssl || !network->Start() || !worker->Start() || !signaling->Start())
      throw std::runtime_error("WebRTC thread initialization failed");
    w::PeerConnectionFactoryDependencies deps;
    deps.network_thread = network.get();
    deps.worker_thread = worker.get();
    deps.signaling_thread = signaling.get();
    deps.socket_factory = network->socketserver();
    deps.video_encoder_factory = std::make_unique<
        w::VideoEncoderFactoryTemplate<w::LibvpxVp8EncoderTemplateAdapter>>();
    deps.video_decoder_factory = std::make_unique<
        w::VideoDecoderFactoryTemplate<w::LibvpxVp8DecoderTemplateAdapter>>();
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
    if (address.starts_with("127.")) {
      w::PeerConnectionFactoryInterface::Options options;
      options.network_ignore_mask = 0;
      factory->SetOptions(options);
    }
    PC::RTCConfiguration cfg;
    cfg.sdp_semantics = w::SdpSemantics::kUnifiedPlan;
    cfg.bundle_policy = PC::kBundlePolicyMaxBundle;
    auto result = factory->CreatePeerConnectionOrError(
        cfg, w::PeerConnectionDependencies(this));
    if (!result.ok())
      throw std::runtime_error(result.error().message());
    pc = result.MoveValue();
    w::DataChannelInit init;
    init.negotiated = true;
    init.id = 0;
    auto dc = pc->CreateDataChannelOrError("zephpane/1", &init);
    if (!dc.ok())
      throw std::runtime_error(dc.error().message());
    channel = dc.MoveValue();
    channel->RegisterObserver(this);
    signal.reset(zp_signal_new(host, address.c_str()));
    if (!signal)
      throw std::runtime_error("Enter a local IPv4 address and port");
    if (host)
      setLocal();
  }
  ~Impl() {
    channel->UnregisterObserver();
    pc->Close();
    signaling->BlockingCall([this] { sinks.clear(); });
    publications.clear();
    channel = nullptr;
    pc = nullptr;
    factory = nullptr;
  }
  void setLocal() {
    localPending = true;
    waiting = host;
    pc->SetLocalDescription(w::make_ref_counted<LocalDone>(q));
  }
  void remote(const std::string &sdp) {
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
    if (s == PC::PeerConnectionState::kFailed ||
        s == PC::PeerConnectionState::kDisconnected)
      q->put('!', "ICE disconnected");
  }
  void OnIceSelectedCandidatePairChanged(
      const w::CandidatePairChangeEvent &e) override {
    auto &pair = e.selected_candidate_pair;
    const bool local = std::string_view(pair.local.type_name()) == "host" &&
                       std::string_view(pair.remote.type_name()) == "host" &&
                       pair.local.address().IsPrivateIP() &&
                       pair.remote.address().IsPrivateIP();
    q->put('B', local ? "lan" : "network");
    q->put('P', std::string(pair.local.type_name()) + "/" +
                    pair.local.protocol() + " " +
                    pair.local.address().ToString() + " -> " +
                    pair.remote.address().ToString());
  }
  void OnStateChange() override {
    if (channel->state() == w::DataChannelInterface::kOpen)
      q->put('O');
    if (channel->state() == w::DataChannelInterface::kClosed)
      q->put('!', "peer closed");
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
  bool send(const std::string &s) {
    return s.size() <= 256 * 1024 &&
           channel->state() == w::DataChannelInterface::kOpen &&
           channel->Send(w::DataBuffer(s));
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
    std::deque<std::pair<char, std::string>> items;
    {
      std::lock_guard lock(q->mutex);
      items.swap(q->queue);
    }
    for (auto &[type, s] : items) {
      if (std::getenv("ZP_TRACE"))
        std::cerr << (host ? "host " : "viewer ") << type
                  << " bytes=" << s.size()
                  << " gather=" << pc->ice_gathering_state()
                  << " pending=" << localPending << "\n";
      if (type == '!') {
        if (s == "peer closed" && auth.complete()) {
          failed = true;
          // Preserve any ordered goodbye already delivered by the channel.
          events.push_back({Event::Fault, s});
          return events;
        }
        return fail(s);
      }
      if ((type == 'C' || type == 'S') && !auth.complete())
        return fail("premature data");
      if (type == 'S' && !auth.sameCertificate(s))
        return fail("certificate changed");
      if (type == 'P')
        events.push_back({Event::Route, s});
      if (type == 'B' && host) {
        localPair = s == "lan";
        // The default camera ramp-up starves the last of several simultaneous
        // display senders. Apply the LAN start rate only to two host candidates
        // on private addresses. The congestion controller still adapts it.
        w::BitrateSettings settings;
        settings.start_bitrate_bps = localPair ? 18000000 : 2000000;
        settings.min_bitrate_bps = localPair ? 1200000 : 64000;
        settings.max_bitrate_bps = localPair ? 64000000 : 12000000;
        if (!pc->SetBitrate(settings).ok())
          std::cerr << "WebRTC using default send rate\n";
      }
      if (type == 'C')
        events.push_back({Event::Control, s});
      if (type == 'S' && !initial)
        remote(s);
      if (type == 'R') {
        if (host)
          waiting = false;
        else
          setLocal();
      }
      if ((type == 'L' || type == 'G') && localPending &&
          (!initial ||
           pc->ice_gathering_state() == PC::kIceGatheringComplete)) {
        std::string desc;
        signaling->BlockingCall([&] {
          if (auto *local = pc->local_description())
            local->ToString(&desc);
        });
        localPending = false;
        bool ok =
            initial
                ? zp_signal_send(signal.get(),
                                 reinterpret_cast<const uint8_t *>(desc.data()),
                                 desc.size())
                : send("S" + desc);
        if (!ok)
          events.push_back({Event::Fault, "SDP delivery failed"});
      }
      if (type == 'O') {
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
        proofDeadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(15);
      }
      if (type == 'A') {
        std::string reply;
        if (!auth.receive(s, reply) || (!reply.empty() && !send(reply)))
          return fail("device proof failed");
        if (auth.complete()) {
          initial = false;
          events.push_back({Event::Pair, auth.pairCode()});
          events.push_back({Event::Open, {}});
        }
      }
    }
    if (initial && std::chrono::steady_clock::now() > proofDeadline)
      return fail("device proof timed out");
    if (!initial && host && dirty && !waiting) {
      dirty = false;
      setLocal();
    }
    return events;
  }
};
Peer::Peer(bool h, const std::string &a) : Peer(h, a, DeviceKey{}) {}
Peer::Peer(bool h, const std::string &a, const DeviceKey &device,
           const Bytes32 &realm)
    : p(std::make_unique<Impl>(h, a, device, realm)) {}
const std::string &Peer::remoteKey() const { return p->auth.peerKey(); }
Peer::~Peer() = default;
std::vector<Event> Peer::poll() { return p->poll(); }
bool Peer::send(const std::string &s) {
  return !p->failed && p->auth.complete() && !s.empty() && s.front() == '{' &&
         p->send(s);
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
  for (auto &[id, f] : latest)
    result.push_back(std::move(f));
  return result;
}
bool Peer::publish(uint64_t id) {
  if (p->failed || !p->host || !id || p->initial ||
      p->publications.contains(id))
    return false;
  auto source = w::make_ref_counted<CaptureSource>();
  auto track = p->factory->CreateVideoTrack(source, std::to_string(id));
  w::RtpTransceiverInit init;
  init.direction = w::RtpTransceiverDirection::kSendOnly;
  init.stream_ids = {"zephpane"};
  w::RtpEncodingParameters encoding;
  encoding.min_bitrate_bps = p->localPair ? 220000 : 50000;
  encoding.max_bitrate_bps = p->localPair ? 16000000 : 7500000;
  encoding.max_framerate = 60;
  init.send_encodings.push_back(encoding);
  auto t = p->pc->AddTransceiver(track, init);
  if (!t.ok())
    return false;
  p->publications.emplace(id, Impl::Publication{source, t.MoveValue()});
  p->dirty = true;
  return true;
}
void Peer::remove(uint64_t id) {
  auto i = p->publications.find(id);
  if (i == p->publications.end())
    return;
  i->second.transceiver->StopStandard();
  p->publications.erase(i);
  p->dirty = true;
}
void Peer::push(uint64_t id, int width, int height, const uint8_t *bgra,
                int stride) {
  auto i = p->publications.find(id);
  if (i == p->publications.end() || !bgra || width < 1 || height < 1 ||
      stride < width * 4)
    return;
  auto b = w::I420Buffer::Create(width, height);
  if (libyuv::ARGBToI420(bgra, stride, b->MutableDataY(), b->StrideY(),
                         b->MutableDataU(), b->StrideU(), b->MutableDataV(),
                         b->StrideV(), width, height))
    return;
  i->second.source->last = b;
  repeat(id);
}
void Peer::repeat(uint64_t id) {
  auto i = p->publications.find(id);
  if (i == p->publications.end() || !i->second.source->last)
    return;
  i->second.source->broadcaster.OnFrame(
      w::VideoFrame::Builder()
          .set_video_frame_buffer(i->second.source->last)
          .set_timestamp_us(w::TimeMicros())
          .build());
}
} // namespace zeph
