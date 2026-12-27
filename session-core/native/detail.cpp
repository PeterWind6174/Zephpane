#include "detail.h"
#include "packet.h"
#include "third_party/zlib/zlib.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <deque>
#include <future>
#include <map>
#include <stdexcept>
#include <tuple>

namespace zeph {
namespace {
using namespace wire;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr size_t maxDecoded = 16777216u * 4;
constexpr size_t maxRetained = 128u * 1024 * 1024;
constexpr size_t maxTracks = 48;
constexpr size_t maxEncoded = maxDecoded + 128 * 1024;
constexpr size_t blockSize = DataPort::maxPacket - 29;
constexpr uint8_t wireVersion = 1;
bool valid(int width, int height) {
  return width > 0 && height > 0 && width <= 65535 && height <= 65535 &&
         uint64_t(width) * height * 4 <= maxDecoded;
}
struct Image {
  StillId key;
  int width{}, height{};
  Bytes bytes;
};
Bytes pack(const Bytes &bytes, int level) {
  Bytes out(compressBound(static_cast<uLong>(bytes.size())));
  uLongf size = static_cast<uLongf>(out.size());
  if (compress2(out.data(), &size, bytes.data(),
                static_cast<uLong>(bytes.size()), level) != Z_OK ||
      size > maxEncoded)
    return {};
  out.resize(size);
  return out;
}
Image unpack(Image image) {
  Bytes out(size_t(image.width) * image.height * 4);
  uLongf n = static_cast<uLongf>(out.size());
  uLong used = static_cast<uLong>(image.bytes.size());
  if (uncompress2(out.data(), &n, image.bytes.data(), &used) != Z_OK ||
      n != out.size() || used != image.bytes.size())
    return {};
  image.bytes = std::move(out);
  return image;
}
struct Record {
  std::shared_ptr<Bytes> pixels;
  unsigned settleMs{}, speed{};
  int w{}, h{};
  uint64_t revision{}, lastFocused{};
  Clock::time_point due = Clock::time_point::max();
  Clock::time_point awaiting{};
  bool deferred{}, retried{};
  StillStats stats;
};
} // namespace

struct StillPublisher::Impl {
  DataPort &port;
  const size_t budget;
  std::map<uint64_t, Record> entries;
  size_t retained{}, offset{};
  uint64_t nextRevision{}, turn{};
  std::future<Bytes> compressing;
  Image active;
  std::vector<StillId> invalid;
  std::chrono::milliseconds settle{550};
  unsigned kib = 1536;
  Clock::time_point schedule{};
  Impl(DataPort &port, size_t limit) : port(port), budget(std::min(limit, maxRetained)) {
    if (!port.begin())
      throw std::runtime_error("still channel unavailable");
  }
  ~Impl() { port.end(); }
  void invalidate(uint64_t track, Record &r) {
    if (r.stats.held)
      invalid.push_back({track, r.revision});
    r.stats.held = false;
    r.awaiting = {};
    r.deferred = false;
    r.retried = false;
    r.revision = ++nextRevision;
    r.due = Clock::now() + (r.settleMs ? std::chrono::milliseconds(r.settleMs) : settle);
    if (active.key.track == track) {
      active = {};
      offset = 0;
    }
  }
  bool tick(const std::function<void(StillId)> &notify, uint64_t preferred,
            Clock::time_point now) {
    for (auto key : invalid)
      notify(key);
    invalid.clear();
    if (!port.online())
      return false;
    if (compressing.valid()) {
      if (compressing.wait_for(0ms) != std::future_status::ready)
        return true;
      auto data = compressing.get();
      if (active.key.track && !data.empty()) {
        active.bytes = std::move(data);
        schedule = std::max(schedule, now);
      } else
        active = {};
    }
    auto front = entries.find(preferred);
    // WGC may never produce another dirty frame for this page. If its
    // receipt was lost or expired, use one idle turn for a fresh offer.
    // Never displace work in progress, retry a background page or accept
    // the original receipt. A change or retirement cancels the attempt.
    if (!active.key.track && front != entries.end()) {
      auto &r = front->second;
      if (r.pixels && !r.retried && r.awaiting != Clock::time_point{} &&
          r.awaiting <= now) {
        r.awaiting = {};
        r.retried = true;
        ++r.stats.retries;
        r.due = now;
      }
    }
    const bool ready = front != entries.end() && front->second.due <= now;
    if (ready && active.key.track && active.key.track != preferred) {
      // The ordered stream accepts one partial image. A new offset-zero
      // packet supersedes it. Yield at most once per unchanged picture,
      // and only if more than one second of work remains and at most one
      // second has been sent. A later attempt starts with a new revision.
      auto &old = entries.at(active.key.track);
      const size_t second = 1024ULL * (old.speed ? old.speed : kib);
      if (!old.deferred && offset <= second &&
          active.bytes.size() - offset > second) {
        old.deferred = true;
        old.due = now;
        active = {};
        offset = 0;
      }
    }
    if (!active.key.track) {
      // Captures in a single batch can settle a few milliseconds apart.
      // Avoid starting a large background image in that last frame.
      if (!ready && front != entries.end() && front->second.due <= now + 40ms)
        return true;
      // One encoded image per connection. Reusing a retained raw image here
      // keeps compression off the capture and control threads.
      auto earlier = [](const auto &a, const auto &b) {
        return a.second.due < b.second.due;
      };
      auto it = ready ? front
                      : std::min_element(entries.begin(), entries.end(), earlier);
      if (it == entries.end() || it->second.due > now)
        return true;
      auto &[id, r] = *it;
      r.due = Clock::time_point::max();
      r.revision = ++nextRevision;
      active = {{id, r.revision}, r.w, r.h, {}};
      offset = 0;
      // At capped WAN rates, the bytes saved on a page of text outweigh
      // the extra compression time. Keep the fast path for LAN and icons.
      const bool compact = (r.speed ? r.speed : kib) <= 560 && r.pixels->size() >= 128 * 1024;
      const int level = compact ? 4 : Z_BEST_SPEED;
      compressing = std::async(std::launch::async, [pixels = r.pixels, level] {
        return pack(*pixels, level);
      });
      return true;
    }
    // Allow a small burst per tick but never make up seconds of missed
    // capacity at once. Delivery::Busy leaves the current slice untouched.
    schedule = std::max(schedule, now - 32ms);
    while (schedule <= now && offset < active.bytes.size()) {
      auto n = std::min(blockSize, active.bytes.size() - offset);
      auto packet = Packet(wireVersion)
                        .number(active.key.track)
                        .number(active.key.revision)
                        .number(active.width, 2)
                        .number(active.height, 2)
                        .number(active.bytes.size(), 4)
                        .number(offset, 4)
                        .bytes({active.bytes.data() + offset, n})
                        .data;
      auto result = port.send(packet);
      if (result == Delivery::Busy)
        return true;
      if (result == Delivery::Closed)
        return false;
      offset += n;
      auto &target = entries.at(active.key.track);
      target.stats.bytes += packet.size();
      schedule += std::chrono::microseconds(packet.size() * 1000000ULL /
                                            (1024ULL * (target.speed ? target.speed : kib)));
    }
    if (offset == active.bytes.size()) {
      // The independent control channel may be delayed, or the receiving
      // window may have closed. Only this track waits for verification.
      entries.at(active.key.track).awaiting = now + 5s;
      active = {};
      offset = 0;
    }
    return true;
  }
};
StillPublisher::StillPublisher(DataPort &port, size_t limit)
    : p(std::make_unique<Impl>(port, limit)) {}
StillPublisher::~StillPublisher() = default;
void StillPublisher::profile(unsigned ms, unsigned speed) {
  p->settle = std::chrono::milliseconds(std::clamp(ms, 100u, 4000u));
  p->kib = std::clamp(speed, 64u, 8192u);
}
bool StillPublisher::observe(uint64_t id, int w, int h, const uint8_t *bgra,
                             int stride, bool *resumed, bool preferred, unsigned settleMs, unsigned speed) {
  if (resumed)
    *resumed = false;
  if (!id || !bgra || !valid(w, h) || stride < w * 4)
    return true;
  auto n = size_t(w) * h * 4;
  auto it = p->entries.find(id);
  if (it != p->entries.end() &&
      (it->second.w != w || it->second.h != h || !it->second.pixels)) {
    if (resumed)
      *resumed = it->second.stats.held;
    forget(id);
    it = p->entries.end();
  }
  if (it == p->entries.end()) {
    if (n > p->budget)
      return true;
    while (p->retained + n > p->budget || p->entries.size() >= maxTracks) {
      if (!preferred)
        return true;
      const bool needSlot = p->entries.size() >= maxTracks;
      auto rank = [&](const auto &entry) {
        const auto &[key, r] = entry;
        return std::tuple(!needSlot && !r.pixels, key == p->active.key.track,
                          r.lastFocused, needSlot ? r.stats.held : !r.stats.held);
      };
      auto victim = std::min_element(p->entries.begin(), p->entries.end(),
          [&](const auto &a, const auto &b) { return rank(a) < rank(b); });
      if (victim == p->entries.end())
        return true;
      auto &r = victim->second;
      if (!needSlot && r.stats.held && r.pixels) {
        // A verified, unchanged frame is already on the viewer. Keep only
        // its receipt so the next capture or revocation resumes video once.
        p->retained -= r.pixels->size();
        r.pixels.reset();
      } else {
        forget(victim->first);
      }
    }
    it = p->entries.try_emplace(id).first;
    it->second.w = w;
    it->second.h = h;
    p->retained += n;
  }
  auto &r = it->second;
  r.settleMs = settleMs ? std::clamp(settleMs, 100u, 4000u) : 0;
  r.speed = speed ? std::clamp(speed, 64u, 8192u) : 0;
  if (preferred)
    r.lastFocused = ++p->turn;
  const auto rowBytes = size_t(w) * 4;
  size_t first = 0;
  if (r.pixels) {
    while (first < size_t(h) &&
           !std::memcmp(r.pixels->data() + first * rowBytes,
                        bgra + first * stride, rowBytes))
      ++first;
    if (first == size_t(h)) {
      ++r.stats.repeats;
      return false;
    }
  }
  if (resumed)
    *resumed |= r.stats.held;
  p->invalidate(id, r);
  // An encoder can still hold the old picture. Only reuse the verified
  // prefix when updating our own buffer in place.
  if (r.pixels.use_count() != 1) {
    r.pixels = std::make_shared<Bytes>(n);
    first = 0;
  }
  if (rowBytes == size_t(stride)) {
    const size_t from = first * rowBytes;
    std::memcpy(r.pixels->data() + from, bgra + from, n - from);
  } else {
    for (size_t y = first; y < size_t(h); ++y)
      std::memcpy(r.pixels->data() + y * rowBytes, bgra + y * stride, rowBytes);
  }
  ++r.stats.changes;
  return true;
}
void StillPublisher::refresh(uint64_t id) {
  auto it = p->entries.find(id);
  if (it == p->entries.end())
    return;
  if (it->second.pixels)
    p->invalidate(id, it->second);
  else
    forget(id);
}
bool StillPublisher::uncover(StillId displayed) {
  const auto it = p->entries.find(displayed.track);
  if (it == p->entries.end())
    return false;
  const auto &r = it->second;
  if (r.stats.held && displayed.revision == r.revision)
    return true;
  // WGC can remain idle indefinitely. Do not discard a pending picture
  // or reset its settle timer. An older viewer may have dropped a partial
  // or verified picture, in which case it will need a new revision.
  if (r.due == Clock::time_point::max())
    refresh(displayed.track);
  return false;
}
void StillPublisher::forget(uint64_t id) {
  auto it = p->entries.find(id);
  if (it == p->entries.end())
    return;
  p->invalidate(id, it->second);
  if (it->second.pixels)
    p->retained -= it->second.pixels->size();
  p->entries.erase(it);
}
bool StillPublisher::tick(const std::function<void(StillId)> &fn,
                          uint64_t preferred, Clock::time_point now) {
  return p->tick(fn, preferred, now);
}
bool StillPublisher::confirm(StillId key, Clock::time_point now) {
  auto it = p->entries.find(key.track);
  if (it == p->entries.end() || it->second.revision != key.revision ||
      it->second.awaiting == Clock::time_point{} ||
      it->second.awaiting <= now)
    return false;
  auto &r = it->second;
  r.awaiting = {};
  ++r.stats.commits;
  r.stats.held = true;
  return true;
}
StillStats StillPublisher::stats(uint64_t id) const {
  auto it = p->entries.find(id);
  return it == p->entries.end() ? StillStats{} : it->second.stats;
}
struct StillReceiver::Impl {
  DataPort &port;
  Image receiving;
  std::deque<Image> waiting;
  size_t total{};
  uint64_t highest{};
  std::future<Image> decoding;
  StillId pending{};
  explicit Impl(DataPort &p) : port(p) {
    if (!port.begin())
      throw std::runtime_error("still channel unavailable");
  }
  ~Impl() { port.end(); }
  void dropThrough(StillId key) {
    auto obsolete = [key](StillId id) {
      return id.track == key.track && id.revision <= key.revision;
    };
    if (obsolete(receiving.key))
      receiving = {};
    if (obsolete(pending))
      pending = {};
    std::erase_if(waiting, [&](const Image &i) { return obsolete(i.key); });
  }
  void retain(Image image) {
    // A different track can arrive before the control channel confirms
    // this one. Bound unconfirmed pixels by the same budget as the sender.
    auto bytes = image.bytes.size();
    for (auto &old : waiting)
      bytes += old.bytes.size();
    while (!waiting.empty() &&
           (bytes > maxRetained || waiting.size() >= maxTracks)) {
      bytes -= waiting.front().bytes.size();
      waiting.pop_front();
    }
    waiting.push_back(std::move(image));
  }
  bool tick(const Permit &allow, const std::function<void(StillId)> &verify) {
    if (!port.online())
      return false;
    if (decoding.valid()) {
      if (decoding.wait_for(0ms) != std::future_status::ready)
        return true;
      auto image = decoding.get();
      if (image.key.track && image.key == pending &&
          allow(image.key.track, image.width, image.height)) {
        const auto key = image.key;
        retain(std::move(image));
        verify(key);
      }
      pending = {};
    }
    for (int count = 0; count < 16; count++) {
      auto bytes = port.take();
      if (bytes.empty())
        break;
      Cursor cursor(std::move(bytes));
      expect(cursor.tag() == wireVersion);
      StillId key{cursor.number(), cursor.number()};
      const auto w = int(cursor.number(2)), h = int(cursor.number(2));
      const auto size = cursor.number(4), offset = cursor.number(4);
      auto body = cursor.tail();
      expect(key.revision && key.track && valid(w, h) && size &&
             size <= maxEncoded && offset < size &&
             body.size() == std::min<uint64_t>(blockSize, size - offset));
      if (!offset) {
        if (key.revision <= highest)
          continue;
        highest = key.revision;
        receiving = {};
        dropThrough(key);
        if (!allow(key.track, w, h))
          continue;
        receiving = {key, w, h, {}};
        total = size;
      }
      if (receiving.key != key)
        continue;
      expect(total == size && receiving.width == w && receiving.height == h &&
             receiving.bytes.size() == offset);
      receiving.bytes.insert(receiving.bytes.end(), body.begin(), body.end());
      if (receiving.bytes.size() == total) {
        if (allow(key.track, w, h)) {
          pending = key;
          decoding =
              std::async(std::launch::async, unpack, std::move(receiving));
        }
        receiving = {};
        break;
      }
    }
    return true;
  }
};
StillReceiver::StillReceiver(DataPort &port)
    : p(std::make_unique<Impl>(port)) {}
StillReceiver::~StillReceiver() = default;
bool StillReceiver::tick(const Permit &permit,
                         const std::function<void(StillId)> &verify) try {
  return p->tick(permit, verify);
} catch (const wire::Malformed &) {
  clear();
  p->port.end();
  return false;
}
Frame StillReceiver::commit(StillId key, const Permit &allow) {
  const auto it = std::find_if(p->waiting.begin(), p->waiting.end(),
                               [key](const Image &i) { return i.key == key; });
  if (!key.track || it == p->waiting.end())
    return {};
  auto image = std::move(*it);
  p->waiting.erase(it);
  if (!allow(key.track, image.width, image.height))
    return {};
  return {key.track, image.width, image.height, std::move(image.bytes)};
}
void StillReceiver::resume(StillId key) { p->dropThrough(key); }
void StillReceiver::forget(uint64_t id) { p->dropThrough({id, UINT64_MAX}); }
void StillReceiver::clear() {
  p->receiving = {};
  p->waiting.clear();
  p->pending = {};
}
} // namespace zeph
