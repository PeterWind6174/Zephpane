#include "quick-account.h"
#include "../../ui/ServiceFields.h"
#include "service.h"
#include "trust-store.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <QScopeGuard>
#include <algorithm>

QuickAccount::QuickAccount(Workspace &w) : home(w) {
  zeph::ServiceLogin cached;
  if (load(cached)) {
    saved = cached.profile;
    loginUntil = cached.until;
  }
  reconnectTimer.setSingleShot(true);
  connect(&reconnectTimer, &QTimer::timeout, this, [this] {
    if (editing && !client && !home.account && liveSaved)
      resumeLogin();
  });
  poll.setInterval(45);
  connect(&poll, &QTimer::timeout, this, &QuickAccount::tick);
}
bool QuickAccount::begin() {
  if (editing || home.account)
    return false;
  editing = true;
  failures = 0;
  liveSaved = false;
  clear({});
  return true;
}
bool QuickAccount::resume(std::shared_ptr<zeph::ServiceClient> login) {
  if (!login || editing || home.account)
    return false;
  try {
    if (!login->returnToLobby())
      return false;
    client = std::move(login);
    editing = true;
    shown = {{"state", "signing"}};
    poll.start();
    renew();
    return true;
  } catch (...) {
    cancel();
    return false;
  }
}
void QuickAccount::renew() {
  revision =
      editing ? QUuid::createUuid().toString(QUuid::WithoutBraces) : QString{};
  Q_EMIT changed();
}
void QuickAccount::clear(const QString &problem) {
  poll.stop();
  reconnectTimer.stop();
  attempt.reset();
  restoring = false;
  client.reset();
  checking = false;
  shown.clear();
  roster.clear();
  pendingDevice.clear();
  request.clear();
  submitted.clear();
  offeredHd.reset();
  approvedHd.reset();
  error = problem;
  renew();
}
void QuickAccount::cancel() {
  if (!editing)
    return;
  editing = false;
  clear({});
}
bool QuickAccount::load(zeph::ServiceLogin &login) const {
  if (home.state.empty())
    return false;
  try {
    auto bytes = readPrivate(home.state / L"account-login.dat");
    auto wipe = qScopeGuard([&] { SecureZeroMemory(bytes.data(), bytes.size()); });
    return login.unpack(QByteArray::fromRawData(bytes.data(), qsizetype(bytes.size())));
  } catch (...) {
    return false;
  }
}
bool QuickAccount::store(const zeph::ServiceLogin &login) {
  if (home.state.empty())
    return false;
  auto record = login.pack();
  auto wipe = qScopeGuard([&] { record.fill(0); });
  const std::string_view raw(record.constData(), size_t(record.size()));
  if (record.isEmpty() || !writePrivate(home.state / L"account-login.dat", raw))
    return false;
  mirrorMachineState(L"account-login.dat", raw);
  saved = login.profile;
  loginUntil = login.until;
  return true;
}

bool QuickAccount::removeLogin(bool eraseProfile) {
  // Replace the protected record atomically. Keep the address and pin only
  // for sign-out. Never delete device identities or unattended permissions.
  zeph::ServiceLogin clean;
  clean.profile = saved;
  clean.profile.extended = clean.profile.automatic = false;
  bool ok = true;
  if (!eraseProfile && saved.valid())
    ok = store(clean);
  else if (!home.state.empty()) {
    ok = writePrivate(home.state / L"account-login.dat", "signed-out");
    if (ok)
      mirrorMachineState(L"account-login.dat", "signed-out");
  }
  if (eraseProfile)
    saved = {};
  loginUntil = 0;
  liveSaved = false;
  return ok;
}

void QuickAccount::forgetServer() {
  if (client || home.account || !editing || reconnectTimer.isActive())
    return;
  error = removeLogin(true) ? QString{} : QStringLiteral("storage");
  renew();
}

void QuickAccount::signOut() {
  if (!editing)
    return;
  {
    std::lock_guard guard(home.trustMutex);
    home.agentInvite = {};
  }
  if (client)
    client->forgetLogin();
  const bool cleared = !hasLogin() || removeLogin(false);
  editing = !cleared;
  liveSaved = false;
  clear(cleared ? QString{} : QStringLiteral("storage"));
}

