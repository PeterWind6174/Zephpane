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
#include <QRegularExpression>
#include <QSysInfo>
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
bool isGenericDeviceName(const QString &name) {
  const auto trimmed = name.trimmed();
  if (trimmed.isEmpty() || trimmed == QStringLiteral("Windows") ||
      trimmed == QStringLiteral("Mac"))
    return true;
  static const QRegularExpression autoName(
      QStringLiteral("^Windows · [0-9A-Fa-f]{4}$"));
  return autoName.match(trimmed).hasMatch();
}
} // namespace
QString Viewer::localName() const {
  auto name = QSysInfo::machineHostName().trimmed();
  if (name.endsWith(QStringLiteral(".local"), Qt::CaseInsensitive))
    name.chop(6);
  return name.isEmpty() ? QStringLiteral("Mac") : name;
}
QString Viewer::deviceKey() const {
  return digest((selfHosted() ? "service:" + accountDomain + ":" : "lan:") +
                (peerKey.isEmpty() ? device : peerKey));
}
QString Viewer::accountPresentationId(const QString &remoteKey) const {
  return digest("service:" + accountDomain + ":" + remoteKey);
}
QString Viewer::appKey(QString app) const {
  return "apps/" + deviceKey() + "/" + digest(app);
}
bool Viewer::routeMatches(const QString &pub, const QString &binding, const QString &proof) const {
  if (pub.size() != 64 || binding.size() != 64 || proof.size() != 128) return false;
  const auto check = pub + binding + proof;
  if (!routeChecks.contains(check)) {
    if (routeChecks.size() >= 256) routeChecks.clear();
    routeChecks.insert(check, zeph::card::matches(
        pub.toStdString(), binding.toStdString(), proof.toStdString()));
  }
  return routeChecks.value(check);
}

