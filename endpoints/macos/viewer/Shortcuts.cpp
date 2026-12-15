#include "Viewer.h"
#include "policy.h"
#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QImage>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QXmlStreamWriter>
#include <unistd.h>

namespace {
QString token(QString name) {
  return QString::fromLatin1(
      QCryptographicHash::hash(name.toUtf8(), QCryptographicHash::Sha256)
          .toHex()
          .left(32));
}
bool valid(QString id) {
  static const QRegularExpression hex("^[0-9a-f]{32}$");
  return id.size() == 32 && hex.match(id).hasMatch();
}
QString label(QString name) {
  // Never let a document title, slash or a bidi control form a path.
  QString result;
  for (QChar c : name.simplified()) {
    if (result.size() >= 36)
      break;
    if (c.isLetterOrNumber() || c == '-' || c == ' ' || c == '_')
      result += c;
  }
  return result.trimmed().isEmpty()
             ? QStringLiteral("Windows")
             : result.trimmed().normalized(QString::NormalizationForm_D);
}
QString filename(const QVariantMap &row) {
  return label(row["title"].toString()) + QStringLiteral(" · ") +
         row["key"].toString().left(10) + ".app";
}
bool ordinary(const QFileInfo &f) {
  return f.exists() && !f.isSymLink() && f.ownerId() == getuid();
}
bool store(const QString &path, const QByteArray &bytes) {
  QFile dest(path);
  return !bytes.isEmpty() &&
         dest.open(QIODevice::NewOnly | QIODevice::WriteOnly) &&
         dest.write(bytes) == bytes.size() && dest.flush();
}
QByteArray content(const QVariantMap &row) {
  return QJsonDocument(QJsonObject{{"device", row["device"].toString()},
                                   {"app", row["app"].toString()}})
      .toJson(QJsonDocument::Compact);
}
QByteArray iconFor(const QString &data) {
  QImage src;
  if (!data.startsWith("data:image/png;base64,") ||
      !src.loadFromData(QByteArray::fromBase64(data.section(',', 1).toLatin1()),
                        "PNG"))
    return {};
  QByteArray payload;
  QDataStream stream(&payload, QIODevice::WriteOnly);
  for (auto item : {std::pair{"icp5", 32}, std::pair{"icp6", 64},
                    std::pair{"ic07", 128}, std::pair{"ic08", 256}}) {
    QBuffer png;
    png.open(QIODevice::WriteOnly);
    if (!src.scaled(item.second, item.second, Qt::KeepAspectRatio,
                    Qt::SmoothTransformation)
             .save(&png, "PNG"))
      return {};
    stream.writeRawData(item.first, 4);
    stream << quint32(png.size() + 8);
    stream.writeRawData(png.data().constData(), int(png.size()));
  }
  QByteArray result;
  QDataStream out(&result, QIODevice::WriteOnly);
  out.writeRawData("icns", 4);
  out << quint32(8 + payload.size());
  return result + payload;
}
QByteArray info(const QVariantMap &row, bool icon) {
  QByteArray data;
  QXmlStreamWriter xml(&data);
  xml.writeStartDocument();
  xml.writeStartElement("plist");
  xml.writeAttribute("version", "1.0");
  xml.writeStartElement("dict");
  auto field = [&](QString k, QString v) {
    xml.writeTextElement("key", k);
    xml.writeTextElement("string", v);
  };
  field("CFBundleIdentifier", "org.zephpane.shortcut." + row["key"].toString());
  field("CFBundleExecutable", "ZephpaneShortcut");
  field("CFBundleName", label(row["title"].toString()));
  field("CFBundleDisplayName", label(row["title"].toString()));
  field("CFBundlePackageType", "APPL");
  field("CFBundleVersion", "2");
  // Only accept intentional drops. Never become the default application.
  xml.writeTextElement("key", "CFBundleDocumentTypes");
  xml.writeStartElement("array");
  xml.writeStartElement("dict");
  field("CFBundleTypeName", "Send to Windows");
  field("CFBundleTypeRole", "Viewer");
  field("LSHandlerRank", "None");
  xml.writeTextElement("key", "LSItemContentTypes");
  xml.writeStartElement("array");
  xml.writeTextElement("string", "public.data");
  xml.writeTextElement("string", "public.folder");
  xml.writeEndElement();
  xml.writeEndElement();
  xml.writeEndElement();
  if (icon)
    field("CFBundleIconFile", "App.icns");
  xml.writeTextElement("key", "LSUIElement");
  xml.writeEmptyElement("true");
  xml.writeEndElement();
  xml.writeEndElement();
  xml.writeEndDocument();
  return data;
}
constexpr auto target = "/Contents/Resources/Target.zplnk";
} // namespace