bool QuickAccount::loginOption(QString key, bool enabled) {
  if (!hasLogin() || home.account || (editing && !liveSaved))
    return false;
  zeph::ServiceLogin login;
  if (!load(login) || !login.saved() || login.profile != saved)
    return false;
  if (key == "automatic")
    login.profile.automatic = enabled;
  else if (key == "retry")
    login.profile.retry = enabled;
  else
    return false;
  if (!store(login)) {
    error = "storage";
    renew();
    return false;
  }
  if (key == "retry" && !enabled && reconnectTimer.isActive()) {
    clear("network");
    return true;
  }
  renew();
  return true;
}

void QuickAccount::suspend() {
  if (!automatic())
    return;
  // Can also be called while a media worker owns the account. Stopping
  // access explicitly must survive a subsequent application restart.
  zeph::ServiceLogin login;
  if (load(login) && login.saved() && login.profile == saved) {
    login.profile.automatic = false;
    if (store(login)) {
      renew();
      return;
    }
  }
  if (!removeLogin(false))
    error = "storage";
  renew();
}

bool QuickAccount::startSaved(bool startup) {
  if (editing || home.account || !hasLogin() || (startup && !automatic()))
    return false;
  if (!begin())
    return false;
  resumeLogin();
  return true;
}
bool QuickAccount::resumeLogin() {
  if (!editing || client || home.account || !hasLogin())
    return false;
  reconnectTimer.stop();
  attempt = std::make_unique<zeph::ServiceLogin>();
  if (!load(*attempt) || !attempt->saved() || attempt->profile != saved ||
      attempt->until != loginUntil) {
    clear("storage");
    return false;
  }
  restoring = liveSaved = true;
  QString empty;
  return authenticate(empty);
}

bool QuickAccount::recover() {
  if (!liveSaved || !reconnect() || home.account)
    return false;
  // Only reopen the authenticated lobby. No address, pending decision,
  // session ID, temporary code or input is ever retried.
  poll.stop();
  client.reset();
  attempt.reset();
  pendingDevice.clear();
  request.clear();
  submitted.clear();
  error.clear();
  checking = restoring = false;
  editing = true;
  const auto delay = std::min(60, 1 << std::min(failures, 6));
  ++failures;
  shown = {{"state", "offline"}, {"retrySeconds", delay}};
  reconnectTimer.start(delay * 1000);
  renew();
  return true;
}

void QuickAccount::signIn(QString origin, QString pin, QString login,
                          QString password, QString mode, QString node,
                          QVariantMap options) {
  if (!editing || client || reconnectTimer.isActive() || home.account) {
    password.fill(QChar{});
    return;
  }
  origin = origin.trimmed();
  pin = pin.trimmed();
  login = login.trimmed().toLower();
  node = mode == "direct" ? QString{} : node.trimmed();
  if (!zeph::fields::login(origin, pin, login, password, mode, node)) {
    password.fill(QChar{});
    clear("fields");
    return;
  }
  liveSaved = restoring = false;
  failures = 0;
  attempt = std::make_unique<zeph::ServiceLogin>();
  const bool keep = options.value("remember").toBool();
  attempt->saveProfile = keep || options.value("saveProfile", true).toBool();
  attempt->profile = {origin, pin, login, mode, node, false,
                      options.value("retry", true).toBool(),
                      keep && options.value("automatic").toBool()};
  if (keep) {
    try {
      attempt->generate();
    } catch (...) {
      password.fill(QChar{});
      clear("storage");
      return;
    }
  }
  authenticate(password);
}

bool QuickAccount::authenticate(QString &password) {
  auto erase = qScopeGuard([&] { password.fill(QChar{}); });
  try {
    auto secret = password.toStdWString();
    auto receipt = QString::fromLatin1(attempt->receipt).toStdWString();
    auto wipe = qScopeGuard([&] {
      SecureZeroMemory(secret.data(), secret.size() * sizeof(wchar_t));
      SecureZeroMemory(receipt.data(), receipt.size() * sizeof(wchar_t));
    });
    const auto &profile = attempt->profile;
    client = signInHost(home, profile.origin.toStdWString(), profile.pin.toStdWString(),
                        profile.login.toStdWString(), secret, profile.mode.toStdWString(),
                        profile.node.toStdWString(), receipt, attempt->device.toStdWString());
    error.clear();
    shown = {{"state", "signing"}};
    poll.start();
    renew();
    return true;
  } catch (...) {
    clear(restoring ? "storage" : "failed");
    return false;
  }
}

bool QuickAccount::confirmed(const QJsonObject &status) {
  if (!attempt)
    return true;
  if (!attempt->verified(status))
    return false;
  if (!restoring) {
    if (attempt->saveProfile) {
      if (!store(*attempt))
        return false;
    } else if (saved.valid() && !removeLogin(true)) {
      return false;
    }
  }
  liveSaved = attempt->saved();
  attempt.reset();
  restoring = false;
  failures = 0;
  return true;
}