// Use the same visible workspace on two paths to the same PC. Only the
// host's own proof can link an active personal account to an active personal
// LAN card. Keychain, input permissions, helper IDs, file associations and
// the destination of a launch continue to use the original deviceKey().
QString Viewer::linkedPresentation(const QString &binding, const QString &key,
                                   const QString &candidate) const {
  if (!prefs.value("lanKey").toBool() || !selfHosted()) return {};
  const auto remote = accountReceipt(binding, key);
  const auto allowed = [](const QVariantMap &row) {
    return row.value("personal").toBool() && !row.value("keyHint").toString().isEmpty() &&
           zeph::granted(row.value("trustScope").toUInt(), zeph::Launch | zeph::Fusion | zeph::Input);
  };
  if (!allowed(remote)) return {};
  const auto proof = remote.value("routeProof").toString();
  if (proof.size() != 128) return {};
  const auto now = zeph::utcSeconds();
  const auto records = candidate.isEmpty() ? settings.allKeys() : QStringList{"devices/" + candidate};
  for (const auto &record : records) {
    if (!record.startsWith("devices/")) continue;
    const auto item = settings.value(record).toMap();
    const auto pub = item.value("publicKey").toString();
    const auto lan = item.value("key").toString();
    if (record == "devices/" + lan && lan == digest("lan:" + pub) &&
        allowed(item) && activeTrust(item, now) && routeMatches(pub, binding, proof))
      return lan;
  }
  return {};
}
QString Viewer::presentationProfile() const {
  if (presentationLan.isEmpty() || !personalControl() || !selfHosted() || oneTimePair ||
      !prefs.value("rememberDevices").toBool() || !prefs.value("lanKey").toBool())
    return deviceKey();
  return presentationLan;
}
QString Viewer::appPresentationKey(const QString &app) const {
  return "apps/" + presentationProfile() + "/" + digest(app);
}
// This ID addresses a local display label and folder only. It never changes
// which route grants access or reactivates a parked account.
QString Viewer::sessionCardBinding() const {
  if (!personalControl() || oneTimePair || !prefs.value("rememberDevices").toBool())
    return {};
  if (selfHosted())
    return accountReceipt(expectedBinding, peerKey).isEmpty() ? QString{} : expectedBinding;
  if (!persistentKey || peerKey.isEmpty() || lobby.retry || lobby.extended ||
      lobby.domain.isEmpty() || lobby.hint.isEmpty() || !prefs.value("lanKey").toBool() ||
      lobby.info.value("state") != "online") return {};
  QString match;
  const auto now = zeph::utcSeconds();
  for (const auto &entry : lobby.info.value("devices").toList()) {
    const auto row = entry.toMap();
    const auto binding = row.value("binding").toString();
    if (row.value("state") != "active" || row.value("paused").toBool() ||
        row.value("device") == lobby.info.value("device") || !zeph::deviceId(binding.toStdString()))
      continue;
    const auto receipt = settings.value("serviceReceipts/" + binding).toMap();
    const auto remote = accountKey(row.value("public_key").toString());
    if (remote.isEmpty() || receipt.value("profile") != lobby.domain || receipt.value("keyHint") != lobby.hint ||
        !receipt.value("personal").toBool() || !activeTrust(receipt, now) ||
        receipt.value("publicKey") != remote ||
        !routeMatches(peerKey, binding, receipt.value("routeProof").toString())) continue;
    if (!match.isEmpty()) return {};
    match = binding;
  }
  return match;
}
// A presentation link remembers a deliberate edit on a merged personal card.
// Never copy grants, endpoints or aliases into a second trust record. Validate
// the link on every read, including the LAN-only path without a live lobby.
QString Viewer::linkedCard(const QString &id, const QVariantMap &local) const {
  if (id.size() != 32 || id.contains('/') || !prefs.value("rememberDevices").toBool() ||
      !prefs.value("lanKey").toBool() || !local.value("personal").toBool()) return {};
  const auto binding = settings.value("linkedCards/" + id).toString();
  if (!zeph::deviceId(binding.toStdString())) return {};
  const auto receipt = settings.value("serviceReceipts/" + binding).toMap();
  const auto key = local.value("publicKey").toString();
  const auto now = zeph::utcSeconds();
  if (local.value("key") != id || digest("lan:" + key) != id || !activeTrust(local, now) ||
      !receipt.value("personal").toBool() || !activeTrust(receipt, now) ||
      !routeMatches(key, binding, receipt.value("routeProof").toString())) return {};
  if (selfHosted() || !lobby.domain.isEmpty()) {
    const auto &info = selfHosted() ? accountInfo : lobby.info;
    if (receipt.value("profile") != (selfHosted() ? accountDomain : lobby.domain) ||
        receipt.value("keyHint") != (selfHosted() ? keyHint : lobby.hint)) return {};
    for (const auto &value : info.value("devices").toList()) {
      const auto row = value.toMap();
      if (row.value("binding") == binding && row.value("state") == "active" &&
          !row.value("paused").toBool() && row.value("device") != info.value("device") &&
          accountKey(row.value("public_key").toString()) == receipt.value("publicKey"))
        return binding;
    }
    return {};
  }
  return binding;
}
void Viewer::setCardName(const QString &binding, const QString &lan, const QString &label, QVariant pin) {
  if (!zeph::deviceId(binding.toStdString())) return;
  const auto key = "serviceCards/" + binding;
  auto card = settings.value(key).toMap();
  if (!label.isEmpty()) card["label"] = label;
  if (pin.isValid()) card["pinned"] = pin.toBool();
  settings.setValue(key, card);
  if (lan.size() == 32 && !lan.contains('/')) settings.setValue("linkedCards/" + lan, binding);
}
QString Viewer::deviceName() const {
  if (!connected())
    return {};
  if (selfHosted()) {
    QString savedHost;
    if (prefs.value("rememberDevices").toBool() &&
        zeph::deviceId(expectedBinding.toStdString())) {
      const auto card = settings.value("serviceCards/" + expectedBinding).toMap();
      const auto name = card.value("label").toString().trimmed();
      if (!name.isEmpty() && !isGenericDeviceName(name))
        return name;
      savedHost = card.value("hostName").toString().trimmed();
    }
    if (!peerHostName.isEmpty())
      return peerHostName;
    if (!savedHost.isEmpty())
      return savedHost;
    for (const auto &entry : accountInfo.value("devices").toList()) {
      const auto row = entry.toMap();
      if (row.value("binding") == expectedBinding) {
        const auto name = row.value("name").toString().trimmed();
        if (!isGenericDeviceName(name))
          return name;
        break;
      }
    }
    return QString("Windows · %1").arg(deviceKey().left(4).toUpper());
  }
  const auto item = settings.value("devices/" + deviceKey()).toMap();
  auto binding = sessionCardBinding();
  if (binding.isEmpty() && personalControl() && !oneTimePair && persistentKey && lobby.domain.isEmpty())
    binding = linkedCard(deviceKey(), item);
  if (!binding.isEmpty()) {
    const auto label = settings.value("serviceCards/" + binding).toMap().value("label").toString().trimmed();
    if (!label.isEmpty() && !isGenericDeviceName(label)) return label;
  }
  const auto saved = item.value("name").toString().trimmed();
  if (!saved.isEmpty() && !isGenericDeviceName(saved))
    return saved;
  if (!peerHostName.isEmpty())
    return peerHostName;
  const auto savedHost = item.value("hostName").toString().trimmed();
  if (!savedHost.isEmpty())
    return savedHost;
  return saved.isEmpty() ? QStringLiteral("Windows") : saved;
}
QString Viewer::deviceGroup() const {
  const auto binding = selfHosted() ? expectedBinding : sessionCardBinding();
  if (!binding.isEmpty()) {
    const auto group = groupBook.nameFor(groupBook.accountKey(binding));
    if (!group.isEmpty()) return group;
  }
  const auto lan = selfHosted() ? presentationLan : deviceKey();
  return lan.isEmpty() ? QString{} : groupBook.nameFor("lan-" + lan);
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
  row["savedLaunch"] = until && grant.personal() && (grant.rights & zeph::Launch);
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
      auto row = entry.toMap();
      // Recompute after merging verified LAN and account cards.
      if (row.remove("nameTag"))
        entry = row;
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
    // A legacy card can lack a verified fingerprint. Mark its stable
    // local record number with #, never as a device fingerprint.
    QHash<QString, int> prefixes;
    QStringList hints;
    for (const auto *entry : group) {
      const auto row = entry->toMap();
      const auto hint = row.contains("fingerprint")
                          ? row.value("fingerprint").toString().toUpper()
                          : row.value("device").toString();
      hints.append(hint);
      for (const auto length : {6, 8, 10, 12})
        ++prefixes[hint.left(length).toUpper()];
    }
    for (qsizetype i = 0; i < group.size(); ++i) {
      auto row = group[i]->toMap();
      const auto &hint = hints.at(i);
      QString tag;
      for (const auto length : {6, 8, 10, 12}) {
        if (!hint.isEmpty() && prefixes.value(hint.left(length).toUpper()) == 1) {
          tag = hint.left(length);
          break;
        }
      }
      if (tag.isEmpty()) {
        const auto record = row.contains("fingerprint") ? "local/" + row.value("key").toString()
                                                        : "account/" + row.value("device").toString();
        tag = "#" + digest(record).left(7).toUpper();
      }
      row["nameTag"] = tag;
      *group[i] = row;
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
    const auto linked = valid ? linkedCard(id, item) : QString{};
    if (!linked.isEmpty()) {
      const auto card = settings.value("serviceCards/" + linked).toMap();
      if (!card.value("label").toString().isEmpty()) item["name"] = card.value("label");
      if (card.contains("pinned")) item["pinned"] = card.value("pinned");
    }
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
    if (verified && prefs.value("rememberDevices").toBool()) {
      const auto choice = settings.value("deviceViews/" + id).toMap();
      item["defaultView"] = choice.value("view").toString();
      item["viewChosenAt"] = choice.value("at", 0);
    }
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
    auto choice = prefs.value("rememberDevices").toBool()
                      ? settings.value("deviceViews/" + binding).toMap() : QVariantMap{};
    row["last"] = receipt.value("last", 0);
    row["lastSeen"] = custom.value("lastSeen", 0);
    row["label"] = custom.value("label");
    if (row.value("label").toString().isEmpty() &&
        !custom.value("hostName").toString().isEmpty() &&
        isGenericDeviceName(row.value("name").toString()))
      row["label"] = custom.value("hostName");
    row["pinned"] = custom.value("pinned", false);
    if (proof.size() == 128) {
      for (const auto &candidate : candidates) {
        const auto lan = candidate.toMap();
        const auto id = lan.value("key").toString();
        if (!lan.value("saved").toBool() || consumed.contains(id))
          continue;
        const auto pub = settings.value("devices/" + id).toMap().value("publicKey").toString();
        if (!routeMatches(pub, binding, proof))
          continue;
        row["lan"] = lan;
        // Use the latest explicit choice, not the latest connection. A
        // one-off desktop or watch-only visit does not change the default.
        if (lan.value("viewChosenAt").toLongLong() > choice.value("at").toLongLong())
          choice = {{"view", lan.value("defaultView")}, {"at", lan.value("viewChosenAt")}};
        // Remember the latest view across this verified device's two paths.
        // A remembered HD view is a hint, never a grant to move windows.
        if (lan.value("last").toLongLong() > row.value("last").toLongLong()) {
          row["last"] = lan.value("last");
          const auto view = lan.value("view").toString();
          row["view"] = view == "desktop" || view == "hd" ? view : "standard";
        }
        if (row.value("label").toString().isEmpty()) {
          const auto lanName = lan.value("name").toString();
          if (!lanName.isEmpty() &&
              (!isGenericDeviceName(lanName) ||
               isGenericDeviceName(row.value("name").toString())))
            row["label"] = lanName;
        }
        if (!custom.contains("pinned"))
          row["pinned"] = lan.value("pinned", false);
        consumed.insert(id);
        break;
      }
    }
    row["defaultView"] = choice.value("view").toString();
    entry = row;
  }
  local.removeIf([&](const auto &v) {
    return consumed.contains(v.toMap().value("key").toString());
  });
  std::stable_sort(remote.begin(), remote.end(), [](auto a, auto b) {
    const auto left = a.toMap(), right = b.toMap();
    if (left.value("pinned").toBool() != right.value("pinned").toBool())
      return left.value("pinned").toBool();
    return left.value("last").toLongLong() > right.value("last").toLongLong();
  });
  if (!remote.isEmpty())
    distinguishNames(local, &remote, me);
  return {{"local", local}, {"remote", remote}};
}