QString Viewer::shortcutRoot() const {
#ifdef ZP_VIEWER_BINARY
  if (!bundles.isValid())
    return {};
  auto parent = bundles.filePath("Applications");
#else
  auto parent = QDir::home().filePath("Applications");
#endif
  for (const QString &dir : {parent, parent + "/Zephpane"}) {
    QFileInfo f(dir);
    if (f.isSymLink() || (f.exists() && (!ordinary(f) || !f.isDir())))
      return {};
  }
  return parent + "/Zephpane";
}
QString Viewer::shortcutFile(QString key) const {
  if (!valid(key))
    return {};
  auto row = settings.value("shortcuts/" + key).toMap();
  auto dev = row["device"].toString(), app = row["app"].toString();
  if (!valid(dev) || !valid(app) || row["key"].toString() != key ||
      token(dev + ":" + app) != key)
    return {};
  auto root = shortcutRoot();
  if (root.isEmpty())
    return {};
  return root + "/" + filename(row) + target;
}
bool Viewer::validShortcut(QString key) const {
  const auto path = shortcutFile(key);
  if (path.isEmpty())
    return false;
  const auto row = settings.value("shortcuts/" + key).toMap();
  const auto root = QFileInfo(shortcutRoot()).canonicalFilePath();
  const QFileInfo marker(path);
  if (root.isEmpty() || !ordinary(marker) || !marker.isFile() ||
      marker.size() > 256 ||
      marker.canonicalFilePath() != root + "/" + filename(row) + target)
    return false;
  QFile f(path);
  return f.open(QIODevice::ReadOnly) && f.read(257) == content(row);
}

// A pinned app is scoped to the exact connection identity which created
// it. Never map by device name, current IP, or even a different valid grant
// for the same PC. A service shortcut requires a matching live receipt.
QVariantMap Viewer::shortcutAccount(QString dev) const {
  if (!selfHosted() || !valid(dev))
    return {};
  const auto devices = accountInfo.value("devices").toList();
  for (const auto &entry : devices) {
    const auto row = entry.toMap();
    const auto key = accountKey(row.value("public_key").toString());
    if (key.isEmpty() || token("service:" + accountDomain + ":" + key) != dev ||
        accountReceipt(row.value("binding").toString(), key).isEmpty())
      continue;
    if (currentAccountTarget({{"op", "connect"}, {"host", row.value("device")},
                              {"key", row.value("public_key")}}))
      return row;
  }
  return {};
}

QString Viewer::connectShortcut(QString key, bool documents) {
  if (!validShortcut(key))
    return "missing";
  if (singleAgent() || (busy() && !idleLobby()))
    return "pending";
  auto dev = settings.value("shortcuts/" + key).toMap().value("device").toString();
  const auto remote = shortcutAccount(dev);
  if (!remote.isEmpty()) {
    if (!idleLobby())
      return "pending";
    if (documents && !accountExtended)
      return "extended";
    connectHome(remote.value("binding").toString(), {}, "service", false,
                "standard", documents);
  } else if (settings.contains("devices/" + dev)) {
    connectDevice(dev, false, "standard", documents);
  } else {
    return "offline";
  }
  // An idle account lobby also counts as busy. Only report a start when
  // the actual device connection has begun.
  return opening() && !expectedKey.isEmpty() ? "pair" : "offline";
}

