#include "KeyBindings.h"
#include "Viewer.h"
#include "policy.h"
#include "route-card.h"
#include "trust.h"
#include "../../ui/CatalogArtwork.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QJSValue>
#include <QJsonDocument>
#include <algorithm>
#include <utility>

QString searchWords(const QString &text);
namespace zk = zeph::keys;
bool Viewer::validateKeys(const QString &key, QVariant &value) const {
  if ((key == "quality" || key == "keyBindings" || key == "keyProfile" || key == "hotkey" ||
       key == "hotkeyTarget") &&
      value.metaType() == QMetaType::fromType<QJSValue>())
    value = value.value<QJSValue>().toVariant();
  if (key == "quality")
    return value.typeId() == QMetaType::QString && pictureProfile(value.toString()) >= 0;
  if (key == "hotkey")
    return value.typeId() == QMetaType::QString &&
           (value == "off" || value == "optSpace" || value == "ctrlOptSpace" ||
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
// Index familiar names once. Never expose a Windows executable path in the
// Dock helper's search index or treat a typed command as a launch request.
QString catalogWords(const QString &app, const QString &title) {
  const QString name = title.simplified().toCaseFolded();
  const QString file = app.section('\\', -1).toCaseFolded();
  QString words = searchWords(title);
  if (file == "cmd.exe" || name == "命令提示符" || name == "命令提示字元" ||
      name == "command prompt")
    words += " cmd 命令提示符 commandprompt";
  else if (file == "wechat.exe" || file == "weixin.exe" || name == "wechat" ||
           name == "微信" || name == "微信电脑版" || name == "weixin")
    words += " wechat weixin 微信 wx";
  else if (file == "notepad.exe" || name == "记事本" || name == "記事本" ||
           name == "notepad")
    words += " notepad 记事本 記事本 jsb";
  else if (file == "msedge.exe" || name == "microsoft edge")
    words += " edge";
  else if (file == "explorer.exe" || name == "文件资源管理器" ||
           name == "檔案總管" || name == "file explorer")
    words += " explorer 文件资源管理器 资源管理器 檔案總管 zyglq";
  else if (file == "code.exe" || name == "visual studio code" ||
           name.startsWith("visual studio code "))
    words += " vscode";
  else if (file == "devenv.exe" || name == "visual studio" ||
           name.startsWith("visual studio 20") || name.startsWith("microsoft visual studio 20")) {
    words += " vs";
    for (const auto &part : name.split(' ', Qt::SkipEmptyParts)) {
      if (part.size() == 4 && part.startsWith("20") && part.toInt())
        words += " vs" + part;
    }
  } else if (file == "winword.exe" || name == "word" || name == "microsoft word")
    words += " word winword 文档 wd";
  else if (file == "excel.exe" || name == "excel" || name == "microsoft excel")
    words += " excel 表格 电子表格 試算表 bg";
  else if (file == "powerpnt.exe" || name == "powerpoint" || name == "microsoft powerpoint")
    words += " ppt powerpnt 幻灯片 投影片 hdp";
  else if (file == "windowsterminal.exe" || name == "windows terminal" ||
           name == "终端" || name == "終端機" || name == "terminal")
    words += " wt windows终端 终端 終端機 terminal zd";
  else if (file == "pwsh.exe" || file == "powershell.exe" || name == "windows powershell" ||
           name == "powershell" || name.startsWith("powershell 7"))
    words += " powershell pwsh";
  else if (file == "calc.exe" || file == "calculatorapp.exe" ||
           name == "计算器" || name == "小算盤" || name == "calculator")
    words += " calc calculator 计算器 小算盤 jsq";
  return words;
}

QString digest(const QString &text) {
  return QString::fromLatin1(
      QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256)
          .toHex()
          .left(32));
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
  // Advertise choices for the saved personal grant only. One-time
  // requests still negotiate their own view on the host.
  QStringList views;
  if (until && grant.personal()) {
    if (grant.rights & zeph::Fusion)
      views << "standard";
    if (grant.rights & zeph::Desktop)
      views << "desktop";
    if ((grant.rights & zeph::Layout) && (grant.rights & zeph::Fusion))
      views << "hd";
  }
  row["savedViews"] = views;
  row["agentAllowed"] = until && grant.agentEnabled();
  row["extraAccess"] = until ? grant.rights & zeph::optionalSavedRights : 0u;
}
// A hint for look-alike names only. Keep both the saved label and the
// connection identity untouched, including while filtering or pinning.
static void distinguishNames(QVariantList &local, QVariantList *accounts = nullptr,
                              const QVariant &me = {}) {
  QHash<QString, QList<QVariant *>> groups;
  auto collect = [&](QVariantList &rows, bool account) {
    for (auto &entry : rows) {
      const auto row = entry.toMap();
      if (account && (row.value("device") == me || row.value("state") == "revoked"))
        continue;
      auto name = row.value("label").toString().simplified();
      if (name.isEmpty())
        name = row.value("name").toString().simplified();
      groups[name.toCaseFolded()].append(&entry);
    }
  };
  collect(local, false);
  if (accounts)
    collect(*accounts, true);
  for (const auto &group : std::as_const(groups)) {
    if (group.size() < 2)
      continue;
    for (auto *entry : group) {
      auto row = entry->toMap();
      const auto tag = row.contains("fingerprint")
                          ? row.value("fingerprint").toString().left(6).toUpper()
                          : row.value("device").toString().left(6);
      if (!tag.isEmpty()) {
        row["nameTag"] = tag;
        *entry = row;
      }
    }
  }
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
  distinguishNames(out);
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
  if (!remote.isEmpty())
    distinguishNames(local, &remote, me);
  return {{"local", local}, {"remote", remote}};
}

// Use only saved personal cards. Never derive a connection from a label,
// an address or the order of the rows in an open menu.
QList<Viewer::MenuDevice> Viewer::menuDevices() const {
  if (connected() || !canBrowseLan() || !prefs.value("rememberDevices").toBool())
    return {};
  const auto home = deviceHome();
  QList<MenuDevice> rows;
  const auto append = [&](const QVariantMap &item, const QString &binding,
                          const QVariantMap &lan) {
    const bool local = !lan.isEmpty();
    const auto &source = local ? lan : item;
    if (!source.value("personal").toBool() ||
        (local && (!lan.value("saved").toBool() || !lan.value("direct").toBool())))
      return;
    QString name = item.value("label").toString().simplified();
    if (name.isEmpty())
      name = item.value("name").toString().simplified();
    const auto tag = item.value("nameTag").toString();
    if (!tag.isEmpty())
      name += " · " + tag;
    const auto id = binding + "/" + lan.value("key").toString();
    const auto modes = source.value("savedViews").toStringList();
    const bool desktop = modes.contains("desktop"), fusion = modes.contains("standard");
    if (!desktop && !fusion)
      return;
    rows.append({id, name.isEmpty() ? "Windows" : name,
                 source.value("canInput").toBool(),
                 desktop && (!fusion || item.value("view") == "desktop"), desktop && fusion,
                 item.value("pinned").toBool(), item.value("last").toLongLong(),
                 modes.contains("hd") && item.value("view") == "hd"});
  };
  for (const auto &value : home.value("local").toList()) {
    const auto row = value.toMap();
    append(row, {}, row);
  }
  for (const auto &value : home.value("remote").toList()) {
    const auto row = value.toMap();
    const auto binding = row.value("binding").toString();
    if (row.value("state") != "active" || row.value("paused").toBool() ||
        row.value("device") == accountInfo.value("device") ||
        !zeph::deviceId(binding.toStdString()))
      continue;
    const auto lan = row.value("lan").toMap();
    const bool account = row.value("online").toBool() && row.value("personal").toBool() &&
                         row.value("trusted").toBool() && !row.value("canPairAgain").toBool();
    const bool useLan = lan.value("personal").toBool() && lan.value("online").toBool() &&
                        (!account || lan.value("canInput").toBool() || !row.value("canInput").toBool());
    if (useLan || account)
      append(row, binding, useLan ? lan : QVariantMap{});
  }
  std::stable_sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) {
    return a.pinned != b.pinned ? a.pinned : a.last > b.last;
  });
  return rows.mid(0, 3);
}

