#include "sound.h"
#include "packet.h"
#include "policy.h"
#include "third_party/opus/src/include/opus.h"
#include <map>
#include <stdexcept>

namespace zeph {
bool audioAllowed(uint32_t rights, bool fusion, bool system, uint64_t source,
                  bool visible, bool personalSystem) {
  if (!granted(rights, Audio))
    return false;
  if (system)
    return (!fusion || personalSystem) && !source && granted(rights, Desktop);
  return fusion && source && visible && granted(rights, Fusion);
}
namespace {
constexpr uint8_t version = 1;
constexpr int frame = 960;
constexpr int packetLimit = 1275;
struct Codec {
  std::unique_ptr<OpusEncoder, decltype(&opus_encoder_destroy)> enc{
      nullptr, opus_encoder_destroy};
  std::unique_ptr<OpusDecoder, decltype(&opus_decoder_destroy)> dec{
      nullptr, opus_decoder_destroy};
  uint64_t number = 0;
  SoundStats stats;
};
} // namespace
struct SoundBus::State {
  DataPort &port;
  bool host, active = false;
  std::map<uint64_t, Codec> channels;
  State(DataPort &port, bool host, uint32_t rights) : port(port), host(host) {
    if (!granted(rights, Audio) || !port.begin())
      throw std::invalid_argument("audio grant");
    active = true;
  }
  void stop() {
    if (active)
      port.end();
    active = false;
    channels.clear();
  }
  ~State() { stop(); }
};
SoundBus::SoundBus(DataPort &port, bool host, uint32_t rights)
    : p(std::make_unique<State>(port, host, rights)) {}
SoundBus::~SoundBus() = default;
bool SoundBus::add(uint64_t token, bool lowBandwidth) {
  if (!token || !p->active || p->channels.contains(token) ||
      p->channels.size() >= 4)
    return false;
  Codec c;
  int error;
  if (p->host) {
    c.enc.reset(opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, &error));
    if (!c.enc || error ||
        opus_encoder_ctl(c.enc.get(),
                         OPUS_SET_BITRATE(lowBandwidth ? 32000 : 96000)) !=
            OPUS_OK ||
        opus_encoder_ctl(c.enc.get(), OPUS_SET_COMPLEXITY(5)) != OPUS_OK)
      return false;
  } else {
    c.dec.reset(opus_decoder_create(48000, 2, &error));
    if (!c.dec || error)
      return false;
  }
  p->channels.emplace(token, std::move(c));
  return true;
}
bool SoundBus::remove(uint64_t token) { return p->channels.erase(token) != 0; }
bool SoundBus::push(uint64_t token, const Stereo &samples) {
  if (!p->host || !p->active || !p->channels.contains(token))
    return false;
  auto &c = p->channels.at(token);
  std::array<uint8_t, packetLimit> buf;
  auto n = opus_encode(c.enc.get(), samples.data(), frame, buf.data(),
                       int(buf.size()));
  if (n <= 0 || c.number >= 0xffffffffu)
    return false;
  auto data = wire::Packet(version)
                  .number(token)
                  .number(++c.number, 4)
                  .bytes({buf.data(), size_t(n)})
                  .data;
  auto result = p->port.send(data);
  if (result == Delivery::Closed)
    return false;
  if (result == Delivery::Queued) {
    ++c.stats.frames;
    c.stats.bytes += data.size();
  } else
    ++c.stats.skipped;
  return true;
}
bool SoundBus::poll(const Play &play) try {
  using namespace wire;
  if (!p->active || !p->port.online())
    return false;
  for (int i = 0; i < 12; ++i) {
    auto data = p->port.take();
    if (data.empty())
      break;
    expect(!p->host && bool(play));
    auto size = data.size();
    Cursor pkt(std::move(data));
    expect(pkt.tag() == version);
    auto token = pkt.number(), seq = pkt.number(4);
    auto opus = pkt.tail();
    expect(token && seq && !opus.empty() && opus.size() <= packetLimit);
    auto it = p->channels.find(token);
    if (it == p->channels.end())
      continue;
    auto &c = it->second;
    if (seq <= c.number) {
      ++c.stats.skipped;
      continue;
    }
    if (c.number && seq > c.number + 1) {
      auto missing = seq - c.number - 1;
      c.stats.skipped += missing;
      // Conceal one isolated gap. Never replay a long backlog after a stall.
      if (missing == 1) {
        Stereo plc;
        if (opus_decode(c.dec.get(), nullptr, 0, plc.data(), frame, 0) == frame)
          play(token, plc);
      } else
        opus_decoder_ctl(c.dec.get(), OPUS_RESET_STATE);
    }
    Stereo samples;
    expect(opus_decode(c.dec.get(), opus.data(), int(opus.size()),
                       samples.data(), frame, 0) == frame);
    c.number = seq;
    ++c.stats.frames;
    c.stats.bytes += size;
    play(token, samples);
  }
  return true;
} catch (const wire::Malformed &) {
  p->stop();
  return false;
}
SoundStats SoundBus::stats(uint64_t token) const {
  auto it = p->channels.find(token);
  return it == p->channels.end() ? SoundStats{} : it->second.stats;
}
void SoundBus::revoke() { p->stop(); }
} // namespace zeph