uint32_t QuickAccount::trustedLimit(const QJsonObject &incoming) const {
  if (!home.unified || home.folder || !incoming["temporary"].isBool() ||
      incoming["temporary"].toBool())
    return 0;
  const auto binding = incoming["binding"].toString().toStdString();
  const auto requested = uint32_t(incoming["requested"].toInt(-1));
  const auto mask = uint32_t(incoming["mask"].toInt(-1));
  if (!zeph::deviceId(binding) || !(mask & zeph::viewingRights) ||
      (mask & ~requested) || zeph::sanitize(mask) != mask)
    return 0;
  std::lock_guard guard(home.trustMutex);
  const auto trust = loadTrust(home.state, TrustDomain::Account);
  if (incoming["personal"].toBool())
    return trust.personalLimit(binding, zeph::utcSeconds(), requested, mask);
  // This only opens the signed signaling path. The media peer must still
  // produce the one-use nonce over its new authenticated control channel.
  if (requested & zeph::AgentConnect) {
    const auto it = trust.entries.find(binding);
    return it != trust.entries.end() && requested == mask &&
                   home.agentInvite.matches(true, binding, it->second, mask,
                                            GetTickCount64(), zeph::utcSeconds())
               ? mask : 0u;
  }
  const auto saved = trust.allows(binding, zeph::utcSeconds());
  // Every requested bit must have been saved explicitly. This also covers
  // newly added permissions and server-side narrowing of a larger request.
  return (requested & ~saved) == 0 ? mask : 0;
}

std::optional<Workspace::HdUpgrade> QuickAccount::hdOffer(const QJsonObject &incoming) const {
  if (!home.unified || home.folder || incoming["temporary"] != false ||
      incoming["personal"] != true || incoming["requested"] != incoming["mask"])
    return {};
  const auto binding = incoming["binding"].toString().toStdString();
  const auto requested = uint32_t(incoming["requested"].toInt());
  std::lock_guard guard(home.trustMutex);
  const auto trust = loadTrust(home.state, TrustDomain::Account);
  const auto now = zeph::utcSeconds();
  if (!requested || !trust.allows(binding, now))
    return {};
  const auto &prior = trust.entries.at(binding);
  if (requested != prior.hdUpgradeScope(now))
    return {};
  return Workspace::HdUpgrade{binding, prior};
}