// Use only saved personal cards. Never derive a connection from a label,
// an address or the order of the rows in an open menu.
QList<Viewer::MenuDevice> Viewer::menuDevices(bool all) const {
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
    const auto preferred = item.value("defaultView").toString();
    const auto view = preferred.isEmpty() ? item.value("view").toString() : preferred;
    const bool desktop = modes.contains("desktop"), fusion = modes.contains("standard");
    if (!desktop && !fusion)
      return;
    const auto accountProfile = binding.isEmpty() ? QString{} :
        accountPresentationId(accountKey(item.value("public_key").toString()));
    const auto profile = local ? lan.value("key").toString() : accountProfile;
    auto catalog = profile;
    // A LAN announcement can expire while Apps is visible. Only reuse a
    // catalog when deviceHome verified the route proof and both current
    // personal receipts allow launching. Keep the destination profile strict.
    if (!binding.isEmpty() && !libraryCache.contains(profile)) {
      const auto other = local ? item : item.value("lan").toMap();
      if (other.value("personal").toBool() && other.value("savedLaunch").toBool() &&
          other.value("canInput").toBool() &&
          other.value("savedViews").toStringList().contains("standard") &&
          (local ? !other.value("canPairAgain").toBool() : other.value("saved").toBool()))
        catalog = local ? accountProfile : other.value("key").toString();
    }
    const auto presentation = !local && item.contains("lan")
        ? linkedPresentation(binding, accountKey(item.value("public_key").toString()),
                             item.value("lan").toMap().value("key").toString()) : QString();
    rows.append({id, name.isEmpty() ? "Windows" : name,
                 source.value("canInput").toBool(),
                 desktop && (!fusion || view == "desktop"), desktop && fusion,
                 item.value("pinned").toBool(), item.value("last").toLongLong(),
                 modes.contains("hd") && view == "hd",
                 profile, source.value("savedLaunch").toBool(), catalog,
                 presentation.isEmpty() ? profile : presentation});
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
  return all ? rows : rows.mid(0, 3);
}

void Viewer::openMenuDevice(const QString &id, bool watch, bool desktop, const QString &initialView) {
  // The device may have been forgotten, paused or moved to a different
  // route while AppKit tracked the menu. Do not silently change target.
  for (const auto &card : menuDevices(true)) {
    if (card.id != id || (!watch && !card.control) ||
        (!card.bothViews && desktop != card.desktop))
      continue;
    const auto binding = id.section('/', 0, 0);
    const auto lan = id.section('/', 1);
    const bool hd = initialView == "hd" || (initialView != "standard" && card.hd);
    const auto view = desktop ? "desktop" : hd && !watch ? "hd" : "standard";
    if (binding.isEmpty())
      connectDevice(lan, watch, view);
    else
      // The card fixes this connection's identity. With no LAN key the
      // initial path remains the account, even if discovery just changed.
      connectHome(binding, lan, "auto", watch, view, false);
    return;
  }
}