void Viewer::openMenuDevice(const QString &id, bool watch, bool desktop) {
  // The device may have been forgotten, paused or moved to a different
  // route while AppKit tracked the menu. Do not silently change target.
  for (const auto &card : menuDevices()) {
    if (card.id != id || (!watch && !card.control) ||
        (!card.bothViews && desktop != card.desktop))
      continue;
    const auto binding = id.section('/', 0, 0);
    const auto lan = id.section('/', 1);
    const auto view = desktop ? "desktop" : card.hd && !watch ? "hd" : "standard";
    if (binding.isEmpty())
      connectDevice(lan, watch, view);
    else
      connectHome(binding, lan, lan.isEmpty() ? "service" : "auto", watch, view, false);
    return;
  }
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
      (route != "lan" && route != "service" && route != "auto") ||
      (view != "standard" && view != "desktop" && view != "hd"))
    return;
  const auto rows = deviceHome().value("remote").toList();
  for (const auto &entry : rows) {
    const auto row = entry.toMap();
    if (row.value("binding") != binding || row.value("state") != "active" ||
        row.value("paused").toBool() || row.value("device") == accountInfo.value("device"))
      continue;
    const auto lan = row.value("lan").toMap();
    if (route == "auto") {
      // Re-evaluate the cryptographically linked LAN card at activation,
      // including after an address change between rendering and clicking.
      const bool nearby = !lanKey.isEmpty() && lan.value("key") == lanKey &&
                          lan.value("saved").toBool() && lan.value("online").toBool() &&
                          lan.value("direct").toBool();
      route = nearby && (watch || lan.value("canInput").toBool() ||
                         !row.value("online").toBool() || !row.value("canInput").toBool())
                  ? "lan" : "service";
      if (route == "service" && !row.value("online").toBool())
        return;
    }
    if (route == "lan") {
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
bool Viewer::canSaveDevice() const {
  return connected() && !oneTimePair && !selfHosted() && !agentLink &&
         prefs.value("rememberDevices").toBool() && !endpoint.isEmpty() && !device.isEmpty();
}
void Viewer::saveDevice(QString label, QString group) {
  if (!canSaveDevice())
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
  settings.remove("hd/" + key);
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
  if (item["listen"].toBool() && address.startsWith("listen@") &&
      !address.startsWith("listen@[")) {
    const auto available = localAddresses();
    const auto saved = address.mid(7).section(':', 0, 0);
    if (!available.isEmpty() && !available.contains(saved + ":48730"))
      address = "listen@" + available.first().section(':', 0, 0) + ":" +
                address.section(':', -1);
  }
  const bool watch = activeTrust(item, zeph::utcSeconds()) &&
                     !(item.value("trustScope", zeph::standard).toUInt() & zeph::Input);
  const bool hd = item.value("view") == "hd" && !watch && item.value("personal").toBool() &&
                  activeTrust(item, zeph::utcSeconds()) && (item.value("trustScope").toUInt() & zeph::Layout);
  const auto view = item.value("view") == "desktop" ? "desktop" : hd ? "hd" : "standard";
  loadConnection(address, item["publicKey"].toString(), watch, view);
}
void Viewer::connectDevice(QString key, bool watch, QString view,
                           bool requestApproval) {
  if (!canBrowseLan() || key.size() != 32 || key.contains('/') ||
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
    // No packet has been sent. Offer a new discovery or an explicit
    // account login without timing out against the old network.
    dismissStartup();
    note = missingLanAddress;
    emit changed();
    return;
  }
  const bool current = activeTrust(item, zeph::utcSeconds());
  const bool personal = current && item.value("personal").toBool();
  if (view.isEmpty()) {
    view = item.value("view", "standard").toString();
    if (view != "desktop" && (view != "hd" || (!requestApproval && !personal)))
      view = "standard";
  }
  if (!requestApproval && current &&
      !(item.value("trustScope", zeph::standard).toUInt() & zeph::Input))
    watch = true;
  if (watch && view == "hd")
    view = "standard";
  parkLobby();
  const bool extra = requestApproval || (view == "hd" && !personal);
  // Expired LAN entries are address hints only. Keep the expected PC identity
  // and use the same fresh approval as Nearby, never a stale quick grant.
  if (!recovery || !recovery->afterSleep)
    emit connectingToCard(key, watch, view, requestApproval);
  loadConnection(address, identity, watch, view, extra, !current && !extra);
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
QString Viewer::macFrameKey(const QJsonObject &row) {
  if (!personalControl() || oneTimePair || peerKey.isEmpty() || !isFusion || isPreview ||
      desktopPause || hiddenView || onSecureDesktop ||
      !prefs.value("rememberDevices").toBool() || !prefs.value("rememberMacFrames").toBool())
    return {};
  const int slot = placement.windowSlot(row);
  return slot < 0 ? QString{} :
      appKey(row["app"].toString()) + "/frame/" + QString::number(slot);
}
void Viewer::rememberMacFrame(const QJsonObject &row, const QJsonObject &message,
                              const QString &app) {
  if (!placement.moved(row, message, app))
    return;
  const auto frame = message["macFrame"].toArray();
  if (!FusionPlacement::validFrame(frame))
    return;
  const auto key = macFrameKey(row);
  if (key.isEmpty())
    return;
  const auto style = appPreferences(app);
  const QVariantMap stored{{"bounds", frame.toVariantList()},
                           {"mode", style.value("scaleMode")}, {"zoom", style.value("zoom")}};
  if (settings.value(key).toMap() != stored)
    settings.setValue(key, stored);
}
QJsonObject Viewer::sourceForAgent(const QJsonObject &row) {
  // Drop any remote geometry hints first. The short-lived exact origin
  // supplied by a mode switch takes precedence over a stored workspace.
  auto local = placement.forAgent(row);
  const auto key = macFrameKey(row);
  if (!key.isEmpty()) {
    const auto saved = settings.value(key).toMap();
    const auto frame = QJsonArray::fromVariantList(saved.value("bounds").toList());
    if (FusionPlacement::validFrame(frame)) {
      const auto style = appPreferences(row["app"].toString());
      if (style.value("scaleMode") == saved.value("mode") &&
          style.value("zoom") == saved.value("zoom"))
        local["macFrame"] = frame;
    }
  }
  return local;
}
void Viewer::saveView() {
  // A watch-only visit must not overwrite a saved control layout.
  if (!connected() || oneTimePair || agentLink || watchOnly || isPreview || hiddenView ||
      (isFusion && (!hdFallback.isEmpty() ||
                    (requestedView == "hd" && (plannedDisplay.isEmpty() || plannedDisplay == "standard")))) ||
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
  if (oneTimePair)
    return;
  const auto key = "recent/" + deviceKey();
  auto recent = settings.value(key).toStringList();
  auto hash = digest(app);
  recent.removeAll(hash);
  recent.prepend(hash);
  settings.setValue(key, recent.mid(0, 12));
  catalogDirty = true;
}
namespace {
const QStringList appOverrides{"scaleMode", "zoom", "rawKeys", "keyProfile",
                               "keyBindings", "badge", "badgeStyle", "fusionIme",
                               "invertWheel", "smooth", "momentum", "skipHD"};
}
bool Viewer::hasSavedWindowLayout(QString app) const {
  if (app.isEmpty() || !apps.contains(app) || !personalControl() ||
      oneTimePair || peerKey.isEmpty())
    return false;
  const auto prefix = appKey(app) + "/frame/";
  for (int slot = 0; slot < FusionPlacement::slotsPerApp; ++slot)
    if (settings.contains(prefix + QString::number(slot)))
      return true;
  return false;
}
bool Viewer::forgetWindowLayout(QString app) {
  if (!hasSavedWindowLayout(app))
    return false;
  // Forget only this app's persisted Mac frames. Keep the current windows,
  // remote desktop, Dock entries and input preferences exactly as they are.
  settings.remove(appKey(app) + "/frame");
  return !hasSavedWindowLayout(app);
}
void Viewer::restoreAppDefaults(QString app) {
  if (app.isEmpty() || !apps.contains(app))
    return;
  const auto prefix = appKey(app) + "/";
  const bool layout = settings.contains(prefix + "skipHD");
  for (const auto &key : appOverrides)
    settings.remove(prefix + key);
  // Publish one coherent configuration for the app's windows.
  applyAppPreferences(app, layout);
}
void Viewer::appPreference(QString app, QString key, QVariant value) {
  if (app.isEmpty() || !apps.contains(app) || !prefs.contains(key) ||
      !appOverrides.contains(key))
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
  applyAppPreferences(app, key == "skipHD");
}
void Viewer::applyAppPreferences(const QString &app, bool updateLayout) {
  if (updateLayout) {
    const bool skip = settings.value(appKey(app) + "/skipHD", prefs.value("skipHD")).toBool();
    layoutChoices.remove(app);
    for (auto it = sources.cbegin(); it != sources.cend(); ++it) {
      if (it.value()["app"].toString() != app)
        continue;
      if (skip && it.value()["migrated"].toBool()) {
        moveToDisplay(it.key(), {});
        break;
      }
      if (!skip)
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
  for (const auto &key : appOverrides) {
    auto value = settings.value(prefix + key, prefs.value(key));
    if (validateKeys(key, value))
      result[key] = value;
  }
  return result;
}
QString Viewer::nativeIcon(const QString &key) const {
  const auto url = icons.value(key);
  if (url.isEmpty())
    return {};
  auto raw = apps.value(key)["icon"].toString();
  return raw.startsWith("png:") ? url : raw;
}
void Viewer::catalogArtwork(const QJsonObject &image) {
  const auto id = image.value("app").toString();
  const auto ticket = image.value("ticket").toInteger();
  const auto generation = image.value("epoch").toInteger();
  const auto icon = image.value("icon").toString();
  if (!connected() || generation < qint64(epoch) || ticket <= 0 || id.isEmpty() ||
      icon.isEmpty() || icon.size() > zeph::artwork::maxWire)
    return;
  // A packet can precede its ordered catalog row or even its view reset.
  // Only the control channel defines the app, its name and permissions.
  auto current = apps.value(id);
  const auto expected = current.value("artwork").toInteger();
  if (generation == qint64(epoch) && expected == ticket) {
    current["icon"] = icon;
    catalogItem(current);
  } else if (expected < ticket) {
    pendingArtwork.insert(ticket, image);
    if (pendingArtwork.size() > 64)
      pendingArtwork.erase(pendingArtwork.begin());
  }
}
void Viewer::catalogItem(QJsonObject item) {
  auto app = item["app"].toString();
  if (app.isEmpty())
    return;
  if (auto ticket = item.value("artwork").toInteger(); ticket > 0) {
    const auto image = pendingArtwork.take(ticket);
    if (image.value("app") == app && image.value("epoch").toInteger() == qint64(epoch))
      item["icon"] = image.value("icon");
  }
  const auto old = apps.value(app);
  const bool added = old.isEmpty();
  const bool renamed = added || old["title"] != item.value("title");
  // A rank change may arrive without artwork while the control channel is
  // busy. Keep the same app's validated icon until it changes or is removed.
  if (!renamed && item.value("icon").toString().isEmpty() && !icons.value(app).isEmpty())
    item["icon"] = old.value("icon");
  const bool changedIcon = added || old["icon"] != item.value("icon");
  // Keep ListView delegates and any press or current scroll position alive
  // while late artwork arrives. Permissions still take effect immediately.
  catalogDirty |= renamed || old["startPin"] != item.value("startPin") ||
                  old["startRecent"] != item.value("startRecent") ||
                  old["startFrequent"] != item.value("startFrequent") ||
                  old["launchable"] != item.value("launchable") ||
                  old["documents"] != item.value("documents");
  if (changedIcon)
    icons[app] = zeph::artwork::dataUrl(item["icon"].toString());
  if (renamed)
    keywords[app] = catalogWords(app, item["title"].toString());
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
    const auto order = a.name.localeAwareCompare(b.name);
    return order ? order < 0 : a.uid < b.uid;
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