void QuickAccount::update(const QJsonObject &event) {
  using zeph::fields::token;
  const auto state = event["state"].toString();
  if (state == "action-error") {
    approvedHd.reset();
    error = "denied";
    submitted.clear();
    checking = false;
    renew();
    return;
  }
  if (state != "online" && state != "pending" && state != "offline" &&
      state != "request" && state != "bound") {
    clear("failed");
    return;
  }
  QVariantMap view{{"state", state}};
  std::optional<Workspace::HdUpgrade> upgrade;
  std::set<std::string> members;
  QString nextRequest, pending;
  if (state != "offline") {
    const auto key = event["key"].toString();
    const auto device = event["device"].toString();
    if (!token(key, 32) || !token(device, 18)) {
      clear("failed");
      return;
    }
    if (state != "pending" && !confirmed(event)) {
      if (client)
        client->forgetLogin();
      clear("storage");
      return;
    }
    if (liveSaved) {
      view["loginUntil"] = loginUntil;
      view["persistentLogin"] = event["persistentLogin"].toBool();
    }
    view["personalDevices"] = event["personalDevices"].toBool();
    view["key"] = key;
    view["device"] = device;
    if (state == "online") {
      view["relayState"] = event["relayState"].toString();
      const auto assist = event["assist"].toObject();
      const auto code = assist["code"].toString();
      if (token(code, 12)) {
        view["code"] = code;
        view["assistUntil"] = assist["until"].toInteger();
      }
      QVariantList devices;
      for (const auto &row : event["devices"].toArray()) {
        auto item = row.toObject();
        const auto id = item["device"].toString();
        const auto identity = item["public_key"].toString();
        if (id == device || identity == key || !token(id, 18) || !token(identity, 32))
          continue;
        if (item["state"] != "pending" && item["state"] != "active")
          continue;
        devices.append(QVariantMap{{"device", id}, {"public_key", identity},
            {"name", item["name"].toString().simplified().left(96)},
            {"state", item["state"].toString()}, {"paused", item["paused"].toBool()},
            {"online", item["online"].toBool()}});
        if (item["state"] == "pending" && pending.isEmpty()) {
          pending = id;
          view["pendingKey"] = identity;
        } else if (item["state"] == "active" && !item["paused"].toBool()) {
          // The broker derives this value for the current account and both
          // identities. The remote Mac does not have to be online yet.
          const auto binding = item["binding"].toString().toStdString();
          if (zeph::deviceId(binding))
            members.insert(binding);
        }
      }
      view["devices"] = devices;
    } else if (state == "request") {
      const auto incoming = event["incoming"].toObject();
      const auto identity = incoming["public_key"].toString();
      const auto sid = incoming["id"].toString();
      if (token(sid, 18) && token(identity, 32) && identity != key &&
          incoming["temporary"].isBool()) {
        nextRequest = sid;
        view["incomingKey"] = identity;
        view["temporary"] = incoming["temporary"].toBool();
        if (event["personalDevices"].toBool() && (upgrade = hdOffer(incoming)))
          view["hdUpgrade"] = true;
        // Mark a viewer's explicit one-time viewing request, never a
        // control request narrowed only by the server. Keep its exact
        // ceiling on the approval ticket if the visible request changes.
        const auto requested = uint32_t(incoming["requested"].toInt(-1));
        const auto mask = uint32_t(incoming["mask"].toInt(-1));
        if (incoming["temporary"].toBool() && mask && !(mask & ~requested) &&
            !(requested & ~zeph::viewingRights)) {
          view["watchOnly"] = true;
          view["watchLimit"] = mask;
        }
      }
    }
  }
  if (roster != members) {
    roster = std::move(members);
    // Do not discard a review or rotate its ticket for a display-only change.
    Q_EMIT rosterChanged();
  }
  // A display-only roster refresh must not invalidate an unrelated decision.
  // The selected ID, key and state are checked against the new list on submit.
  if (state == "online" && pendingDevice == pending && shown != view &&
      submitted != "approve" && submitted != "revoke") {
    auto updated = shown;
    updated["devices"] = view.value("devices");
    if (updated == view) {
      shown = std::move(updated);
      Q_EMIT changed();
      return;
    }
  }
  // An unrelated node becoming available must not re-enable an approval
  // or change the identity on a pressed confirmation button.
  if (nextRequest == request && pendingDevice == pending &&
      (!upgrade || (offeredHd && offeredHd->prior == upgrade->prior &&
                    offeredHd->binding == upgrade->binding)) &&
      (shown == view || (waiting() && !request.isEmpty() &&
                         shown.value("trusted").toBool())))
    return;
  // The broker validates the requesting device's signed command before
  // publishing incoming. Never authorize from an account list, display
  // name or server-provided trust flag. Consent is checked again against
  // the authenticated media peer and the current local grant in Host.
  if (!nextRequest.isEmpty() && client) {
    if (!canAccept || !canAccept()) {
      const QJsonObject reject{{"op", "reject"}, {"session", nextRequest}};
      if (!client->command(QJsonDocument(reject).toJson(QJsonDocument::Compact).toStdString())) {
        clear("failed");
        return;
      }
      // Do not show an actionable approval after the master switch is off.
      shown = {{"state", "online"}};
      request = nextRequest;
      pendingDevice.clear();
      submitted = "reject";
      checking = false;
      renew();
      return;
    }
    if (const auto mask = trustedLimit(event["incoming"].toObject())) {
      const QJsonObject accept{{"op", "accept"}, {"session", nextRequest},
                               {"limit", qint64(mask)}};
      if (!client->command(QJsonDocument(accept)
                               .toJson(QJsonDocument::Compact).toStdString())) {
        clear("failed");
        return;
      }
      view["trusted"] = true;
    }
  }
  if (state != "bound" && (nextRequest.isEmpty() || nextRequest != request))
    approvedHd.reset();
  offeredHd = std::move(upgrade);
  shown = view;
  pendingDevice = pending;
  request = nextRequest;
  submitted = view.value("trusted").toBool() ? QStringLiteral("accept") : QString{};
  checking = false;
  error.clear();
  renew();
}

