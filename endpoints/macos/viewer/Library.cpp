#include "KeyBindings.h"
#include "Viewer.h"
#include "policy.h"
#include "trust.h"
#include <QBuffer>
#include <QCryptographicHash>
#include <QDateTime>
#include <QImage>
#include <QJSValue>
#include <QJsonDocument>

QString searchWords(const QString &text);
namespace zk = zeph::keys;
bool Viewer::validateKeys(const QString &key, QVariant &value) const {
  if ((key == "keyBindings" || key == "keyProfile") &&
      value.metaType() == QMetaType::fromType<QJSValue>())
    value = value.value<QJSValue>().toVariant();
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
  if (selfHosted())
    return QString("Windows · %1").arg(deviceKey().left(4).toUpper());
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
QVariantList Viewer::devices() const {
  QVariantList out;
  for (auto &key : settings.allKeys()) {
    if (!key.startsWith("devices/"))
      continue;
    auto item = settings.value(key).toMap();
    if (item.isEmpty())
      continue;
    item.remove("endpoint");
    item.remove("publicKey");
    item["trusted"] = activeTrust(item, zeph::utcSeconds());
    item.remove("keyHint");
    item.remove("trustSince");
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
void Viewer::reconnect(QString key) {
  if (peer || key.size() != 32 || key.contains('/'))
    return;
  const auto item = settings.value("devices/" + key).toMap();
  auto address = item["endpoint"].toString();
  if (address.isEmpty())
    return;
  if (item["listen"].toBool() && !localAddress().isEmpty()) {
    auto port = address.section(':', -1);
    address = "listen@" + localAddress().section(':', 0, 0) + ":" + port;
  }
  loadConnection(address, item["publicKey"].toString());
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
  const bool changedIcon =
      !apps.contains(app) || apps.value(app)["icon"] != item["icon"];
  if (changedIcon)
    icons[app] = iconData(item["icon"].toString());
  if (!apps.contains(app) || apps.value(app)["title"] != item["title"])
    keywords[app] = searchWords(item["title"].toString());
  apps[app] = std::move(item);
  if (changedIcon) {
    if (auto it = agents.find(app); it != agents.end())
      sendIcon(*it->second);
  }
  catalogDirty = true;
}
QVariantList Viewer::entries() const {
  QVariantList list;
  const auto recent = settings.value("recent/" + deviceKey()).toStringList();
  QSet<QString> running;
  for (const auto &row : sources)
    running.insert(row["app"].toString());
  auto add = [&](QJsonObject j, bool open) {
    QString app = j["app"].toString();
    if (app.isEmpty() || !apps.contains(app))
      return;
    auto name = apps.value(app)["title"].toString();
    auto caption = j["title"].toString();
    int id = j["id"].toInt();
    list << QVariantMap{
        {"id", id},
        {"uid", app + "/" + QString::number(id) + "/" +
                    QString::number(j["track"].toInteger())},
        {"app", app},
        {"title", caption.isEmpty() ? name : caption},
        {"name", name},
        {"screen", j["display"].toString()},
        {"width", j["width"].toInt()},
        {"height", j["height"].toInt()},
        {"dpi", j["dpi"].toInt()},
        {"owner", j["owner"].toInt()},
        {"migrated", j["migrated"].toBool()},
        {"restricted", open && j["restricted"].toBool()},
        {"inspectable", j["inspectable"].toBool()},
        {"parked", parked.contains(app) || filtered(app)},
        {"running", running.contains(app)},
        {"icon", icons.value(app)},
        {"pinned", settings.value(appKey(app) + "/pin").toBool()},
        {"keywords", keywords.value(app) + " " + windowKeywords.value(id)},
        {"recent", recent.indexOf(digest(app))},
        {"open", open}};
  };
  for (auto j : sources)
    add(j, true);
  for (auto j : apps)
    if (j["launchable"].toBool() && (rights & zeph::Launch))
      add(j, false);
  std::stable_sort(
      list.begin(), list.end(), [](const QVariant &x, const QVariant &y) {
        const auto a = x.toMap(), b = y.toMap();
        for (auto criterion : {"pinned", "open"})
          if (a[criterion].toBool() != b[criterion].toBool())
            return a[criterion].toBool();
        auto r = [](const QVariantMap &m) {
          int i = m["recent"].toInt();
          return i < 0 ? 999 : i;
        };
        if (r(a) != r(b))
          return r(a) < r(b);
        return a["name"].toString().localeAwareCompare(b["name"].toString()) <
               0;
      });
  return list;
}
void Viewer::setBackground(bool enabled) {
  if (!connected() || enabled == hiddenView)
    return;
  if (fileView && !enabled)
    send({{"action", "transferView"}, {"hide", false}});
  else if (zeph::granted(rights, zeph::Background))
    send({{"action", "background"}, {"hide", enabled}});
}
