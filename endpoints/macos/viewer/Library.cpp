#include "KeyBindings.h"
#include "Viewer.h"
#include "policy.h"
#include "route-card.h"
#include "trust.h"
#include <QBuffer>
#include <QCryptographicHash>
#include <QDateTime>
#include <QImage>
#include <QJSValue>
#include <QJsonDocument>
#include <algorithm>

QString searchWords(const QString &text);
namespace zk = zeph::keys;
bool Viewer::validateKeys(const QString &key, QVariant &value) const {
  if ((key == "keyBindings" || key == "keyProfile" || key == "hotkey" ||
       key == "hotkeyTarget") &&
      value.metaType() == QMetaType::fromType<QJSValue>())
    value = value.value<QJSValue>().toVariant();
  if (key == "hotkey")
    return value.typeId() == QMetaType::QString &&
           (value == "off" || value == "ctrlOptSpace" ||
            value == "ctrlOptK" || value == "cmdShiftK");
  if (key == "hotkeyTarget")
    return value.typeId() == QMetaType::QString &&
           (value == "palette" || value == "start");
  if (key == "keyProfile")
    return value.typeId() == QMetaType::QString &&
           zk::profile(value.toString().toStdString());
  if (key != "keyBindings")
    return true;
  if (value.typeId() != QMetaType::QVariantMap)
    return false;
  zk::KeyMap check;
  const auto rules = value.toMap();
  for (auto it = rules.cbegin(); it != rules.cend(); ++it)
    if (it.value().typeId() != QMetaType::QString ||
        !check.bind(it.key().toStdString(),
                    it.value().toString().toStdString()))
      return false;
  return true;
}
QString Viewer::keyRuleError(QString from, QString to,
                             QVariantMap existing) const {
  if (!zk::parse(from.toStdString(), true))
    return "mac";
  if (!zk::parse(to.toStdString(), false))
    return "windows";
  if (!existing.contains(from) && existing.size() >= int(zk::KeyMap::capacity))
    return "limit";
  existing.insert(from, to);
  QVariant updated = existing;
  return validateKeys("keyBindings", updated) ? QString() : "duplicate";
}
namespace {
QString digest(const QString &text) {
  return QString::fromLatin1(
      QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256)
          .toHex()
          .left(32));
}
QString iconData(const QString &bgra) {
  if (bgra.size() > 5600)
    return {};
  auto bytes = QByteArray::fromBase64(bgra.toLatin1(),
                                      QByteArray::AbortOnBase64DecodingErrors);
  if (bytes.size() != 4096)
    return {};
  QImage img(reinterpret_cast<const uchar *>(bytes.constData()), 32, 32, 128,
             QImage::Format_ARGB32_Premultiplied);
  QByteArray data;
  QBuffer buffer(&data);
  if (!img.save(&buffer, "PNG"))
    return {};
  return "data:image/png;base64," + QString::fromLatin1(data.toBase64());
}
} // namespace
QString Viewer::deviceKey() const {
  return digest((selfHosted() ? "service:" + accountDomain + ":" : "lan:") +
                (peerKey.isEmpty() ? device : peerKey));
}
QString Viewer::appKey(QString app) const {
  return "apps/" + deviceKey() + "/" + digest(app);
}
QString Viewer::deviceName() const {
  if (!connected())
    return {};
  if (selfHosted()) {
    if (prefs.value("rememberDevices").toBool() &&
        zeph::deviceId(expectedBinding.toStdString())) {
      const auto name = settings.value("serviceCards/" + expectedBinding)
                            .toMap().value("label").toString();
      if (!name.isEmpty())
        return name;
    }
    return QString("Windows · %1").arg(deviceKey().left(4).toUpper());
  }
  return settings.value("devices/" + deviceKey())
      .toMap()
      .value("name", "Windows")
      .toString();
}
QString Viewer::deviceGroup() const {
  return settings.value("devices/" + deviceKey())
      .toMap()
      .value("group")
      .toString();
}
void Viewer::describeReceipt(QVariantMap &row, const QVariantMap &receipt,
                             qint64 now) {
  const zeph::LocalGrant grant{
      receipt.value("trustScope", zeph::standard).toUInt(),
      receipt.value("trustSince").toLongLong(),
      receipt.value("trustDays", zeph::LocalGrant::defaultDays).toInt(),
      receipt.value("personal").toBool() ? uint32_t(zeph::LocalGrant::Personal) : 0u};
  const auto until = grant.validUntil(now);
  row["validUntil"] = qint64(until);
  row["personal"] = until && grant.personal();
  row["agentAllowed"] = until && grant.agentEnabled();
  row["extraAccess"] = until ? grant.rights & zeph::optionalSavedRights : 0u;
}
QVariantList Viewer::devices() const {
  QVariantList out;
  earliestExpiry = 0;
  const auto now = zeph::utcSeconds();
  for (auto &key : settings.allKeys()) {
    if (!key.startsWith("devices/"))
      continue;
    auto item = settings.value(key).toMap();
    if (item.isEmpty())
      continue;
    const auto id = item.value("key").toString();
    const auto identity = item.value("publicKey").toString();
    const bool verified = zeph::deviceId(identity.toStdString()) &&
                          digest("lan:" + identity) == id && key == "devices/" + id;
    const bool valid = verified && activeTrust(item, now);
    const auto days = item.value("trustDays", zeph::LocalGrant::defaultDays).toInt();
    const auto since = item.value("trustSince").toLongLong();
    item["trusted"] = valid;
    item["saved"] = valid && prefs.value("lanKey").toBool() &&
                    prefs.value("rememberDevices").toBool();
    describeReceipt(item, item["saved"].toBool() ? item : QVariantMap{}, now);
    const auto expiry = item["validUntil"].toLongLong();
    if (expiry > 0 && (!earliestExpiry || expiry < earliestExpiry))
      earliestExpiry = expiry;
    item["days"] = valid ? (days < 0 ? -1 : days - int((now - since) / 86400)) : 0;
    item["canInput"] = !valid || (item.value("trustScope", zeph::standard).toUInt() &
                                  zeph::Input) != 0;
    const auto online = verified && !liveEndpoint(id).isEmpty();
    item["online"] = online;
    item["direct"] = verified && (online || !item.value("listen").toBool() ||
                                   !item.value("hostEndpoint").toString().isEmpty());
    item["fingerprint"] = verified ? identity.left(12) : QString();
    item["view"] = item.value("view", "standard");
    for (const auto field : {"endpoint", "hostEndpoint", "publicKey", "keyHint",
                             "trustSince", "trustScope", "trustDays"})
      item.remove(field);
    out.append(item);
  }
  std::stable_sort(out.begin(), out.end(), [](auto x, auto y) {
    auto a = x.toMap(), b = y.toMap();
    if (a["pinned"].toBool() != b["pinned"].toBool())
      return a["pinned"].toBool();
    return a["last"].toLongLong() > b["last"].toLongLong();
  });
  return out;
}
// The lobby receives only the account's public device list. Join a LAN
// record only when the paired host signed this exact account / viewer /
// device binding with its independent LAN key. Names and IPs play no part.
QVariantMap Viewer::deviceHome() const {
  auto local = devices();
  const bool active = selfHosted() && accountInfo.value("state") == "online";
  auto remote = active ? accountInfo.value("devices").toList() : QVariantList{};
  const auto me = accountInfo.value("device");
  QSet<QString> consumed;
  const auto candidates = local;
  for (auto &entry : remote) {
    auto row = entry.toMap();
    const auto binding = row.value("binding").toString();
    if (row.value("device") == me || row.value("state") != "active" ||
        !zeph::deviceId(binding.toStdString()))
      continue;
    const auto key = accountKey(row.value("public_key").toString());
    const auto receipt = accountReceipt(binding, key);
    const auto proof = receipt.value("routeProof").toString();
    const auto keyId = "serviceCards/" + binding;
    const auto custom = prefs.value("rememberDevices").toBool()
                            ? settings.value(keyId).toMap()
                            : QVariantMap{};
    row["last"] = receipt.value("last", 0);
    row["lastSeen"] = custom.value("lastSeen", 0);
    row["label"] = custom.value("label");
    row["pinned"] = custom.value("pinned", false);
    if (proof.size() == 128) {
      for (const auto &candidate : candidates) {
        const auto lan = candidate.toMap();
        const auto id = lan.value("key").toString();
        if (!lan.value("saved").toBool() || consumed.contains(id))
          continue;
        const auto pub = settings.value("devices/" + id).toMap().value("publicKey").toString();
        const auto check = pub + binding + proof;
        if (!routeChecks.contains(check)) {
          if (routeChecks.size() >= 256)
            routeChecks.clear();
          routeChecks.insert(check, zeph::card::matches(
              pub.toStdString(), binding.toStdString(), proof.toStdString()));
        }
        if (!routeChecks.value(check))
          continue;
        row["lan"] = lan;
        // Remember the latest view across this verified device's two paths.
        // A remembered HD view is a hint, never a grant to move windows.
        if (lan.value("last").toLongLong() > row.value("last").toLongLong()) {
          row["last"] = lan.value("last");
          const auto view = lan.value("view").toString();
          row["view"] = view == "desktop" || view == "hd" ? view : "standard";
        }
        if (row.value("label").toString().isEmpty())
          row["label"] = lan.value("name");
        if (!custom.contains("pinned"))
          row["pinned"] = lan.value("pinned", false);
        consumed.insert(id);
        break;
      }
    }
    entry = row;
  }
  local.removeIf([&](const auto &v) {
    return consumed.contains(v.toMap().value("key").toString());
  });
  std::stable_sort(remote.begin(), remote.end(), [](auto a, auto b) {
    return a.toMap().value("pinned").toBool() && !b.toMap().value("pinned").toBool();
  });
  return {{"local", local}, {"remote", remote}};
}