QVariantList Viewer::shortcuts() const {
  QVariantList out;
  for (auto &entry : settings.allKeys()) {
    if (!entry.startsWith("shortcuts/"))
      continue;
    auto row = settings.value(entry).toMap();
    QString key = entry.mid(10);
    auto path = shortcutFile(key);
    if (path.isEmpty())
      continue;
    QString dev = row["device"].toString();
    row["title"] = label(row["title"].toString());
    row["deviceName"] =
        settings.value("devices/" + dev)
            .toMap()
            .value("name", "Windows · " + dev.left(4).toUpper());
    const auto remote = shortcutAccount(dev);
    if (!remote.isEmpty()) {
      const auto binding = remote.value("binding").toString();
      auto custom = settings.value("serviceCards/" + binding).toMap();
      auto name = custom.value("label").toString();
      if (name.isEmpty())
        name = remote.value("name").toString();
      if (!name.isEmpty())
        row["deviceName"] = label(name);
    }
    row["exists"] = ordinary(QFileInfo(path));
    row.remove("app");
    out.append(row);
  }
  return out;
}
QString Viewer::createShortcut(QString app) {
  if (!connected() || !isFusion || hiddenView || !(rights & zeph::Fusion) ||
      !apps.contains(app) || app.isEmpty() || device.isEmpty())
    return {};
  const auto dev = deviceKey(), hash = token(app),
             key = token(dev + ":" + hash);
  const auto title = label(apps.value(app)["title"].toString());
  const QVariantMap row{
      {"title", title}, {"key", key}, {"device", dev}, {"app", hash}};
  QString root = shortcutRoot();
  if (root.isEmpty() || !QDir().mkpath(root) || !ordinary(QFileInfo(root)))
    return {};
  if (settings.contains("shortcuts/" + key)) {
    auto path = shortcutFile(key);
    if (path.isEmpty())
      return {};
    if (QFileInfo::exists(path))
      return key;
  }
  auto path = root + "/" + filename(row);
  if (QFileInfo(path).exists() || QFileInfo(path).isSymLink())
    return {};
  QTemporaryDir staging(root + "/.creating-XXXXXX");
  if (!staging.isValid())
    return {};
  auto bundle = staging.filePath("Zephpane.app");
  auto contents = bundle + "/Contents";
  auto launcher = QCoreApplication::applicationDirPath() + "/ZephpaneShortcut";
  QFile viewer(QCoreApplication::applicationFilePath());
  QCryptographicHash sha(QCryptographicHash::Sha256);
  if (!viewer.open(QIODevice::ReadOnly) || !sha.addData(&viewer))
    return {};
  auto icon = iconFor(icons.value(app));
  if (!QDir().mkpath(contents + "/MacOS") ||
      !QDir().mkpath(contents + "/Resources") ||
      !QFile::copy(launcher, contents + "/MacOS/ZephpaneShortcut") ||
      !store(contents + "/Info.plist", info(row, !icon.isEmpty())) ||
      !store(bundle + target, content(row)) ||
      !store(contents + "/Resources/Viewer.sha256", sha.result()) ||
      (!icon.isEmpty() && !store(contents + "/Resources/App.icns", icon)) ||
      QProcess::execute("/usr/bin/codesign",
                        {"--force", "--sign", "-", bundle}) != 0 ||
      QProcess::execute("/usr/bin/codesign",
                        {"--verify", "--strict", bundle}) != 0 ||
      !QDir().rename(bundle, path))
    return {};
  settings.setValue("shortcuts/" + key, row);
  settings.sync();
  emit shortcutsChanged();
  return key;
}
bool Viewer::removeShortcut(QString key) {
  auto path = shortcutFile(key);
  if (path.isEmpty())
    return false;
  auto base = path.chopped(qstrlen(target));
  const auto stored = settings.value("shortcuts/" + key).toMap();
  if (QFileInfo(base).isSymLink())
    return false;
  if (QFileInfo::exists(base)) {
    for (auto &part : QStringList{base, base + "/Contents",
                                  base + "/Contents/Resources", path})
      if (!ordinary(QFileInfo(part)))
        return false;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.read(256) != content(stored))
      return false;
#ifdef ZP_VIEWER_BINARY
    if (!base.startsWith(bundles.path() + "/Applications/Zephpane/") ||
        !QDir(base).removeRecursively())
      return false;
#else
    if (!QFile::moveToTrash(base))
      return false;
#endif
  }
  settings.remove("shortcuts/" + key);
  emit shortcutsChanged();
  return true;
}
bool Viewer::requestShortcut(QString file, QList<QUrl> documents) {
  // A file-open event is untrusted. No reading the supplied path. Resolve
  // existing local records first, then ask before any network or app action.
  for (auto record : shortcuts()) {
    auto row = record.toMap();
    auto key = row["key"].toString();
    auto path = shortcutFile(key);
    if (!row["exists"].toBool())
      continue;
    // Launch Services resolves system aliases such as /var -> /private/var.
    // Derive the other exact spelling only from our trusted enclosing root.
    // Never canonicalize or read a file suggested by a third party.
    const auto root = QFileInfo(shortcutRoot()).canonicalFilePath();
    const auto expected = root + "/" + filename(row) + target;
    if (root.isEmpty() || (file != path && file != expected))
      continue;
    if (!validShortcut(key))
      return false;
    if (!documents.isEmpty()) {
      if (!connected())
        return documentCenter.offerShortcut(row, std::move(documents));
      const auto saved = settings.value("shortcuts/" + key).toMap();
      const QString app = saved["app"].toString();
      return documentCenter.inspect(std::move(documents), app,
                                    saved["device"].toString());
    }
    emit showWorkspace(0);
    emit shortcutRequested(key);
    return true;
  }
  return false;
}
QString Viewer::openShortcut(QString key) {
  if (!connected())
    return connectShortcut(key, false);
  if (!validShortcut(key))
    return "missing";
  const auto row = settings.value("shortcuts/" + key).toMap();
  QString dev = row["device"].toString();
  if (dev != deviceKey())
    return "different";
  if (!(rights & zeph::Fusion) || hiddenView || isPreview || suspended)
    return "blocked";
  if (!isFusion) {
    switchMode();
    return "fusion";
  }
  QVariantMap fallback;
  for (auto record : entries()) {
    auto item = record.toMap();
    if (token(item["app"].toString()) != row["app"].toString())
      continue;
    if (item["open"].toBool() && !item["owner"].toInt()) {
      selectEntry(item);
      return "open";
    }
    if (!item["open"].toBool() && (rights & zeph::Launch))
      fallback = item;
  }
  if (!fallback.isEmpty()) {
    selectEntry(fallback);
    return "launch";
  }
  return "denied";
}
