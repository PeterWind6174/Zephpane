#include "SoundCenter.h"
#include "policy.h"
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <QDeadlineTimer>
#include <QThread>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>

namespace {
// A route notification alone is not a failure. Core Audio usually reroutes
// the queue by itself. Only shorten the no-progress grace period on a switch.
struct DefaultOutput {
  static inline std::atomic<unsigned> generation{};
  AudioObjectPropertyAddress route{kAudioHardwarePropertyDefaultOutputDevice,
                                  kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
  static OSStatus changed(AudioObjectID, UInt32, const AudioObjectPropertyAddress *, void *) {
    ++generation;
    return noErr;
  }
  DefaultOutput() {
    AudioObjectAddPropertyListener(kAudioObjectSystemObject, &route, changed, nullptr);
  }
  ~DefaultOutput() {
    AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &route, changed, nullptr);
  }
};
class Speaker {
  AudioQueueRef queue{};
  std::atomic<unsigned> callbacks{};
  unsigned lastCallback{}, route{}, retries{};
  QElapsedTimer progress, started;
  QDeadlineTimer reopen{0};
  std::mutex lock;
  std::deque<zeph::Stereo> samples;
  unsigned waiting = 2;
  std::atomic<bool> failed{false};
#ifdef ZP_FIXTURE_BINARY
  std::atomic<bool> consumed{false};
#endif
  static void fill(void *context, AudioQueueRef queue,
                   AudioQueueBufferRef buffer) {
    auto &speaker = *static_cast<Speaker *>(context);
    {
      std::lock_guard guard(speaker.lock);
      if (speaker.samples.empty()) {
        speaker.waiting = 2;
        std::memset(buffer->mAudioData, 0, sizeof(zeph::Stereo));
      } else if (speaker.samples.size() < speaker.waiting) {
        std::memset(buffer->mAudioData, 0, sizeof(zeph::Stereo));
      } else {
        speaker.waiting = 1;
        std::memcpy(buffer->mAudioData, speaker.samples.front().data(),
                    sizeof(zeph::Stereo));
#ifdef ZP_FIXTURE_BINARY
        if (speaker.samples.front().front() != 0)
          speaker.consumed = true;
#endif
        speaker.samples.pop_front();
      }
    }
    buffer->mAudioDataByteSize = sizeof(zeph::Stereo);
    if (AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr) != noErr)
      speaker.failed = true;
    else
      ++speaker.callbacks;
  }

public:
  bool healthy() const { return !failed.load(); }
  // Only decoded PCM still waiting for an output callback. This excludes
  // AudioQueue and the output device; it is not an end-to-end latency.
  int queuedMs() {
    std::unique_lock guard(lock, std::try_to_lock);
    return guard && queue && healthy() ? int(samples.size()) * 20 : -1;
  }
#ifdef ZP_FIXTURE_BINARY
  bool drained() const { return consumed.load(); }
  void failForTest() { failed = true; }
  bool reopenedForTest() const { return retries > 0 && queue && healthy(); }
#endif
  bool open(int volume) {
    static DefaultOutput watch;
    route = DefaultOutput::generation;
    failed = false;
    lastCallback = callbacks;
    started.start();
    progress.start();
    AudioStreamBasicDescription format{};
    format.mSampleRate = 48000;
    format.mFormatID = kAudioFormatLinearPCM;
    format.mFormatFlags =
        kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked;
    format.mBytesPerPacket = format.mBytesPerFrame = 4;
    format.mFramesPerPacket = 1;
    format.mChannelsPerFrame = 2;
    format.mBitsPerChannel = 16;
    if (AudioQueueNewOutput(&format, fill, this, nullptr, nullptr, 0, &queue) !=
        noErr)
      return false;
    if (!level(volume))
      return false;
    for (int i = 0; i < 3; i++) {
      AudioQueueBufferRef b{};
      if (AudioQueueAllocateBuffer(queue, sizeof(zeph::Stereo), &b) != noErr)
        return false;
      fill(this, queue, b);
    }
    return healthy() && AudioQueueStart(queue, nullptr) == noErr;
  }
  void submit(const zeph::Stereo &s) {
    std::lock_guard guard(lock);
    if (samples.size() >= 5)
      samples.pop_front();
    samples.push_back(s);
  }
  bool level(int v) {
    return queue && AudioQueueSetParameter(queue, kAudioQueueParam_Volume,
                                           float(v) / 100.f) == noErr;
  }
  void dispose() {
    if (!queue)
      return;
    AudioQueueStop(queue, true);
    AudioQueueDispose(queue, true);
    queue = nullptr;
    waiting = 2;
  }
  void volume(int value) {
    if (queue && !level(value))
      failed = true;
  }
  // The UI timer owns disposal and creation. Never close a queue in its
  // callback. Keep the same receive stream, user gain and Windows mute lease.
  bool maintain(int volume) {
    const auto count = callbacks.load();
    if (count != lastCallback) {
      progress.start();
      lastCallback = count;
      route = DefaultOutput::generation;
      if (started.isValid() && started.elapsed() > 2000)
        retries = 0;
    }
    if (queue && healthy() && progress.elapsed() <
        (route != DefaultOutput::generation ? 350 : 950))
      return true;
    if (queue)
      dispose();
    if (!reopen.hasExpired())
      return true;
    if (retries >= 6)
      return false;
    reopen = QDeadlineTimer(125 << std::min(3u, retries++));
    if (!open(volume))
      dispose();
    return true;
  }
  ~Speaker() { dispose(); }
};
} // namespace
#ifdef ZP_FIXTURE_BINARY
bool silentQueueCheck() {
  Speaker speaker;
  if (!speaker.open(0))
    return false;
  // Keep this queue's gain at zero. Exercise real callback consumption,
  // without changing the system volume or playing an audible test tone.
  zeph::Stereo sample{};
  sample.front() = 256;
  for (int i = 0; i < 4; ++i)
    speaker.submit(sample);
  for (int i = 0; i < 100 && !speaker.drained(); ++i)
    QThread::msleep(10);
  if (!speaker.drained() || !speaker.healthy() || !speaker.level(0))
    return false;
  speaker.failForTest();
  return speaker.maintain(0) && speaker.reopenedForTest();
}
#endif