void Viewer::editDevice(QString id, QString label, bool pinned) {
  if (!prefs.value("rememberDevices").toBool() || id.isEmpty())
    return;
  auto home = deviceHome();
  for (const bool remote : {false, true}) {
    const auto rows = home.value(remote ? "remote" : "local").toList();
    for (const auto &entry : rows) {
      const auto row = entry.toMap();
      if (row.value(remote ? "binding" : "key").toString() != id ||
          (remote ? !zeph::deviceId(id.toStdString()) || row.value("state") != "active"
                  : id.size() != 32 || id.contains('/') || row.value("fingerprint").toString().isEmpty()))
        continue;
      const auto record = (remote ? "serviceCards/" : "devices/") + id;
      auto item = settings.value(record).toMap();
      label = label.simplified().left(48);
      if (!label.isEmpty())
        item[remote ? "label" : "name"] = label;
      item["pinned"] = pinned;
      settings.setValue(record, item);
      emit devicesChanged();
      return;
    }
  }
}

// The caller specifies the actual route shown when the button was pressed.
// Re-read live receipts and status to reject stale rows. Never fall through
// to a second request on a different identity or under a different grant.
void Viewer::connectHome(QString binding, QString lanKey, QString route, bool watch,
                         QString view, bool fresh) {
  if (!idleLobby() || !zeph::deviceId(binding.toStdString()) ||
      (route != "lan" && route != "service") ||
      (view != "standard" && view != "desktop" && view != "hd"))
    return;
  const auto rows = deviceHome().value("remote").toList();
  for (const auto &entry : rows) {
    const auto row = entry.toMap();
    if (row.value("binding") != binding || row.value("state") != "active" ||
        row.value("paused").toBool() || row.value("device") == accountInfo.value("device"))
      continue;
    if (route == "lan") {
      const auto lan = row.value("lan").toMap();
      if (lanKey.isEmpty() || lan.value("key") != lanKey ||
          !lan.value("saved").toBool() || !lan.value("direct").toBool())
        return;
      connectDevice(lanKey, watch, view, !watch &&
                    (fresh || !lan.value("canInput").toBool()));
    } else {
      accountCommand({{"op", "connect"}, {"host", row.value("device")},
                      {"key", row.value("public_key")}, {"watch", watch},
                      {"view", view}, {"fresh", fresh},
                      {"requestControl", !watch && !row.value("canInput").toBool()}});
    }
    return;
  }
}
void Viewer::saveDevice(QString label, QString group) {
  if (selfHosted() || !connected() || endpoint.isEmpty() || device.isEmpty())
    return;
  const auto key = deviceKey(), record = "devices/" + key;
  auto item = settings.value(record).toMap();
  label = label.simplified().left(48);
  if (!label.isEmpty()) {
    item["name"] = label;
    item["group"] = group.simplified().left(42);
  } else if (item.isEmpty()) {
    item["name"] = "Windows · " + key.left(4).toUpper();
  }
  item["key"] = key;
  item["endpoint"] = endpoint;
  if (!peerKey.isEmpty()) {
    item["publicKey"] = peerKey;
    item["trusted"] = remembered;
    item["keyHint"] = remembered ? keyHint : QString();
    item["trustSince"] = trustSince;
    item["trustDays"] = trustDays;
    item["trustScope"] = trustScope;
    item["personal"] = remembered && personalPair;
    if (!hostAddress.isEmpty())
      item["hostEndpoint"] = hostAddress;
  }
  item["listen"] = endpoint.startsWith("listen@");
  item["last"] = QDateTime::currentMSecsSinceEpoch();
  settings.setValue(record, item);
  emit devicesChanged();
  emit changed();
}
void Viewer::forget(QString key) {
  if (key.isEmpty() || key.size() != 32 || key.contains('/'))
    return;
  presence.remove(key);
  settings.remove("devices/" + key);
  settings.remove("recent/" + key);
  settings.remove("fusion/" + key);
  settings.remove("apps/" + key);
  settings.remove("documents/" + key);
  dataControls.forget(key);
  settings.remove("tcp/" + key);
  emit devicesChanged();
  emit catalogChanged();
  emit changed();
}
void Viewer::pinDevice(QString key) {
  if (key.size() != 32 || key.contains('/'))
    return;
  auto record = "devices/" + key;
  auto item = settings.value(record).toMap();
  if (item.isEmpty())
    return;
  item["pinned"] = !item["pinned"].toBool();
  settings.setValue(record, item);
  emit devicesChanged();
}
// Explicit "Reverse" action. Automatic entries go through connectDevice.
void Viewer::reconnect(QString key) {
  if (busy() || key.size() != 32 || key.contains('/'))
    return;
  const auto item = settings.value("devices/" + key).toMap();
  auto address = item["endpoint"].toString();
  if (address.isEmpty())
    return;
  if (item["listen"].toBool() && !localAddress().isEmpty()) {
    auto port = address.section(':', -1);
    address = "listen@" + localAddress().section(':', 0, 0) + ":" + port;
  }
  const bool watch = activeTrust(item, zeph::utcSeconds()) &&
                     !(item.value("trustScope", zeph::standard).toUInt() & zeph::Input);
  const auto view = item.value("view") == "desktop" ? "desktop" : "standard";
  loadConnection(address, item["publicKey"].toString(), watch, view);
}
void Viewer::connectDevice(QString key, bool watch, QString view,
                           bool requestApproval) {
  if ((busy() && !idleLobby()) || key.size() != 32 || key.contains('/') ||
      (!view.isEmpty() && view != "standard" && view != "desktop" && view != "hd"))
    return;
  const auto item = settings.value("devices/" + key).toMap();
  const auto identity = item.value("publicKey").toString();
  if (!zeph::deviceId(identity.toStdString()) || digest("lan:" + identity) != key ||
      item.value("key").toString() != key) {
    note = "请在 Windows 选择添加 Mac，重新核对配对码";
    emit changed();
    return;
  }
  auto address = lanAddress(item.value("hostEndpoint").toString());
  if (!item.value("listen").toBool()) {
    const auto last = item.value("endpoint").toString();
    if (!lanAddress(last).isEmpty())
      address = last;
  }
  const auto announced = lanAddress(liveEndpoint(key));
  if (!announced.isEmpty())
    address = announced;
  if (address.isEmpty()) {
    note = "未找到此设备。请在 Windows 开启待命或选择添加 Mac";
    emit changed();
    return;
  }
  const bool personal = item.value("personal").toBool() && activeTrust(item, zeph::utcSeconds());
  if (view.isEmpty()) {
    view = item.value("view", "standard").toString();
    if (view != "desktop" && (view != "hd" || (!requestApproval && !personal)))
      view = "standard";
  }
  if (!requestApproval && activeTrust(item, zeph::utcSeconds()) &&
      !(item.value("trustScope", zeph::standard).toUInt() & zeph::Input))
    watch = true;
  if (watch && view == "hd")
    view = "standard";
  parkLobby();
  loadConnection(address, identity, watch, view, requestApproval || (view == "hd" && !personal));
}
void Viewer::expiredPair() {
  const bool active = trusted();
  if (!peerKey.isEmpty() && (active || (expectedKey == peerKey && (quickPair || retainable)))) {
    const auto record = trustRecord();
    auto item = settings.value(record).toMap();
    if (item.value("publicKey").toString() == peerKey &&
        item.value("keyHint").toString() == keyHint &&
        item.value("trustSince").toLongLong() == trustSince) {
      item["trusted"] = false;
      item.remove("trustSince");
      item.remove("trustDays");
      item.remove("trustScope");
      item.remove("personal");
      item.remove("keyHint");
      if (!selfHosted())
        presence.remove(deviceKey());
      settings.setValue(record, item);
      emit devicesChanged();
    }
  }
  const bool hosted = selfHosted();
  closeSession(hosted);
  note = hosted ? "自建账号的设备授权已失效，请在两端重新核对授权"
                : active ? "Windows 授权已撤销或过期，请重新配对"
                : "请在 Windows 选择添加 Mac，重新核对配对码";
  emit changed();
}
void Viewer::saveView() {
  if (!connected() || isPreview || hiddenView ||
      !prefs.value("rememberDevices").toBool() || peerKey.isEmpty() ||
      (selfHosted() && (!remembered || trustRecord().isEmpty())))
    return;
  const auto record = trustRecord();
  auto item = settings.value(record).toMap();
  if (item.value("publicKey").toString() != peerKey)
    return;
  const auto display = fusionTarget();
  const bool hd = !display.isEmpty() && display != "standard" &&
                  zeph::granted(rights, zeph::Layout);
  const QString view = !isFusion ? "desktop" : hd ? "hd" : "standard";
  if (item.value("view") != view) {
    item["view"] = view;
    settings.setValue(record, item);
    emit devicesChanged();
  }
}
void Viewer::pinApp(QString app) {
  if (!connected() || !apps.contains(app) || app.isEmpty())
    return;
  auto name = appKey(app) + "/pin";
  settings.setValue(name, !settings.value(name).toBool());
  emit catalogChanged();
}
void Viewer::remember(QString app) {
  const auto key = "recent/" + deviceKey();
  auto recent = settings.value(key).toStringList();
  auto hash = digest(app);
  recent.removeAll(hash);
  recent.prepend(hash);
  settings.setValue(key, recent.mid(0, 12));
  catalogDirty = true;
}
void Viewer::appPreference(QString app, QString key, QVariant value) {
  if (app.isEmpty() || !apps.contains(app) || !prefs.contains(key))
    return;
  static const QSet<QString> perApp = {
      "scaleMode",   "zoom",   "rawKeys",    "keyProfile",
      "keyBindings", "badge",  "badgeStyle", "fusionIme",
      "invertWheel", "smooth", "momentum",   "skipHD"};
  if (!perApp.contains(key))
    return;
  auto path = appKey(app) + "/" + key;
  if (!value.isValid() || value.isNull())
    settings.remove(path);
  else {
    if (key == "zoom")
      value = qBound(.25, value.toDouble(), 4.);
    if ((key == "fusionIme" && value != "mac") || !validateKeys(key, value))
      return;
    settings.setValue(path, value);
  }
  if (key == "skipHD") {
    layoutChoices.remove(app);
    for (auto it = sources.cbegin(); it != sources.cend(); ++it) {
      if (it.value()["app"].toString() != app)
        continue;
      if (value.toBool() && it.value()["migrated"].toBool()) {
        moveToDisplay(it.key(), {});
        break;
      }
      if (!value.toBool())
        considered.remove(it.key());
    }
    scheduling = true;
  }
  if (auto it = agents.find(app); it != agents.end())
    configure(*it->second);
  emit catalogChanged();
}
QVariantMap Viewer::appPreferences(QString app) const {
  auto result = prefs;
  if (app.isEmpty())
    return result;
  const auto prefix = appKey(app) + "/";
  for (auto key : {"scaleMode", "zoom", "rawKeys", "keyProfile", "keyBindings",
                   "badge", "badgeStyle", "fusionIme", "smooth", "momentum",
                   "invertWheel", "skipHD"}) {
    auto value = settings.value(prefix + key, prefs.value(key));
    if (validateKeys(key, value))
      result[key] = value;
  }
  return result;
}
void Viewer::catalogItem(QJsonObject item) {
  auto app = item["app"].toString();
  if (app.isEmpty())
    return;
  const auto old = apps.value(app);
  const bool added = old.isEmpty();
  const bool changedIcon = added || old["icon"] != item.value("icon");
  const bool renamed = added || old["title"] != item.value("title");
  // Keep ListView delegates and any press or current scroll position alive
  // while late artwork arrives. Permissions still take effect immediately.
  catalogDirty |= renamed || old["startPin"] != item.value("startPin") ||
                  old["startRecent"] != item.value("startRecent") ||
                  old["startFrequent"] != item.value("startFrequent") ||
                  old["launchable"] != item.value("launchable") ||
                  old["documents"] != item.value("documents");
  if (changedIcon)
    icons[app] = iconData(item["icon"].toString());
  if (renamed)
    keywords[app] = searchWords(item["title"].toString());
  apps[app] = std::move(item);
  if (changedIcon) {
    if (auto it = agents.find(app); it != agents.end())
      sendIcon(*it->second);
    if (!added)
      emit appIconChanged(app);
  }
}
// Keep the ranking common to the library and Dock. The menu never needs
// window captions, geometry or the QML dictionaries used by the library.
QList<Viewer::CatalogEntry> Viewer::rankedEntries() const {
  QList<CatalogEntry> list;
  list.reserve(sources.size() + ((rights & zeph::Launch) ? apps.size() : 0));
  const auto key = deviceKey();
  const auto prefix = "apps/" + key + "/";
  const auto recent = settings.value("recent/" + key).toStringList();
  auto add = [&](const QJsonObject &row, bool open) {
    const auto app = row["app"].toString();
    const auto found = apps.constFind(app);
    if (app.isEmpty() || found == apps.cend())
      return;
    const auto hash = digest(app);
    const int id = row["id"].toInt();
    const auto uid = app + "/" + QString::number(id) + "/" +
                     QString::number(row["track"].toInteger());
    list.append(CatalogEntry{row, app, found.value()["title"].toString(), uid,
                             id, recent.indexOf(hash),
                             settings.value(prefix + hash + "/pin").toBool(), open});
  };
  for (const auto &row : sources)
    add(row, true);
  if (rights & zeph::Launch)
    for (const auto &app : apps)
      if (app["launchable"].toBool())
        add(app, false);

  std::stable_sort(list.begin(), list.end(),
                   [](const CatalogEntry &a, const CatalogEntry &b) {
    if (a.pinned != b.pinned)
      return a.pinned;
    if (a.open != b.open)
      return a.open;
    const auto rank = [](qsizetype i) { return i < 0 ? 999 : i; };
    if (rank(a.recent) != rank(b.recent))
      return rank(a.recent) < rank(b.recent);
    return a.name.localeAwareCompare(b.name) < 0;
  });
  return list;
}