void Viewer::rememberLibrary() {
  if (!personalControl() || !isFusion || hiddenView || oneTimePair ||
      !prefs.value("rememberDevices").toBool())
    return;
  const auto profile = deviceKey();
  if (!zeph::granted(rights, zeph::Launch | zeph::Input | zeph::Fusion)) {
    libraryCache.remove(profile);
    return;
  }
  if (apps.isEmpty())
    return;
  QVariantList rows;
  qsizetype artworkBudget = 2 * 1024 * 1024;
  for (const auto &item : rankedEntries()) {
    if (item.open || item.name.isEmpty())
      continue;
    const auto image = icons.value(item.app);
    const bool keepIcon = image.size() <= artworkBudget;
    if (keepIcon)
      artworkBudget -= image.size();
    rows << QVariantMap{{"title", item.name}, {"key", digest(item.app)},
                        {"icon", keepIcon ? image : QString{}},
                        {"pinned", item.pinned}, {"recent", item.recent},
                        {"terms", keywords.value(item.app)}};
    if (rows.size() >= 512)
      break;
  }
  if (libraryCache.size() >= 6 && !libraryCache.contains(profile))
    libraryCache.erase(libraryCache.begin());
  libraryCache.insert(profile, rows);
}
QVariantList Viewer::libraryDevices(bool recentOnly) const {
  QVariantList result;
  for (const auto &card : menuDevices(true)) {
    if (!card.control || (card.desktop && !card.bothViews))
      continue;
    // Take the device and its authorized catalog from the same lobby
    // snapshot. A newly returned lobby can switch between LAN and account.
    auto items = card.launch ? libraryCache.value(card.catalog) : QVariantList{};
    const bool saved = recentOnly && card.launch && hasSavedWorkspace(card.presentation);
    if (recentOnly) {
      // Home shows six launchers. Do not send the full icon catalog to
      // QML every time another LAN device updates its presence.
      items.removeIf([](const QVariant &value) {
        const auto row = value.toMap();
        return row.value("recent", -1).toInt() < 0 || row.value("key").toString().isEmpty();
      });
      // The icon cache is session-local. Keep the workspace shortcut
      // after a cold launch without persisting any additional catalog.
      if (items.isEmpty() && !saved)
        continue;
      std::stable_sort(items.begin(), items.end(), [](const QVariant &a, const QVariant &b) {
        return a.toMap().value("recent").toInt() < b.toMap().value("recent").toInt();
      });
      items = items.mid(0, 6);
    }
    // A discovery refresh changes the connection id, even for the same
    // verified PC. Use this value only for keeping a UI selection. Every
    // activation still needs a fresh route id and live authorization.
    const auto binding = card.id.section('/', 0, 0);
    const auto selection = digest("picker/" + (binding.isEmpty() ? QString{} : accountDomain) +
                                  "/" + binding + "/" + card.presentation);
    result << QVariantMap{{"id", card.id}, {"selection", selection}, {"name", card.name}, {"hd", card.hd},
                          {"workspace", saved},
                          {"last", card.last}, {"launch", card.launch}, {"items", items}};
  }
  return result;
}
bool Viewer::connectLibrary(QString id, QString item) {
  if (connected() || opening() || singleAgent() || !libraryRequest.app.isEmpty() ||
      !work.name.isEmpty() || documentCenter.requestingFiles())
    return false;
  // Only an explicit click in Apps or Devices, never a URL or a launch command, gets
  // to request an app. Recheck the saved grant again when the catalog arrives.
  for (const auto &card : menuDevices(true)) {
    if (card.id != id || !card.control || (card.desktop && !card.bothViews))
      continue;
    if (!item.isEmpty() && !card.launch)
      return false;
    QString title;
    if (item == "@start") {
      title = item;
    } else if (!item.isEmpty()) {
      const auto list = libraryCache.value(card.catalog);
      for (const auto &entry : list) {
        const auto row = entry.toMap();
        if (row.value("key") == item) {
          title = row.value("title").toString();
          break;
        }
      }
      if (title.isEmpty())
        return false;
    }
    const auto view = title.isEmpty() || item == "@start" ? QString{} :
        settings.value("apps/" + card.presentation + "/" + item + "/launchView").toString();
    openMenuDevice(card.id, false, false, view);
    if (!opening())
      return false;
    if (!item.isEmpty()) {
      libraryRequest = {card.profile, item, title, QDeadlineTimer(30000)};
      emit libraryRequestChanged();
    }
    return true;
  }
  return false;
}
void Viewer::cancelLibraryLaunch() {
  if (libraryRequest.app.isEmpty())
    return;
  libraryRequest = {};
  if (work.name.isEmpty()) fusionIntent.reset();
  emit libraryRequestChanged();
}
void Viewer::stopPendingOpen(bool failed) {
  fusionIntent.reset();
  documentCenter.cancelOpening(failed);
  const bool requested = !libraryRequest.app.isEmpty();
  const int total = work.total;
  const bool restoring = !work.name.isEmpty();
  cancelLibraryLaunch();
  cancelWorkspace();
  if (failed && requested) emit libraryUnavailable();
  if (failed && restoring) emit workspaceResult(total, total);
}
void Viewer::activateLibraryRequest() {
  if (libraryRequest.app.isEmpty() || !connected())
    return;
  const bool shortcut = !libraryRequest.shortcut.isEmpty();
  if (libraryRequest.expires.hasExpired() || deviceKey() != libraryRequest.profile ||
      !personalControl() || (!isFusion && !fusionIntent) || hiddenView || isPreview || suspended ||
      onSecureDesktop || desktopPause || oneTimePair || singleAgent() ||
      !zeph::granted(rights, zeph::Launch | zeph::Input | zeph::Fusion)) {
    cancelLibraryLaunch();
    emit libraryUnavailable();
    return;
  }
  if (!isFusion) return;
  if (libraryRequest.app == "@start") {
    if (apps.isEmpty())
      return;
    cancelLibraryLaunch();
    if (!showWindowsStart())
      emit libraryUnavailable();
    return;
  }
  for (auto it = apps.cbegin(); it != apps.cend(); ++it) {
    if (digest(it.key()) != libraryRequest.app)
      continue;
    const auto app = it.key();
    if (!it.value()["launchable"].toBool() ||
        (shortcut ? !matchesLaunchShortcut(app) : it.value()["title"].toString() != libraryRequest.title)) {
      cancelLibraryLaunch();
      emit libraryUnavailable();
      return;
    }
    int id = 0;
    bool present = false;
    for (const auto &source : std::as_const(sources)) {
      if (source["app"].toString() != app) continue;
      present = true;
      if (FusionPlacement::eligible(source) && source["track"].toInteger() &&
          source["epoch"].toInteger() == qint64(epoch)) {
        id = source["id"].toInt();
        break;
      }
    }
    // App records and their first windows arrive independently. Prefer the
    // existing window instead of launching twice during cold startup.
    if (!id) {
      if (!libraryRequest.windowGrace) libraryRequest.windowGrace.emplace(650);
      if (!libraryRequest.windowGrace->hasExpired()) return;
      if (present) {
        libraryRequest.windowGrace.emplace(QDeadlineTimer::Forever);
        return;
      }
    }
    id = appOpenTarget(app, id);
    cancelLibraryLaunch();
    selectEntry({{"app", app}, {"id", id}});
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
      label = label.simplified().left(48);
      if (remote) {
        const auto candidate = row.value("lan").toMap().value("key").toString();
        const auto lan = candidate.isEmpty() || row.value("paused").toBool() ? QString{} :
            linkedPresentation(id, accountKey(row.value("public_key").toString()), candidate);
        setCardName(id, lan, label, pinned);
      } else {
        auto item = settings.value("devices/" + id).toMap();
        setCardName(linkedCard(id, item), id, label, pinned);
        if (!label.isEmpty()) item["name"] = label;
        item["pinned"] = pinned;
        settings.setValue("devices/" + id, item);
      }
      emit devicesChanged();
      return;
    }
  }
}