QJsonObject QuickAccount::command(const QString &action,
                                  const QString &ticket) const {
  if (!editing || revision != ticket || waiting())
    return {};
  if (action == "approve" && checking && !pendingDevice.isEmpty())
    return {{"op", action},
            {"device", pendingDevice},
            {"key", shown.value("pendingKey").toString()}};
  if (checking)
    return {};
  if ((action == "reject" || action == (offeredHd ? "allowHd" : "accept")) &&
      !request.isEmpty()) {
    QJsonObject answer{{"op", action == "allowHd" ? "accept" : action}, {"session", request}};
    if (action == "allowHd")
      answer["limit"] = int(offeredHd->prior.hdUpgradeScope(zeph::utcSeconds()));
    if (action == "accept" && shown.value("watchOnly").toBool())
      answer["limit"] = shown.value("watchLimit").toInt();
    return answer;
  }
  // The service replaces the previous code in the same operation.
  // A held Generate button still cannot rotate an already displayed code.
  if (action == "refresh_assist" && shown.value("state") == "online" && shown.contains("code"))
    return {{"op", "assist"}};
  if (shown.value("state") == "online" &&
      action == (shown.contains("code") ? "cancel_assist" : "assist"))
    return {{"op", action}};
  return {};
}
bool QuickAccount::decide(const QString &action, const QString &ticket) {
  if (!editing || revision != ticket || waiting())
    return false;
  if ((action == "review" || action == "back") && !pendingDevice.isEmpty()) {
    checking = action == "review";
    renew();
    return true;
  }
  if ((action == "accept" || action == "allowHd" || action == "assist" || action == "refresh_assist") &&
      (!canAccept || !canAccept()))
    return false;
  return submit(action, command(action, ticket));
}
QJsonObject QuickAccount::deviceCommand(const QString &action, const QString &device,
                                        const QString &publicKey, const QString &ticket) const {
  if (!editing || revision != ticket || waiting() || checking ||
      shown.value("state") != "online" || !request.isEmpty() ||
      (action != "approve" && action != "revoke") ||
      device == shown.value("device") || publicKey == shown.value("key"))
    return {};
  const auto devices = shown.value("devices").toList();
  for (const auto &value : devices) {
    const auto row = value.toMap();
    if (row.value("device") == device && row.value("public_key") == publicKey &&
        (row.value("state") == "pending" || (action == "revoke" && row.value("state") == "active")))
      return {{"op", action}, {"device", device}, {"key", publicKey}};
  }
  return {};
}
bool QuickAccount::reviewDevice(const QString &action, const QString &device,
                                const QString &publicKey, const QString &ticket) {
  return submit(action, deviceCommand(action, device, publicKey, ticket));
}
bool QuickAccount::submit(const QString &action, const QJsonObject &next) {
  if (next.isEmpty() || !client)
    return false;
  try {
    if (!client->command(
            QJsonDocument(next).toJson(QJsonDocument::Compact).toStdString())) {
      clear("failed");
      return false;
    }
  } catch (...) {
    clear("failed");
    return false;
  }
  approvedHd = action == "allowHd" ? offeredHd : std::nullopt;
  submitted = action;
  checking = false;
  error.clear();
  renew();
  return true;
}

void QuickAccount::tick() {
  if (!editing || !client)
    return;
  try {
    const auto status = client->poll();
    if (!status.empty()) {
      update(
          QJsonDocument::fromJson(QByteArray::fromStdString(status)).object());
      return;
    }
    const auto reason = client->error();
    if (!reason.empty()) {
      if ((reason == "network" || reason == "service-unavailable" ||
           reason == "limited" || reason == "unauthorized" ||
           reason == "account-closed" || reason == "ended") && recover())
        return;
      if (reason == "login-expired") {
        clear(removeLogin(false) ? "expired" : "storage");
        return;
      }
      if (reason == "remember-unsupported")
        clear("unsupported");
      else if (reason == "pin" || reason == "invalid-proof")
        clear("pin");
      else if (reason == "network")
        clear("network");
      else if (reason == "limited" || reason == "route")
        clear("relay");
      else if (reason == "clock")
        clear("clock");
      else if (reason == "denied" || reason == "unauthorized")
        clear("login");
      else
        clear("failed");
    } else if (client->ready()) {
      if (!canAccept || !canAccept()) {
        if (!recover())
          clear("busy");
        return;
      }
      {
        std::lock_guard guard(home.trustMutex);
        home.hdUpgrade = client->personal() && approvedHd &&
                         approvedHd->binding == client->binding() &&
                         approvedHd->prior.hdUpgradeScope(zeph::utcSeconds()) == client->ceiling()
                             ? approvedHd : std::nullopt;
      }
      verifiedClient = std::move(client);
      cancel();
      Q_EMIT verified();
      verifiedClient.reset();
    }
  } catch (...) {
    clear("failed");
  }
}