QVariantList Viewer::entries() const {
  QSet<QString> running, withOwnedWindow;
  for (const auto &row : sources) {
    const auto app = row["app"].toString();
    running.insert(app);
    if (row["owner"].toInt())
      withOwnedWindow.insert(app);
  }
  const auto ranked = rankedEntries();
  QVariantList list;
  list.reserve(ranked.size());
  for (const auto &item : ranked) {
    const auto &j = item.row;
    const auto &app = item.app;
    const auto caption = j["title"].toString();
    // Same owner exception as filtered(), without rescanning every window.
    const bool hidden = !solo.isEmpty() && solo != app &&
                        !withOwnedWindow.contains(app);
    list << QVariantMap{
        {"id", item.id},
        {"uid", item.uid},
        {"app", app},
        {"title", caption.isEmpty() ? item.name : caption},
        {"name", item.name},
        {"screen", j["display"].toString()},
        {"width", j["width"].toInt()},
        {"height", j["height"].toInt()},
        {"dpi", j["dpi"].toInt()},
        {"owner", j["owner"].toInt()},
        {"migrated", j["migrated"].toBool()},
        {"restricted", item.open && j["restricted"].toBool()},
        {"inspectable", j["inspectable"].toBool()},
        {"parked", parked.contains(app) || hidden},
        {"running", running.contains(app)},
        {"icon", icons.value(app)},
        {"pinned", item.pinned},
        {"keywords", keywords.value(app) + " " + windowKeywords.value(item.id)},
        {"recent", item.recent},
        {"open", item.open}};
  }
  return list;
}
void Viewer::setBackground(bool enabled) {
  if (agentLink || !connected() || enabled == hiddenView)
    return;
  if (fileView && !enabled)
    send({{"action", "transferView"}, {"hide", false}});
  else if (zeph::granted(rights, zeph::Background))
    send({{"action", "background"}, {"hide", enabled}});
}
