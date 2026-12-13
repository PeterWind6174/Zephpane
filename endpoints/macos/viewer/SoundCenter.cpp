#include "SoundCenter.h"
#include "policy.h"
#include <AudioToolbox/AudioToolbox.h>
#include <QDeadlineTimer>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>

namespace {
class Speaker {
  AudioQueueRef queue{};
  std::mutex lock;
  std::deque<zeph::Stereo> samples;
  unsigned waiting = 2;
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
        speaker.samples.pop_front();
      }
    }
    buffer->mAudioDataByteSize = sizeof(zeph::Stereo);
    AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr);
  }

public:
  bool open(int volume) {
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
    return AudioQueueStart(queue, nullptr) == noErr;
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
  ~Speaker() {
    if (queue) {
      AudioQueueStop(queue, true);
      AudioQueueDispose(queue, true);
    }
  }
};
} // namespace
#ifdef ZP_FIXTURE_BINARY
bool silentQueueCheck() {
  Speaker speaker;
  if (!speaker.open(0))
    return false;
  for (int i = 0; i < 8; i++)
    speaker.submit({});
  return speaker.level(0);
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
  timer.stop();
  audio.reset();
  channelsById.clear();
  epoch = 0;
  scope = 0;
  connection = nullptr;
  const bool notify = enabled && rows.isEmpty();
  enabled = false;
  refresh();
  if (notify)
    emit changed();
}
void SoundCenter::bind(zeph::Peer *peer, uint32_t rights, quint64 generation,
                       bool isFusion, bool suspended) {
  auto allowed = rights & (zeph::Audio | zeph::Fusion | zeph::Desktop);
  if (!peer || !(allowed & zeph::Audio) || suspended || !generation) {
    if (connection)
      close();
    return;
  }
  if (peer == connection && epoch == generation && allowed == scope &&
      isFusion == fusion)
    return;
  close();
  scope = allowed;
  epoch = generation;
  connection = peer;
  fusion = isFusion;
  enabled = true;
  if (!fusion && (rights & zeph::Desktop))
    channelsById[0] = std::make_unique<Channel>();
  refresh();
  if (rows.isEmpty())
    emit changed();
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
    if (seen.contains(it.first))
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
  ch.token = 0;
  ch.state = state;
}
bool SoundCenter::listen(int id, bool low) {
  if (!enabled || !connection || !command || !channelsById.contains(id) ||
      !zeph::audioAllowed(scope, fusion, id == 0, id, id > 0))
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
  end(*channelsById[id], {}, true);
  refresh();
}
void SoundCenter::stopAll() {
  for (auto &[id, ch] : channelsById)
    end(*ch, {}, true);
  refresh();
}
void SoundCenter::volume(int id, int level) {
  if (!channelsById.contains(id) || level < 0 || level > 100)
    return;
  auto &ch = *channelsById[id];
  ch.level = level;
  if (ch.speaker && !ch.speaker->level(level))
    end(ch, "output", true);
  refresh();
}
void SoundCenter::event(QJsonObject message) {
  auto token = quint64(message["token"].toInteger());
  if (!token || !audio)
    return;
  for (auto &[id, ch] : channelsById)
    if (ch->token == token) {
      const auto state = message["state"].toString();
      if (state == "live" && ch->state == "starting") {
        ch->state = state;
#ifndef ZP_FIXTURE_BINARY
        ch->speaker = std::make_unique<Speaker>();
        if (!ch->speaker->open(ch->level))
          end(*ch, "output", true);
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
                            {"leftDb", c->left.db()},
                            {"rightDb", c->right.db()},
                            {"frames", qint64(c->last.frames)},
                            {"skipped", qint64(c->last.skipped)}});
  }
  if (!any)
    timer.stop();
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
  if (last.elapsed() >= 300)
    refresh();
}