struct SoundCenter::Channel {
  int id{};
  quint64 token{};
  QString title, state;
  QDeadlineTimer deadline;
  std::unique_ptr<Speaker> speaker;
  int level = 60;
  bool low{};
  zeph::SoundStats last;
  QElapsedTimer started, lastPacket, lastSignal;
  QString reception() const {
    if (state != "live")
      return {};
    if (!level)
      return "muted";
    if (lastSignal.isValid() && lastSignal.elapsed() < 1800)
      return "signal";
    if (!started.isValid() || started.elapsed() < 2200)
      return {};
    return lastPacket.isValid() && lastPacket.elapsed() < 1800 ? "silent" : "waiting";
  }
  // Peak before the per-stream volume. Keep levels only, never PCM history.
  struct Meter {
    int peak{};
    QElapsedTimer hold;
    void sample(int value) {
      if (value > peak || !hold.isValid() || hold.elapsed() >= 800) {
        peak = value;
        hold.start();
      }
    }
    int db() const {
      if (!peak || !hold.isValid() || hold.elapsed() >= 800)
        return -96;
      return int(std::lround(20. * std::log10(peak / 32768.)));
    }
  } left, right;
  void measure(const zeph::Stereo &block) {
    int l = 0, r = 0;
    for (size_t i = 0; i < block.size(); i += 2) {
      l = std::max(l, std::abs(int(block[i])));
      r = std::max(r, std::abs(int(block[i + 1])));
    }
    lastPacket.start();
    if (std::max(l, r) >= 33) // about -60 dBFS, above Opus silence noise
      lastSignal.start();
    left.sample(l);
    right.sample(r);
  }
};
SoundCenter::SoundCenter() {
  timer.setInterval(10);
  timer.setTimerType(Qt::PreciseTimer);
  connect(&timer, &QTimer::timeout, this, &SoundCenter::poll);
}
SoundCenter::~SoundCenter() { close(); }
void SoundCenter::close() {
  appliedDefault = false;
  systemWanted = true;
  clearStreams();
}
void SoundCenter::clearStreams() {
  timer.stop();
  audio.reset();
  channelsById.clear();
  epoch = 0;
  scope = 0;
  connection = nullptr;
  const bool notify = enabled && rows.isEmpty();
  enabled = systemOwner = muted = failedMute = false;
  mute = true;
  refresh();
  if (notify)
    emit changed();
}
void SoundCenter::bind(zeph::Peer *peer, uint32_t rights, quint64 generation,
                       bool isFusion, bool suspended, bool owner,
                       const QJsonObject &status, bool playOnConnect) {
  auto allowed = rights & (zeph::Audio | zeph::Fusion | zeph::Desktop);
  if (!peer || !(allowed & zeph::Audio) || suspended || !generation) {
    if (connection)
      clearStreams();
    return;
  }
  const bool automatic = owner && status["personalSound"].toBool() &&
                         (allowed & zeph::Desktop);
  if (peer == connection && allowed == scope && automatic == systemOwner) {
    if (automatic)
      outputState(status);
    const auto channel = channelsById.find(0);
    const bool matching = channel != channelsById.end() && channel->second->token &&
        qint64(channel->second->token) == status["systemToken"].toInteger();
    if ((epoch == generation && isFusion == fusion) ||
        (automatic && (matching || !systemWanted))) {
      if (epoch != generation || !isFusion) {
        std::erase_if(channelsById, [&](const auto &ch) {
          if (!ch.first)
            return false;
          end(*ch.second, {}, false);
          return true;
        });
      }
      epoch = generation;
      fusion = isFusion;
      refresh();
      return;
    }
  }
  clearStreams();
  scope = allowed;
  epoch = generation;
  connection = peer;
  fusion = isFusion;
  enabled = true;
  systemOwner = automatic;
  // Only seed the first authorised mix. Suspend, resume and view changes
  // keep the listener’s explicit selection for the rest of this connection.
  if (systemOwner && !appliedDefault) {
    systemWanted = playOnConnect;
    appliedDefault = true;
  }
  if (systemOwner)
    outputState(status);
  if ((!fusion || systemOwner) && (rights & zeph::Desktop))
    channelsById[0] = std::make_unique<Channel>();
  if (!systemOwner || !systemWanted || !listen(0, false))
    refresh();
  if (rows.isEmpty())
    emit changed();
}
bool SoundCenter::listening() const {
  auto it = channelsById.find(0);
  return it != channelsById.end() && it->second->token;
}
bool SoundCenter::setListening(bool on) {
  if (!personal())
    return false;
  if (!on)
    stopAll();
  else if (!listening())
    return listen(0, false);
  return true;
}
bool SoundCenter::setWindowsMute(bool on) {
  if (!personal() || !listening() || !command)
    return false;
  if (!command({{"action", "soundOutput"}, {"token", qint64(channelsById.at(0)->token)},
                {"mute", on}}))
    return false;
  mute = on;
  refresh();
  return true;
}
void SoundCenter::outputState(const QJsonObject &status) {
  if (!status["personalSound"].toBool())
    return;
  mute = status["muteWindows"].toBool(true);
  muted = status["outputMuted"].toBool();
  failedMute = status["muteError"].toBool();
}
void SoundCenter::catalog(const QMap<int, QJsonObject> &sources,
                          const QMap<QString, QJsonObject> &apps) {
  if (!enabled || !fusion || !(scope & zeph::Fusion))
    return;
  std::set<int> seen;
  for (const auto &row : sources) {
    auto id = row["id"].toInt();
    auto app = row["app"].toString();
    if (id <= 0 || row["owner"].toInt() || !row["track"].toInteger() ||
        !row["audible"].toBool() || !apps.contains(app))
      continue;
    seen.insert(id);
    auto &ch = channelsById[id];
    if (!ch)
      ch = std::make_unique<Channel>();
    ch->id = id;
    ch->title = apps[app]["title"].toString() + " · " +
                row["title"].toString().left(120);
  }
  std::erase_if(channelsById, [&](const auto &it) {
    if (!it.first || seen.contains(it.first))
      return false;
    end(*it.second, {}, true);
    return true;
  });
  refresh();
}
void SoundCenter::end(Channel &ch, QString state, bool request) {
  if (ch.token) {
    if (audio)
      audio->remove(ch.token);
    if (command && request)
      command({{"action", "soundStop"}, {"token", qint64(ch.token)}});
  }
  ch.speaker.reset();
  ch.left = ch.right = {};
  ch.started.invalidate();
  ch.lastPacket.invalidate();
  ch.lastSignal.invalidate();
  ch.token = 0;
  ch.state = state;
}
bool SoundCenter::listen(int id, bool low) {
  if (!enabled || !connection || !command || !channelsById.contains(id) ||
      !zeph::audioAllowed(scope, fusion, id == 0, id, id > 0, systemOwner))
    return false;
  auto &ch = *channelsById[id];
  if (ch.token)
    return false;
  if (!audio) {
    try {
      audio = std::make_unique<zeph::SoundBus>(
          connection->port(zeph::Stream::Audio), false, scope);
    } catch (...) {
      return false;
    }
  }
  if (systemOwner) {
    systemWanted = !id;
    for (auto &[other, item] : channelsById)
      if (item->token && (!id || !other))
        end(*item, {}, true);
  }
  ch.token =
      command({{"action", "sound"}, {"system", !id}, {"id", id}, {"low", low}});
  if (!ch.token || !audio->add(ch.token)) {
    end(ch, "limit", true);
    refresh();
    return false;
  }
  ch.low = low;
  ch.last = {};
  ch.deadline = QDeadlineTimer(6000);
  ch.state = "starting";
  timer.start();
  refresh();
  return true;
}
void SoundCenter::stop(int id) {
  if (!channelsById.contains(id))
    return;
  if (systemOwner && !id)
    systemWanted = false;
  end(*channelsById[id], {}, true);
  refresh();
}
void SoundCenter::stopAll() {
  if (systemOwner)
    systemWanted = false;
  for (auto &[id, ch] : channelsById)
    end(*ch, {}, true);
  refresh();
}
void SoundCenter::volume(int id, int level) {
  if (!channelsById.contains(id) || level < 0 || level > 100)
    return;
  auto &ch = *channelsById[id];
  ch.level = level;
  if (ch.speaker)
    ch.speaker->volume(level);
  refresh();
}
void SoundCenter::event(QJsonObject message) {
  auto token = quint64(message["token"].toInteger());
  if (!token || !audio)
    return;
  for (auto &[id, ch] : channelsById)
    if (ch->token == token) {
      if (!id && systemOwner)
        outputState(message);
      const auto state = message["state"].toString();
      if (state == "live" && ch->state == "starting") {
        ch->state = state;
        ch->started.start();
#ifndef ZP_FIXTURE_BINARY
        ch->speaker = std::make_unique<Speaker>();
        if (!ch->speaker->open(ch->level))
          ch->speaker->dispose();
#endif
      } else if (state != "live")
        end(*ch, state, false);
      refresh();
      return;
    }
}
void SoundCenter::refresh() {
  QVariantList next;
  bool any = false;
  for (auto &[id, c] : channelsById) {
    if (c->token) {
      any = true;
      c->last = audio->stats(c->token);
    }
    next.append(QVariantMap{{"source", id},
                            {"title", c->title},
                            {"active", bool(c->token)},
                            {"level", c->level},
                            {"state", c->state},
                            {"low", c->low},
                            {"bytes", qint64(c->last.bytes)},
                            {"reception", c->reception()},
                            {"queuedMs", c->speaker ? c->speaker->queuedMs() : -1},
                            {"heard", c->lastSignal.isValid()},
                            {"leftDb", c->left.db()},
                            {"rightDb", c->right.db()},
                            {"frames", qint64(c->last.frames)},
                            {"skipped", qint64(c->last.skipped)}});
  }
  if (!any)
    timer.stop();
  if (!listening())
    muted = failedMute = false;
  const unsigned controls = personal() | (listening() << 1) | (mute << 2) |
                            (muted << 3) | (failedMute << 4);
  if (lastControls != controls) {
    lastControls = controls;
    emit controlsChanged();
  }
  last.start();
  if (next != rows) {
    rows = next;
    emit changed();
  }
}
void SoundCenter::poll() {
  if (!audio)
    return;
  if (!audio->poll([this](auto token, const auto &samples) {
        for (auto &[id, ch] : channelsById)
          if (ch->token == token && ch->state == "live") {
            ch->measure(samples);
            if (ch->speaker)
              ch->speaker->submit(samples);
          }
      })) {
    for (auto &[id, ch] : channelsById)
      if (ch->token)
        end(*ch, "network", true);
    audio.reset();
    refresh();
    return;
  }
  for (auto &[id, ch] : channelsById)
    if (ch->token && ch->state == "starting" && ch->deadline.hasExpired())
      end(*ch, "unavailable", true);
    else if (ch->speaker && !ch->speaker->maintain(ch->level))
      end(*ch, "output", true);
  if (last.elapsed() >= 300)
    refresh();
}
