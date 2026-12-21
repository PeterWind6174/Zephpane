#include "Viewer.h"
#include "build-id.h"
#include "policy.h"
#include <IOKit/ps/IOPSKeys.h>
#include <IOKit/ps/IOPowerSources.h>
#include <QDesktopServices>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <QUrl>
#include <ctime>
#include <mach/mach.h>
#include <utility>

namespace {
bool onBattery() {
  auto info = IOPSCopyPowerSourcesInfo();
  if (!info)
    return false;
  auto source = IOPSGetProvidingPowerSourceType(info);
  bool battery = source && CFEqual(source, CFSTR(kIOPSBatteryPowerValue));
  CFRelease(info);
  return battery;
}
qint64 resident() {
  mach_task_basic_info_data_t info{};
  mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
  if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS)
    return -1;
  return qint64(info.resident_size);
}
} // namespace
RecentPerformance::Bucket *Viewer::recentSample() {
  if (!connectionClock.isValid() || hiddenView)
    return nullptr;
  return &recent.sample(connectionClock.elapsed(), isFusion, isPreview);
}
void Viewer::startConnection() {
  lockReturn.reset();
  closeStatsPreview();
  documentCenter.cancelOpening();
  if (agentLink && !agentLink->requested)
    endAgentLink();
  if (recovery && !recovery->issuing)
    recovery.reset();
  startupDismissed = false;
  const bool hadDiagnostics = hasLastDiagnostics();
  lastDiagnostics.clear();
  archivedRoute.clear();
  recent = {};
  lastRecentReport = 0;
  connectionClock.start();
  milestones.clear();
  remoteMilestones.clear();
  firstInput = 0;
  recordStage("start");
  if (hadDiagnostics)
    emit videoChanged();
}
void Viewer::stopConnection() {
  lockReturn.reset();
  closeStatsPreview();
  documentCenter.cancelOpening();
  recovery.reset();
  if (!connectionClock.isValid())
    return;
  if (opening())
    milestones["stopped"] = connectionClock.elapsed();
  else
    milestones["ended"] = connectionClock.elapsed();
  // The peer and frame counters are destroyed on disconnect. Snapshot before
  // that point, without retaining an address, window label or file contents.
  // Exclude cancelled requests and background-only tasks. A file session
  // which was promoted to a visible desktop can still have useful stats.
  if (!milestones.contains("cancelled") &&
      (!milestones.contains("background") || milestones.contains("display"))) {
    lastDiagnostics = diagnostics();
    archivedRoute = routeKind();
  }
  connectionClock.invalidate();
  recent = {};
  lastRecentReport = 0;
  emit startupChanged();
  emit videoChanged();
}
void Viewer::dismissStartup() {
  // Starting a new search clears only the previous attempt's feedback.
  // Its redacted report remains available in Settings until the next call.
  if (busy() || !failedStartup())
    return;
  startupDismissed = true;
  note.clear();
  emit startupChanged();
  emit changed();
}
void Viewer::forgetDiagnostics() {
  if (connectionClock.isValid() || lastDiagnostics.isEmpty())
    return;
  lastDiagnostics.clear();
  archivedRoute.clear();
  milestones.clear();
  remoteMilestones.clear();
  emit startupChanged();
  emit videoChanged();
}
void Viewer::cancelOpening() {
  if (!opening())
    return;
  recordStage("cancelled");
  if (recovery && !recovery->attempted && service && !peer) {
    // No new request has left the device. Leave the authenticated lobby alone.
    stopConnection();
    note = "已取消自动重连";
    emit changed();
    return;
  }
  const bool resume = usingRecord && hasLogin() && !peer;
  closeSession(service && peer && !service->temporary());
  if (!busy() && resume)
    resumeLogin();
}
void Viewer::recordStage(const QString &key) {
  if (!connectionClock.isValid() || milestones.contains(key))
    return;
  milestones[key] = connectionClock.elapsed();
  if (qEnvironmentVariableIntValue("ZP_TRACE_TIMING") == 1)
    qInfo().noquote() << "startup" << key << milestones.value(key).toLongLong();
  emit startupChanged();
}
QVariantMap Viewer::startup() const {
  auto trace = milestones;
  if (peer) {
    const auto &p = peer->startup();
    QVariantMap media;
    for (const auto &[name, time] : std::initializer_list<std::pair<QString, int>>{
             {"gather", p.gather}, {"relay", p.relay}, {"local", p.local},
             {"remote", p.remote}, {"route", p.route}, {"channel", p.channel},
             {"verified", p.verified}})
      if (time >= 0)
        media[name] = time;
    if (!media.isEmpty())
      trace["viewerPeer"] = media;
  }
  if (!remoteMilestones.isEmpty())
    trace["hostPeer"] = remoteMilestones;
  return trace;
}
QString Viewer::routeKind() const {
  // The endpoints can have different ICE candidate types. Only allow the
  // exact type pair and transport in the UI, history and diagnostic export.
  // In particular, don't turn a reflexive candidate into a LAN assertion.
  static const QRegularExpression valid(
      R"(\A(?:host|srflx|prflx|relay)(?:\+(?:host|srflx|prflx|relay))?/(?:tcp|udp|tls)\z)");
  const auto kind = path.section(' ', 0, 0);
  return valid.match(kind).hasMatch() ? kind : QStringLiteral("unknown");
}
void Viewer::updateConnectionSummary() {
  QStringList parts;
  if (connected()) {
    const QString lang = prefs.value("language").toString();
    auto tr = [&](const char *zh, const char *tw, const char *en) {
      return QString::fromUtf8(lang == "en" ? en : lang == "zh-Hant" ? tw : zh);
    };
    const auto kind = routeKind();
    const auto candidates = kind.section('/', 0, 0).split('+');
    if (kind == "unknown")
      parts << tr("连接路径待确认", "連線路徑待確認", "Checking connection");
    else if (candidates.contains("relay"))
      parts << tr("中继连接", "中繼連線", "Relayed");
    else if (kind.startsWith("host/") && localNetwork())
      parts << tr("局域网直连", "區域網路直連", "Local network");
    else
      parts << tr("直连", "直連", "Direct");
    if (viewerPulse.waiting() || linkPaused()) {
      parts << tr("正在恢复连接", "正在恢復連線", "Reconnecting");
    } else {
      // Keep the summary identical in the workspace and native menu. Use
      // measured control round trips and display receipts, never the cap,
      // sum of window rates, or a previous route's sample.
      auto ms = videoView.value("controlMs", -1).toLongLong();
      if (ms >= 0)
        parts << tr("延迟 %1 ms", "延遲 %1 ms", "Latency %1 ms").arg(ms);
      double rate = videoView.value("peakShownRate", -1.).toDouble();
      bool still = videoView.value("stillVisible").toBool();
      // During focus handoff the two apps may briefly both report a key
      // window. Never substitute a busy background stream for a focused one.
      bool focused = false;
      if (isFusion && !isPreview) {
        for (auto it = interest.cbegin(); it != interest.cend(); ++it) {
          if (it.value() != 3 || retiredForWake.contains(it.key()))
            continue;
          if (!focused) {
            focused = true;
            rate = -1;
            still = false;
          }
          const auto sample = previousStats.constFind(it.key());
          if (sample == previousStats.cend())
            continue;
          if (held.contains(it.key()))
            still = true;
          else if (!sample->value("fixed").toBool())
            rate = std::max(rate, sample->value("shownRate", -1.).toDouble());
        }
      }
      if (!inBackground() && rate >= 0 && rate < 1000)
        parts << QStringLiteral("%1 fps").arg(qRound(rate));
      else if (!inBackground() && still)
        parts << tr("静止画面", "靜止畫面", "Still image");
    }
  }
  const auto line = parts.join(QStringLiteral("  ·  "));
  if (line != connectionLine) {
    connectionLine = line;
    emit connectionSummaryChanged();
  }
}
void Viewer::selectedRoute(const QString &value) {
  const bool changedPair = !path.isEmpty() && path != value;
  path = value;
  if (changedPair) {
    controlProbe = 0;
    controlTime.invalidate();
    controlAge.invalidate();
    lastControlMs = -1;
    previousStats.clear();
    if (!videoView.isEmpty()) {
      videoView["controlMs"] = -1;
      videoView["peakShownRate"] = -1;
      videoView.remove("stillVisible");
    }
  }
  const auto kind = routeKind();
  // ICE may change while the two codes are still on screen. The periodic
  // video counters begin later, and are also reset between desktop and fusion.
  // Store only the validated candidate types, transport and relative time.
  if (kind != "unknown" &&
      (routeHistory.isEmpty() ||
       routeHistory.last().toMap().value("route").toString() != kind)) {
    if (!routeClock.isValid())
      routeClock.start();
    routeHistory.append(
        QVariantMap{{"route", kind}, {"elapsedMs", routeClock.elapsed()}});
    if (routeHistory.size() > 8)
      routeHistory.removeFirst();
  }
  if (!videoView.isEmpty() && (changedPair || videoView.value("route").toString() != kind)) {
    videoView["route"] = kind;
    emit videoChanged();
  } else {
    updateConnectionSummary();
  }
}
void Viewer::clearVideo(bool all) {
  closeStatsPreview();
  presentation.reset();
  held.clear();
  interest.clear();
  retiredForWake.clear();
  videoSeen.clear();
  stalledVideo.clear();
  shown.clear();
  previousStats.clear();
  reportTime.invalidate();
  controlTime.invalidate();
  controlAge.invalidate();
  lastHostTime = 0;
  lastHostCpu = -1;
  videoView.clear();
  controlProbe = 0;
  lastControlMs = -1;
  supportsMedia = supportsDelay = false;
  delays.clear();
  if (detail)
    detail->clear();
  if (all) {
    localControlHolds = manualControlHolds = 0;
    detail.reset();
    series.clear();
    routeHistory.clear();
    routeClock.invalidate();
  }
  emit videoChanged();
}
void Viewer::retireVideo(qint64 track) {
  if (!track)
    return;
  held.remove(track);
  shown.remove(track);
  previousStats.remove(track);
  interest.remove(track);
  retiredForWake.remove(track);
  videoSeen.remove(track);
  stalledVideo.remove(track);
  delays.remove(track);
  if (detail)
    detail->forget(track);
}
int Viewer::codecChoice() const {
  const auto selected = prefs.value("codec").toString();
  return selected == "avc" ? 2 : selected == "auto" ? 1 : 0;
}
void Viewer::receivedVideo(qint64 track, unsigned backlogMs) {
  if (!supportsMedia || !track)
    return;
  const bool seen = videoSeen.contains(track);
  bool alert = false;
  const bool visible = !hiddenView && !held.contains(track) &&
                       !retiredForWake.contains(track) && interest.value(track, 2) >= 2;
  if (seen && visible) {
    if (auto *b = recentSample()) {
      ++b->received;
      if (supportsDelay && backlogMs <= 5000)
        b->excessPeakMs = std::max(b->excessPeakMs, int(backlogMs));
    }
  }
  if (seen && supportsDelay && visible) {
    auto &sample = delays[track];
    sample.peak = std::max(sample.peak, int(backlogMs));
    alert = peer && (peer->localNetwork() || peer->streamRelay() ||
                     peer->nonLocalUdp()) && !linkPaused() &&
            sample.report.due(backlogMs, zeph::FrameClock::now(),
                              peer->udpPath());
  }
  if (seen && !alert)
    return;
  for (const auto &row : std::as_const(sources)) {
    if (row["track"].toInteger() != track)
      continue;
    if (alert) {
      QJsonObject report{{"action", "videoDelay"},
                         {"id", row["id"]},
                         {"track", track},
                         {"geometry", row["geometry"]},
                         {"extraMs", int(backlogMs)}};
      if (backlogMs <= zeph::settledVideoDelayMs) {
        if (!row["avc"].toBool())
          break;
        report["recovered"] = true;
      }
      send(report);
      break;
    }
    if (visible) {
      if (auto *b = recentSample())
        ++b->received; // First frame has no comparable delay baseline.
    }
    if (!row["avc"].toBool() || send({{"action", "videoSeen"},
                                      {"id", row["id"]},
                                      {"geometry", row["geometry"]},
                                      {"track", track}}))
      videoSeen.insert(track);
    break;
  }
}
int Viewer::pictureProfile(const QString &name) {
  static const QStringList profiles{"balanced", "office", "smooth", "economy",
                                    "original", "custom", "auto"};
  return int(profiles.indexOf(name));
}
void Viewer::selectPicturePreset(const QString &name) {
  if (canAdjustPicture() && name != prefs.value("quality"))
    setPreference("quality", name);
}
void Viewer::configureVideo() {
  if (!supportsMedia || !peer || !(rights & (zeph::Desktop | zeph::Fusion)))
    return;
  if (!detail) {
    try {
      detail = std::make_unique<zeph::StillReceiver>(
          peer->port(zeph::Stream::Detail));
    } catch (...) {
    }
  }
  const auto index = std::max(0, pictureProfile(prefs["quality"].toString()));
  send({{"action", "media"},
        {"profile", int(index)},
        {"codec", codecChoice()},
        {"fps", qBound(1, prefs["frameLimit"].toInt(), 240)},
        {"kbps", qBound(256, prefs["bitrate"].toInt(), 64000)},
        {"detail",
         bool(detail) && (index != 5 || prefs["stillImages"].toBool())},
        {"battery", onBattery()}});
  powerTime.start();
}
void Viewer::updateInterest(const QJsonObject &row, int level) {
  auto track = row["track"].toInteger();
  // A late host reply must never undo a newer minimize or local quit.
  // Cancel even on older peers without dynamic video subscriptions.
  if (!level && track && pendingActivation.value("track") == row["track"] &&
      pendingActivation.value("id") == row["id"]) {
    pendingActivation = {};
    activationOp = 0;
  }
  if (!supportsMedia || !track || !peer || level < 0 || level > 3 ||
      interest.value(track, -1) == level)
    return;
  auto old = interest.value(track, 2);
  interest[track] = level;
  // Level 3 is AppKit's key window. This does not imply that Windows
  // also accepted a foreground change.
  if ((old == 3) != (level == 3)) {
    if (auto *b = recentSample()) {
      if (level == 3)
        ++b->focusGains;
      else
        ++b->focusLosses;
    }
  }
  if (level < 2)
    delays.remove(track);
  if (!level || (old == 1 && level > 1)) {
    held.remove(track);
    if (detail)
      detail->forget(track);
  }
  if (!level) {
    retiredForWake.insert(track);
    if (pointerTarget && pointerTarget == row["id"].toInt()) {
      localAction("clearPointer", pointerTarget);
      pointerTarget = 0;
    }
    auto agent = agents.find(row["app"].toString());
    if (agent != agents.end()) {
      agent->second->resizes.remove(row["id"].toInt());
      agent->second->frames.remove(row["id"].toInt());
      agent->second->displayed.remove(track);
    }
  }
  send({{"action", "visibility"},
        {"id", row["id"]},
        {"geometry", row["geometry"]},
        {"track", track},
        {"level", level}});
}
bool Viewer::permitsStill(uint64_t track, int width, int height) const {
  if (!peer || !supportsMedia || hiddenView || retiredForWake.contains(track) ||
      !interest.value(track, 2))
    return false;
  for (const auto &row : sources)
    if (quint64(row["track"].toInteger()) == track) {
      auto app = row["app"].toString();
      auto it = agents.find(app);
      return (rights & (app.isEmpty() ? zeph::Desktop : zeph::Fusion)) &&
             row["epoch"].toInteger() == qint64(epoch) &&
             row["width"].toInt() == width && row["height"].toInt() == height &&
             it != agents.end() &&
             (it->second->starting || it->second->process.state() == QProcess::Running) &&
             !parked.contains(app);
    }
  return false;
}
void Viewer::mediaTick() {
  if (connectionClock.isValid())
    recent.advance(connectionClock.elapsed());
  if (!supportsMedia || !peer)
    return;
  if (detail && !detail->tick([this](auto t, int w,
                                     int h) { return permitsStill(t, w, h); },
                              [this](auto key) {
                                send({{"action", "verifyStill"},
                                      {"serial", qint64(key.revision)},
                                      {"track", qint64(key.track)}});
                              })) {
    detail.reset();
    held.clear();
  }
  if (controlAge.isValid() && controlAge.elapsed() > 3500) {
    controlAge.invalidate();
    lastControlMs = -1;
    if (!videoView.isEmpty()) {
      videoView["controlMs"] = -1;
      emit videoChanged();
    }
  }
  if (reportTime.isValid() && reportTime.elapsed() - lastReport > 3500 &&
      (!previousStats.isEmpty() || videoView.value("peakShownRate", -1).toDouble() >= 0 ||
       videoView.value("stillVisible").toBool())) {
    previousStats.clear();
    videoView["peakShownRate"] = -1;
    videoView.remove("stillVisible");
    emit videoChanged();
  }
  if (!controlTime.isValid() ||
      controlTime.elapsed() > (controlProbe ? 4000 : 1000)) {
    controlTime.start();
    controlProbe = send({{"action", "report"}});
  }
  if (powerTime.isValid() && powerTime.elapsed() >= 20000 &&
      prefs["quality"] == "auto")
    configureVideo();
}
void Viewer::mediaEvent(const QJsonObject &j) {
  if (!supportsMedia || !peer)
    return;
  auto type = j["type"].toString();
  auto track = j["track"].toInteger(), serial = j["serial"].toInteger();
  if (type == "report") {
    if (controlProbe && j["op"].toInteger() == qint64(controlProbe)) {
      lastControlMs = controlTime.elapsed();
      controlAge.start();
      if (auto *b = recentSample())
        b->controlPeakMs = std::max(b->controlPeakMs, lastControlMs);
      controlProbe = 0;
    }
  } else if (type == "still" && detail) {
    auto f = detail->commit(
        {uint64_t(track), uint64_t(serial)},
        [this](auto t, int w, int h) { return permitsStill(t, w, h); });
    if (f.track) {
      held[track] = serial;
      delays.remove(track);
      frame(std::move(f));
    }
  } else if (type == "resumeVideo" && track > 0 && serial > 0) {
    if (held.value(track) == serial)
      held.remove(track);
    if (detail)
      detail->resume({uint64_t(track), uint64_t(serial)});
  } else if (type == "detailReset") {
    held.clear();
    if (detail)
      detail->clear();
  } else if (type == "videoStats") {
    if (remoteMilestones.isEmpty() && j["startup"].isObject()) {
      // Fixed numeric fields only. Never copy a host-provided object into
      // the diagnostic export or use host times for authorization.
      const auto times = j["startup"].toObject();
      for (const auto name : {"gather", "relay", "local", "remote", "route",
                              "channel", "verified", "granted", "capture", "submit"}) {
        const int value = times.value(name).toInt(-1);
        if (value >= 0 && value <= 600000)
          remoteMilestones[name] = value;
      }
      if (!remoteMilestones.isEmpty())
        emit startupChanged();
    }
    const auto hostAt = j["time"].toInteger();
    const auto rawRows = j["rows"].toArray();
    QHash<qint64, int> sourceByTrack;
    for (const auto &row : std::as_const(sources))
      sourceByTrack.insert(row["track"].toInteger(), row["id"].toInt());
    // Take the short foreground peak even when a burst of reports cannot
    // provide a usable rate denominator. These are observations at arrival,
    // never a subtraction of timestamps from different machines.
    if (hostAt > lastRecentReport) {
      lastRecentReport = hostAt;
      if (auto *b = recentSample()) {
        ++b->reports;
        QSet<qint64> sampled;
        for (int i = 0; i < rawRows.size() && i < 96; ++i) {
          const auto raw = rawRows.at(i).toObject();
          const auto id = raw["track"].toInteger();
          const int level = raw["interest"].toInt();
          if (id <= 0 || !sourceByTrack.value(id) || sampled.contains(id) ||
              held.contains(id) || retiredForWake.contains(id) ||
              interest.value(id, 2) < 2 || (level != 2 && level != 3))
            continue;
          sampled.insert(id);
          b->sender(raw);
        }
      }
    }
    // Delayed reports can arrive back to back. Keep the last full set of
    // counter baselines and fold the burst into the next usable interval.
    // Layer timestamps are recorded independently, including the full stall.
    const bool first = !reportTime.isValid();
    if (first)
      reportTime.start();
    const auto tick = reportTime.elapsed();
    const auto now = first ? 0 : tick - lastReport;
    if (!first && now < 200)
      return;
    lastReport = tick;
    auto cpu = qint64(1000. * double(std::clock()) / CLOCKS_PER_SEC);
    // GetProcessTimes is in 100 ns units. JSON milliseconds are fractional.
    const double cpuHost = j["cpuMs"].toDouble(-1);
    double winMs = lastHostTime > 0 && hostAt > lastHostTime
                       ? double(hostAt - lastHostTime)
                       : 0;
    double localCpu = now ? 100. * (cpu - lastCpu) / now : -1;
    double remoteCpu = winMs > 0 && lastHostCpu >= 0 && cpuHost >= lastHostCpu
                           ? 100. * (cpuHost - lastHostCpu) / winMs
                           : -1;
    lastHostTime = hostAt;
    lastCpu = cpu;
    lastHostCpu = cpuHost;
    std::map<uint64_t, zeph::StreamStats> inbound;
    for (auto &m : peer->statistics())
      inbound[m.track] = m;
    QVariantList rows;
    double total = 0;
    bool hasRate = false;
    double shownRate = -1;
    bool stillVisible = false, liveVisible = false;
    double peakPacketSendMs = -1;
    qint64 peak = -1;
    int busyStreams = 0;
    // Rates use one report interval. An omitted track needs a fresh baseline
    // when it returns, otherwise a multi-second jump looks like a burst.
    const auto prior = std::exchange(previousStats, {});
    for (auto value : rawRows) {
      if (rows.size() >= 96)
        break;
      auto raw = value.toObject();
      auto id = raw["track"].toInteger();
      if (!id)
        continue;
      const int source = sourceByTrack.value(id);
      if (!source || previousStats.contains(id))
        continue;
      auto m = inbound.find(id);
      const auto old = prior.value(id);
      QVariantMap row;
      for (auto k :
           {"inputToFrame", "captured",  "pushed",      "repeat",   "encoded",
            "sent",         "bytes",     "detailBytes", "exact",    "interest",
            "target",       "width",     "height",      "encodeMs", "rtt",
            "lost",         "efficient", "configured",  "avc",      "fallback",
            "delayReports"})
        if (raw[k].isDouble() || raw[k].isBool())
          row[k] = raw[k].toVariant();
      // Optional, numeric sender diagnostics only. Older hosts omit them.
      // A negative sentinel, bool or string must not appear as a zero delay.
      const double sendMs = raw["packetSendMs"].toDouble(-1);
      if (sendMs >= 0 && sendMs <= 60000)
        row["packetSendMs"] = sendMs;
      if (const int count = RecentPerformance::Bucket::shortSamples(raw)) {
        row["shortSendPeakMs"] = raw["shortSendPeakMs"].toDouble();
        row["shortSendSamples"] = count;
      }
      const double encoderKbps = raw["encoderKbps"].toDouble(-1);
      if (encoderKbps > 0 && encoderKbps <= 64000)
        row["encoderKbps"] = encoderKbps;
      auto delay = delays.find(id);
      if (delay != delays.end() && delay->peak >= 0) {
        row["excessPeakMs"] = delay->peak;
        delay->peak = -1;
      }
      auto safe = [](QString key) {
        key.truncate(64);
        static QRegularExpression permitted("^[a-zA-Z0-9 .,()/+_-]{0,64}$");
        return permitted.match(key).hasMatch() ? key : QString{};
      };
      for (auto k : {"encoder", "codec", "limited"})
        row[k] = safe(raw[k].toString());
      if (m != inbound.end()) {
        row["decoded"] = qint64(m->second.frames);
        row["received"] = qint64(m->second.delivered);
        row["decoder"] = safe(QString::fromStdString(m->second.implementation));
        row["decodeMs"] = m->second.codecMs;
        row["bufferMs"] = m->second.bufferMs;
        row["processingMs"] = m->second.processingMs;
        row["decodePower"] = m->second.efficient;
      }
      // Detect a decoder that stops after its first frame. A quiet window
      // or a paused stream has no continuous decode requirement.
      if (row.value("avc").toBool() && videoSeen.contains(id) &&
          row.value("interest").toInt() >= 2 &&
          row.value("pushed").toLongLong() > old.value("pushed").toLongLong() &&
          row.value("decoded").toLongLong() <=
              old.value("decoded").toLongLong()) {
        if (++stalledVideo[id] >= 4) {
          send({{"action", "videoFallback"},
                {"id", source},
                {"track", id},
                {"geometry", sources.value(source)["geometry"]}});
          stalledVideo.remove(id);
        }
      } else
        stalledVideo.remove(id);
      row["track"] = id;
      row["source"] = source;
      row["shown"] = qint64(shown.value(id));
      row["fixed"] = held.contains(id);
      auto rate = [&](const char *key, double dt) {
        auto value = row.value(key).toLongLong() - old.value(key).toLongLong();
        if (dt <= 0 || value < 0 || !old.contains(key) || !row.contains(key))
          return -1.;
        return double(value) * 1000. / dt;
      };
      for (auto key : {"encoded", "captured", "sent", "repeat", "bytes",
                       "detailBytes", "pushed"})
        row[QString(key) + "Rate"] = rate(key, winMs);
      for (auto key : {"shown", "decoded", "received"})
        row[QString(key) + "Rate"] = rate(key, now);
      hasRate |= row.value("bytesRate").toDouble() >= 0 ||
                 row.value("detailBytesRate").toDouble() >= 0;
      total += std::max(0., row.value("bytesRate").toDouble()) +
               std::max(0., row.value("detailBytesRate").toDouble());
      row["sourceW"] = sources.value(source)["width"].toInt();
      row["sourceH"] = sources.value(source)["height"].toInt();
      // Retain the busiest visible stream's presentation rate, not a sum
      // across unrelated windows. -1 means no comparable pair of samples.
      const bool visible = row.value("interest").toInt() >= 2 &&
                           interest.value(id, 2) >= 2 && !retiredForWake.contains(id);
      if (row.value("fixed").toBool() && visible)
        stillVisible = true;
      if (!row.value("fixed").toBool() && visible) {
        liveVisible = true;
        shownRate = std::max(shownRate, row.value("shownRate").toDouble());
        if (row.contains("packetSendMs"))
          peakPacketSendMs = std::max(peakPacketSendMs, sendMs);
        if (row.value("pushedRate").toDouble() > 0)
          ++busyStreams;
      }
      if (row.contains("excessPeakMs"))
        peak = qMax(peak, row.value("excessPeakMs").toLongLong());
      previousStats[id] = row;
      row["label"] = sources.value(source)["title"].toString().left(120);
      rows.append(row);
    }
    if (hasRate) {
      if (auto *b = recentSample())
        b->mediaKbps = std::max(b->mediaKbps, total * 8 / 1000.);
    }
    // No device names, titles, addresses, user content or key data in history.
    QVariantMap sample{{"hostCpu", remoteCpu},
                       {"macCpu", localCpu},
                       {"hostMB", j["resident"].toDouble() / 1048576.},
                       {"macMB", double(resident()) / 1048576.},
                       {"controlMs", lastControlMs},
                       {"mbps", total * 8 / 1e6},
                       {"streams", rows.size()},
                       {"busyStreams", busyStreams},
                       {"peakShownRate", shownRate},
                       {"excessPeakMs", peak},
                       {"fusion", isFusion},
                       {"preview", isPreview},
                       {"route", routeKind()},
                       {"span", now}};
    // This is the largest per-track mean among visible live video streams
    // in this sample. It is not the slowest individual packet or an RTT.
    if (peakPacketSendMs >= 0)
      sample["peakPacketSendMs"] = peakPacketSendMs;
    series.append(sample);
    while (series.size() > 90)
      series.removeFirst();
    videoView = sample;
    videoView["stillVisible"] = stillVisible && !liveVisible;
    videoView["series"] = series;
    videoView["rows"] = rows;
    videoView["fps"] = j["fps"].toInt();
    videoView["kbps"] = j["kbps"].toInt();
    emit videoChanged();
  }
}
QVariantMap Viewer::video() const {
  auto view = videoView;
  if (!view.isEmpty()) {
    view["localControlHolds"] = localControlHolds;
    view["manualControlHolds"] = manualControlHolds;
  }
  if (!view.isEmpty() && !routeHistory.isEmpty())
    view["routeHistory"] = routeHistory;
  if (!view.isEmpty() && viewerPulse.enabled()) {
    const auto &stats = viewerPulse.stats();
    view["controlTimeouts"] = qint64(stats.timeouts);
    view["maxProbeGapMs"] = qint64(stats.maxGapMs);
    view["waitingForReply"] = viewerPulse.waiting();
    if (stats.recovered) {
      view["lastControlHoldMs"] = qint64(stats.lastHoldMs);
      view["longestControlHoldMs"] = qint64(stats.longestHoldMs);
    }
  }
  return view;
}
QString Viewer::diagnostics() const {
  if (hasLastDiagnostics())
    return lastDiagnostics;
  auto view = video();
  if (view.isEmpty() && !routeHistory.isEmpty())
    view["routeHistory"] = routeHistory;
  QVariantList streams;
  for (auto r : view.value("rows").toList()) {
    const auto values = r.toMap();
    QVariantMap row;
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
      const auto type = it.value().typeId();
      if (type == QMetaType::Int || type == QMetaType::UInt ||
          type == QMetaType::LongLong || type == QMetaType::ULongLong ||
          type == QMetaType::Double || type == QMetaType::Bool)
        row[it.key()] = it.value();
    }
    // Free-form implementation names should remain visible locally, but a
    // diagnostics download must not carry a peer-supplied string as a name.
    static const QRegularExpression formats(
        "^(video/"
        ")?(VP8|VP9|H264|H265|AV1|libvpx|OpenH264|FFmpeg|VideoToolbox|"
        "MediaFoundation|MF H264|VT H264|none|cpu|bandwidth|other)$",
        QRegularExpression::CaseInsensitiveOption);
    for (auto key : {"encoder", "decoder", "codec", "limited"})
      if (values.contains(key)) {
        const auto name = values.value(key).toString();
        const auto match = formats.match(name);
        row[key] = match.hasMatch() && match.capturedLength() == name.size()
                       ? name
                       : QStringLiteral("unknown");
      }
    streams.append(row);
  }
  view["rows"] = streams;
  if (connectionClock.isValid()) {
    const auto at = connectionClock.elapsed();
    const auto values = recent.values(at);
    if (!values.isEmpty()) {
      view["recentAtMs"] = at;
      view["recentPeriodMs"] = RecentPerformance::periodMs;
      view["recent30s"] = values;
    }
  }
  view["startupMs"] = startup();
  view["version"] = QString::fromLatin1(zeph::buildId());
  return QString::fromUtf8(
      QJsonDocument::fromVariant(view).toJson(QJsonDocument::Indented));
}
QString Viewer::previewStats() {
  if (hasLastDiagnostics())
    return lastDiagnostics;
  liveStatsPreview = videoView.isEmpty() ? QString{} : diagnostics();
  return liveStatsPreview;
}
bool Viewer::exportStats() {
  // Never reconstruct a live report at save time. Even without a new video
  // event the recent window advances, so this could export unreviewed data.
  const auto &report = hasLastDiagnostics() ? lastDiagnostics : liveStatsPreview;
  if (report.isEmpty())
    return false;
#ifdef ZP_FIXTURE_BINARY
  auto dir = QDir(bundles.path()).canonicalPath() + "/Diagnostics";
#else
  auto dir = QDir::home().canonicalPath() +
             "/Library/Application Support/Zephpane/Diagnostics";
#endif
  if (!QDir().mkpath(dir) || QDir(dir).canonicalPath() != dir)
    return false;
  QTemporaryFile f(dir + "/video-XXXXXX.json");
  const auto bytes = report.toUtf8();
  if (!f.open() || f.write(bytes) != bytes.size() || !f.flush())
    return false;
  f.setAutoRemove(false);
  f.close();
#ifndef ZP_FIXTURE_BINARY
  QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
#endif
  return true;
}