// Explicit choices from the device page and the native panel share one
// preference. Keep it out of the trust receipt, which can be renewed or
// replaced independently. Neither a name nor an IP address identifies a PC.
void Viewer::storeViewChoice(const QString &id, const QString &view) {
  settings.setValue("deviceViews/" + id, QVariantMap{
      {"view", view}, {"at", QDateTime::currentMSecsSinceEpoch()}});
  emit devicesChanged();
}
bool Viewer::selectDeviceView(QString id, QString view) {
  if (!prefs.value("rememberDevices").toBool() ||
      (view != "standard" && view != "desktop" && view != "hd"))
    return false;
  const auto home = deviceHome();
  const bool remote = zeph::deviceId(id.toStdString());
  for (const auto &value : home.value(remote ? "remote" : "local").toList()) {
    const auto row = value.toMap();
    if (remote ? row.value("binding") != id || row.value("state") != "active" ||
                     row.value("device") == accountInfo.value("device")
               : id.size() != 32 || id.contains('/') || row.value("key") != id ||
                     row.value("fingerprint").toString().isEmpty())
      continue;
    storeViewChoice(id, view);
    return true;
  }
  return false;
}

// The row was joined by deviceHome via a verified route proof. Carry just
// the display hint across routes. prepareHD still checks this session's
// fresh grant and the exact virtual screen identity before any change.
void Viewer::shareDisplayHint(const QVariantMap &row, const QString &route) {
  const auto lan = row.value("lan").toMap();
  const auto id = lan.value("key").toString();
  const auto serviceKey = accountKey(row.value("public_key").toString());
  if (id.isEmpty() || serviceKey.isEmpty() || !selfHosted() ||
      !lan.value("personal").toBool() || !row.value("canPersonal").toBool() ||
      !prefs.value("rememberDevices").toBool())
    return;
  const auto remote = digest("service:" + accountDomain + ":" + serviceKey);
  const auto from = route == "lan" ? remote : id;
  const auto to = route == "lan" ? id : remote;
  const auto source = "hd/" + from + "/";
  const auto target = "hd/" + to + "/";
  const auto screen = settings.value("fusion/" + from).toString();
  const auto key = settings.value(source + "key").toString();
  if (screen.isEmpty() || screen == "standard" || key.isEmpty())
    return;
  const auto current = settings.value("fusion/" + to).toString();
  if (!current.isEmpty() && current != "standard" &&
      settings.value(target + "chosenAt").toLongLong() >= settings.value(source + "chosenAt").toLongLong())
    return;
  settings.setValue("fusion/" + to, screen);
  for (const auto *field : {"key", "scale", "chosenAt"})
    settings.setValue(target + field, settings.value(source + field, 0));
}

