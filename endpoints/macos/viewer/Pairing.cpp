#include "../../ui/ServiceFields.h"
#include "Viewer.h"
#include "LinkRetry.h"
#include "route-card.h"
#include "compatibility.h"
#include "build-id.h"
#include "desktop-return.h"
#include "trust.h"
#include <QDateTime>
#include "lan-presence.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkDatagram>
#include <QThread>
#include <QScopeGuard>
#include <QUuid>
#include <limits>
#include <utility>
#ifndef ZP_VIEWER_BINARY
bool localDeviceKey(zeph::DeviceKey &, bool, const std::string & = {});
bool readLoginReceipt(const std::string &, std::string &);
bool writeLoginReceipt(const std::string &, const char *, size_t);
bool deleteLoginReceipt(const std::string &);
#endif

void Viewer::connectHost(QString address) { loadConnection(address, {}); }
// Validate before asking for a saved identity. The signalling layer checks
// the address again when it opens the socket. Never perform DNS here.
QString Viewer::pairEndpoint(QString text) const {
  if (text.size() > 80)
    return {};
  text = zeph::fields::lanInput(std::move(text));
  if (text.isEmpty())
    return {};
  QString host = text, suffix;
  if (text.startsWith('[')) {
    const auto end = text.indexOf(']');
    if (end <= 1)
      return {};
    host = text.mid(1, end - 1);
    suffix = text.mid(end + 1);
  } else if (text.count(':') == 1) {
    const auto separator = text.indexOf(':');
    host = text.left(separator);
    suffix = text.mid(separator);
  }
  const QHostAddress ip(host);
  const bool v4 = ip.protocol() == QAbstractSocket::IPv4Protocol;
  if (ip.isNull() || !(ip.isPrivateUse() || ip.isLinkLocal() || ip.isLoopback()) ||
      (v4 && (ip.toString() != host || text.startsWith('['))))
    return {};
  const auto port = suffix.isEmpty() ? 48730 : suffix.mid(1).toUShort();
  if (!port || (!suffix.isEmpty() && suffix != ":" + QString::number(port)))
    return {};
  const auto target = v4 ? ip.toString() : "[" + ip.toString() + "]";
  return target + ":" + QString::number(port);
}
void Viewer::pairDevice(QString address, bool watch, bool once) {
  address = address.trimmed();
  const bool listen = address.startsWith("listen@");
  auto value = pairEndpoint(listen ? address.mid(7) : address);
  if (value.isEmpty()) {
    if (canBrowseLan()) {
      note = "Enter a local IPv4 address and port";
      emit changed();
    }
    return;
  }
  loadConnection(listen ? "listen@" + value : value, {}, watch,
                 prefs["startFusion"].toBool() ? "standard" : "desktop", false,
                 !listen, once);
}
void Viewer::loadConnection(QString a, QString expected, bool watch,
                            QString view, bool requestApproval, bool nearby,
                            bool once, uint onceLimit) {
  if (selfHosted()) {
    if (!canBrowseLan())
      return;
    parkLobby();
  }
  a = a.trimmed();
  if (busy() && (epoch || endpoint == a))
    return;
  if (busy())
    disconnectHost();
  if (!expected.isEmpty() && !zeph::deviceId(expected.toStdString()))
    return;
  startConnection();
  alternate.reset();
  sessionLimit = onceLimit;
  findHosts(false);
  expectedKey = expected;
  watchOnly = watch;
  newApproval = requestApproval;
  nearbyPair = nearby;
  requestedView = view;
  hostAddress.clear();
  trustDays = 0;
  trustScope = 0;
  trustSince = 0;
  device = endpoint = a;
  sequence = revision = 0;
  oneTimePair = once;
  persistentKey = !oneTimePair && prefs.value("lanKey").toBool() &&
                  prefs.value("rememberDevices").toBool();
  try {
    if (!persistentKey) {
      beginPeer(a, zeph::DeviceKey{});
      return;
    }
#ifdef ZP_VIEWER_BINARY
    // Tests have no Keychain entitlement and must not touch real credentials.
    if (!memoryKey)
      memoryKey = std::make_unique<zeph::DeviceKey>();
    beginPeer(a, *memoryKey);
#else
    // Keychain may still be waiting for a system dialog from a cancelled
    // request. Never pile on prompts or reuse a late result for a new peer.
    if (identityWorker && identityWorker->isRunning()) {
      recordStage("identityUnavailable");
      stopConnection();
      endpoint.clear();
      note = "请先处理上一次钥匙串提示，再连接或选择「仅连接这一次」。";
      emit changed();
      return;
    }
    struct Result {
      zeph::DeviceKey key;
      bool success{};
    };
    auto result = std::make_shared<Result>();
    auto ticket = ++keyRequest;
    bool allowAdd = !settings.value("security/localKeyCreated").toBool();
    auto worker = QThread::create([result, allowAdd] {
      result->success = localDeviceKey(result->key, allowAdd);
    });
    identityWorker = worker;
    loadingKey = true;
    note = "正在打开本机钥匙串";
    recordStage("identity");
    QTimer::singleShot(25000, this, [this, ticket] { identityTimeout(ticket); });
    connect(worker, &QThread::finished, this, [this, ticket, result, a] {
      if (ticket != keyRequest)
        return;
      loadingKey = false;
      if (!result->success) {
        recordStage("identityUnavailable");
        stopConnection();
        endpoint.clear();
        note = "无法读取配对身份。请检查钥匙串，或在手动连接中选择「仅连接这一次」。";
        emit changed();
        return;
      }
      settings.setValue("security/localKeyCreated", true);
      beginPeer(a, result->key);
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
    emit changed();
#endif
  } catch (...) {
    loadingKey = false;
    endpoint.clear();
    stopConnection();
    note = "无法初始化本机身份";
    emit changed();
  }
}

void Viewer::identityTimeout(quint64 ticket) {
  if (ticket != keyRequest || !loadingKey || (service && !lobbyFailures) || peer)
    return;
  const bool login = selfHosted() && loginAttempt;
  if (!login && (!opening() || selfHosted() || !milestones.contains("identity") ||
                 milestones.contains("peer")))
    return;
  if (!login)
    recordStage("identityUnavailable");
  // closeSession invalidates the ticket even if the OS prompt is still open.
  closeSession(false);
  note = login ? "登录等待超时。请处理 Mac 钥匙串提示后重试。"
               : "读取配对身份超时。请检查钥匙串提示后重试。";
  emit changed();
}

bool Viewer::hasOnlineAlternative() const {
  if (!alternate || lobby.retry || lobby.extended || oneTimePair || newApproval ||
      !persistentKey || sessionLimit || !lobby.info.value("personalDevices").toBool() ||
      alternate->remoteGrant.value("profile") != lobby.domain ||
      alternate->remoteGrant.value("keyHint") != lobby.hint ||
      alternate->localGrant.value("publicKey") != expectedKey) return false;
  for (const auto &entry : lobby.info.value("devices").toList()) {
    const auto row = entry.toMap();
    if (row.value("binding") == alternate->binding && row.value("online").toBool() &&
        row.value("state") == "active" && !row.value("paused").toBool() &&
        accountKey(row.value("public_key").toString()) == alternate->remoteGrant.value("publicKey").toString() &&
        (watchOnly || row.value("canInput").toBool()) &&
        row.value("savedViews").toStringList().contains(requestedView))
      return alternate == verifiedPair(alternate->lan, alternate->binding);
  }
  return false;
}

bool Viewer::stopUnansweredLan(quint64 ticket) {
  // This deadline only covers a new outbound LAN request before an
  // offer arrives. Never count time spent in Keychain, waiting for
  // approval, gathering ICE, restoring a link or listening in reverse.
  if (ticket != keyRequest || !peer || !opening() || connected() || selfHosted() ||
      reversePairing() || agentLink || recovery || !peerKey.isEmpty() ||
      peer->startup().remote >= 0 || !milestones.contains("peer"))
    return false;
  recordStage("unanswered");
  const auto linked = alternate;
  const bool automatic = linked && lobby && !newApproval && !oneTimePair && !sessionLimit && persistentKey &&
      linked->localGrant.value("publicKey") == expectedKey &&
      linked == verifiedPair(linked->lan, linked->binding);
  const auto mode = requestedView;
  const auto watch = watchOnly;
  // No peer has answered and no action has been sent. Preserve only the
  // pending app choice. Never carry a transfer, shortcut URL or live job.
  const auto choice = automatic && !watch && libraryRequest.profile == linked->lan
                        ? libraryRequest : LibraryRequest{};
  const auto set = automatic && !watch && work.profile == linked->lan &&
                   !work.epoch && !work.ticket ? work : WorkspaceJob{};
  const auto origin = requestClock;
  closeSession(false);
  if (automatic) {
    restoreLobby();
    if (idleLobby() && !accountExtended && accountInfo.value("personalDevices").toBool() &&
        linked == verifiedPair(linked->lan, linked->binding) &&
        linked->remoteGrant.value("profile") == accountDomain &&
        linked->remoteGrant.value("keyHint") == keyHint) {
      for (const auto &entry : deviceHome().value("remote").toList()) {
        const auto row = entry.toMap();
        if (row.value("binding") != linked->binding || !row.value("online").toBool() ||
            row.value("lan").toMap().value("key") != linked->lan ||
            row.value("paused").toBool() || (!watch && !row.value("canInput").toBool()) ||
            !row.value("savedViews").toStringList().contains(mode)) continue;
        connectHome(linked->binding, linked->lan, "service", watch, mode, false);
        if (opening()) {
          inheritRequest(origin);
          recordStage("autoRoute");
          if (!newApproval && !agentLink && expectedBinding == linked->binding &&
              expectedKey == linked->remoteGrant.value("publicKey").toString() &&
              requestedView == mode && !watch && row.value("savedLaunch").toBool() &&
              linked->lan == linkedPresentation(expectedBinding, expectedKey, linked->lan)) {
            if (!choice.app.isEmpty() && !choice.expires.hasExpired()) {
              libraryRequest = choice;
              libraryRequest.profile = accountPresentationId(expectedKey);
              emit libraryRequestChanged();
            } else if (!set.name.isEmpty() && !set.deadline.hasExpired()) {
              work = set;
              work.profile = accountPresentationId(expectedKey);
              emit workspacesChanged();
            }
          }
          return true;
        }
        break;
      }
    }
  }
  note = "没有收到 Windows 的响应。请确认「允许本机被控」已开启，并检查两端网络。";
  emit changed();
  return true;
}

void Viewer::beginPeer(QString a, const zeph::DeviceKey &identity) {
  try {
    keyHint = QString::fromStdString(identity.publicId().substr(0, 16));
    peer = std::make_unique<zeph::Peer>(false, a.toStdString(), identity);
    recordStage("peer");
    if (!reversePairing() && !agentLink && !recovery) {
      // A fresh signed beacon can briefly outlive a change of Wi-Fi. Cut
      // the wait only when an independent online route is already known.
      QTimer::singleShot(3600, this, [this, ticket = keyRequest] {
        if (ticket == keyRequest && lobby.client && peerKey.isEmpty() && !connected() &&
            hasOnlineAlternative()) stopUnansweredLan(ticket);
      });
      QTimer::singleShot(15000, this, [this, ticket = keyRequest] {
        stopUnansweredLan(ticket);
      });
    }
    note =
        a.startsWith("listen@") ? "等待 Windows 主机连接" : "正在连接 Windows";
  } catch (const std::exception &e) {
    endpoint.clear();
    stopConnection();
    note = QString::fromUtf8(e.what());
  }
  emit changed();
}
QString Viewer::trustRecord() const {
  if (selfHosted())
    return zeph::deviceId(expectedBinding.toStdString())
               ? "serviceReceipts/" + expectedBinding
               : QString{};
  return "devices/" + deviceKey();
}

QVariantMap Viewer::accountReceipt(const QString &binding, const QString &key) const {
  if (!prefs.value("rememberDevices").toBool() ||
      !zeph::deviceId(binding.toStdString()) || !zeph::deviceId(key.toStdString()))
    return {};
  const auto stored = settings.value("serviceReceipts/" + binding).toMap();
  if (stored.value("publicKey").toString() != key || keyHint.isEmpty() ||
      stored.value("keyHint").toString() != keyHint ||
      stored.value("profile").toString() != accountDomain ||
      !activeTrust(stored, zeph::utcSeconds()))
    return {};
  return stored;
}

static uint32_t legacyHdScope(const QVariantMap &receipt) {
  if (receipt.value("personal").toBool() || !receipt.value("trusted").toBool())
    return 0;
  const zeph::LocalGrant grant{receipt.value("trustScope").toUInt(),
                               receipt.value("trustSince").toLongLong(),
                               receipt.value("trustDays").toInt()};
  return grant.hdUpgradeScope(zeph::utcSeconds());
}

bool Viewer::acceptKey(QString code) {
  auto key = QString::fromStdString(peer->remoteKey());
  if (!zeph::deviceId(key.toStdString()) || !peerKey.isEmpty() ||
      (!expectedKey.isEmpty() && key != expectedKey)) {
    disconnectHost();
    note = "设备密钥已更改，已停止连接。请当面重新配对。";
    emit changed();
    return false;
  }
  peerKey = key;
  comparison = code;
  auto stored = selfHosted() ? accountReceipt(expectedBinding, peerKey)
                             : settings.value(trustRecord()).toMap();
  const bool known = persistentKey && expectedKey == peerKey &&
                     activeTrust(stored, zeph::utcSeconds()) &&
                     stored["keyHint"].toString() == keyHint &&
                     stored["publicKey"].toString() == peerKey;
  if (recovery && (!known || newApproval || !recovery->attempted ||
                   recovery->key != peerKey || recovery->hint != keyHint ||
                   recovery->record != trustRecord() ||
                   recovery->watch != watchOnly || !sameGrant(*recovery))) {
    disconnectHost();
    note = "设备或授权有变化，已停止自动重连";
    emit changed();
    return false;
  }
  if (agentLink && (!agentLink->requested || !validAgentLink() || !known ||
                    newApproval || agentLink->grant.key != peerKey ||
                    agentLink->grant.hint != keyHint ||
                    agentLink->grant.record != trustRecord())) {
    disconnectHost();
    note = "无法核验 Agent 的原始授权";
    emit changed();
    return false;
  }
  const bool ownerTicket = selfHosted() && service && service->personal();
  const bool approvedHd = requestedHdUpgrade && ownerTicket && known &&
      requestedView == "hd" && !watchOnly && !recovery &&
      requestedHdUpgrade == service->ceiling() && legacyHdScope(stored) == requestedHdUpgrade;
  if ((recovery && selfHosted() && recovery->personal != ownerTicket) ||
      (requestedHdUpgrade && !approvedHd) ||
      (ownerTicket && (!persistentKey || newApproval || agentLink ||
                       expectedKey != key || (known && !stored.value("personal").toBool() && !approvedHd)))) {
    disconnectHost();
    note = "设备身份与本次连接不一致";
    emit changed();
    return false;
  }
  personalPair = ownerTicket || (known && stored.value("personal").toBool());
  quickPair = (known || ownerTicket) && !newApproval;
  retainable = known && newApproval;
  legacyScope = known && !stored.contains("trustScope");
  trustSince = known ? stored["trustSince"].toLongLong() : 0;
  if (known) {
    trustDays = stored.value("trustDays", zeph::LocalGrant::defaultDays).toInt();
    trustScope = stored.value("trustScope", zeph::standard).toUInt();
  }
  pairTimeout = QDeadlineTimer(100000);
  note = "两组代码均与 Windows 一致后，在两端确认\n" + comparison;
  if (quickPair || nearbyPair)
    confirmPeer();
  else {
    emit showWorkspace(0);
    emit codesReady();
  }
  return bool(peer);
}

void Viewer::confirmPeer() {
  if (!checkCodes() || pairTimeout.hasExpired())
    return;
  QJsonObject confirm{
      {"action", "confirm"}, {"version", watchOnly ? 3 : 2}, {"fileVersion", 7}, {"focusVersion", 1},
      {"viewOnly", watchOnly}, {"fresh", newApproval}, {"retain", retainable},
      {"view", requestedView.isEmpty() ? "desktop" : requestedView},
      {"codec", codecChoice()},    {"pointerVersion", 1}, {"inputHeartbeat", 1},
      {"remember", persistentKey}, {"quick", quickPair},  {"consentResult", 1}};
  confirm["build"] = QString::fromLatin1(zeph::buildId());
  confirm["protoMin"] = int(zeph::protocolMin);
  confirm["protoMax"] = int(zeph::protocolMax);
  desktopWaitOffered = 0;
  if (quickPair && !watchOnly && !newApproval && !agentLink && !legacyScope &&
      persistentKey && requestedView != "hd")
    desktopWaitOffered = zeph::desktopWaitVersion(trustScope, personalPair);
  // A newly saved nearby device and a first account login learn their
  // actual grant only in bindDevice. Offer the capability, never a grant.
  offeredDesktopFollow = persistentKey && !watchOnly && !agentLink && !newApproval &&
      !legacyScope && requestedView != "hd" && (nearbyPair || (personalPair && quickPair));
  if (offeredDesktopFollow)
    confirm["desktopFollow"] = 1;
  if (nearbyPair) {
    confirm["version"] = 5;
    confirm["pairCode"] = 1;
  }
  if (personalPair && !agentLink)
    confirm["personal"] = true;
  if (desktopWaitOffered)
    confirm["desktopWait"] = int(desktopWaitOffered);
  if (desktopWaitOffered == zeph::reconnectControl)
    confirm["lockReturn"] = 1;
  if (sessionLimit && !watchOnly)
    confirm["oneUse"] = int(sessionLimit);
  if (newApproval && !watchOnly && documentCenter.requestingFiles())
    confirm["documentRequest"] = true;
  if (agentLink) {
    if (!quickPair || watchOnly || !validAgentLink())
      return endAgentLink();
    confirm["version"] = 4;
    confirm["agentMask"] = int(agentLink->mask);
    confirm["agentNonce"] = agentLink->nonce;
  }
  // Older entrances accept at most 512 bytes. The full picture preferences
  // also follow in the first media message, after the permission decision.
  if (peer->port(zeph::Stream::Artwork).begin()) {
    confirm["artworkVersion"] = 1;
    if (QJsonDocument(confirm).toJson(QJsonDocument::Compact).size() > 512)
      confirm.remove("artworkVersion");
  }
  auto extendedConfirm = confirm;
  addVideoChoices(extendedConfirm);
  if (QJsonDocument(extendedConfirm).toJson(QJsonDocument::Compact).size() <= 512)
    confirm = std::move(extendedConfirm);
  confirm["sdpZip"] = 1;
  if (QJsonDocument(confirm).toJson(QJsonDocument::Compact).size() <= 512)
    peer->allowCompactDescription();
  else
    confirm.remove("sdpZip");
  if (!peer->send(QJsonDocument(confirm)
                      .toJson(QJsonDocument::Compact)
                      .toStdString())) {
    disconnectHost();
    note = "操作发送失败";
  } else {
    confirmedPair = true;
    note = nearbyPair ? "正在请求 Windows 配对"
                     : quickPair ? "正在验证已配对设备\n" + comparison
                     : "请在 Windows 核对两组代码并允许连接\n" + comparison;
  }
  emit changed();
}

bool Viewer::submitPairCode(QString digits) {
  auto wipe = qScopeGuard([&] { digits.fill(QChar{}); });
  if (!peer || !awaitingPairCode() || pairTimeout.hasExpired() || digits.size() != 6)
    return false;
  auto local = digits.toLatin1();
  auto erase = qScopeGuard([&] { local.fill(0); });
  auto proof = pairCode.answer(comparison.toStdString(),
      std::string_view(local.constData(), size_t(local.size())), pairChallenge.toStdString());
  if (proof.empty())
    return false;
  const QJsonObject msg{{"action", "pairProof"}, {"proof", QString::fromStdString(proof)}};
  if (!peer->send(QJsonDocument(msg).toJson(QJsonDocument::Compact).toStdString())) {
    disconnectHost();
    return false;
  }
  awaitingReceipt = true;
  note = "正在验证配对码";
  emit changed();
  return true;
}

bool Viewer::bindDevice(const QJsonObject &reset) {
  auto alias = reset["device"].toString();
  if (!peer) {
    if (!alias.isEmpty())
      device = alias;
    return true;
  }
  const QUuid uuid(alias);
  if (!confirmedPair || peerKey.isEmpty() || uuid.isNull() ||
      alias != uuid.toString().toUpper() ||
      (!pairAlias.isEmpty() && pairAlias != alias))
    return false;
  const bool quick = reset["quickEntry"].toBool();
  const bool saved = persistentKey && reset["remembered"].toBool();
  const bool retained = reset["retained"].toBool();
  const uint32_t granted = uint32_t(reset["rights"].toInt());
  if (sessionLimit && (granted & ~sessionLimit))
    return false;
  if (reset.value("agentSession").toBool() != bool(agentLink))
    return false;
  if (agentLink && (!validAgentLink() || !agentLink->requested || !quick ||
                    !saved || agentLink->grant.alias != alias ||
                    agentLink->mask != granted || !reset["background"].toBool() ||
                    reset["mode"] != "fusion"))
    return false;
  if (recovery) {
    const auto &original = *recovery;
    if (!quick || !saved || original.alias != alias || original.rights != granted ||
        original.personal != reset.value("personal").toBool() ||
        reset["mode"] != (original.view == "desktop" ? "desktop" : "fusion") ||
        reset["viewOnly"] != original.watch || !sameGrant(original))
      return false;
    // The fresh session must start in the same interactive view. A missing
    // flag is not proof that a transfer, agent or layout mode is disabled.
    if ((original.afterDesktop || original.retryTransport()) &&
        (reset["trustScope"].toInteger() != original.scope ||
         reset["trustDays"].toInteger(0) != original.days ||
         reset["inputVersion"].toInteger() <= 0 ||
         reset["inputVersion"].toInteger() > std::numeric_limits<uint32_t>::max() ||
         reset["manual"] != false || reset["background"] != false ||
         reset["transferView"] != false || reset["preview"] != false ||
         reset["layout"] != false || reset.contains("agentSession")))
      return false;
  }
  if (quick != quickPair || (quick && !saved) ||
      (retained && (!saved || !retainable || quick)) ||
      reset["viewOnly"].toBool() != watchOnly ||
      (watchOnly && (!granted || (granted & ~zeph::viewingRights))))
    return false;
  // A reset after a view change must pass the same account checks as
  // the first one. No unverified binding or wider media grant is accepted.
  if (selfHosted() &&
      (!service || (granted & ~service->ceiling()) ||
       (reset["remembered"].toBool() &&
        (!saved || service->temporary() || trustRecord().isEmpty() ||
         service->binding() != expectedBinding.toStdString()))))
    return false;
  const bool personal = reset.value("personal").toBool();
  if (requestedHdUpgrade && (!personal || !quick || !saved ||
      reset["trustScope"].toInteger() != requestedHdUpgrade || granted != requestedHdUpgrade))
    return false;
  if (nearbyPair) {
    if (awaitingReceipt || (pairChallenge.isEmpty() && !localConfirmation) || quick || retained ||
        selfHosted() || agentLink || (granted & ~zeph::personalRights) ||
        (saved && !personal) ||
        (!saved && (granted & ~zeph::standard)))
      return false;
    personalPair = personal;
    nearbyPair = false;
    pairChallenge.clear();
  }
  if ((personal && !saved) || (saved && personal != personalPair))
    return false;
  if (saved) {
    // Older hosts saved only office grants for 30 days. A quick entry
    // must never extend the local expiry or silently widen the scope.
    const int days = reset.contains("trustDays") ? reset["trustDays"].toInt()
                                                : zeph::LocalGrant::defaultDays;
    const auto scope = reset.contains("trustScope")
                           ? uint32_t(reset["trustScope"].toInt())
                           : zeph::savedScope(granted);
    const auto now = zeph::utcSeconds();
    // A one-time grant for a known device can keep its original receipt.
    // It cannot renew its lifetime, nor add the temporary privileges to it.
    // A new signed owner connection may learn a changed Windows policy.
    // A recovery or view switch must still match the original receipt.
    const bool refreshOwner = personal && quick && !recovery && !agentLink &&
        pairAlias.isEmpty() && !expectedKey.isEmpty() && expectedKey == peerKey &&
        (selfHosted() ? service && service->personal() : personalPair);
    const bool reuse = !refreshOwner && (quick || retained || !pairAlias.isEmpty());
    const bool narrowed = legacyScope && pairAlias.isEmpty() &&
                          !(scope & ~trustScope);
    zeph::LocalGrant receipt{scope, reuse ? trustSince : now, days,
        personal ? uint32_t(zeph::LocalGrant::Personal) : 0u};
    if (!receipt.valid(now) || (!reuse && !refreshOwner && (scope & ~granted)) ||
        (reuse && (days != trustDays || (!narrowed && scope != trustScope))) ||
        (quick && !agentLink && (granted & ~scope)))
      return false;
    if (refreshOwner && !trustSince)
      trustSince = now;
    trustDays = days;
    trustScope = scope;
  }
  if (!pairAlias.isEmpty())
    return remembered == saved;
  pairAlias = alias;
  requestedHdUpgrade = 0;
  remembered = saved;
  if (offeredDesktopFollow && personal && saved && !retained &&
      zeph::desktopWaitVersion(trustScope, true) == zeph::reconnectControl)
    desktopWaitOffered = zeph::reconnectControl;
  else
    offeredDesktopFollow = false;
  if (!quick && !retained)
    trustSince = remembered ? zeph::utcSeconds() : 0;
  if (!remembered)
    trustDays = trustScope = 0;
  if (selfHosted()) {
    device = "service:" + accountDomain + ":" + peerKey;
    if (!agentLink && remembered && prefs.value("rememberDevices").toBool()) {
      QVariantMap receipt{{"trusted", true}, {"personal", personalPair}, {"trustScope", trustScope},
                                {"trustSince", trustSince}, {"trustDays", trustDays},
                                {"profile", accountDomain}, {"publicKey", peerKey},
                                {"keyHint", keyHint}, {"view", requestedView}};
      if (watchOnly) {
        const auto prior = settings.value(trustRecord()).toMap();
        if (prior.value("publicKey") == peerKey && prior.contains("view"))
          receipt["view"] = prior.value("view");
      }
      const auto proof = reset.value("routeProof").toString();
      zeph::Bytes64 bytes{};
      if (zeph::unhex(proof.toStdString(), bytes.data(), bytes.size()))
        receipt["routeProof"] = proof;
      receipt["last"] = QDateTime::currentMSecsSinceEpoch();
      settings.setValue(trustRecord(), receipt);
    }
    return true;
  }
  hostAddress = lanAddress(reset["hostEndpoint"].toString());
  // Keep a project's legacy Dock identifier only for the first verified key
  // claiming its local GUID. A different key must not inherit that namespace,
  // preferences or a previously approved Computer Use app identifier.
  QString reserved = "legacy/" + QCryptographicHash::hash(
                                     alias.toUtf8(), QCryptographicHash::Sha256)
                                     .toHex();
  auto old = settings.value(reserved).toString();
  const auto reverse = "identities/" + deviceKey();
  auto assigned = settings.value(reverse).toString();
  if (!oneTimePair && assigned.isEmpty() && old.isEmpty() &&
      prefs.value("rememberDevices").toBool()) {
    settings.setValue(reserved, peerKey);
    old = peerKey;
  }
  device = old == peerKey && (assigned.isEmpty() || assigned == alias)
               ? alias
               : peerKey;
  if (!oneTimePair && assigned.isEmpty() && prefs.value("rememberDevices").toBool())
    settings.setValue(reverse, device);
  return true;
}

bool Viewer::activeTrust(const QVariantMap &item, qint64 now) {
  qint64 since = item.value("trustSince").toLongLong();
  zeph::LocalGrant grant{
      item.value("trustScope", zeph::standard).toUInt(), since,
      item.value("trustDays", zeph::LocalGrant::defaultDays).toInt(),
      item.value("personal").toBool() ? uint32_t(zeph::LocalGrant::Personal) : 0u};
  return item.value("trusted").toBool() && grant.valid(now);
}

QList<QNetworkAddressEntry> Viewer::lanInterfaces() {
  QList<QNetworkAddressEntry> local;
  for (const auto &adapter : QNetworkInterface::allInterfaces())
    if ((adapter.type() == QNetworkInterface::Ethernet ||
         adapter.type() == QNetworkInterface::Wifi) &&
        adapter.flags().testFlag(QNetworkInterface::IsRunning))
      local.append(adapter.addressEntries());
  return local;
}

QString Viewer::lanAddress(const QString &address) {
  auto ip = QHostAddress(address.section(':', 0, 0));
  const auto port = address.section(':', 1).toUShort();
  if (port < 1024 || address != ip.toString() + ":" + QString::number(port))
    return {};
  QByteArray hint("ZPL2");
  hint.append(char(port >> 8));
  hint.append(char(port));
  return advertised(hint, ip, lanInterfaces());
}

// Treat discovery as an address suggestion only. Never advertise or accept a
// device identifier, display name, destination address or trust claim here.
QString Viewer::advertised(const QByteArray &message,
                           const QHostAddress &sender,
                           const QList<QNetworkAddressEntry> &local) {
  if (message.size() != 6 || !message.startsWith("ZPL2") ||
      sender.protocol() != QAbstractSocket::IPv4Protocol ||
      !sender.isPrivateUse())
    return {};
  auto port = (quint8(message[4]) << 8) | quint8(message[5]);
  if (port < 1024)
    return {};
  for (const auto &entry : local) {
    const auto bound = entry.ip();
    if (bound == sender || entry.broadcast() == sender)
      return {};
  }
  for (const auto &entry : local) {
    const auto bound = entry.ip();
    if (bound.protocol() == QAbstractSocket::IPv4Protocol &&
        bound.isPrivateUse() && entry.prefixLength() >= 8 &&
        entry.prefixLength() <= 30 &&
        sender.isInSubnet(bound, entry.prefixLength()) &&
        (sender.toIPv4Address() & ~entry.netmask().toIPv4Address()) != 0)
      return sender.toString() + ":" + QString::number(port);
  }
  return {};
}
QString Viewer::liveEndpoint(const QString &key) const {
  const auto it = presence.constFind(key);
  return it == presence.constEnd() || it->expires.hasExpired() ? QString()
                                                               : it->address;
}

bool Viewer::recordPresence(const QByteArray &data, QHostAddress from,
                            const QList<QNetworkAddressEntry> &local,
                            qint64 now) {
  zeph::lan::Presence packet{};
  if (data.size() != qsizetype(packet.size()) || !data.startsWith("ZPL3"))
    return false;
  const auto endpoint = advertised("ZPL2" + data.mid(4, 2), from, local);
  if (endpoint.isEmpty())
    return false;
  std::copy(data.cbegin(), data.cend(), packet.begin());
  int keys = 32;
  settings.beginGroup("devices");
  const auto records = settings.childKeys();
  settings.endGroup();
  for (const auto &key : records) {
    if (keys-- <= 0)
      break;
    const auto item = settings.value("devices/" + key).toMap();
    const auto pk = item.value("publicKey").toString();
    if (item.value("key").toString() != key || pk.size() != 64)
      continue;
    const auto stamp = zeph::lan::verified(packet, from.toIPv4Address(),
                                           pk.toStdString(), now);
    if (!stamp)
      continue;
    auto &previous = presence[key];
    if (stamp <= previous.stamp)
      return false;
    const bool update = previous.expires.hasExpired() ||
                        previous.address != endpoint;
    previous = {stamp, endpoint, QDeadlineTimer(5500)};
    if (prefs.value("rememberDevices").toBool() &&
        now - item.value("lastSeen").toLongLong() / 1000 >= 120) {
      auto seen = item;
      seen["lastSeen"] = now * 1000;
      settings.setValue("devices/" + key, seen);
    }
    return update;
  }
  return false;
}

void Viewer::closeDiscovery() {
  if (!discovery)
    return;
  auto old = discovery;
  discovery = nullptr;
  old->disconnect(this);
  old->close();
  old->deleteLater();
  scanning = false;
}

bool Viewer::idleLobby() const {
  return service && !peer && !loadingKey && !loginAttempt &&
         !lobby && accountInfo.value("state") == "online" &&
         !accountInfo.value("submitting").toBool() && expectedBinding.isEmpty() &&
         expectedKey.isEmpty() && !service->ready() && service->error().empty();
}
QVariantMap Viewer::account() const {
  if (!lobby)
    return accountInfo;
  // LAN sessions park the service client. Keep its display identity, never
  // its stale device list, authorization status or assistance code.
  return {{"state", "parked"}, {"login", lobby.info.value("login").toString()},
          {"name", lobby.info.value("name").toString()}};
}
void Viewer::parkLobby() {
  if (!canBrowseLan() || !selfHosted() || lobby)
    return;
  const bool retry = loginRetry.isActive();
  if (retry) {
    loginRetry.stop();
    loadingKey = false;
  }
  lobby = {std::move(service), accountDomain, keyHint, accountInfo,
           accountExtended, usingRecord, retry};
  accountDomain.clear();
  accountInfo.clear();
  keyHint.clear();
  accountExtended = usingRecord = false;
  emit accountChanged();
}
void Viewer::restoreLobby() {
  if (!lobby || busy())
    return;
  if (lobby.retry) {
    lobby = {};
    emit accountChanged();
    if (hasLogin())
      resumeLogin();
    return;
  }
  service = std::move(lobby.client);
  accountDomain = lobby.domain;
  keyHint = lobby.hint;
  accountInfo = lobby.info;
  accountExtended = lobby.extended;
  usingRecord = lobby.saved;
  lobby = {};
  refreshAccountTrust();
  accountTick(); // Consume queued offline/revocation events before re-enabling UI.
  emit accountChanged();
  emit changed();
}
void Viewer::observeDevices(bool enabled) {
  if (!enabled || !canBrowseLan()) {
    if (recovery && recovery->linked && !recovery->domain.isEmpty() &&
        !recovery->routed && !recovery->attempted && !scanning) return;
    if (!scanning)
      closeDiscovery();
    return;
  }
  bool expired = earliestExpiry && zeph::utcSeconds() >= earliestExpiry;
  if (expired)
    earliestExpiry = 0;
  for (auto &last : presence) {
    if (!last.address.isEmpty() && last.expires.hasExpired()) {
      last.address.clear();
      expired = true;
    }
  }
  if (expired)
    emit devicesChanged();
  if (!discovery)
    openDiscovery(false);
}

void Viewer::refreshDeviceList() {
  if (!canBrowseLan() || scanning)
    return;
  // A paired PC advertises signed presence. Only a PC offering a new
  // pairing sends the six-byte beacon used by the Add device dialog.
  emit localAddressChanged();
  if (!devices().isEmpty())
    observeDevices(true);
  if (idleLobby())
    accountTick();
  emit devicesChanged();
}

void Viewer::findHosts(bool start) {
  if (start)
    emit localAddressChanged();
  if (needsLanAddress() || note == "未发现设备，请手动输入地址" ||
      note == "附近设备搜索正被占用" || note == "无法访问本地网络" ||
      note == "无法发现附近设备，请手动输入地址")
    note.clear();
  closeDiscovery();
  addresses.clear();
  if (start && canBrowseLan())
    openDiscovery(true);
  emit changed();
}

void Viewer::openDiscovery(bool manual, quint16 port) {
  if (offlineCheck)
    return;
  auto socket = new QUdpSocket(this);
  if (!socket->bind(QHostAddress::AnyIPv4, port,
                    QAbstractSocket::DontShareAddress)) {
    socket->deleteLater();
    if (manual) {
      if (socket->error() == QAbstractSocket::AddressInUseError)
        note = "附近设备搜索正被占用";
      else if (socket->error() == QAbstractSocket::SocketAccessError)
        note = "无法访问本地网络";
      else
        note = "无法发现附近设备，请手动输入地址";
    }
    return;
  }
  if (manual)
    note.clear();
  scanning = manual;
  discovery = socket;
  connect(socket, &QUdpSocket::readyRead, this, [this, socket] {
    bool updated = false, changedAddress = false;
    QList<QNetworkAddressEntry> local;
    for (int budget = 32;
         discovery == socket && budget > 0 && socket->hasPendingDatagrams();
         --budget) {
      const auto packet = socket->receiveDatagram(83);
      const auto data = packet.data();
      if (budgetWindow.hasExpired()) {
        budgetWindow = QDeadlineTimer(250);
        presenceBudget = 4;
      }
      if (data.size() == 82 && data.startsWith("ZPL3") && presenceBudget > 0) {
        --presenceBudget;
        if (local.empty())
          local = lanInterfaces();
        changedAddress |= recordPresence(data, packet.senderAddress(), local,
                                         zeph::utcSeconds());
        continue;
      }
      if ((!scanning && !diagnostic.running()) || data.size() != 6 ||
          addresses.size() >= 12)
        continue;
      if (local.empty())
        local = lanInterfaces();
      auto address = advertised(data, packet.senderAddress(), local);
      if (diagnostic.running() && !address.isEmpty())
        checkSawHost = true;
      if (!scanning || address.isEmpty() || addresses.contains(address))
        continue;
      addresses.append(address);
      updated = true;
    }
    if (changedAddress)
      emit devicesChanged();
    if (updated)
      emit changed();
  });
  if (manual)
    QTimer::singleShot(12000, socket, [this, socket] {
      if (discovery != socket)
        return;
      closeDiscovery();
      if (addresses.empty())
        note = "未发现设备，请手动输入地址";
      emit changed();
    });
}

namespace {
constexpr auto serviceForm = "connection/verifiedServer";
constexpr auto receiptKey = "security/currentLogin";
#ifndef ZP_VIEWER_BINARY
void removeRecord(QString previous) {
  if (previous.isEmpty())
    return;
  auto *job = QThread::create([name = previous.toStdString()] {
    deleteLoginReceipt(name);
  });
  QObject::connect(job, &QThread::finished, job, &QObject::deleteLater);
  job->start();
}
#endif
} // namespace

void Viewer::loadServiceProfile() {
  savedServer = zeph::ServiceProfile::from(settings.value(serviceForm).toMap());
  auto id = settings.value(receiptKey).toString();
  if (savedServer.valid() && !QUuid(id).isNull() &&
      QUuid(id).toString(QUuid::WithoutBraces) == id)
    loginRecord = id;
  loginRetry.setSingleShot(true);
  connect(&loginRetry, &QTimer::timeout, this, [this] {
    if (retryLoginOnPath && !networkAvailable && localAddresses().isEmpty()) {
      loginRetry.start(2000);
      return;
    }
    retryLoginOnPath = false;
    if (lobbyFailures) {
      if (service && !peer && selfHosted()) {
        if (lobbyFailures >= 3 && usingRecord && savedServer.retry &&
            hasLogin() && savedServer.valid()) {
          // Keep the retired handle quarantined until openLogin constructs
          // its replacement from the verified Keychain profile.
          loginAttempt = std::make_shared<zeph::ServiceLogin>();
          loginAttempt->profile = savedServer;
          openLogin({}, true);
        } else {
          returnAccount();
        }
        emit accountChanged();
        emit changed();
      }
      return;
    }
    loadingKey = false;
    if (!resumeLogin())
      closeSession(false);
  });
  if (hasLogin() && savedServer.automatic) {
    startupLoginQueued = true;
    QTimer::singleShot(0, this, [this, id] {
      startupLoginQueued = false;
      if (busy() || loginRecord != id || !resumeLogin())
        emit changed();
    });
  }
}

bool Viewer::resumeLogin() {
  if (busy() || !hasLogin() || !savedServer.valid())
    return false;
  loginAttempt = std::make_shared<zeph::ServiceLogin>();
  loginAttempt->profile = savedServer;
  openLogin({}, true);
  return true;
}

void Viewer::signIn(QString origin, QString pin, QString login,
                    QString password, QString mode, QString node,
                    bool extended, QVariantMap options) {
  if (busy()) {
    password.fill(QChar(0));
    return;
  }
  origin = origin.trimmed();
  pin = pin.trimmed();
  login = login.trimmed();
  node = mode == "direct" ? QString() : node.trimmed();
  if (!zeph::fields::login(origin, pin, login, password, mode, node)) {
    password.fill(QChar(0));
    note = "检查服务地址、公钥、账号和节点";
    emit changed();
    return;
  }
  loginFailures = 0;
  const bool keep = options.value("remember").toBool();
  loginAttempt = std::make_shared<zeph::ServiceLogin>();
  loginAttempt->profile = {origin, pin, login.toLower(), mode, node, extended,
                           options.value("retry", true).toBool(), keep};
  loginAttempt->saveProfile = keep || options.value("saveProfile", true).toBool();
  try {
    if (keep)
      loginAttempt->generate();
  } catch (...) {
    loginAttempt.reset();
    password.fill(QChar(0));
    note = "无法创建本机登录凭据";
    emit changed();
    return;
  }
  openLogin(std::move(password), false);
}

void Viewer::openLogin(QString password, bool restoring) {
#ifndef ZP_VIEWER_BINARY
  if (identityWorker && identityWorker->isRunning()) {
    password.fill(QChar(0));
    disconnectHost();
    note = "请先处理上一次钥匙串提示，再登录账号。";
    emit changed();
    return;
  }
#endif
  findHosts(false);
  sequence = revision = 0;
  usingRecord = restoring;
  const auto &p = loginAttempt->profile;
  accountDomain = QCryptographicHash::hash((p.pin + ":" + p.login).toUtf8(),
                                           QCryptographicHash::Sha256).toHex();
  const auto profile = accountDomain.toStdString();
  const auto address = "security/accounts/" + accountDomain;
  auto ticket = ++keyRequest;
  loadingKey = true;
  note = restoring ? "正在恢复已验证的自建账号" : "正在打开本机钥匙串";
  accountExtended = p.extended;
  // Never use QSettings as authority for a resume. Compare the entire profile
  // to the protected record before sending any request. An absent key fails.
  struct SignIn {
    std::unique_ptr<zeph::DeviceKey> key;
    QString password;
    bool ok{};
    ~SignIn() { password.fill(QChar(0)); }
  };
  auto result = std::make_shared<SignIn>();
  result->password = std::move(password);
  const bool newKey = !restoring && !settings.value(address).toBool();
#ifdef ZP_VIEWER_BINARY
  if (!restoring && !loginAttempt->receipt.isEmpty())
    fixtureAccountKey = std::make_shared<zeph::DeviceKey>();
  auto testKey = fixtureAccountKey;
  auto testLogin = fixtureLogin;
#endif
  auto job = QThread::create([=, attempt = loginAttempt, id = loginRecord] {
    try {
      result->key = std::make_unique<zeph::DeviceKey>();
      if (restoring) {
        zeph::ServiceLogin secure;
#ifdef ZP_VIEWER_BINARY
        if (!testKey || !secure.unpack(testLogin))
          return;
#else
        std::string bytes;
        auto wipe = qScopeGuard([&] { std::fill(bytes.begin(), bytes.end(), 0); });
        if (!readLoginReceipt(id.toStdString(), bytes) ||
            !secure.unpack(QByteArray::fromRawData(bytes.data(), qsizetype(bytes.size()))))
          return;
#endif
        if (!secure.saved() || secure.profile != attempt->profile)
          return;
        attempt->receipt = std::move(secure.receipt);
        attempt->device = secure.device;
        attempt->until = secure.until;
      }
#ifdef ZP_VIEWER_BINARY
      Q_UNUSED(newKey);
      (void)profile;
      if (testKey && !attempt->receipt.isEmpty())
        result->key->seed = testKey->seed;
      result->ok = true;
#else
      result->ok = localDeviceKey(*result->key, newKey, profile);
#endif
    } catch (...) {
    }
  });
  identityWorker = job;
  QTimer::singleShot(25000, this, [this, ticket] { identityTimeout(ticket); });
  connect(job, &QThread::finished, this, [this, address, ticket, result, restoring] {
    if (ticket != keyRequest || !loginAttempt)
      return;
    loadingKey = false;
    if (!result->ok) {
      accountError("keychain");
      return;
    }
    settings.setValue(address, true);
    std::string json;
    auto wipe = qScopeGuard([&] {
      std::fill(json.begin(), json.end(), 0);
      result->password.fill(QChar(0));
    });
    try {
      keyHint = QString::fromStdString(result->key->publicId().substr(0, 16));
      const auto &p = loginAttempt->profile;
      QJsonObject cfg{{"origin", p.origin}, {"pin", p.pin}, {"login", p.login},
                      {"mode", p.mode}, {"node", p.node},
                      {"rights", qint64(zeph::knownRights)}};
      if (restoring) {
        cfg["device"] = loginAttempt->device;
        cfg["resume"] = QString::fromLatin1(loginAttempt->receipt);
      } else {
        cfg["password"] = result->password;
        cfg["device_name"] = localName();
        if (!loginAttempt->receipt.isEmpty())
          cfg["remember"] = QString::fromLatin1(loginAttempt->receipt);
      }
      auto bytes = QJsonDocument(cfg).toJson(QJsonDocument::Compact);
      json = bytes.toStdString();
      bytes.fill(0);
#ifdef ZP_VIEWER_BINARY
      const bool loopback = testLoopbackTurn;
#else
      constexpr bool loopback = false;
#endif
      service = std::make_unique<zeph::ServiceClient>(
          false, std::move(result->key), json, loopback, true);
      lobbyFailures = 0;
      note = "正在验证自建服务";
    } catch (...) {
      accountError("profile");
    }
    emit changed();
  });
  connect(job, &QThread::finished, job, &QObject::deleteLater);
  job->start();
  emit changed();
}

void Viewer::eraseLogin(bool clearServer) {
  ++storageGeneration;
  settings.remove(receiptKey);
#ifdef ZP_VIEWER_BINARY
  fixtureLogin.fill(0);
  fixtureLogin.clear();
#else
  removeRecord(loginRecord);
#endif
  loginRecord.clear();
  usingRecord = false;
  if (clearServer) {
    savedServer = {};
    settings.remove(serviceForm);
  } else if (savedServer.valid()) {
    savedServer.automatic = savedServer.extended = false;
    settings.setValue(serviceForm, savedServer.form());
  }
  settings.sync();
  emit profileChanged();
}
void Viewer::forgetServer() {
  if (!busy())
    eraseLogin(true);
}
void Viewer::signOut() {
  if (lobby) {
    if (lobby.client)
      lobby.client->forgetLogin();
    lobby = {};
    emit accountChanged();
  }
  if (service)
    service->forgetLogin();
  eraseLogin(false);
  closeSession(false);
  clearSessionHistory();
  settings.remove("versionReceipts");
  note = "已退出自建账号";
  emit changed();
}

void Viewer::saveLogin(const QJsonObject &status) {
  auto attempt = std::move(loginAttempt);
  if (!attempt)
    return;
  if (!attempt->verified(status)) {
    accountError("invalid-proof");
    return;
  }
  loginFailures = 0;
  if (usingRecord)
    return;
  eraseLogin(true);
  if (!attempt->saveProfile)
    return;
  savedServer = attempt->profile;
  settings.setValue(serviceForm, savedServer.form());
  emit profileChanged();
  if (!attempt->saved())
    return;
  const auto generation = storageGeneration;
  const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
  auto finish = [this, generation, id](bool ok) {
    if (!ok || generation != storageGeneration) {
#ifndef ZP_VIEWER_BINARY
      if (ok)
        removeRecord(id);
#endif
      if (generation == storageGeneration) {
        note = "无法在钥匙串中保存登录，本次退出后请重新登录";
        emit changed();
      }
      return;
    }
    loginRecord = id;
    settings.setValue(receiptKey, loginRecord);
    settings.sync();
    usingRecord = selfHosted();
    emit profileChanged();
  };
#ifdef ZP_VIEWER_BINARY
  fixtureLogin = attempt->pack();
  finish(!fixtureLogin.isEmpty());
#else
  auto saved = std::make_shared<bool>(false);
  auto *job = QThread::create([id, saved, attempt] {
    auto bytes = attempt->pack();
    *saved = writeLoginReceipt(id.toStdString(), bytes.constData(), size_t(bytes.size()));
    bytes.fill(0);
  });
  connect(job, &QThread::finished, this, [saved, finish] { finish(*saved); });
  connect(job, &QThread::finished, job, &QObject::deleteLater);
  job->start();
#endif
}

void Viewer::releaseClient() {
  loginRetry.stop();
  retryLoginOnPath = false;
  lobbyFailures = 0;
  loginAttempt.reset();
  usingRecord = false;
  service.reset();
  accountInfo.clear();
  accountExpiry = 0;
  accountDomain.clear();
  accountExtended = false;
  keyHint.clear();
}

void Viewer::returnAccount() {
  // A fresh inbox and media certificate, never a re-dial. Keep the old
  // client quarantined while retrying so a late ticket cannot attach.
  bool returned = false;
  try {
    returned = service->returnToLobby() || service->refreshViewerLogin();
  } catch (...) {
    // Certificate creation may fail before the old handle is transferred.
  }
  accountExpiry = 0;
  accountInfo.remove("submitting");
  accountInfo.remove("devices");
  accountInfo.remove("incoming");
  if (returned) {
    lobbyFailures = 0;
    loginRetry.stop();
    accountInfo["state"] = "returning";
    accountInfo.remove("retrySeconds");
    note = "已断开连接";
    return;
  }
  lobbyFailures = std::min(7, lobbyFailures + 1);
  const int delay = lobbyFailures >= 7 ? 30000 : std::min(4000, 250 << (lobbyFailures - 1));
  accountInfo["state"] = "offline";
  accountInfo["retrySeconds"] = (delay + 999) / 1000;
  note = "服务暂时离线，正在重连";
  loginRetry.start(delay);
}

bool Viewer::retryLogin(const std::string &reason) {
  if (!usingRecord || !savedServer.retry || !hasLogin() ||
      (reason != "network" && reason != "service-unavailable" &&
       reason != "unauthorized" && reason != "limited" &&
       reason != "ended" && reason != "account-closed" &&
       reason != "closed" && reason != "gone"))
    return false;
  // Restore only the lobby. New control always requires an explicit action.
  auto domain = accountDomain;
  if (!peer && !connected() && !opening())
    releaseClient();
  else
    closeSession(false);
  accountDomain = domain;
  const int delay = std::min(60, 1 << std::min(loginFailures, 6));
  ++loginFailures;
  accountInfo = {{"state", "offline"}, {"retrySeconds", delay}};
  note = "服务暂时离线，正在重连";
  loadingKey = true;
  retryLoginOnPath = reason == "network" || reason == "service-unavailable";
  loginRetry.start(1000 * delay);
  emit accountChanged();
  emit changed();
  return true;
}

void Viewer::accountError(const std::string &reason) {
  if ((reason == "network" || reason == "service-unavailable") && retryUnanswered())
    return;
  if (retryLogin(reason))
    return;
  if (reason == "login-expired")
    eraseLogin(false);
  closeSession(false);
  if (reason == "keychain")
    note = "自建账号需要钥匙串中的设备密钥。请允许 Zephpane 读取后再登录。";
  else if (reason == "pin" || reason == "address" || reason == "invalid-proof")
    note = "自建服务地址或签名校验失败";
  else if (reason == "unauthorized" || reason == "denied")
    note = "登录或设备授权失败";
  else if (reason == "login-expired")
    note = "保持登录已到期或被撤销，请重新登录";
  else if (reason == "remember-unsupported")
    note = "服务器暂不支持保持登录，请关闭该选项或升级服务";
  else if (reason == "network" || reason == "service-unavailable")
    note = "无法连接自建服务";
  else if (reason == "ended" || reason == "account-closed")
    note = "账号会话已结束或授权失效";
  else if (reason == "limited" || reason == "route")
    note = "服务节点不可用或达到限额";
  else if (reason == "clock")
    note = "请校准两端和服务的时钟";
  else
    note = "自建连接失败，请检查配置和权限";
  emit changed();
}
// Only offer an attended re-pair for a previous record on this exact
// account and device pair. expiredPair() strips the hint on revocation.
// History here is a UI hint only. It can never authorize a connection.
static bool previousAccountPair(const QSettings &settings, const QString &binding,
                                const QString &key, const QString &domain,
                                const QString &hint) {
  if (domain.isEmpty() || hint.isEmpty() || !zeph::deviceId(binding.toStdString()) ||
      !zeph::deviceId(key.toStdString()))
    return false;
  const auto previous = settings.value("serviceReceipts/" + binding).toMap();
  return previous.value("profile") == domain && previous.value("publicKey") == key &&
         (previous.value("keyHint") == hint ||
          (previous.value("trusted") == false && !previous.contains("keyHint")));
}

bool Viewer::currentAccountTarget(const QVariantMap &args) const {
  using zeph::fields::token;
  if (accountInfo.value("state") != "online" ||
      accountInfo.value("submitting").toBool())
    return false;
  const auto op = args.value("op").toString();
  const auto target =
      args.value(op == "connect" ? "host" : "device").toString();
  if (!token(target, 18) || target == accountInfo.value("device").toString())
    return false;
  const bool pairAgain = args.contains("pairAgain");
  if (pairAgain && (op != "connect" || args.contains("code") || peer || recovery ||
                    agentLink || !accountInfo.value("personalDevices").toBool() ||
                    !prefs.value("rememberDevices").toBool()))
    return false;
  if (args.contains("code"))
    return op == "connect" && token(args.value("code").toString(), 12);
  const auto key = args.value("key").toString();
  if (!token(key, 32) || key == accountInfo.value("key").toString())
    return false;
  const auto devices = accountInfo.value("devices").toList();
  for (const auto &device : devices) {
    auto row = device.toMap();
    if (row.value("device") != target || row.value("public_key") != key)
      continue;
    if (pairAgain) {
      const auto binding = row.value("binding").toString();
      const auto identity = accountKey(key);
      if (args.value("pairAgain") != binding || !row.value("canPairAgain").toBool() ||
          !accountReceipt(binding, identity).isEmpty() ||
          !previousAccountPair(settings, binding, identity, accountDomain, keyHint))
        return false;
    }
    const auto state = row.value("state").toString();
    if (op == "approve")
      return state == "pending";
    if (op == "revoke")
      return state == "active" || state == "pending";
    return op == "connect" && state == "active" &&
           row.value("online").toBool() && !row.value("paused").toBool();
  }
  return false;
}
QString Viewer::accountKey(const QString &token) {
  if (!zeph::fields::token(token, 32))
    return {};
  return QString::fromLatin1(
      QByteArray::fromBase64(token.toLatin1(), QByteArray::Base64UrlEncoding)
          .toHex().toUpper());
}

static QString accountStartView(const QVariantMap &receipt, bool startFusion) {
  const auto saved = receipt.value("view").toString();
  if (saved == "standard" || saved == "desktop" || saved == "hd")
    return saved;
  return startFusion ? "standard" : "desktop";
}

bool Viewer::prepareAccountConnection(QVariantMap &args) {
  const bool pairAgain = args.contains("pairAgain");
  if (pairAgain && !currentAccountTarget(args))
    return false;
  args.remove("pairAgain");
  startConnection();
  alternate.reset();
  watchOnly = args.value("watch").toBool();
  const bool temporary = args.contains("code");
  const auto assistExtended = args.take("assistExtended");
  const auto limit = args.take("onceLimit").toUInt();
  if (limit && (watchOnly || pairAgain || agentLink || recovery || !zeph::validOneUse(limit)))
    return false;
  const bool extended = args.value("fresh").toBool() && !watchOnly &&
                        accountExtended && !temporary;
  const bool requestControl = args.take("requestControl").toBool() && !watchOnly;
  requestedView = args.value("view").toString();
  requestedHdUpgrade = 0;
  hdFallback.clear();
  const bool hdSelected = requestedView == "hd";
  bool hd = requestedView == "hd" && !watchOnly && accountExtended && !temporary;
  newApproval = extended || hd;
  args.remove("watch");
  args.remove("fresh");
  args.remove("view");
  args.remove("limit");
  args.remove("personal");
  expectedKey.clear();
  expectedBinding.clear();
  if (temporary) {
    // A watch invitation uses only the viewingRights cap below, even on
    // an extended login. Windows still approves each invitation separately.
    if (!watchOnly) {
      const bool extras = accountExtended ||
          (assistExtended.typeId() == QMetaType::Bool && assistExtended.toBool());
      args["limit"] = extras ? zeph::standard | zeph::dataRights | zeph::Layout
                             : zeph::standard;
    }
  } else {
    if (!accountExtended)
      args["limit"] = zeph::standard;
    expectedKey = accountKey(args.value("key").toString());
    for (const auto &device : accountInfo.value("devices").toList()) {
      const auto row = device.toMap();
      if (row.value("device") == args.value("host") &&
          row.value("public_key") == args.value("key")) {
        expectedBinding = row.value("binding").toString();
        break;
      }
    }
    if (!zeph::deviceId(expectedBinding.toStdString()) ||
        !zeph::deviceId(expectedKey.toStdString())) {
      accountError("invalid-proof");
      return false;
    }
    const auto receipt = accountReceipt(expectedBinding, expectedKey);
    const auto scope = receipt.value("trustScope").toUInt();
    if (requestedView.isEmpty())
      requestedView = accountStartView(receipt, prefs.value("startFusion").toBool());
    // A signed personal ticket is always capped at the saved rights.
    // An explicit one-session request from a view-only card must follow
    // the attended approval path instead, without updating that receipt.
    const bool askForInput = requestControl && !receipt.isEmpty() && !(scope & zeph::Input);
    const bool owner = !askForInput && accountInfo.value("personalDevices").toBool() &&
                       prefs.value("rememberDevices").toBool() &&
                       !extended && !agentLink &&
                       (receipt.isEmpty() || receipt.value("personal").toBool());
    // Explicitly requesting control on a view-only pairing must prompt
    // the host, even on a standard login. Never request all extended
    // rights just to move a window to the HD display.
    if (hdSelected && !watchOnly && !extended && !pairAgain && !agentLink && !recovery &&
        accountInfo.value("personalDevices").toBool() && !askForInput)
      requestedHdUpgrade = legacyHdScope(receipt);
    if (requestedHdUpgrade) {
      // A signed, narrow request. The old receipt remains usable after denial.
      args["personal"] = true;
      args["limit"] = requestedHdUpgrade;
      hd = true;
      newApproval = false;
    } else if (pairAgain) {
      // Use the original two-code path even on an extended login. Only
      // Windows can decide to remember the newly approved ordinary grant.
      newApproval = true;
      hd = false;
      args["limit"] = zeph::standard;
    } else if (owner) {
      // A personal grant already includes Layout. Only legacy requests
      // depend on the optional advanced permissions login.
      hd = requestedView == "hd" && !watchOnly;
      newApproval = false;
      args["personal"] = true;
      args["limit"] = zeph::personalRights | zeph::interactiveAgent;
    } else if (!extended && (hd || (requestControl && !(scope & zeph::Input)))) {
      newApproval = true;
      args["limit"] = uint32_t(zeph::standard | (hd ? zeph::Layout : 0u));
    } else if (!newApproval && !receipt.isEmpty()) {
      watchOnly |= !(scope & zeph::Input);
      args["limit"] = accountExtended ? scope : (scope & zeph::standard);
    }
  }
  if (agentLink) {
    if (!agentLink->requested || !validAgentLink() || watchOnly || newApproval ||
        expectedKey != agentLink->grant.key ||
        expectedBinding != agentLink->grant.binding) {
      endAgentLink();
      return false;
    }
    args["limit"] = agentLink->mask;
  }
  if (limit) {
    if (!temporary && !newApproval)
      return false;
    // This is intersected again with the signed service grant. Never pass
    // the UI field through as a new service command or a saved preference.
    sessionLimit = zeph::sanitize(limit & args.value("limit", zeph::knownRights).toUInt());
    if (!sessionLimit)
      return false;
    args["limit"] = sessionLimit;
  }
  if (watchOnly)
    args["limit"] = args.value("limit", zeph::viewingRights).toUInt() &
                    zeph::viewingRights;
  if (recovery) {
    // A reconnect cannot acquire a new owner binding or request a broader
    // service ticket while waiting for the original Windows receipt.
    if (!recovery->issuing || !recovery->attempted || !sameGrant(*recovery) ||
        recovery->binding != expectedBinding || recovery->key != expectedKey ||
        recovery->watch != watchOnly || recovery->view != requestedView ||
        args.value("personal").toBool() != recovery->personal || newApproval ||
        !zeph::granted(args.value("limit").toUInt(), recovery->rights)) {
      // Let reconnectTick stop immediately rather than await a request that
      // was never submitted.
      expectedKey.clear();
      expectedBinding.clear();
      return false;
    }
    args["limit"] = recovery->rights;
  }
  if (requestedView == "hd" && !hd)
    hdFallback = watchOnly ? "watch" : temporary ? "assist" :
                 !accountInfo.value("personalDevices").toBool() ? "server" : "grant";
  if (requestedView != "desktop" && !hd)
    requestedView = "standard";
  sequence = revision = 0;
  return true;
}

void Viewer::accountCommand(QVariantMap args) {
  if (!service || peer || (args.contains("pairAgain") && !idleLobby()) ||
      !currentAccountTarget(args))
    return;
  if (args.value("op") == "connect" && !prepareAccountConnection(args))
    return;
  if (!service->command(QJsonDocument(QJsonObject::fromVariantMap(args))
                            .toJson(QJsonDocument::Compact)
                            .toStdString())) {
    accountError("profile");
    return;
  }
  if (args.value("op") == "connect")
    recordStage("request");
  accountInfo.remove("actionDenied");
  accountInfo["submitting"] = true;
  emit accountChanged();
}
void Viewer::refreshAccountTrust() {
  accountExpiry = 0;
  const auto now = zeph::utcSeconds();
  auto devices = accountInfo.value("devices").toList();
  for (auto &value : devices) {
    auto row = value.toMap();
    const auto binding = row.value("binding").toString();
    const auto key = accountKey(row.value("public_key").toString());
    const auto receipt = accountReceipt(binding, key);
    describeReceipt(row, receipt, now);
    const auto expiry = row["validUntil"].toLongLong();
    if (expiry > 0 && (!accountExpiry || expiry < accountExpiry))
      accountExpiry = expiry;
    row["canPersonal"] = accountInfo.value("personalDevices").toBool() &&
                         prefs.value("rememberDevices").toBool() &&
                         (receipt.isEmpty() || receipt.value("personal").toBool()) &&
                         row.value("state") == "active" && !row.value("paused").toBool();
    row["canPairAgain"] = row.value("canPersonal").toBool() && receipt.isEmpty() &&
                          previousAccountPair(settings, binding, key, accountDomain, keyHint);
    row["trusted"] = expiry != 0;
    row["canUpgradeHd"] = accountInfo.value("personalDevices").toBool() &&
                           legacyHdScope(receipt) != 0;
    if (expiry && row.value("online").toBool() && row.value("state") == "active") {
      const auto storage = "serviceCards/" + row.value("binding").toString();
      auto card = settings.value(storage).toMap();
      if (now - card.value("lastSeen").toLongLong() / 1000 >= 120) {
        card["lastSeen"] = qint64(now * 1000);
        settings.setValue(storage, card);
      }
    }
    row["canInput"] = !expiry || (receipt.value("trustScope").toUInt() & zeph::Input);
    row["view"] = accountStartView(receipt, prefs.value("startFusion").toBool());
    value = row;
  }
  accountInfo["extended"] = accountExtended;
  accountInfo["devices"] = devices;
}
void Viewer::accountStatus(const std::string &json) {
  auto status =
      QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
  auto state = status["state"].toString();
  const auto before = accountInfo;
  if (state == "action-error") {
    if (!peer)
      stopConnection();
    accountInfo.remove("submitting");
    accountInfo["actionDenied"] = true;
    if (!peer) {
      expectedBinding.clear();
      expectedKey.clear();
      requestedView.clear();
      watchOnly = newApproval = false;
    }
    note = "请求被拒绝。请核对设备状态和权限";
  } else if (state == "offline") {
    accountExpiry = 0;
    accountInfo = {{"state", state}};
    note = "授权服务离线";
  } else {
    if (loginAttempt && (state == "online" || state == "request" || state == "bound")) {
      saveLogin(status);
      if (!service)
        return;
    }
    accountInfo = status.toVariantMap();
    accountExpiry = 0;
    if (!peer && state == "online")
      refreshAccountTrust();
    if (!peer) {
      if (state == "pending")
        note = "请在另一台受信任设备核对本机公钥";
      if (state == "online") {
        if (status["requestEnded"].toBool()) {
          stopConnection();
          expectedBinding.clear();
          expectedKey.clear();
          requestedView.clear();
          watchOnly = newApproval = false;
          note = "本次请求未获接受，当前账号仍已登录";
        } else {
          note = "已登录，请选择在线设备";
        }
      }
      if (state == "request") {
        recordStage("pending");
        note = "正在等待主机接受";
      }
    }
  }
  if (accountInfo != before)
    emit accountChanged();
  emit changed();
}
void Viewer::accountTick() {
  auto msg = service->poll();
  if (!msg.empty())
    accountStatus(msg);
  else if (!peer && accountExpiry && zeph::utcSeconds() >= accountExpiry &&
           accountInfo.value("state") == "online") {
    // The server only emits changes. A local grant may expire between them.
    refreshAccountTrust();
    emit accountChanged();
  }
  if (!service)
    return;
  if (!service->error().empty()) {
    auto error = service->error();
    accountError(error);
  } else if (service->ready()) {
    try {
      if (service->temporary() != expectedKey.isEmpty() ||
          service->binding() != expectedBinding.toStdString() ||
          (!service->temporary() && service->peerIdentity() != expectedKey.toStdString()) ||
          (watchOnly && (service->ceiling() & ~zeph::viewingRights))) {
        accountError("invalid-proof");
        return;
      }
      persistentKey = prefs.value("rememberDevices").toBool() && !service->temporary();
      recordStage("authorized");
      peer = service->attach();
      recordStage("peer");
      note = "正在连接 Windows";
      emit changed();
    } catch (...) {
      accountError("profile");
    }
  }
}

bool Viewer::canRenewData() const {
  return beforeSecureRights && beforeSecureRights == trustScope &&
         (rights & zeph::Input) && rights == (beforeSecureRights & ~zeph::dataRights) &&
         personalControl() && confirmedPair && persistentKey && !legacyScope &&
         !oneTimePair && !sessionLimit && !onSecureDesktop && !desktopPause &&
         !isPreview && !hiddenView && !suspended && !viewerHold && !automationPaused &&
         !recovery && !sleeping && (!service || !service->temporary());
}

bool Viewer::renewSessionData() {
  // A user gesture starts a fresh handshake. Never change rights on this
  // connection or replay any requests made before the desktop switch.
  auto intent = personalIntent(false, true);
  if (!intent)
    return false;
  intent->delay = QDeadlineTimer(700);
  return queueReconnect(std::move(*intent));
}

std::optional<Viewer::Reconnect> Viewer::personalIntent(bool afterSleep, bool userRenewal) const {
  if (userRenewal && (afterSleep || !canRenewData()))
    return {};
  const auto original = userRenewal ? beforeSecureRights : rights;
  if (!trusted() || !personalPair || !confirmedPair || !persistentKey || oneTimePair ||
      legacyScope || newApproval || agentLink || fileView || hiddenView || isPreview ||
      manualPause || viewerHold || onSecureDesktop || desktopPause || recovery ||
      (service && service->temporary()) ||
      !zeph::canRetryLink(trustScope, original, watchOnly, true))
    return {};
  const bool hd = isFusion && !watchOnly && !localRestore && !stopLayout &&
                  !movedDisplay.isEmpty() && zeph::granted(rights, zeph::Layout);
  Reconnect r{trustRecord(), peerKey, keyHint, pairAlias, accountDomain, expectedBinding,
              hd ? "hd" : isFusion ? "standard" : "desktop",
              trustScope, original, trustSince, trustDays, watchOnly, true};
  r.afterSleep = afterSleep;
  r.userRenewal = userRenewal;
  if (!userRenewal && alternate && lobby && r.domain.isEmpty() &&
      r.record == "devices/" + alternate->lan && alternate->localGrant.value("publicKey") == r.key &&
      alternate == verifiedPair(alternate->lan, alternate->binding))
    r.linked = alternate;
  if (!userRenewal && alternate && !r.domain.isEmpty() && !accountExtended &&
      r.binding == alternate->binding && alternate->remoteGrant.value("publicKey") == r.key &&
      alternate == verifiedPair(alternate->lan, r.binding))
    r.linked = alternate;
  if (hd)
    r.hdTarget = movedDisplay;
  if (personalControl()) {
    r.origins = placement.snapshot(sources, isFusion);
    if (!isFusion && !userRenewal && !layoutChanging() && !desktopRestorePending())
      r.outputs = desktopIdentities(multi);
    if (!userRenewal)
      r.interrupted = fileCenter.interrupted();
  }
  if (!sameGrant(r))
    return {};
  return r;
}

Viewer::Reconnect::Path Viewer::Reconnect::nextPath(bool online, bool lan, bool parked) const {
  if (lan || (online && !domain.isEmpty())) return Path::Ready;
  // On IPv6-only and public networks there may never be a usable local
  // endpoint. Only an automatic, previously linked request can change route.
  if (online && linked && parked && !routed && retryTransport() && !userRenewal)
    return Path::Account;
  return Path::Wait;
}
void Viewer::Reconnect::waitForPath(bool wait) {
  if (wait == waitingForPath || !retryTransport() || userRenewal || attempted ||
      issuing || deadline.hasExpired()) return;
  waitingForPath = wait;
  const auto left = deadline.remainingTime();
  // Allow one bounded pause for DHCP. Repeated path notifications never
  // renew this allowance. As soon as the network returns drop unused time.
  if (wait && !beforeWait) {
    beforeWait = left;
    deadline = QDeadlineTimer(left + 30000);
  } else if (!wait && left > beforeWait) {
    deadline = QDeadlineTimer(beforeWait);
  }
}
QVariantMap Viewer::reconnectProgress() const {
  if (!recovery || !recovery->retryTransport() || recovery->userRenewal ||
      !opening() || connected() || recovery->deadline.hasExpired()) return {};
  return {{"waiting", recovery->waitingForPath}, {"offline", recovery->waitingForDevice},
          {"viaAccount", recovery->routed},
          {"viaLan", recovery->viaLan},
          {"seconds", (recovery->deadline.remainingTime() + 999) / 1000},
          {"attempt", recovery->retries + 1}};
}
void Viewer::networkChanged(bool available, bool constrained) {
  const bool returned = !networkAvailable && available;
  networkAvailable = available;
  if (constrained != lowDataMode) {
    lowDataMode = constrained;
    if (connected() && !sleeping && !onSecureDesktop && !desktopPause && !agentLink && !paused())
      configureVideo(true);
  }
  if (!returned || sleeping) return;
  // Speed up an existing retry only. Never re-arm a cancelled timer, a
  // refused request, or a request that is already waiting for an answer.
  if (retryLoginOnPath && loginRetry.isActive() && loginRetry.remainingTime() > 350)
    loginRetry.start(350);
  if (!recovery || recovery->attempted || recovery->issuing ||
      !recovery->retryTransport() || recovery->deadline.hasExpired()) return;
  if (recovery->delay.remainingTime() > 250)
    recovery->delay = QDeadlineTimer(250);
  recordStage("pathReady");
}
void Viewer::workspaceWillSleep() {
  if (sleeping)
    return;
  sleeping = true;
  std::optional<Reconnect> intent;
  if (prefs.value("recoverWake").toBool()) {
    intent = personalIntent(true);
    // Wi-Fi can disappear before the sleep notification. Preserve only
    // a verified device still in backoff, never a sent request or renewal.
    if (!intent && recovery && recovery->retryTransport() && !recovery->userRenewal &&
        !recovery->attempted && !recovery->issuing && !peer && !connected() &&
        !loadingKey && !loginAttempt && sameGrant(*recovery)) {
      intent = recovery;
      intent->afterSleep = true;
      intent->waitingForPath = false;
      intent->waitingForDevice = false;
      intent->beforeWait = 0;
    }
  }
  // End even temporary and unremembered sessions. Use the normal goodbye
  // so the host releases its speaker lease and restores the layout.
  if (connected() || peer || recovery || opening())
    endSession();
  sleepIntent = std::move(intent);
}
void Viewer::workspaceDidWake() {
  if (!sleeping)
    return;
  sleeping = false;
  auto intent = std::exchange(sleepIntent, std::nullopt);
  if (!intent || peer || recovery || connected() || loadingKey)
    return;
  // Start the deadline here, not when the computer went to sleep.
  intent->delay = QDeadlineTimer(1500);
  intent->deadline = QDeadlineTimer(20000);
  if (!sameGrant(*intent))
    return;
  startConnection();
  recovery = std::move(intent);
  listenForReturn();
  recordStage("reconnect");
  note = "正在等待网络恢复";
  emit changed();
}
bool Viewer::canRestoreLobby(const Reconnect &r) const {
  if (!r.retryTransport() || r.domain.isEmpty() || service ||
      !accountDomain.isEmpty() || !hasLogin() || !savedServer.valid())
    return false;
  const auto domain = QCryptographicHash::hash(
      (savedServer.pin + ":" + savedServer.login).toUtf8(), QCryptographicHash::Sha256);
  return r.domain == QString::fromLatin1(domain.toHex());
}
// The automatic route is only for two previously verified personal grants.
// Connection timestamps, labels and last-used views may change independently.
std::optional<Viewer::LinkedPair> Viewer::verifiedPair(const QString &lan, const QString &binding) const {
  if (lan.size() != 32 || lan.contains('/') || !zeph::deviceId(binding.toStdString()) ||
      !prefs.value("lanKey").toBool() || !prefs.value("rememberDevices").toBool())
    return {};
  const auto local = settings.value("devices/" + lan).toMap();
  const auto remote = settings.value("serviceReceipts/" + binding).toMap();
  const auto now = zeph::utcSeconds();
  const auto pub = local.value("publicKey").toString();
  if (!activeTrust(local, now) || !activeTrust(remote, now) ||
      !local.value("personal").toBool() || !remote.value("personal").toBool() ||
      local.value("key") != lan || local.value("keyHint").toString().isEmpty() ||
      local.value("trustScope").toUInt() != remote.value("trustScope").toUInt() ||
      remote.value("profile").toString().isEmpty() || remote.value("keyHint").toString().isEmpty() ||
      !zeph::deviceId(remote.value("publicKey").toString().toStdString()) ||
      !zeph::card::matches(pub.toStdString(), binding.toStdString(),
                           remote.value("routeProof").toString().toStdString())) return {};
  const auto stamp = [](const QVariantMap &row) {
    QVariantMap result;
    for (const auto *field : {"publicKey", "profile", "keyHint", "trustSince", "trustDays",
                               "trustScope", "routeProof"})
      result.insert(field, row.value(field));
    return result;
  };
  return LinkedPair{lan, binding, stamp(local), stamp(remote)};
}

void Viewer::listenForReturn() {
  if (!recovery || !recovery->linked || recovery->domain.isEmpty() ||
      recovery->routed || !recovery->retryTransport() || recovery->userRenewal) return;
  // Listen during the existing wake/reconnect backoff. Never delay a
  // healthy account path to wait for a beacon or use a pre-sleep address.
  recovery->presenceBefore = presence.value(recovery->linked->lan).stamp;
  if (!discovery) openDiscovery(false);
}
bool Viewer::preferNearby(Reconnect &r, qint64 stamp) const {
  if (!r.linked || !r.retryTransport() || r.routed || r.viaLan || r.retries ||
      r.attempted || r.issuing || r.userRenewal || r.domain.isEmpty() ||
      stamp <= r.presenceBefore || accountExtended || !accountInfo.value("personalDevices").toBool() ||
      r.binding != r.linked->binding || r.domain != accountDomain ||
      r.record != "serviceReceipts/" + r.binding || r.key != r.linked->remoteGrant.value("publicKey") ||
      r.hint != keyHint || !sameGrant(r) || r.linked != verifiedPair(r.linked->lan, r.binding))
    return false;
  // The host can be back on this LAN before its signalling connection is
  // online again. Require the current authenticated roster and a new signed
  // beacon. Paused, revoked, self and replaced devices never qualify.
  if (accountInfo.value("state") != "online" || accountInfo.value("submitting").toBool())
    return false;
  bool listed = false;
  const auto devices = accountInfo.value("devices").toList();
  for (const auto &value : devices) {
    const auto row = value.toMap();
    if (row.value("binding") != r.binding) continue;
    const auto device = row.value("device").toString(), key = row.value("public_key").toString();
    if (listed || row.value("state") != "active" || row.value("paused").toBool() ||
        device == accountInfo.value("device") || key == accountInfo.value("key") ||
        !zeph::fields::token(device, 18) || !zeph::fields::token(key, 32) || accountKey(key) != r.key)
      return false;
    listed = true;
  }
  if (!listed) return false;
  const auto &saved = r.linked->localGrant;
  r.domain.clear();
  r.binding.clear();
  r.record = "devices/" + r.linked->lan;
  r.key = saved.value("publicKey").toString();
  r.hint = saved.value("keyHint").toString();
  r.since = saved.value("trustSince").toLongLong();
  r.days = saved.value("trustDays").toInt();
  r.alias.clear();
  r.viaLan = true;
  r.interrupted.forgetJobs();
  return true;
}
bool Viewer::resumeByAccount(Reconnect &r) {
  if (!r.linked || !lobby || !r.domain.isEmpty() || r.routed || r.userRenewal ||
      !r.retryTransport() || r.record != "devices/" + r.linked->lan ||
      r.linked->localGrant.value("publicKey") != r.key ||
      r.linked->remoteGrant.value("profile") != lobby.domain ||
      r.linked->remoteGrant.value("keyHint") != lobby.hint ||
      r.linked != verifiedPair(r.linked->lan, r.linked->binding)) return false;
  const auto &saved = r.linked->remoteGrant;
  r.domain = saved.value("profile").toString();
  r.key = saved.value("publicKey").toString();
  r.binding = r.linked->binding;
  r.record = "serviceReceipts/" + r.binding;
  r.hint = saved.value("keyHint").toString();
  r.since = saved.value("trustSince").toLongLong();
  r.days = saved.value("trustDays").toInt();
  r.alias.clear();
  r.routed = true;
  r.viaLan = false;
  r.interrupted.forgetJobs();
  r.delay = QDeadlineTimer(180);
  restoreLobby();
  return true;
}

bool Viewer::retryUnanswered() {
  // Only retry an unanswered transport. Never repeat an approval, a
  // credential failure, or a declined connection.
  if (!recovery || !recovery->retryTransport() || !peerKey.isEmpty() || connected() ||
      recovery->retries >= 3 || recovery->deadline.remainingTime() < 1700 ||
      !sameGrant(*recovery))
    return false;
  auto r = *recovery;
  r.attempted = r.issuing = false;
  r.delay = QDeadlineTimer(1000 << r.retries++);
  // An unanswered media request doesn't invalidate a healthy login. Only
  // rebuild a failed actor when a matching protected login is available.
  const bool keepLobby = !r.domain.isEmpty() && service &&
      ((!loginAttempt && service->error().empty()) || !hasLogin());
  const auto origin = requestClock;
  closeSession(keepLobby);
  const bool routed = resumeByAccount(r);
  if (!sameGrant(r))
    return false;
  startConnection();
  inheritRequest(origin);
  recovery = std::move(r);
  recordStage("reconnect");
  if (recovery->routed) recordStage("autoRoute");
  note = routed ? "局域网无响应，正在通过账号重新核验设备" : "正在等待网络恢复";
  emit changed();
  return true;
}
bool Viewer::sameGrant(const Reconnect &attempt, bool explicitRequest) const {
  if (attempt.viaLan &&
      (!attempt.linked || !attempt.domain.isEmpty() || attempt.record != "devices/" + attempt.linked->lan ||
       attempt.linked != verifiedPair(attempt.linked->lan, attempt.linked->binding)))
    return false;
  if (attempt.routed &&
      (!attempt.linked || attempt.linked->binding != attempt.binding ||
       attempt.linked != verifiedPair(attempt.linked->lan, attempt.binding)))
    return false;
  if ((attempt.afterSleep || (attempt.retryTransport() && !explicitRequest)) &&
      (!attempt.personal || attempt.afterDesktop ||
       !zeph::canRetryLink(attempt.scope, attempt.rights, attempt.watch, true) ||
       (attempt.view != "standard" && attempt.view != "desktop" &&
        (attempt.view != "hd" || attempt.watch || attempt.hdTarget.isEmpty() ||
         !zeph::granted(attempt.rights, zeph::Layout)))))
    return false;
  if (attempt.afterDesktop &&
      (!attempt.personal || attempt.watch ||
       (attempt.view != "standard" && attempt.view != "desktop") ||
       !zeph::canWaitForDesktop(attempt.rights, attempt.scope, attempt.view == "standard",
                                 zeph::reconnectControl, true)))
    return false;
  if (attempt.deadline.hasExpired() || (attempt.afterSleep && !prefs.value("recoverWake").toBool()) ||
      (!explicitRequest && !attempt.userRenewal && !attempt.afterDesktop && !attempt.afterSleep &&
       !prefs.value(attempt.personal ? "recoverPersonal" : "recoverLink").toBool()) ||
      !prefs.value("rememberDevices").toBool() || attempt.key.isEmpty() ||
      attempt.hint.isEmpty() ||
      (attempt.domain != accountDomain && !canRestoreLobby(attempt)) ||
      (attempt.domain.isEmpty() && !prefs.value("lanKey").toBool()))
    return false;
  const auto receipt = settings.value(attempt.record).toMap();
  return activeTrust(receipt, zeph::utcSeconds()) &&
         receipt.value("publicKey") == attempt.key &&
         receipt.value("keyHint") == attempt.hint &&
         receipt.value("profile").toString() == attempt.domain &&
         receipt.value("personal").toBool() == attempt.personal &&
         receipt.value("trustScope").toUInt() == attempt.scope &&
         receipt.value("trustSince").toLongLong() == attempt.since &&
         receipt.value("trustDays").toInt() == attempt.days;
}

bool Viewer::beginReconnect(const QString &failure, uint64_t controlPoll) {
  // A stopped or expired share, account failure, lost consent, secure
  // desktop or closed data channel is not an invitation to control again.
  const bool lostService = personalPair && service &&
                           (failure == "network" || failure == "service-unavailable");
  const bool silent = controlPoll && failure.isEmpty() && connected() &&
                      personalPair && viewerPulse.silent(controlPoll) && !lockReturn;
  if ((!silent && !lostService && failure != "ICE disconnected") || !peer || !trusted() ||
      !confirmedPair || (!quickPair && !personalPair) || newApproval || legacyScope ||
      !persistentKey || oneTimePair || agentLink || desktopPause || onSecureDesktop ||
      (hostPaused && !linkPause) || manualPause || viewerHold || hiddenView ||
      fileView || isPreview || recovery || !retryCooldown.hasExpired() || automationPaused ||
      !zeph::canRetryLink(trustScope, rights, watchOnly, personalPair) ||
      (selfHosted() && (!service || service->temporary())))
    return false;
  if (personalPair) {
    // In fusion a system prompt can have its own window while the
    // original desktop stream and its heartbeats are temporarily paused.
    for (const auto &row : std::as_const(sources))
      if (row["secureDialog"].toBool() && row["epoch"].toInteger() == qint64(epoch))
        return false;
    auto attempt = personalIntent(false);
    if (!attempt)
      return false;
    attempt->delay = QDeadlineTimer(900);
    if (!queueReconnect(std::move(*attempt)))
      return false;
    if (silent) {
      note = "控制响应中断，正在重新核验设备";
      emit changed();
    }
    return true;
  }
  if (!movedDisplay.isEmpty() || requestedView == "hd")
    return false;
  Reconnect attempt{trustRecord(), peerKey, keyHint, pairAlias, accountDomain,
                    expectedBinding, isFusion ? "standard" : "desktop",
                    trustScope, rights, trustSince, trustDays, watchOnly, personalPair};
  return queueReconnect(std::move(attempt));
}

bool Viewer::queueReconnect(Reconnect attempt) {
  if (!sameGrant(attempt))
    return false;
  const bool fromLock = lockReturn.has_value();
  if (fromLock) {
    if (!attempt.afterDesktop || !canRetryAfterLock())
      return false;
    // The lock already closed the peer and returned us to the account lobby.
    lockReturn.reset();
  } else {
    closeSession(!attempt.domain.isEmpty());
  }
  if (!attempt.domain.isEmpty() && (!service || accountDomain != attempt.domain))
    return false;
  // Limit repeated outages without blocking a second Wi-Fi change for 90 s.
  retryCooldown = QDeadlineTimer(attempt.retryTransport() ? 8000 : 90000);
  startConnection();
  recovery = std::move(attempt);
  listenForReturn();
  recordStage("reconnect");
  note = fromLock ? "正在重新核验原设备"
       : recovery->userRenewal ? "正在重新核验设备与数据权限"
       : recovery->afterDesktop ? "桌面已恢复，正在重新核验设备"
                                : "网络连接中断，正在重新核验设备";
  emit showWorkspace(0);
  emit changed();
  return true;
}

void Viewer::reconnectTick() {
  const auto stop = [this](QString reason = {}) {
    cancelOpening();
    note = reason.isEmpty() ? QStringLiteral("未能恢复原授权，请在设备页重新连接") : reason;
    emit changed();
  };
  if (recovery->deadline.hasExpired()) {
    if (!recovery->retryTransport() || recovery->userRenewal) return stop();
    if (recovery->waitingForPath) return stop("网络尚未恢复，联网后请重新连接");
    if (recovery->waitingForDevice) return stop("等待设备上线超时，请检查 Windows 的接入状态");
    return stop("自动重连超时，请在设备页重新连接");
  }
  if (recovery->attempted) {
    if (recovery->retryTransport() && recovery->domain.isEmpty() && peer &&
        recovery->unanswered.hasExpired() && peerKey.isEmpty() &&
        peer->startup().remote < 0 && !retryUnanswered())
      return stop("局域网设备未响应，请检查网络或设备状态");
    return;
  }
  if (!recovery->delay.hasExpired())
    return;
  if (!sameGrant(*recovery))
    return stop();
  if (recovery->retryTransport()) {
    if (loadingKey || loginAttempt)
      return;
    // Avoid using up a finite retry budget before DHCP. A LAN-only
    // interface can still work even when macOS reports no default path.
    const auto path = recovery->nextPath(networkAvailable, !localAddresses().isEmpty(), bool(lobby));
    recovery->waitForPath(path == Reconnect::Path::Wait);
    recovery->waitingForDevice = false;
    if (path == Reconnect::Path::Wait) {
      recovery->delay = QDeadlineTimer(750);
      return;
    }
    if (path == Reconnect::Path::Account) {
      if (!retryUnanswered() || !recovery || !recovery->routed) return stop();
      return;
    }
    if (!service && !recovery->domain.isEmpty()) {
      if (!canRestoreLobby(*recovery))
        return stop();
      recovery->issuing = true;
      const bool ok = resumeLogin();
      if (!recovery)
        return;
      recovery->issuing = false;
      if (!ok)
        return stop();
      return;
    }
  }
  auto attempt = *recovery;
  QVariantMap request;
  if (!attempt.domain.isEmpty()) {
    // An account lobby must first publish a fresh device list. Never follow
    // a display name, an online flag cached before the fault, or a new key.
    if (!idleLobby())
      return;
    if (attempt.linked && !attempt.routed) {
      const auto lan = attempt.linked->lan;
      if (!lanAddress(liveEndpoint(lan)).isEmpty() &&
          preferNearby(attempt, presence.value(lan).stamp)) {
        *recovery = attempt;
        if (!scanning) closeDiscovery();
      }
    }
  }
  if (!attempt.domain.isEmpty()) {
    const auto devices = accountInfo.value("devices").toList();
    for (const auto &value : devices) {
      const auto row = value.toMap();
      if (row.value("binding") != attempt.binding ||
          accountKey(row.value("public_key").toString()) != attempt.key)
        continue;
      if (row.value("state") != "active" || row.value("paused").toBool())
        return stop();
      if (!row.value("online").toBool()) {
        recovery->waitingForDevice = true;
        recovery->delay = QDeadlineTimer(180);
        return;
      }
      request = {{"op", "connect"}, {"host", row.value("device")},
                 {"key", row.value("public_key")}, {"watch", attempt.watch},
                 {"view", attempt.view}};
      break;
    }
    if (request.isEmpty() || !currentAccountTarget(request))
      return stop();
    if (attempt.linked && !attempt.routed && !scanning) closeDiscovery();
  }
  recovery->attempted = recovery->issuing = true;
  if (recovery->retryTransport())
    recovery->unanswered = QDeadlineTimer(4700);
  if (request.isEmpty())
    connectDevice(attempt.record.section('/', 1), attempt.watch, attempt.view, false);
  else
    accountCommand(request);
  if (!recovery)
    return;
  recovery->issuing = false;
  if (recovery->retryTransport() && recovery->domain.isEmpty() &&
      expectedKey.isEmpty() && retryUnanswered())
    return;
  if (expectedKey != attempt.key || expectedBinding != attempt.binding ||
      newApproval || watchOnly != attempt.watch || requestedView != attempt.view)
    return stop();
  if (attempt.viaLan) recordStage("nearbyReturn");
  recordStage("reconnect");
}
