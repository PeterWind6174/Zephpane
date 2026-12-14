#include "quick-account.h"
#include "../../ui/ServiceFields.h"
#include "service.h"
#include "trust-store.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>

QuickAccount::QuickAccount(Workspace &w) : home(w) {
  poll.setInterval(45);
  connect(&poll, &QTimer::timeout, this, &QuickAccount::tick);
}
bool QuickAccount::begin() {
  if (editing || home.account)
    return false;
  editing = true;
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
  client.reset();
  checking = false;
  shown.clear();
  pendingDevice.clear();
  request.clear();
  submitted.clear();
  error = problem;
  renew();
}
void QuickAccount::cancel() {
  if (!editing)
    return;
  editing = false;
  clear({});
}
void QuickAccount::signIn(QString origin, QString pin, QString login,
                          QString password, QString mode, QString node) {
  if (!editing || client) {
    password.fill(QChar{});
    return;
  }
  origin = origin.trimmed();
  pin = pin.trimmed();
  login = login.trimmed();
  node = mode == "direct" ? QString{} : node.trimmed();
  if (!zeph::fields::login(origin, pin, login, password, mode, node)) {
    password.fill(QChar{});
    clear("fields");
    return;
  }
  try {
    auto secret = password.toStdWString();
    password.fill(QChar{});
    client = signInHost(home, origin.toStdWString(), pin.toStdWString(),
                        login.toStdWString(), secret, mode.toStdWString(),
                        node.toStdWString());
    error.clear();
    shown = {{"state", "signing"}};
    poll.start();
    renew();
  } catch (...) {
    clear("failed");
  }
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
  const auto saved = trust.allows(binding, zeph::utcSeconds());
  // Every requested bit must have been saved explicitly. This also covers
  // newly added permissions and server-side narrowing of a larger request.
  return (requested & ~saved) == 0 ? mask : 0;
}

void QuickAccount::update(const QJsonObject &event) {
  using zeph::fields::token;
  const auto state = event["state"].toString();
  if (state == "action-error") {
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
  QString nextRequest, pending;
  if (state != "offline") {
    const auto key = event["key"].toString();
    const auto device = event["device"].toString();
    if (!token(key, 32) || !token(device, 18)) {
      clear("failed");
      return;
    }
    view["key"] = key;
    view["device"] = device;
    if (state == "online") {
      const auto code = event["assist"].toObject()["code"].toString();
      if (token(code, 12))
        view["code"] = code;
      for (const auto &row : event["devices"].toArray()) {
        auto item = row.toObject();
        const auto id = item["device"].toString();
        const auto identity = item["public_key"].toString();
        if (item["state"] == "pending" && id != device && identity != key &&
            token(id, 18) && token(identity, 32)) {
          pending = id;
          view["pendingKey"] = identity;
          break;
        }
      }
    } else if (state == "request") {
      const auto incoming = event["incoming"].toObject();
      const auto identity = incoming["public_key"].toString();
      const auto sid = incoming["id"].toString();
      if (token(sid, 18) && token(identity, 32) && identity != key &&
          incoming["temporary"].isBool()) {
        nextRequest = sid;
        view["incomingKey"] = identity;
        view["temporary"] = incoming["temporary"].toBool();
      }
    }
  }
  // An unrelated node becoming available must not re-enable an approval
  // or change the identity on a pressed confirmation button.
  if (nextRequest == request && pendingDevice == pending &&
      (shown == view || (waiting() && !request.isEmpty() &&
                         shown.value("trusted").toBool())))
    return;
  // The broker validates the requesting device's signed command before
  // publishing incoming. Never authorize from an account list, display
  // name or server-provided trust flag. Consent is checked again against
  // the authenticated media peer and the current local grant in Host.
  if (!nextRequest.isEmpty() && client) {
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
  if ((action == "accept" || action == "reject") && !request.isEmpty())
    return {{"op", action}, {"session", request}};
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
  const auto next = command(action, ticket);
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
      if (reason == "pin" || reason == "invalid-proof")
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
      home.account = std::move(client);
      cancel();
      Q_EMIT verified();
    }
  } catch (...) {
    clear("failed");
  }
}