// The caller specifies the actual route shown when the button was pressed.
// Re-read live receipts and status to reject stale rows. Never fall through
// to a second request on a different identity or under a different grant.
void Viewer::connectHome(QString binding, QString lanKey, QString route, bool watch,
                         QString view, bool fresh, uint onceLimit) {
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
    const bool automatic = route == "auto";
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
      if (!watch && !fresh && view == "hd")
        shareDisplayHint(row, route);
      const auto linked = automatic && !fresh && !onceLimit && !accountExtended &&
                          accountInfo.value("personalDevices").toBool()
                        ? verifiedPair(lanKey, binding) : std::nullopt;
      connectDevice(lanKey, watch, view, !watch &&
                    (fresh || !lan.value("canInput").toBool()), onceLimit);
      if (linked && lobby && opening() && persistentKey && !newApproval && !agentLink &&
          linked->localGrant.value("publicKey") == expectedKey &&
          linked->remoteGrant.value("profile") == lobby.domain &&
          linked->remoteGrant.value("keyHint") == lobby.hint)
        alternate = linked;
    } else {
      if (!watch && !fresh && view == "hd")
        shareDisplayHint(row, route);
      const auto linked = automatic && !fresh && !onceLimit && !accountExtended &&
                          accountInfo.value("personalDevices").toBool()
                        ? verifiedPair(lan.value("key").toString(), binding) : std::nullopt;
      accountCommand({{"op", "connect"}, {"host", row.value("device")},
                      {"key", row.value("public_key")}, {"watch", watch},
                      {"view", view}, {"fresh", fresh}, {"onceLimit", onceLimit},
                      {"requestControl", !watch && !row.value("canInput").toBool()}});
      if (linked && opening() && !newApproval && !agentLink && !requestedHdUpgrade &&
          expectedBinding == binding && linked->remoteGrant.value("publicKey") == expectedKey &&
          linked->remoteGrant.value("profile") == accountDomain &&
          linked->remoteGrant.value("keyHint") == keyHint)
        alternate = linked;
    }
    return;
  }
}
bool Viewer::canSaveDevice() const {
  return connected() && !oneTimePair && !agentLink && prefs.value("rememberDevices").toBool() &&
         (selfHosted() ? !sessionCardBinding().isEmpty() : !endpoint.isEmpty() && !device.isEmpty());
}
bool Viewer::saveDevice(QString label, QString group) {
  label = label.simplified().left(48);
  if (!canSaveDevice() || (selfHosted() && label.isEmpty()))
    return false;
  const auto key = deviceKey(), record = "devices/" + key;
  auto item = settings.value(record).toMap();
  if (!label.isEmpty()) {
    const auto binding = sessionCardBinding();
    if (selfHosted() && binding.isEmpty()) return false;
    const auto lan = selfHosted() ? linkedPresentation(binding, peerKey, presentationLan) : key;
    QStringList ids;
    if (!binding.isEmpty()) ids << groupBook.accountKey(binding);
    if (!lan.isEmpty()) ids << "lan-" + lan;
    group = group.simplified().normalized(QString::NormalizationForm_C);
    const auto names = groupBook.names();
    for (const auto &name : names)
      if (!name.compare(group, Qt::CaseInsensitive)) group = name;
    if ((!group.isEmpty() && !names.contains(group) && !groupBook.save(group)) ||
        !groupBook.assign(ids, group)) return false;
    if (!binding.isEmpty())
      setCardName(binding, lan, label);
    else if (personalControl() && persistentKey && lobby.domain.isEmpty())
      setCardName(linkedCard(key, item), key, label);
    if (!selfHosted()) {
      item["name"] = label;
      item.remove("group");
    }
    if (selfHosted() || (item.value("key") == key && item.value("publicKey") == peerKey)) {
      // Editing presentation must not renew or rewrite a saved grant.
      if (!selfHosted()) settings.setValue(record, item);
      emit devicesChanged();
      emit changed();
      return true;
    }
  } else if (item.isEmpty()) {
    item["name"] = !peerHostName.isEmpty()
                       ? peerHostName
                       : "Windows · " + key.left(4).toUpper();
  } else if (!peerHostName.isEmpty() &&
             isGenericDeviceName(item.value("name").toString())) {
    item["name"] = peerHostName;
  }
  if (!peerHostName.isEmpty())
    item["hostName"] = peerHostName;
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
  return true;
}
void Viewer::forget(QString key) {
  if (key.isEmpty() || key.size() != 32 || key.contains('/'))
    return;
  presence.remove(key);
  if (presentationLan == key) {
    cancelWorkspace();
    presentationLan.clear();
    emit workspacesChanged();
  }
  groupBook.unassign("lan-" + key);
  for (auto &owner : sessionOwners)
    if (owner == "lan-" + key) owner.clear();
  emit sessionHistoryChanged();
  settings.remove("devices/" + key);
  settings.remove("recent/" + key);
  libraryCache.remove(key);
  settings.remove("fusion/" + key);
  settings.remove("deviceViews/" + key);
  settings.remove("linkedCards/" + key);
  settings.remove("versionReceipts/" + key);
  settings.remove("hd/" + key);
  settings.remove("apps/" + key);
  settings.remove("localOutputs/" + key);
  if (tiledGroup.startsWith("localOutputs/" + key + "/")) {
    tiledGroup.clear();
    beforeTiling.clear();
  }
  if (captureGroup.startsWith("localOutputs/" + key + "/")) {
    captureGroup.clear();
    Q_EMIT desktopLayoutResult(false);
  }
  settings.remove("workspaces/" + key);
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
  const auto binding = linkedCard(key, item);
  const auto card = binding.isEmpty() ? QVariantMap{} : settings.value("serviceCards/" + binding).toMap();
  item["pinned"] = !card.value("pinned", item.value("pinned")).toBool();
  setCardName(binding, key, {}, item.value("pinned"));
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
                           bool requestApproval, uint onceLimit) {
  if (onceLimit && (watch || !requestApproval || agentLink || recovery ||
                    !zeph::validOneUse(onceLimit)))
    return;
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
    view = settings.value("deviceViews/" + key).toMap().value("view", item.value("view", "standard")).toString();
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
  loadConnection(address, identity, watch, view, extra, !current && !extra, false, onceLimit);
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
QString Viewer::macFrameKey(const QJsonObject &row, QString *writeKey) {
  if (!personalControl() || oneTimePair || peerKey.isEmpty() || !isFusion || isPreview ||
      desktopPause || hiddenView || onSecureDesktop ||
      !prefs.value("rememberDevices").toBool() || !prefs.value("rememberMacFrames").toBool())
    return {};
  const int slot = placement.windowSlot(row);
  if (slot < 0) return {};
  const auto app = row["app"].toString();
  const auto readKey = savedFrameKey(app, slot);
  if (writeKey)
    *writeKey = presentationLan.isEmpty() ? readKey :
        appPresentationKey(app) + "/frame/" + QString::number(slot);
  return readKey;
}
QString Viewer::savedFrameKey(const QString &app, int slot) const {
  // A proven account / LAN pair can share geometry. Input, launch and
  // data grants stay on their own route. Older builds saved each layout
  // under the active route, so keep that fallback until the next move.
  const auto suffix = "/frame/" + QString::number(slot);
  const auto key = appPresentationKey(app) + suffix;
  if (presentationLan.isEmpty() || settings.contains(key)) return key;
  return appKey(app) + suffix;
}
QVariantMap Viewer::savedMacFrame(const QString &key) const {
  auto saved = settings.value(key).toMap();
  if (saved.isEmpty()) return {};
  const auto layouts = saved.take("layouts").toList();
  if (!layouts.isEmpty()) {
    const auto current = macLayoutId();
    for (const auto &entry : layouts) {
      const auto slot = entry.toMap();
      if (slot.value("layout").toString() == current) { saved = slot; break; }
    }
  }
  const auto screen = saved.value("screen").toString();
  if (screen.isEmpty()) return saved; // original single-layout record
  auto bounds = saved.value("bounds").toList();
  if (bounds.size() != 5) return {};
  bounds[0] = 0; // never reuse a stale NSScreenNumber for a different monitor
  for (const auto &output : localOutputs) {
    const auto item = output.toMap();
    if (item.value("key").toString() == screen) {
      bounds[0] = item.value("number");
      break;
    }
  }
  saved["bounds"] = bounds;
  return saved;
}
void Viewer::rememberMacFrame(const QJsonObject &row, const QJsonObject &message,
                              const QString &app) {
  if (!placement.moved(row, message, app))
    return;
  const auto frame = message["macFrame"].toArray();
  if (!FusionPlacement::validFrame(frame))
    return;
  QString key;
  const auto priorKey = macFrameKey(row, &key);
  if (priorKey.isEmpty())
    return;
  // A move made while the workspace editor is open supersedes its earlier
  // snapshot. Only save validated coordinates, never the rest of the event.
  if (canSaveWorkspace())
    workspaceFrames[row["id"].toInt()] = {{"epoch", row["epoch"]}, {"track", row["track"]},
        {"geometry", row["geometry"]}, {"macFrame", frame}};
  const auto style = appPreferences(app);
  QVariantMap stored{{"bounds", frame.toVariantList()},
                     {"mode", style.value("scaleMode")}, {"zoom", style.value("zoom")}};
  const auto old = settings.value(priorKey).toMap();
  const auto current = macLayoutId();
  if (!current.isEmpty()) {
    QString screen;
    for (const auto &output : localOutputs) {
      const auto item = output.toMap();
      if (item.value("number").toLongLong() == frame.first().toInteger())
        screen = item.value("key").toString();
    }
    if (screen.isEmpty()) return; // the display changed during the gesture
    stored["screen"] = screen;
    stored["layout"] = current;
    QVariantList layouts{stored};
    const auto prior = old.value("layouts").toList();
    for (const auto &entry : prior) {
      if (layouts.size() >= 6) break;
      if (entry.toMap().value("layout").toString() != current) layouts.append(entry);
    }
    stored["layouts"] = layouts;
  } else if (!old.value("layouts").toList().isEmpty()) {
    // Unplug/sleep can temporarily leave AppKit without a screen.
    return;
  }
  if (old != stored || priorKey != key)
    settings.setValue(key, stored);
}
QJsonObject Viewer::sourceForAgent(const QJsonObject &row) {
  // Drop any remote geometry hints first. The short-lived exact origin
  // supplied by a mode switch takes precedence over a stored workspace.
  auto local = placement.forAgent(row);
  const auto key = macFrameKey(row);
  if (personalControl() && !oneTimePair && !peerKey.isEmpty() && isFusion && !isPreview &&
      !onSecureDesktop && !desktopPause && !hiddenView && FusionPlacement::eligible(row)) {
    const auto output = settings.value(appPresentationKey(row["app"].toString()) + "/macOutput").toString();
    if (!output.isEmpty())
      for (const auto &item : localOutputs)
        if (const auto screen = item.toMap(); screen.value("key").toString() == output) {
          local["macTarget"] = screen.value("number").toLongLong();
          break;
        }
  }
  if (!key.isEmpty()) {
    const auto saved = savedMacFrame(key);
    auto frame = QJsonArray::fromVariantList(saved.value("bounds").toList());
    if (FusionPlacement::validFrame(frame)) {
      if (local.contains("macTarget")) frame[0] = local.value("macTarget");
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
                               "invertWheel", "smooth", "momentum", "skipHD",
                               "macOutput", "windowQuality", "windowRate", "launchView", "launchAction"};
const QVariantMap localAppDefaults{{"macOutput", ""}, {"windowQuality", "follow"},
                                   {"windowRate", -1}, {"launchView", "follow"}, {"launchAction", "follow"}};
}
// Only application-level selections use this preference. An explicit
// window, a document, or a saved workspace must keep its exact target.
int Viewer::appOpenTarget(const QString &app, int suggested) const {
  if (!personalControl() || oneTimePair || peerKey.isEmpty() || !isFusion ||
      hiddenView || desktopPause || suspended || onSecureDesktop || isPreview ||
      !zeph::granted(rights, zeph::Fusion | zeph::Launch | zeph::Input) ||
      !apps.value(app)["launchable"].toBool()) return suggested;
  const auto action = settings.value(appPresentationKey(app) + "/launchAction").toString();
  if (action == "new") return 0;
  if (action != "reuse") return suggested;
  int best = suggested, rank = -1;
  for (const auto &src : sources) {
    const auto track = src["track"].toInteger();
    if (src["app"] != app || track <= 0 || src["epoch"].toInteger() != qint64(epoch) ||
        !FusionPlacement::eligible(src) || src["popupSurface"].toBool() ||
        src["secureDialog"].toBool() || src["blankPopup"].toBool()) continue;
    const int priority = interest.value(track, 2);
    if (priority > rank || (priority == rank && src["id"].toInt() == suggested)) {
      best = src["id"].toInt();
      rank = priority;
    }
  }
  return best;
}
bool Viewer::hasSavedWindowLayout(QString app) const {
  if (app.isEmpty() || !apps.contains(app) || !personalControl() ||
      oneTimePair || peerKey.isEmpty())
    return false;
  for (int slot = 0; slot < FusionPlacement::slotsPerApp; ++slot)
    if (settings.contains(savedFrameKey(app, slot)))
      return true;
  return false;
}
bool Viewer::forgetWindowLayout(QString app) {
  if (!hasSavedWindowLayout(app))
    return false;
  // Forget only this app's persisted Mac frames. Keep the current windows,
  // remote desktop, Dock entries and input preferences exactly as they are.
  settings.remove(appKey(app) + "/frame");
  if (presentationProfile() != deviceKey()) settings.remove(appPresentationKey(app) + "/frame");
  return !hasSavedWindowLayout(app);
}
void Viewer::restoreAppDefaults(QString app) {
  if (app.isEmpty() || !apps.contains(app))
    return;
  const auto prefix = appKey(app) + "/";
  const bool layout = settings.contains(prefix + "skipHD");
  for (const auto &key : appOverrides)
    settings.remove((localAppDefaults.contains(key) ? appPresentationKey(app) + "/" : prefix) + key);
  // Publish one coherent configuration for the app's windows.
  applyAppPreferences(app, layout);
}
void Viewer::appPreference(QString app, QString key, QVariant value) {
  if (app.isEmpty() || !apps.contains(app) || !appOverrides.contains(key) ||
      (!prefs.contains(key) && !localAppDefaults.contains(key)))
    return;
  if (localAppDefaults.contains(key)) {
    if (!personalControl() || oneTimePair || peerKey.isEmpty()) return;
    if (value.metaType() == QMetaType::fromType<QJSValue>())
      value = value.value<QJSValue>().toVariant();
    if (value.isValid() && !value.isNull()) {
      if (key == "windowRate") {
        bool ok = false;
        const int rate = value.toString().toInt(&ok);
        if (!ok || (rate != -1 && rate != 0 && rate != 30 && rate != 60 && rate != 120)) return;
        value = rate;
      }
      if (value == localAppDefaults.value(key))
        value = QVariant{};
      else if (key == "windowQuality" &&
               (pictureProfile(value.toString()) < 0 || value == "custom")) return;
      else if (key == "launchView" && value != "standard" && value != "hd") return;
      else if (key == "launchAction" && value != "reuse" && value != "new") return;
      else if (key == "macOutput" && std::none_of(localOutputs.cbegin(), localOutputs.cend(),
               [&](const auto &item) { return item.toMap().value("key") == value; })) return;
    }
  }
  auto path = (localAppDefaults.contains(key) ? appPresentationKey(app) : appKey(app)) + "/" + key;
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
  if (appPictureAvailable() && !suspended && isFusion && !hiddenView && !onSecureDesktop)
    for (const auto &row : sources) {
      const auto level = interest.value(row["track"].toInteger(), 0);
      if (level && row["app"].toString() == app)
        sendInterest(row, level);
    }
  emit catalogChanged();
}
QVariantMap Viewer::appPreferences(QString app) const {
  auto result = prefs;
  if (app.isEmpty())
    return result;
  const auto prefix = appKey(app) + "/";
  result["usesGlobalKeys"] = !settings.contains(prefix + "keyProfile") &&
                              !settings.contains(prefix + "keyBindings");
  const auto displayPrefix = appPresentationKey(app) + "/";
  for (const auto &key : appOverrides) {
    auto value = settings.value((localAppDefaults.contains(key) ? displayPrefix : prefix) + key,
                                localAppDefaults.value(key, prefs.value(key)));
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
                  old["adminLaunch"] != item.value("adminLaunch") ||
                  old["documents"] != item.value("documents") ||
                  old["documentProfile"] != item.value("documentProfile") ||
                  old["solutionReview"] != item.value("solutionReview");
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
    if (open && !row["systemDialog"].toBool() && !row["activeDialog"].toBool() &&
        (row["menu"].toBool() || row["popupSurface"].toBool()))
      return;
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
        {"videoTrack", item.open ? j["track"].toInteger() : 0},
        {"session", item.open ? QString::number(epoch) : QString{}},
        {"adminSession", adminSessionFor(app)},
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
