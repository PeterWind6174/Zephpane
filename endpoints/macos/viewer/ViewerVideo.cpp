#include "Viewer.h"
#include "build-id.h"
#include "window-corners.h"
#include "policy.h"
#include "reception.h"
#include <IOKit/ps/IOPSKeys.h>
#include <IOKit/ps/IOPowerSources.h>
#include <QDesktopServices>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <QThreadPool>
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
void Viewer::checkConnection() {
  const bool live = connected(), lan = live && localNetwork() && routeKind().startsWith("host/");
  QVariantMap data{{"nearby", lan}, {"lan", lan}, {"live", live},
                   {"accountOnline", accountInfo.value("state") == "online"},
                   {"peerBuild", peerBuild}, {"protocol", peerProtocol},
                   {"route", routeKind()}};
  const auto caps = zeph::videoCapabilities();
  data["avc"] = caps.avc;
  data["hevc"] = caps.hevc;
  data["main10"] = caps.main10;
  if (live) {
    data["input"] = bool(rights & zeph::Input);
    data["layout"] = bool(rights & zeph::Layout);
    data["virtualScreen"] = std::any_of(displayInfo.cbegin(), displayInfo.cend(), [](const auto &row) {
      return row["virtualScreen"].toBool() && (!row["primary"].toBool() || row["nativeCanvas"].toBool());
    });
    data["sound"] = soundCenter.listening();
    if (routeKind().contains("relay"))
      data["relayRtt"] = videoView.value("controlMs", -1);
  }
  const bool discover = canBrowseLan() && !live;
  if (discover && !diagnostic.running()) {
    checkSawHost = false;
    if (!discovery)
      openDiscovery(false);
  }
  std::function<bool()> nearby;
  if (discover)
    nearby = [this] {
      if (checkSawHost)
        return true;
      for (const auto &seen : std::as_const(presence))
        if (!seen.address.isEmpty() && !seen.expires.hasExpired())
          return true;
      return false;
    };
  auto ticket = diagnostic.begin(serviceProfile(), data,
      live && personalControl() && healthVersion && !secureDesktop() && !paused(), nearby);
  if (ticket && !send({{"action", "connectionCheck"}, {"request", int(ticket)}}))
    diagnostic.retire();
}
void Viewer::startConnection() {
  sessionLimit = 0;
  dropCenter.clearReceipts();
  sleepIntent.reset();
  refreshPower();
  pictureChange = QDeadlineTimer(0);
  shownNotices.clear();
  peerBuild.clear();
  peerProtocol = -1;
  remoteRange = {};
  healthVersion = false;
  canOfferRelease = false;
  canStageRelease = false;
  diagnostic.retire();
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
  controlHistory = {};
  recent = {};
  lastRecentReport = 0;
  connectionClock.start();
  milestones.clear();
  remoteMilestones.clear();
  if (recovery && recovery->issuing && requestClock.isValid()) {
    // Retain time waiting for a network and any earlier transport attempt.
    // The peer's own clock and the timeout thresholds stay route-relative.
    inheritRequest(requestClock);
    if (recovery->routed) recordStage("autoRoute");
  } else {
    requestClock = connectionClock;
  }
  firstInput = 0;
  recordStage("start");
  if (hadDiagnostics)
    emit videoChanged();
}
void Viewer::inheritRequest(const QElapsedTimer &origin) {
  if (!origin.isValid() || !opening()) return;
  requestClock = origin;
  const auto previous = requestClock.msecsTo(connectionClock);
  if (previous > 0) milestones["priorMs"] = previous;
}
void Viewer::stopConnection() {
  stopPendingOpen(false);
  if (recovery && recovery->linked && !scanning) closeDiscovery();
  sleepIntent.reset();
  lockReturn.reset();
  closeStatsPreview();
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
    // Keep only scalar, non-identifying summaries of the last five interactive
    // sessions in memory. The full report still expires at the next connect.
    if (milestones.contains("display") && !agentLink && !onSecureDesktop) {
      const auto prior = milestones.value("priorMs").toLongLong();
      const auto displayed = milestones.value("display").toLongLong();
      QVariantMap item{{"route", archivedRoute}, {"fusion", isFusion && !isPreview},
                       {"durationMs", prior + connectionClock.elapsed()},
                       {"firstFrame", prior + displayed}};
      if (prior) item["priorMs"] = prior;
      if (videoView.value("route").toString() == archivedRoute) {
        item["delay"] = videoView.value("controlMs", -1);
        item["fps"] = videoView.value("peakShownRate", -1);
        if (videoView.value("hasRate").toBool())
          item["mbps"] = videoView.value("mbps");
      }
      controlHistory.summarize(item);
      const auto grant = milestones.value("granted", -1).toLongLong();
      if (grant >= 0 && displayed >= grant) {
        item["grantMs"] = grant;
        item["renderMs"] = displayed - grant;
      }
      item["resumed"] = milestones.contains("reconnect");
      item["accountRetry"] = milestones.contains("autoRoute");
      item["lanReturn"] = milestones.contains("nearbyReturn");
      item["endedAt"] = QDateTime::currentMSecsSinceEpoch();
      item["hd"] = isFusion && !isPreview && !movedDisplay.isEmpty();
      // No disk history and no identity in the exportable diagnostics.
      // Associate a summary only with an already trusted personal card.
      QString owner;
      if (remembered && personalPair && !oneTimePair && !peerKey.isEmpty() &&
          prefs.value("rememberDevices").toBool() && !trustRecord().isEmpty() &&
          settings.contains(trustRecord())) {
        if (selfHosted() && !expectedBinding.isEmpty())
          owner = groupBook.accountKey(expectedBinding);
        else if (!selfHosted())
          owner = "lan-" + deviceKey();
      }
      sessionSummaries.prepend(item);
      sessionOwners.prepend(owner);
      if (sessionSummaries.size() > 5) {
        sessionSummaries.removeLast();
        sessionOwners.removeLast();
      }
      emit sessionHistoryChanged();
    }
  }
  connectionClock.invalidate();
  requestClock.invalidate();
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
QVariantMap Viewer::deviceSessions() const {
  QVariantMap results;
  for (qsizetype i = 0; i < sessionOwners.size() && i < sessionSummaries.size(); ++i) {
    const auto &key = sessionOwners.at(i);
    if (key.isEmpty()) continue;
    auto rows = results.value(key).toList();
    rows.append(sessionSummaries.at(i));
    results[key] = rows;
  }
  return results;
}
void Viewer::clearSessionHistory() {
  dropCenter.clearReceipts();
  sessionSummaries.clear();
  sessionOwners.clear();
  emit sessionHistoryChanged();
  if (!connectionClock.isValid() && hasLastDiagnostics())
    forgetDiagnostics();
}
void Viewer::forgetDiagnostics() {
  dropCenter.clearReceipts();
  if (connectionClock.isValid() || lastDiagnostics.isEmpty())
    return;
  lastDiagnostics.clear();
  archivedRoute.clear();
  if (!sessionSummaries.isEmpty()) {
    sessionSummaries.clear();
    sessionOwners.clear();
    emit sessionHistoryChanged();
  }
  milestones.clear();
  remoteMilestones.clear();
  emit startupChanged();
  emit videoChanged();
}
void Viewer::cancelOpening() {
  if (!opening())
    return;
  recordStage("cancelled");
  endSession();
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
QJsonObject Viewer::desktopMetrics() const {
  // Only the currently selected path and the measured payload rate. Do not
  // forward track titles, endpoints or encoder limits to the desktop strip.
  if (!connected() || (isFusion && !isPreview) || onSecureDesktop || hiddenView ||
      !prefs.value("desktopStatus").toBool())
    return {};
  const auto route = routeKind();
  const bool sampled = videoView.value("route").toString() == route &&
                       !viewerPulse.waiting() && !linkPaused();
  return {{"type", "desktopMetrics"}, {"viewerGeneration", viewerGeneration},
          {"epoch", qint64(epoch)}, {"route", route}, {"local", localNetwork()},
          {"delay", sampled ? videoView.value("controlMs", -1).toDouble() : -1.},
          {"mbps", sampled && videoView.value("hasRate").toBool()
                       ? videoView.value("mbps").toDouble() : -1.},
          {"codec", sampled ? videoView.value("pictureLabel").toString() : QString{}}};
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
      videoView.remove("hasRate");
    }
  }
  const auto kind = routeKind();
  // ICE may change while the two codes are still on screen. The periodic
  // video counters begin later, and are also reset between desktop and fusion.
  // Store only the validated candidate types, transport and relative time.
  if (connectionClock.isValid())
    controlHistory.route(kind, connectionClock.elapsed());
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
  dismissPictureChoice();
  pictureInfo.clear();
  emit pictureNoticeChanged({});
  closeStatsPreview();
  if (all || !needsActivity(false))
    presentation.reset();
  lastMediaOptions = {};
  held.clear();
  interest.clear();
  retiredForWake.clear();
  videoSeen.clear();
  stalledVideo.clear();
  shown.clear();
  displayState.clear();
  receivedChroma.clear();
  previousStats.clear();
  reportTime.invalidate();
  controlTime.invalidate();
  controlAge.invalidate();
  lastHostTime = 0;
  lastHostCpu = -1;
  videoView.clear();
  controlProbe = 0;
  lastControlMs = -1;
  supportsMedia = supportsDelay = supportsWindowPicture = false;
  delays.clear();
  if (detail)
    detail->clear();
  if (all) {
    probeWaitMs = 0;
    probeReception.reset();
    probeAtMs = -1;
    probeHostStep.clear();
    probeHostMs = 0;
    pendingPower.reset();
    powerTime.invalidate();
    localControlHolds = manualControlHolds = 0;
    localDialogMoves = 0;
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
  displayState.remove(track);
  if (pictureInfo.value("track").toLongLong() == track) {
    pictureInfo.clear();
    dismissPictureChoice();
  }
  receivedChroma.remove(track);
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
  return selected == "hevc" ? 3 : selected == "avc" ? 2 : selected == "auto" ? 1 : 0;
}
bool zpHasExtendedDisplay();
void Viewer::addVideoChoices(QJsonObject &msg) const {
  const auto caps = zeph::videoCapabilities();
  const auto hdr = prefs.value("hdr").toString();
  msg["pictureRequest"] = qint64(pictureRequest);
  msg["decodeAvc"] = caps.avc;
  msg["decodeHevc"] = caps.hevc;
  msg["decode10"] = caps.main10;
  msg["decodeChroma"] = caps.chroma;
  msg["chroma"] = prefs.value("chroma").toInt();
  msg["rate"] = prefs.value("frameRate").toInt();
  // Explicit wide chroma takes priority over automatic HDR, since Main10
  // carries 4:2:0. Explicit HDR still takes priority on an HDR source.
  msg["hdr"] = hdr == "on" || (hdr == "auto" && prefs.value("chroma").toInt() == 420 &&
                                 zpHasExtendedDisplay());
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
                              peer->udpPath(), peer->localNetwork());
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
        if (!row["avc"].toBool() && !(peer->localNetwork() && peer->udpPath()))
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
    if ((!row["avc"].toBool() && !row["advanced"].toBool()) || send({{"action", "videoSeen"},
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
void Viewer::refreshPower() {
  // IOKit can wait for a system service. Don't put that wait on the input
  // path when choosing a new stream or checking for a power change.
  powerTime.start();
  pendingPower = std::make_shared<std::atomic_int>(-1);
  QThreadPool::globalInstance()->start([result = pendingPower] {
    result->store(onBattery() ? 1 : 0);
  });
}
bool Viewer::applyPower() {
  if (!pendingPower)
    return false;
  const int value = pendingPower->load();
  if (value < 0)
    return false;
  battery = value != 0;
  pendingPower.reset();
  return true;
}
void Viewer::configureVideo(bool refreshOnly) {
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
#ifndef ZP_FIXTURE_BINARY
  peer->nativeFrames(true);
#endif
  applyPower();
  QJsonObject media{{"action", "media"},
        {"profile", int(index)},
        {"codec", codecChoice()},
        {"fps", qBound(1, prefs["frameLimit"].toInt(), 240)},
        {"kbps", qBound(256, prefs["bitrate"].toInt(), 64000)},
        {"detail",
         bool(detail) && (index != 5 || prefs["stillImages"].toBool())},
        {"battery", battery}, {"lowData", lowDataMode}};
  addVideoChoices(media);
  if ((!refreshOnly || lastMediaOptions != media) && send(media))
    lastMediaOptions = media;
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
  if (!level) {
    // A covered window (level 1) continues to receive frames. Keep the
    // confirmed still until the host invalidates it or the track retires.
    held.remove(track);
    if (detail)
      detail->forget(track);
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
  sendInterest(row, level);
  // A minimized track is deliberately never displayed again. If the remote
  // missed the old subscription, request the replacement just once.
  if (!old && level > 0 && retiredForWake.contains(track))
    QTimer::singleShot(1600, this, [this, row, generation = viewerGeneration] {
      retryWake(row, generation);
    });
}
void Viewer::sendInterest(const QJsonObject &row, int level) {
  QJsonObject update{{"action", "visibility"},
                     {"id", row["id"]},
                     {"geometry", row["geometry"]},
                     {"track", row["track"]},
                     {"level", level}};
  const auto app = row["app"].toString();
  if (appPictureAvailable() && isFusion && !app.isEmpty() && !row["menu"].toBool() &&
      !row["restricted"].toBool() && !row["systemDialog"].toBool()) {
    const auto prefix = appPresentationKey(app) + "/";
    const int quality = pictureProfile(settings.value(prefix + "windowQuality").toString());
    update["windowProfile"] = quality < 0 || quality == 5 ? 7 : quality;
    update["windowRate"] = settings.value(prefix + "windowRate", 1).toInt();
  }
  const auto serial = held.value(row["track"].toInteger());
  if (level >= 2 && serial > 0)
    update["stillSerial"] = serial;
  send(update);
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
      controlTime.elapsed() > (controlProbe ? ControlHistory::timeoutMs : 1000)) {
    if (controlProbe && controlTime.isValid() && !hiddenView && !onSecureDesktop)
      controlHistory.observe(controlTime.elapsed());
    controlTime.start();
    controlProbe = send({{"action", "report"}});
  }
  if (!pendingPower && powerTime.isValid() && powerTime.elapsed() >= 20000 &&
      prefs["quality"] == "auto")
    refreshPower();
  if (applyPower())
    configureVideo(true);
}
void Viewer::mediaEvent(const QJsonObject &j) {
  if (!supportsMedia || !peer)
    return;
  auto type = j["type"].toString();
  auto track = j["track"].toInteger(), serial = j["serial"].toInteger();
  if (type == "report") {
    if (controlProbe && j["op"].toInteger() == qint64(controlProbe)) {
      lastControlMs = controlTime.elapsed();
      if (!hiddenView && !onSecureDesktop)
        controlHistory.observe(lastControlMs);
      if (lastControlMs >= 200)
        peer->noteDelayedControl();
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
    if (canOfferRelease && j.contains("releaseOp") && releases.peer().second) {
      const auto op = j["releaseOp"].toInteger();
      if (op > 0)
        releases.peerStatus(quint64(op), j["releaseStep"].toString(), j["releasePercent"].toInt(-1),
                            {j["releaseSpeed"].toInt(), j["releaseSecondsLeft"].toInt(),
                             j["releaseResuming"].toBool()});
    }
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
            "delayReports", "advanced", "hdr", "mapped", "screenHDR",
            "colorFailed", "peakNits", "displayBits", "chroma", "displayHz", "streamCeiling",
            "poolLimited", "wideLimit", "yielding", "stillRetries", "windowRate", "windowKbps",
            "activityKind", "appRate"})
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
      if ((row.value("avc").toBool() || row.value("advanced").toBool()) &&
          videoSeen.contains(id) && !hiddenView && !held.contains(id) &&
          !retiredForWake.contains(id) && interest.value(id, 2) >= 2 &&
          row.value("interest").toInt() >= 2 &&
          // Missing stats during renegotiation, a stalled network, or a
          // still refresh are not evidence that the decoder has failed.
          row.contains("decoded") && old.contains("decoded") &&
          row.value("received").toLongLong() > old.value("received").toLongLong() &&
          row.value("pushed").toLongLong() > old.value("pushed").toLongLong() &&
          qint64(shown.value(id)) == old.value("shown").toLongLong() &&
          row.value("decoded").toLongLong() == old.value("decoded").toLongLong()) {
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
      row["visibleHere"] = visible;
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
      if (receivedChroma.contains(id))
        row["chroma"] = int(receivedChroma[id]);
      row["pictureCodec"] = safe(raw["pictureCodec"].toString());
      row["metal"] = displayState.value(id).metal;
      row["displayHDR"] = displayState.value(id).edr;
      row["viewerHz"] = displayState.value(id).hz;
      row["edrCapable"] = displayState.value(id).edrCapable;
      const auto meta = sources.value(source);
      if (meta["popupSurface"].toBool() || meta["menu"].toBool()) {
        row["popup"] = true;
        row["passivePopup"] = meta["passivePopup"].toBool() || meta["menu"].toBool();
        row["blankPopup"] = meta["blankPopup"].toBool();
        row["outlinePending"] = meta["outlinePending"].toBool();
        const auto shape = zeph::WindowCorners::decode(
            meta["frameInsets"].toString().toStdString(),
            meta["width"].toInt(), meta["height"].toInt());
        const auto &[left, top, right, bottom] = shape.insets();
        row["trimLeft"] = left;
        row["trimTop"] = top;
        row["trimRight"] = right;
        row["trimBottom"] = bottom;
      }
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
                       {"hasRate", hasRate},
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
    // Only a presented track can claim a codec or HDR. Prefer the key
    // window over background streams, and actual RTP stats over requests.
    QVariantMap main;
    int hardware = 0, shared = 0;
    for (const auto &entry : rows) {
      const auto row = entry.toMap();
      // A short-lived popup runs on its own lightweight stream. It must
      // never describe the encoding of the document or trigger a warning.
      if (!row.value("shown").toLongLong() || row.value("interest").toInt() < 1 ||
          row.value("popup").toBool())
        continue;
      if (row.value("avc").toBool())
        ++hardware;
      else if (row.value("poolLimited").toBool())
        ++shared;
      if (main.isEmpty() || row.value("interest").toInt() > main.value("interest").toInt())
        main = row;
    }
    auto format = main.value("codec").toString().section('/', -1).toUpper();
    if (format == "H265")
      format = "HEVC";
    if (format == "H264")
      format = "H.264";
    if (format.isEmpty())
      format = main.value("pictureCodec").toString();
    const bool en = prefs.value("language") == "en";
    const bool tw = prefs.value("language") == "zh-Hant";
    if (isFusion && shared) {
      videoView["poolSummary"] = (en ? QStringLiteral("%1 hardware streams · %2 temporarily using software")
                                  : tw ? QStringLiteral("%1 路硬編 · %2 路暫用軟編")
                                       : QStringLiteral("%1 路硬编 · %2 路暂用软编")).arg(hardware).arg(shared);
    }
    auto chroma = main.value("chroma").toInt();
    QStringList description;
    if (!format.isEmpty()) {
      auto label = chroma == 444 ? "4:4:4" : chroma == 422 ? "4:2:2" : "4:2:0";
      description << (format + " " + label);
      const bool hw = main.value("avc").toBool() && (format == "HEVC" || format == "H.264");
      description << (hw ? (en ? "Hardware" : tw ? "硬編" : "硬编")
                         : (en ? "Software" : tw ? "軟編" : "软编"));
      description << (main.value("displayHDR").toBool() ? "HDR" :
          main.value("mapped").toBool() || main.value("hdr").toBool() ? "HDR → SDR" : "SDR");
      if (isFusion && main.value("poolLimited").toBool() && !hw)
        description << (en ? "Hardware busy" : tw ? "硬編已滿" : "硬编已满");
      else if (main.value("fallback").toBool() || main.value("colorFailed").toBool() ||
          (chroma && chroma != prefs.value("chroma").toInt()) ||
          (prefs.value("codec") == "hevc" && format != "HEVC") ||
          (prefs.value("codec") == "avc" && format != "H.264"))
        description << (en ? "Fallback" : tw ? "已調整" : "已回退");
    }
    videoView["displayHDR"] = main.value("displayHDR").toBool();
    videoView["screenHDR"] = main.value("screenHDR").toBool();
    videoView["pictureLabel"] = description.join(" · ");
    videoView["effectiveFps"] = main.value("target", j["fps"].toInt());
    // Update the existing label in place. Sending a full agent config on
    // every stats tick would also rebuild the monitor and keyboard menus.
    if (auto it = agents.find(""); it != agents.end()) {
      auto metrics = desktopMetrics();
      if (!metrics.isEmpty())
        write(*it->second, QJsonDocument(metrics).toJson(QJsonDocument::Compact));
    }
    evaluatePicture(j, main, format);
    emit videoChanged();
  }
}
void Viewer::dismissPictureChoice() {
  if (pictureChoice) {
    pictureChoice.reset();
    emit pictureDecisionRequired(0, false, {});
  }
}
void Viewer::requestPictureSetting(QString key, QVariant value) {
  dismissPictureChoice();
  if (key == "chroma" || key == "frameRate")
    value = value.toInt();
  else if (key != "codec" && key != "hdr")
    return;
  if (prefs.value(key) != value)
    checkPictureSetting(key, value);
}
void Viewer::resolvePictureChoice(qint64 ticket, bool accept) {
  if (!pictureChoice || ticket != pictureChoice->ticket)
    return;
  const auto p = *pictureChoice;
  dismissPictureChoice();
  if (accept && !p.software.isEmpty() && epoch == p.epoch && p.request == pictureRequest)
    checkPictureSetting(p.key, p.value, p.software);
}
void Viewer::checkPictureSetting(QString key, QVariant value, const QString &accepted) {
  const auto language = prefs.value("language").toString();
  auto tr = [&](const char *cn, const char *tw, const char *en) {
    return QString::fromUtf8(language == "en" ? en : language == "zh-Hant" ? tw : cn);
  };
  auto ask = [&](const QString &reason, const QString &software = {}) {
    pictureChoice = PictureChoice{++pictureTicket, epoch, pictureRequest, key, value, software};
    emit pictureDecisionRequired(pictureTicket, !software.isEmpty(), reason);
  };
  auto proposed = prefs;
  proposed[key] = value;
  const auto codec = proposed.value("codec").toString();
  const int chroma = proposed.value("chroma").toInt(), hz = proposed.value("frameRate").toInt();
  const bool wide = chroma != 420, hdr = proposed.value("hdr") == "on";
  const auto caps = zeph::videoCapabilities();
  const auto &info = pictureInfo;
  const bool live = canAdjustPicture() && !info.isEmpty();
  const bool avc = caps.avc && info.value("encodeAvc", true).toBool();
  const bool hevc = caps.hevc && info.value("encodeHevc", true).toBool();
  const bool pool = live && info.value("poolLimited").toBool();
  // Always allow removing a restriction. A display or power change can
  // have made a previously selected, unrelated setting impossible.
  const bool relaxing = (key == "hdr" && !hdr) || (key == "frameRate" && !hz) ||
                        (key == "codec" && codec == "auto") || (key == "chroma" && !wide);
  if (connected() && !canAdjustPicture())
    return ask(tr("当前会话暂时不能调整画质，请回到远程桌面后再试。",
                  "目前工作階段暫時無法調整畫質，請回到遠端桌面後再試。",
                  "Return to the remote desktop to change picture settings."));
  if (relaxing) {
    setPreference(key, value);
    return;
  }
  if (wide && (hdr || codec != "auto"))
    return ask(tr("4:2:2 和 4:4:4 使用 VP9 软件编码。请先选自动编码，HDR 设为自动或关闭。",
                  "4:2:2 和 4:4:4 使用 VP9 軟體編碼。請先選自動編碼，HDR 設為自動或關閉。",
                  "4:2:2 and 4:4:4 use software VP9. Set Codec to Automatic and HDR to Auto or Off."));
  if (hdr && (codec == "vp8" || codec == "avc"))
    return ask(tr("HDR 需要 HEVC 10 位编码。请将编码改为自动或 HEVC。",
                  "HDR 需要 HEVC 10 位元編碼。請將編碼改為自動或 HEVC。",
                  "HDR requires 10-bit HEVC. Choose Automatic or HEVC."));
  if (connected() && !live)
    return ask(tr("尚未收到当前画面的能力信息，请等画面显示后再试。",
                  "尚未收到目前畫面的能力資訊，請等畫面顯示後再試。",
                  "Wait for the current stream to report its capabilities."));
  if (hdr) {
    if (!live || !info.value("screenHDR").toBool())
      return ask(tr("请先连接设备，并在 Windows 当前显示器上开启 HDR。SDR 屏幕不能发送 HDR。",
                    "請先連接裝置，並在 Windows 目前顯示器上開啟 HDR。SDR 螢幕無法傳送 HDR。",
                    "Connect and enable HDR on the Windows display. An SDR display cannot send HDR."));
    if (!info.value("edrCapable").toBool())
      return ask(tr("当前 Mac 屏幕不支持 EDR。请将窗口移到支持 HDR 的屏幕。",
                    "目前 Mac 螢幕不支援 EDR。請將視窗移至支援 HDR 的螢幕。",
                    "This Mac display lacks EDR. Move the window to an HDR display."));
    if (!hevc || !caps.main10 || !info.value("encode10").toBool() || pool ||
        info.value("colorFailed").toBool())
      return ask(tr("当前画面无法使用 HEVC 10 位硬件通道。请检查两端支持或减少同时显示的窗口。",
                    "目前畫面無法使用 HEVC 10 位元硬體通道。請檢查兩端支援或減少同時顯示的視窗。",
                    "No 10-bit HEVC hardware path. Check both devices or close other active windows."));
  }
  if (wide && (!caps.chroma || !info.value("encodeChroma", true).toBool()))
    return ask(tr("两端需要支持 VP9 高色度编解码。当前只可选 4:2:0。",
                  "兩端需要支援 VP9 高色度編解碼。目前僅可選 4:2:0。",
                  "Both devices need VP9 high chroma support. Use 4:2:0."));
  if (hz && (key == "frameRate" || wide)) {
    for (auto field : {"displayHz", "viewerHz", "rateLimit", "wideLimit"}) {
      const auto limit = info.value(field).toInt();
      if (!limit || hz <= limit || (!wide && QString(field) == "wideLimit"))
        continue;
      const auto component = QString(field) == "displayHz" ? QString("Windows") :
          QString(field) == "viewerHz" ? QString("Mac") :
          QString(field) == "wideLimit" ? QString("VP9") :
          tr("供电与网络", "供電與網路", "Power and network");
      return ask(tr("%1 当前最高支持 %2 fps。请选择自动帧率或降低帧率。",
                    "%1 目前最高支援 %2 fps。請選自動幀率或降低幀率。",
                    "%1 currently limits this stream to %2 fps. Choose Auto or a lower rate.")
                     .arg(component).arg(limit));
    }
  }
  QString software;
  if (wide && key == "chroma")
    software = chroma == 444 ? "VP9 4:4:4" : "VP9 4:2:2";
  else if (!wide && key == "codec" && (codec == "vp8" || pool ||
           (codec == "avc" && !avc) || (codec == "hevc" && !hevc)))
    software = "VP8";
  if (!software.isEmpty() && software != accepted) {
    const auto reason = codec == "vp8" ? tr("VP8 使用软件编码。", "VP8 使用軟體編碼。",
                                            "VP8 uses software encoding.") :
        tr("当前无法使用所选硬件编解码，将改用 %1 软件编码。",
           "目前無法使用所選硬體編解碼，將改用 %1 軟體編碼。",
           "Hardware is unavailable for this selection. Switch to software %1?").arg(software);
    return ask(reason + tr("CPU 占用和延迟可能上升，帧率可能降低。是否继续？",
                           "CPU 使用率和延遲可能上升，幀率可能降低。是否繼續？",
                           " CPU usage and latency may increase, and frame rate may drop."), software);
  }
  setPreference(key, value);
  if (!software.isEmpty())
    shownNotices.insert(wide ? "wide" : "encoder");
}
void Viewer::evaluatePicture(const QJsonObject &report, const QVariantMap &stream,
                             const QString &format) {
  // An old stream can finish a report after the next setting is already
  // selected. Never tell the user that their new selection failed on it.
  if (format.isEmpty() || !canAdjustPicture() ||
      stream.value("interest").toInt() < 2 ||
      (report.contains("pictureRequest") &&
       report["pictureRequest"].toInteger() != pictureRequest))
    return;
  pictureInfo = stream;
  for (auto key : {"encodeAvc", "encodeHevc", "encode10", "encodeChroma", "rateLimit"})
    if (report.contains(key))
      pictureInfo[key] = report[key].toVariant();
  const auto language = prefs.value("language").toString();
  auto say = [&](const char *cn, const char *tw, const char *en) {
    return QString::fromUtf8(language == "en" ? en : language == "zh-Hant" ? tw : cn);
  };
  const auto chroma = stream.value("chroma", 420).toInt();
  const auto wanted = prefs.value("chroma").toInt();
  const auto choice = prefs.value("codec").toString();
  const bool hevc = choice == "hevc", avc = choice == "avc";
  const bool software = format == "VP8" || format == "VP9";
  const bool wide = chroma == 422 || chroma == 444;
  // The per-app choice can explicitly be Auto, even when the global
  // setting asks for 120 fps. Compare the cap to this stream's request.
  const int overrideRate = isFusion ? stream.value("appRate", -1).toInt() : -1;
  const int rate = overrideRate == 0 || overrideRate == 30 ||
                   overrideRate == 60 || overrideRate == 120
                       ? overrideRate : prefs.value("frameRate").toInt();
  const int ceiling = stream.value("streamCeiling", report["fps"].toInt()).toInt();
  const int windows = stream.value("displayHz").toInt();
  const int mac = stream.value("viewerHz").toInt();
  videoView["streamCeiling"] = ceiling;
  videoView["displayHz"] = windows;
  videoView["viewerHz"] = mac;
  QStringList reasons;
  bool show = false;
  auto explain = [&](QString key, QString text) {
    if (!shownNotices.contains(key)) {
      shownNotices.insert(key);
      show = true;
    }
    reasons << text;
  };
  if (wide && software) {
    explain("wide", say("当前两端没有可用的 %1 硬件编解码通道。已保留色度，改用 VP9 软件编码。",
                        "目前兩端沒有可用的 %1 硬體編解碼通道。已保留色度，改用 VP9 軟體編碼。",
                        "Hardware is unavailable for %1 on this connection. Software VP9 preserves your chroma setting.")
                         .arg(chroma == 444 ? "4:4:4" : "4:2:2"));
  } else if (chroma != wanted && chroma) {
    explain("sampling", say("所选色度与当前编码、HDR 或窗口尺寸不兼容，已调整色度。",
                            "所選色度與目前編碼、HDR 或視窗尺寸不相容，已調整色度。",
                            "Chroma was adjusted for the current codec, HDR mode or window size."));
  }
  if (software && !wide && choice != "vp8") {
    const bool fallback = stream.value("fallback").toBool();
    const bool missing = report.contains("encodeAvc") &&
        !(report["encodeAvc"].toBool() && zeph::videoCapabilities().avc) &&
        !(report["encodeHevc"].toBool() && zeph::videoCapabilities().hevc);
    if (isFusion && stream.value("poolLimited").toBool()) {
      // Sharing a finite encoder pool is normal in automatic mode. A
      // manual choice still gets an explicit, window-specific explanation.
      const auto reason = say("硬件编码通道已用满。这个窗口暂用 VP8，其他窗口的硬编不受影响。",
                              "硬體編碼通道已用滿。這個視窗暫用 VP8，其他視窗的硬編不受影響。",
                              "All hardware encoders are busy. Only this window switches to VP8. Other hardware streams continue.");
      if (avc || hevc)
        explain("pool", reason);
      else if (choice == "auto")
        reasons << reason;
    } else if (missing || avc || hevc || fallback)
      explain("encoder", say("当前画面无法使用%1硬件编解码。已切换到 VP8 软件编码。",
                             "目前畫面無法使用%1硬體編解碼。已切換到 VP8 軟體編碼。",
                             "Hardware %1encoding or decoding is unavailable for this view. Using software VP8.")
                            .arg(hevc ? "HEVC " : avc ? "H.264 " : ""));
  }
  if (prefs.value("hdr") == "on" && !stream.value("displayHDR").toBool()) {
    if (!stream.value("screenHDR").toBool())
      explain("sdr", say("Windows 当前屏幕未开启 HDR，画面按 SDR 显示。",
                         "Windows 目前螢幕未開啟 HDR，畫面以 SDR 顯示。",
                         "The Windows display is in SDR. Enable HDR on that display to send HDR."));
    else if (stream.value("hdr").toBool())
      explain("edr", say("当前 Mac 屏幕无法显示 HDR，已映射到 SDR。",
                         "目前 Mac 螢幕無法顯示 HDR，已對應至 SDR。",
                         "The current Mac display is showing a tone-mapped SDR image."));
    else
      explain("hdr", say("此设置无法传输 10 位 HEVC，HDR 已转为 SDR。",
                         "此設定無法傳輸 10 位元 HEVC，HDR 已轉為 SDR。",
                         "10-bit HEVC is unavailable with these settings. HDR is converted to SDR."));
  }
  if (rate && ((windows && rate > windows) || (mac && rate > mac))) {
    const bool source = windows && (!mac || windows <= mac);
    explain(source ? "windowsHz" : "macHz",
            say("%1 屏幕最高约 %2 Hz，无法完整显示所选的 %3 fps。",
                "%1 螢幕最高約 %2 Hz，無法完整顯示所選的 %3 fps。",
                "The %1 display is limited to about %2 Hz and cannot show all %3 fps.")
                .arg(source ? "Windows" : "Mac").arg(source ? windows : mac).arg(rate));
  }
  if (rate && ceiling > 0 && ceiling < rate && (!windows || ceiling < windows))
    explain("cap", say("受编码、供电或网络限制，这一路最高 %1 fps。",
                       "受編碼、供電或網路限制，這一路最高 %1 fps。",
                       "The codec, power or network limits this stream to %1 fps.").arg(ceiling));
  if (reasons.isEmpty())
    return;
  const auto details = reasons.join("\n");
  videoView["pictureNotice"] = details;
  if (show && !pictureChoice)
    emit pictureNoticeChanged(details + "\n\n" +
        say("当前使用　", "目前使用　", "Active    ") + videoView.value("pictureLabel").toString() +
        (ceiling > 0 ? QString(" · ≤ %1 fps").arg(ceiling) : QString{}));
}
QVariantMap Viewer::video() const {
  auto view = videoView;
  if (!view.isEmpty()) {
    if (!peerBuild.isEmpty())
      view["peerBuild"] = peerBuild;
    view["localControlHolds"] = localControlHolds;
    view["manualControlHolds"] = manualControlHolds;
    view["localDialogMoves"] = localDialogMoves;
    if (peer) {
      const auto &stats = peer->negotiationStats();
      view["negotiationMessages"] = qint64(stats.messages);
      view["negotiationCompressed"] = qint64(stats.compact);
      view["negotiationPlainBytes"] = qint64(stats.plainBytes);
      view["negotiationWireBytes"] = qint64(stats.wireBytes);
      view["largestControlBytes"] = qint64(stats.largestControl);
    }
  }
  if (!view.isEmpty() && !routeHistory.isEmpty())
    view["routeHistory"] = routeHistory;
  if (!view.isEmpty() && viewerPulse.enabled()) {
    const auto &stats = viewerPulse.stats();
    view["controlTimeouts"] = qint64(stats.timeouts);
    view["controlInterruptions"] = qint64(stats.interruptions);
    view["controlQuietProbes"] = qint64(stats.quietProbes);
    view["controlQuietAcks"] = qint64(stats.quietAcks);
    view["controlRecoveries"] = qint64(stats.recovered);
    view["maxProbeGapMs"] = qint64(stats.maxGapMs);
    if (stats.sendGapMs && stats.arrivalGapMs) {
      view["probeSendGapMs"] = qint64(stats.sendGapMs);
      view["probeArrivalGapMs"] = qint64(stats.arrivalGapMs);
      view["probeDispatchMs"] = qint64(stats.dispatchMs);
      view["probeWaitMs"] = qint64(probeWaitMs);
      if (stats.bunchedProbes)
        view["probeBunched"] = qint64(stats.bunchedProbes);
      if (probeReception) {
        view["probePacketsInGap"] = bool(*probeReception & zeph::Reception::Packet);
        view["probeFramesInGap"] = bool(*probeReception & zeph::Reception::Picture);
      }
      if (probeHostMs) {
        view["probeHostMs"] = probeHostMs;
        view["probeHostStep"] = probeHostStep;
      }
      if (probeAtMs >= 0)
        view["maxProbeAtMs"] = probeAtMs;
    }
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
