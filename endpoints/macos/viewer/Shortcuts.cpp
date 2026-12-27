#include "Viewer.h"
#include "DocumentKinds.h"
#include "policy.h"
#include "trust.h"
#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFutureWatcher>
#include <QImage>
#include <QPromise>
#include <QThreadPool>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QXmlStreamWriter>
#include <CommonCrypto/CommonDigest.h>
#include <unistd.h>
#include <stdio.h>
#include <sys/stat.h>

QStringList finderTypes(const QStringList &extensions);
void registerFinderShortcut(const QString &path);
bool consumeFinderOpen(const QString &bundle, const QString &key, const QString &file);

namespace {
using zeph::document::extensions;
using zeph::document::profileFor;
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
QString label(QString name, bool legacy = false) {
  // Never let a document title, slash or a bidi control form a path.
  QString result;
  for (QChar c : name.simplified()) {
    if (result.size() >= 36)
      break;
    if (c.isLetterOrNumber() || c == '-' || c == ' ' || c == '_' ||
        (!legacy && (QStringLiteral("+()&[]").contains(c) ||
                     (c == '.' && !result.isEmpty() && !result.endsWith('.')))))
      result += c;
  }
  return result.trimmed().isEmpty()
             ? QStringLiteral("Windows")
             : result.trimmed().normalized(QString::NormalizationForm_D);
}
QString displayTitle(const QVariantMap &row) {
  return label(row["title"].toString()) + QStringLiteral(" · ") +
         label(row["machine"].toString());
}
QString filename(const QVariantMap &row) {
  // Read old launchers at their original path until a verified upgrade.
  if (!row.contains("machine"))
    return label(row["title"].toString(), true) + QStringLiteral(" · ") +
           row["key"].toString().left(10) + ".app";
  return displayTitle(row) + ".app";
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
  const auto name = displayTitle(row);
  field("CFBundleName", name);
  field("CFBundleDisplayName", name);
  field("CFBundlePackageType", "APPL");
  field("CFBundleVersion", QString::number(row.value("revision", 4).toInt()));
  xml.writeTextElement("key", "CFBundleDocumentTypes");
  xml.writeStartElement("array");
  const auto types = finderTypes(row.value("links").toStringList());
  if (!types.isEmpty()) {
    xml.writeStartElement("dict");
    field("CFBundleTypeName", name);
    field("CFBundleTypeRole", "Viewer");
    field("LSHandlerRank", "Alternate");
    xml.writeTextElement("key", "LSItemContentTypes");
    xml.writeStartElement("array");
    for (const auto &type : types)
      xml.writeTextElement("string", type);
    xml.writeEndElement();
    xml.writeEndElement();
  }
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
  xml.writeTextElement("key", "ZephpaneOpenExtensions");
  xml.writeStartElement("array");
  for (const auto &ext : row.value("links").toStringList())
    if (!zeph::document::solution(ext)) xml.writeTextElement("string", ext);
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

// Match the exact executable checked by the Finder launcher in Shortcut.mm.
// Only the current viewer is hashed, once per process, never a path supplied
// by a shortcut or a file-open event.
QByteArray viewerFingerprint(const QString &viewerFile) {
  static const QByteArray digest = [&viewerFile]() -> QByteArray {
    QFile viewer(viewerFile);
    if (!viewer.open(QIODevice::ReadOnly))
      return {};
    const auto size = viewer.size();
    if (size <= 0 || size > 256 * 1024 * 1024)
      return {};
    const auto *bytes = viewer.map(0, size);
    if (!bytes)
      return {};
    unsigned char result[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(bytes, CC_LONG(size), result);
    return QByteArray(reinterpret_cast<const char *>(result), sizeof(result));
  }();
  return digest;
}

enum class ShortcutBuild { Invalid, Current, Other };
// Call only after the marker and its enclosing path passed validShortcut().
ShortcutBuild shortcutBuild(const QString &marker) {
  const QFileInfo file(QFileInfo(marker).dir().filePath("Viewer.sha256"));
  if (!ordinary(file) || !file.isFile() || file.size() != CC_SHA256_DIGEST_LENGTH)
    return ShortcutBuild::Invalid;
  QFile binding(file.filePath());
  if (!binding.open(QIODevice::ReadOnly))
    return ShortcutBuild::Invalid;
  const auto stored = binding.read(CC_SHA256_DIGEST_LENGTH + 1);
  const auto current = viewerFingerprint(QCoreApplication::applicationFilePath());
  if (current.isEmpty() || stored.size() != current.size())
    return ShortcutBuild::Invalid;
  return stored == current ? ShortcutBuild::Current : ShortcutBuild::Other;
}

// The worker only receives a snapshot of the inputs. It never sees the
// Viewer, its settings, a peer, or the final destination.
bool sign(const QStringList &arguments) {
  QProcess process;
  process.start("/usr/bin/codesign", arguments);
  if (!process.waitForFinished(8000)) {
    if (process.state() != QProcess::NotRunning)
      process.kill();
    return false;
  }
  return process.exitStatus() == QProcess::NormalExit && !process.exitCode();
}
bool prepareShortcut(const QString &bundle, const QVariantMap &row,
                     const QString &viewerFile, const QString &launcher,
                     const QString &image) {
  const auto contents = bundle + "/Contents";
  const auto digest = viewerFingerprint(viewerFile);
  if (digest.isEmpty())
    return false;
  const auto icon = iconFor(image);
  // Only create children of the existing temporary directory. A cancelled
  // or destroyed test profile must not be recreated by a finishing worker.
  return QDir().mkdir(bundle) && QDir().mkdir(contents) &&
         QDir().mkdir(contents + "/MacOS") && QDir().mkdir(contents + "/Resources") &&
         QFile::copy(launcher, contents + "/MacOS/ZephpaneShortcut") &&
         store(contents + "/Info.plist", info(row, !icon.isEmpty())) &&
         store(bundle + target, content(row)) &&
         store(contents + "/Resources/Viewer.sha256", digest) &&
         (icon.isEmpty() || store(contents + "/Resources/App.icns", icon)) &&
         sign({"--force", "--sign", "-", bundle}) &&
         sign({"--verify", "--strict", bundle});
}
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

bool Viewer::savedDocumentAccess(const QString &dev) const {
  if (!valid(dev) || !prefs.value("rememberDevices").toBool()) return false;
  const auto remote = shortcutAccount(dev);
  QVariantMap saved;
  if (!remote.isEmpty()) {
    if (!accountInfo.value("personalDevices").toBool()) return false;
    saved = accountReceipt(remote.value("binding").toString(),
                           accountKey(remote.value("public_key").toString()));
  } else {
    if (!prefs.value("lanKey").toBool()) return false;
    saved = settings.value("devices/" + dev).toMap();
    const auto identity = saved.value("publicKey").toString();
    if (saved.value("key") != dev || !zeph::deviceId(identity.toStdString()) ||
        token("lan:" + identity) != dev || saved.value("keyHint").toString().isEmpty() ||
        !saved.value("profile").toString().isEmpty()) return false;
  }
  return activeTrust(saved, zeph::utcSeconds()) && saved.value("personal").toBool() &&
         zeph::granted(saved.value("trustScope").toUInt(),
                       zeph::Fusion | zeph::Launch | zeph::Input | zeph::FileReceive);
}

QString Viewer::connectShortcut(QString key, bool documents) {
  if (!validShortcut(key))
    return "missing";
  const auto shortcut = settings.value("shortcuts/" + key).toMap();
  return connectSavedApp(shortcut.value("device").toString(), shortcut.value("app").toString(), documents);
}
QString Viewer::connectSavedApp(const QString &dev, const QString &appToken, bool documents) {
  if (!valid(dev) || !valid(appToken)) return "missing";
  if (singleAgent() || (busy() && !idleLobby())) return "pending";
  const auto remote = shortcutAccount(dev);
  const auto layout = remote.isEmpty() ? QString() :
      linkedPresentation(remote.value("binding").toString(), accountKey(remote.value("public_key").toString()));
  const auto path = "apps/" + (layout.isEmpty() ? dev : layout) + "/" + appToken + "/launchView";
  auto view = settings.value(path).toString();
  if (view != "hd" && view != "standard") {
    // Inherit the device's fusion choice without changing the shortcut's
    // pinned identity or opening a desktop behind an application.
    view = "standard";
    const auto binding = remote.value("binding").toString();
    for (const auto &card : menuDevices(true)) {
      if (card.profile != dev &&
          (binding.isEmpty() || card.id.section('/', 0, 0) != binding)) continue;
      if (card.hd) view = "hd";
      break;
    }
  }
  // Personal devices can already receive documents. Use the same connection
  // as the device card. Other grants still need the attended file request.
  const bool requestFiles = documents && !savedDocumentAccess(dev);
  if (!remote.isEmpty()) {
    if (!idleLobby())
      return "pending";
    if (requestFiles && !accountExtended)
      return "extended";
    connectHome(remote.value("binding").toString(), {}, "service", false,
                view, requestFiles);
  } else if (settings.contains("devices/" + dev)) {
    connectDevice(dev, false, view, requestFiles);
  } else {
    return "offline";
  }
  // An idle account lobby also counts as busy. Only report a start when
  // the actual device connection has begun.
  return opening() && !expectedKey.isEmpty() ? "pair" : "offline";
}

// An explicit selection in the shelf may use an app from the current
// catalog. Keep the saved shortcut and all file actions on their own route.
QString Viewer::linkedShortcutApp(const QVariantMap &row) const {
  if (!personalControl() || !confirmedPair || !persistentKey || oneTimePair ||
      !isFusion || isPreview || hiddenView || suspended || onSecureDesktop || desktopPause ||
      !zeph::granted(rights, zeph::Input | zeph::Fusion | zeph::Launch)) return {};
  const auto dev = row.value("device").toString();
  if (!valid(dev) || dev == deviceKey()) return {};
  if (selfHosted()) {
    if (accountExtended || dev != presentationLan) return {};
    const auto link = verifiedPair(dev, expectedBinding);
    if (!link || link->remoteGrant.value("publicKey") != peerKey ||
        link->remoteGrant.value("profile") != accountDomain ||
        link->remoteGrant.value("keyHint") != keyHint) return {};
  } else {
    if (!alternate || !lobby || lobby.retry || lobby.extended ||
        alternate->lan != deviceKey() || alternate->localGrant.value("publicKey") != peerKey ||
        alternate->localGrant.value("keyHint") != keyHint ||
        alternate->remoteGrant.value("profile") != lobby.domain ||
        alternate->remoteGrant.value("keyHint") != lobby.hint ||
        dev != token("service:" + lobby.domain + ":" + alternate->remoteGrant.value("publicKey").toString()) ||
        alternate != verifiedPair(alternate->lan, alternate->binding)) return {};
  }
  for (auto it = apps.cbegin(); it != apps.cend(); ++it)
    if (it.value()["launchable"].toBool() && token(it.key()) == row.value("app") &&
        label(it.value()["title"].toString()) == row.value("title").toString())
      return it.key();
  return {};
}
QString Viewer::shortcutChoice(const QString &key) const {
  return token(key + ":" + deviceKey() + ":" + QString::number(epoch) + ":" +
               QString::number(viewerGeneration));
}
bool Viewer::openShortcutHere(QString key, QString choice) {
  if (choice != shortcutChoice(key) || !validShortcut(key) || !work.name.isEmpty() ||
      !libraryRequest.app.isEmpty() || launchOp || documentCenter.requestingFiles()) return false;
  const auto app = linkedShortcutApp(settings.value("shortcuts/" + key).toMap());
  if (app.isEmpty()) return false;
  int id = 0;
  for (const auto &item : entries()) {
    const auto entry = item.toMap();
    if (entry["app"] == app && entry["open"].toBool() && !entry["owner"].toInt()) {
      id = entry["id"].toInt();
      break;
    }
  }
  selectEntry({{"app", app}, {"id", appOpenTarget(app, id)}});
  return true;
}
QVariantList Viewer::shortcuts() const {
  QVariantList out;
  QHash<QString, QString> liveProfiles;
  if (personalControl() && !oneTimePair && isFusion && !hiddenView) {
    for (auto it = apps.cbegin(); it != apps.cend(); ++it) {
      const auto profile = profileFor(it.value());
      if (!profile.isEmpty()) liveProfiles.insert(token(it.key()), profile);
    }
  }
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
    const auto local = settings.value("devices/" + dev).toMap();
    row["deviceName"] = local.value("name", "Windows · " + dev.left(4).toUpper());
    const auto linked = linkedCard(dev, local);
    if (!linked.isEmpty())
      row["deviceName"] = settings.value("serviceCards/" + linked).toMap().value("label", row["deviceName"]);
    const auto remote = shortcutAccount(dev);
    const auto grant = remote.isEmpty() ? settings.value("devices/" + dev).toMap()
        : accountReceipt(remote.value("binding").toString(), accountKey(remote.value("public_key").toString()));
    row["direct"] = grant.value("personal").toBool() &&
        zeph::granted(grant.value("trustScope").toUInt(), zeph::Input | zeph::Launch | zeph::Fusion);
    if (!remote.isEmpty()) {
      const auto binding = remote.value("binding").toString();
      auto custom = settings.value("serviceCards/" + binding).toMap();
      auto name = custom.value("label").toString();
      if (name.isEmpty())
        name = remote.value("name").toString();
      if (!name.isEmpty())
        row["deviceName"] = label(name);
    }
    const auto build = validShortcut(key) ? shortcutBuild(path) : ShortcutBuild::Invalid;
    const auto live = dev == deviceKey() ? liveProfiles.value(row.value("app").toString()) : QString{};
    const bool typesChanged = build == ShortcutBuild::Current && !live.isEmpty() &&
                              live != row.value("profile").toString();
    row["exists"] = build != ShortcutBuild::Invalid;
    row["typesChanged"] = typesChanged;
    const bool rename = !row.contains("machine") ||
        (dev == deviceKey() && connected() && label(deviceName()) != label(row["machine"].toString()));
    row["outdated"] = build == ShortcutBuild::Other || typesChanged || rename;
    row["currentChoice"] = build == ShortcutBuild::Current && !linkedShortcutApp(row).isEmpty()
                            ? shortcutChoice(key) : QString();
    row["extensions"] = shortcutTypes(row);
    const QFileInfo bundle(path.chopped(qstrlen(target)));
    row["repairable"] = build == ShortcutBuild::Other || typesChanged || rename ||
                        (!bundle.exists() && !bundle.isSymLink());
    row.remove("app");
    out.append(row);
  }
  return out;
}
QString Viewer::shortcutKey(const QString &app) const {
  return token(deviceKey() + ":" + token(app));
}
QString Viewer::createShortcut(QString app) {
  if (!connected() || !isFusion || hiddenView || !(rights & zeph::Fusion) ||
      !apps.contains(app) || app.isEmpty() || device.isEmpty())
    return {};
  const auto dev = deviceKey(), hash = token(app), key = shortcutKey(app);
  if (creatingShortcut())
    return creatingKey == key ? key : QString{};
  const auto title = label(apps.value(app)["title"].toString());
  const QVariantMap row{
      {"title", title}, {"key", key}, {"device", dev}, {"app", hash},
      {"machine", deviceName()}, {"pinned", true}, {"links", QStringList{}},
      {"profile", profileFor(apps.value(app))}};
  QString root = shortcutRoot();
  if (root.isEmpty() || !QDir().mkpath(root) || !ordinary(QFileInfo(root)))
    return {};
  if (settings.contains("shortcuts/" + key)) {
    auto path = shortcutFile(key);
    if (path.isEmpty())
      return {};
    if (QFileInfo::exists(path)) {
      if (!validShortcut(key))
        return {};
      const auto build = shortcutBuild(path);
      if (build == ShortcutBuild::Current &&
          (!personalControl() || oneTimePair || row["profile"].toString().isEmpty() ||
           row["profile"] == settings.value("shortcuts/" + key).toMap().value("profile"))) {
        // Independently pinning a Finder shortcut must keep its launcher
        // alive after the last type is removed from Open With.
        auto prior = settings.value("shortcuts/" + key).toMap();
        if (!prior.value("pinned").toBool()) {
          prior["pinned"] = true;
          settings.setValue("shortcuts/" + key, prior);
          emit shortcutsChanged();
        }
        return key;
      }
      // Updating a shortcut is a distinct action in the management sheet.
      emit shortcutsChanged();
      emit shortcutRequested(key);
      return {};
    }
  }
  return saveShortcut(row, app, false);
}

bool Viewer::revealShortcut(QString key) {
  const auto root = shortcutRoot();
  if (root.isEmpty() || !ordinary(QFileInfo(root)) ||
      (!key.isEmpty() && !validShortcut(key)))
    return false;
#ifdef ZP_VIEWER_BINARY
  return root.startsWith(bundles.path() + "/Applications/");
#else
  // Only reveal a known local path. Never launch a bundle supplied by a peer.
  QStringList args;
  if (key.isEmpty())
    args << root;
  else
    args << "-R" << shortcutFile(key).chopped(qstrlen(target));
  return QProcess::startDetached("/usr/bin/open", args);
#endif
}

void Viewer::refreshFinderShortcuts() {
  if (creatingShortcut() || !personalControl() || oneTimePair || onSecureDesktop ||
      desktopPause || deviceName().isEmpty()) return;
  const auto dev = deviceKey(), machine = deviceName();
  const auto generation = epoch;
  QMap<QString, QVariantMap> changes;
  // Refresh only verified, existing Finder entries of this PC. Never bring
  // back a deleted launcher, edit Dock-only pins, or add new associations.
  for (const auto &entry : settings.allKeys()) {
    if (!entry.startsWith("shortcuts/")) continue;
    const auto key = entry.sliced(10);
    auto row = settings.value(entry).toMap();
    if (row["device"] != dev || !validShortcut(key)) continue;
    const auto links = shortcutTypes(row);
    if (links.isEmpty()) continue;
    const auto build = shortcutBuild(shortcutFile(key));
    if (build == ShortcutBuild::Invalid ||
        (build == ShortcutBuild::Current && row.value("machine") == machine &&
         row.contains("links"))) continue;
    if (!row.contains("pinned")) row["pinned"] = false;
    row["links"] = links;
    row["machine"] = machine;
    changes.insert(key, row);
  }
  if (!changes.isEmpty())
    publishShortcuts(changes, [this, dev, machine, generation] {
      return personalControl() && !oneTimePair && !onSecureDesktop && !desktopPause &&
             epoch == generation && deviceKey() == dev && deviceName() == machine;
    }, [] {});
}

bool Viewer::repairShortcut(QString key, bool updateOnly) {
  if (creatingShortcut() || shortcutFile(key).isEmpty())
    return false;
  // No network operation. Reuse the stored device and app identifiers, even
  // when a different PC is connected. Check live permissions at launch time.
  auto row = settings.value("shortcuts/" + key).toMap();
  const auto links = shortcutTypes(row);
  if (!row.contains("pinned")) row["pinned"] = links.isEmpty();
  row["links"] = links;
  if (connected() && row["device"] == deviceKey())
    row["machine"] = deviceName();
  else if (!row.contains("machine")) {
    for (const auto &entry : shortcuts())
      if (entry.toMap().value("key") == key) row["machine"] = entry.toMap().value("deviceName");
  }
  QString app;
  if (connected() && row["device"] == deviceKey())
    for (auto it = apps.cbegin(); it != apps.cend(); ++it)
      if (token(it.key()) == row["app"]) {
        app = it.key();
        row["profile"] = profileFor(it.value());
        break;
      }
  return saveShortcut(row, app, true, updateOnly) == key;
}

QStringList Viewer::shortcutTypes(const QVariantMap &row) const {
  if (row.contains("links")) return row.value("links").toStringList();
  // Old bundles advertised a whole application profile. Carry over only
  // types the user actually paired with this app on this device.
  QStringList result;
  const auto prefix = "documents/" + row.value("device").toString() + "/";
  for (const auto &ext : extensions(row.value("profile").toString())) {
    auto rule = settings.value(prefix + ext).toMap();
    if (rule.value("handler").toString().left(32) == row.value("app"))
      result.append(ext);
  }
  return result;
}

QString Viewer::saveShortcut(const QVariantMap &row, const QString &app, bool repairing, bool updateOnly) {
  const auto key = row["key"].toString(), dev = row["device"].toString();
  const auto path = shortcutFile(key);
  const auto prior = settings.value("shortcuts/" + key).toMap();
  const bool exists = !path.isEmpty() && QFileInfo::exists(path);
  if (updateOnly && !exists) return {};
  const bool refresh = !app.isEmpty() && !row["profile"].toString().isEmpty() &&
                       row["profile"] != prior.value("profile");
  if (exists && (!repairing || !validShortcut(key) ||
      (shortcutBuild(path) == ShortcutBuild::Current && filename(row) == filename(prior) &&
       (!refresh || !personalControl() || oneTimePair)))) return {};
  const auto session = keyRequest;
  const auto generation = epoch;
  auto valid = [this, repairing, session, generation, dev, app, refresh, row] {
    if (repairing && !refresh) return true;
    if (session != keyRequest || generation != epoch || !connected() || deviceKey() != dev ||
        !isFusion || hiddenView || !(rights & zeph::Fusion) || !apps.contains(app)) return false;
    return !repairing || (personalControl() && !oneTimePair &&
                          profileFor(apps.value(app)) == row.value("profile"));
  };
  return publishShortcuts({{key, row}}, valid, [] {}) ? key : QString{};
}

// A rule can move a suffix between two apps. Sign both replacements before
// moving either existing bundle. If a path or the rule changed, roll back
// the whole change without touching any unrecognised file.
bool Viewer::publishShortcuts(QMap<QString, QVariantMap> changes,
                              std::function<bool()> current, std::function<void()> commit) {
  const auto root = shortcutRoot();
  if (creatingShortcut() || changes.isEmpty() || root.isEmpty() || !QDir().mkpath(root) ||
      !ordinary(QFileInfo(root))) return false;
  auto temp = std::make_shared<QTemporaryDir>(root + "/.creating-XXXXXX");
  if (!temp->isValid()) return false;
  struct Job {
    QString key, oldPath, output, input, backup, image;
    QVariant prior;
    QVariantMap row;
    struct stat original{};
    bool exists{};
  };
  QList<Job> jobs;
  for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
    Job j;
    j.key = it.key();
    if (!valid(j.key)) return false;
    j.prior = settings.value("shortcuts/" + j.key);
    const auto prior = j.prior.toMap();
    j.row = it.value();
    if (j.prior.isValid()) {
      auto marker = shortcutFile(j.key);
      if (marker.isEmpty()) return false;
      j.oldPath = marker.chopped(qstrlen(target));
      j.exists = ::lstat(QFile::encodeName(j.oldPath).constData(), &j.original) == 0;
      if (j.exists && (!S_ISDIR(j.original.st_mode) || !validShortcut(j.key) ||
                       shortcutBuild(marker) == ShortcutBuild::Invalid)) return false;
    }
    if (!j.row.isEmpty()) {
      const auto dev = j.row["device"].toString(), hash = j.row["app"].toString();
      if (!valid(dev) || !valid(hash) || j.key != token(dev + ":" + hash) ||
          j.row["key"] != j.key || !j.row.contains("machine")) return false;
      j.row["revision"] = qMax(3, prior.value("revision").toInt()) + 1;
      j.output = root + "/" + filename(j.row);
      const QFileInfo out(j.output);
      if (j.output != j.oldPath && (out.exists() || out.isSymLink())) return false;
      j.input = temp->filePath(j.key + ".app");
      if (dev == deviceKey())
        for (auto app = apps.cbegin(); app != apps.cend(); ++app)
          if (token(app.key()) == hash) { j.image = icons.value(app.key()); break; }
    }
    j.backup = temp->filePath(j.key + ".previous");
    jobs.append(j);
  }
  auto *watcher = new QFutureWatcher<bool>(this);
  connect(watcher, &QFutureWatcher<bool>::finished, this,
          [this, watcher, temp, root, jobs, current, commit] {
    bool ok = !watcher->isCanceled() && watcher->result() && current() && root == shortcutRoot() &&
              ordinary(QFileInfo(root)) && ordinary(QFileInfo(temp->path()));
    watcher->deleteLater();
    for (const auto &job : jobs) {
      if (!ok || settings.value("shortcuts/" + job.key) != job.prior) { ok = false; break; }
      if (!job.exists) continue;
      struct stat now{};
      ok = validShortcut(job.key) && ::lstat(QFile::encodeName(job.oldPath).constData(), &now) == 0 &&
           now.st_dev == job.original.st_dev && now.st_ino == job.original.st_ino;
    }
    struct Move { QString from, to; unsigned flags; };
    QList<Move> done;
    auto move = [&](const QString &from, const QString &to, unsigned flags = RENAME_EXCL) {
      if (!ok) return;
      ok = ::renamex_np(QFile::encodeName(from).constData(), QFile::encodeName(to).constData(), flags) == 0;
      if (ok) done.prepend({to, from, flags});
    };
    for (const auto &job : jobs) {
      if (job.exists && job.output == job.oldPath) {
        move(job.input, job.output, RENAME_SWAP);
      } else {
        if (job.exists) move(job.oldPath, job.backup);
        if (!job.output.isEmpty()) move(job.input, job.output);
      }
    }
    if (!ok) {
      for (const auto &undo : done)
        if (::renamex_np(QFile::encodeName(undo.from).constData(),
                         QFile::encodeName(undo.to).constData(), undo.flags) != 0)
          temp->setAutoRemove(false);
    } else {
      for (const auto &job : jobs) {
        if (job.row.isEmpty()) settings.remove("shortcuts/" + job.key);
        else settings.setValue("shortcuts/" + job.key, job.row);
#ifndef ZP_VIEWER_BINARY
        if (job.exists && !QFile::moveToTrash(job.output == job.oldPath ? job.input : job.backup))
          temp->setAutoRemove(false);
#endif
      }
      commit();
      settings.sync();
      for (const auto &job : jobs)
        if (!job.output.isEmpty()) registerFinderShortcut(job.output);
      emit shortcutsChanged();
    }
    creatingKey.clear();
    emit shortcutBusyChanged();
    emit shortcutFinished(ok);
  });
  QPromise<bool> promise;
  promise.start();
  watcher->setFuture(promise.future());
  creatingKey = jobs.first().key;
  emit shortcutBusyChanged();
  const auto viewerFile = QCoreApplication::applicationFilePath();
  const auto launcher = QCoreApplication::applicationDirPath() + "/ZephpaneShortcut";
  QThreadPool::globalInstance()->start(
      [promise = std::move(promise), temp, jobs, viewerFile, launcher]() mutable {
        bool ok = temp->isValid();
        for (const auto &j : jobs)
          if (ok && !j.row.isEmpty())
            ok = prepareShortcut(j.input, j.row, viewerFile, launcher, j.image);
        promise.addResult(ok);
        promise.finish();
      });
  return true;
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
bool Viewer::requestShortcut(QString file, QList<QUrl> documents, bool confirmed) {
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
      const auto saved = settings.value("shortcuts/" + key).toMap();
      const auto ext = documents.front().fileName().section('.', -1).toLower();
      // Consume even when the preference changed during launch. A later
      // event for the same path must not reuse an earlier app's receipt.
      const bool explicitOpen = documents.size() == 1 &&
          (confirmed || consumeFinderOpen(path.chopped(qstrlen(target)), key, documents.front().toLocalFile()));
      const bool direct = explicitOpen && !zeph::document::solution(ext) &&
          shortcutBuild(path) == ShortcutBuild::Current &&
          saved.value("links").toStringList().contains(ext);
      if (!connected() || (!isFusion && documentCenter.canSwitchForReview(row["device"].toString())))
        return documentCenter.offerShortcut(row, std::move(documents), direct);
      const QString app = saved["app"].toString();
      return documentCenter.inspect(std::move(documents), app, saved["device"].toString(),
          direct ? DocumentCenter::Delivery::Finder : DocumentCenter::Delivery::Review);
    }
    emit showWorkspace(0);
    emit shortcutRequested(key);
    return true;
  }
  return false;
}
bool Viewer::matchesLaunchShortcut(const QString &app) const {
  const auto &key = libraryRequest.shortcut;
  if (!validShortcut(key)) return false;
  const auto row = settings.value("shortcuts/" + key).toMap();
  return row.value("device").toString() == deviceKey() && row.value("app").toString() == token(app) &&
         row.value("title").toString() == libraryRequest.title &&
         label(apps.value(app)["title"].toString()) == libraryRequest.title;
}
QString Viewer::openShortcut(QString key, bool openAfterConnect) {
  if (!validShortcut(key))
    return "missing";
  const auto row = settings.value("shortcuts/" + key).toMap();
  QString dev = row["device"].toString();
  // Only the button in the shelf may queue a launch. A Finder marker or
  // document-open event alone never gets here. Bind this single click to
  // the saved route, then check the actual grant and fresh catalog again.
  const auto queue = [&] {
    libraryRequest = {dev, row.value("app").toString(), row.value("title").toString(),
                      QDeadlineTimer(30000), key};
    emit libraryRequestChanged();
    return QStringLiteral("queued");
  };
  if (!work.name.isEmpty() || !libraryRequest.app.isEmpty() || launchOp ||
      documentCenter.requestingFiles()) return "pending";
  if (!connected()) {
    const auto result = connectShortcut(key, false);
    return result == "pair" && openAfterConnect ? queue() : result;
  }
  if (dev != deviceKey())
    return "different";
  if (!(rights & zeph::Fusion) || hiddenView || isPreview || suspended ||
      onSecureDesktop || desktopPause)
    return "blocked";
  if (!isFusion) {
    if (layoutChanging()) return "blocked";
    if (openAfterConnect && (!personalControl() || oneTimePair ||
        !zeph::granted(rights, zeph::Launch | zeph::Input))) return "blocked";
    const auto op = requestModeChange();
    if (!op) return "blocked";
    if (openAfterConnect) fusionIntent = FusionIntent{op, QDeadlineTimer(8000)};
    return openAfterConnect ? queue() : QStringLiteral("fusion");
  }
  QVariantMap fallback;
  for (auto record : entries()) {
    auto item = record.toMap();
    if (token(item["app"].toString()) != row["app"].toString())
      continue;
    if (item["open"].toBool() && !item["owner"].toInt()) {
      const auto app = item.value("app").toString();
      const int initial = item.value("id").toInt();
      const int target = appOpenTarget(app, initial);
      if (!target) continue; // select the verified launchable entry below
      if (initial == target) selectEntry(item);
      else selectEntry({{"app", app}, {"id", target}});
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
