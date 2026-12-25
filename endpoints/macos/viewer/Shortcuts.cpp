#include "Viewer.h"
#include "policy.h"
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
    const auto build = validShortcut(key) ? shortcutBuild(path) : ShortcutBuild::Invalid;
    row["exists"] = build != ShortcutBuild::Invalid;
    row["outdated"] = build == ShortcutBuild::Other;
    const QFileInfo bundle(path.chopped(qstrlen(target)));
    row["repairable"] = build == ShortcutBuild::Other ||
                        (!bundle.exists() && !bundle.isSymLink());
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
  if (creatingShortcut())
    return creatingKey == key ? key : QString{};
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
    if (QFileInfo::exists(path)) {
      if (!validShortcut(key))
        return {};
      const auto build = shortcutBuild(path);
      if (build == ShortcutBuild::Current)
        return key;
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

bool Viewer::repairShortcut(QString key) {
  if (creatingShortcut() || shortcutFile(key).isEmpty())
    return false;
  // No network operation. Reuse the stored device and app identifiers, even
  // when a different PC is connected. Check live permissions at launch time.
  const auto row = settings.value("shortcuts/" + key).toMap();
  QString app;
  if (connected() && row["device"] == deviceKey())
    for (auto it = apps.cbegin(); it != apps.cend(); ++it)
      if (token(it.key()) == row["app"]) {
        app = it.key();
        break;
      }
  return saveShortcut(row, app, true) == key;
}

QString Viewer::saveShortcut(const QVariantMap &row, const QString &app, bool repairing) {
  const auto key = row["key"].toString(), dev = row["device"].toString();
  const auto root = shortcutRoot();
  if (root.isEmpty() || !QDir().mkpath(root) || !ordinary(QFileInfo(root)))
    return {};
  const auto path = root + "/" + filename(row);
  const auto destination = QFile::encodeName(path);
  struct stat original{};
  const bool replacing = ::lstat(destination.constData(), &original) == 0;
  if (replacing && (!repairing || !S_ISDIR(original.st_mode) || !validShortcut(key) ||
                    shortcutBuild(shortcutFile(key)) != ShortcutBuild::Other))
    return {};
  auto staging = std::make_shared<QTemporaryDir>(root + "/.creating-XXXXXX");
  if (!staging->isValid())
    return {};
  const auto bundle = staging->filePath("Zephpane.app");
  const auto viewerFile = QCoreApplication::applicationFilePath();
  const auto launcher = QCoreApplication::applicationDirPath() + "/ZephpaneShortcut";
  const auto prior = settings.value("shortcuts/" + key);
  const auto session = keyRequest;
  const auto generation = epoch;
  auto *watcher = new QFutureWatcher<bool>(this);
  connect(watcher, &QFutureWatcher<bool>::finished, this,
          [this, watcher, staging, bundle, root, path, key, dev, app, row, prior,
           session, generation, repairing, replacing, original, destination] {
    const bool prepared = !watcher->isCanceled() && watcher->result();
    watcher->deleteLater();
    // Re-check the live connection and local record only on the viewer
    // thread. A disconnect, changed profile or new file wins over this job.
    const QFileInfo output(path);
    const bool live = session == keyRequest && generation == epoch &&
        connected() && deviceKey() == dev && isFusion && !hiddenView &&
        (rights & zeph::Fusion) && apps.contains(app);
    const bool ready = prepared && (repairing || live) &&
        settings.value("shortcuts/" + key) == prior && root == shortcutRoot() &&
        ordinary(QFileInfo(root)) && ordinary(QFileInfo(staging->path()));
    bool saved = false;
    if (ready && replacing) {
      struct stat now{};
      // Exchange a verified stale launcher with its signed replacement. The
      // new app is complete before the old one leaves the Dock's target path.
      saved = validShortcut(key) && shortcutBuild(shortcutFile(key)) == ShortcutBuild::Other &&
          ::lstat(destination.constData(), &now) == 0 && now.st_dev == original.st_dev &&
          now.st_ino == original.st_ino &&
          ::renamex_np(QFile::encodeName(bundle).constData(), destination.constData(), RENAME_SWAP) == 0;
#ifndef ZP_VIEWER_BINARY
      if (saved && !QFile::moveToTrash(bundle))
        staging->setAutoRemove(false); // Keep the old launcher if Trash is unavailable.
#endif
    } else if (ready && !output.exists() && !output.isSymLink()) {
      saved = ::renamex_np(QFile::encodeName(bundle).constData(), destination.constData(), RENAME_EXCL) == 0;
    }
    if (saved) {
      settings.setValue("shortcuts/" + key, row);
      settings.sync();
      emit shortcutsChanged();
    }
    creatingKey.clear();
    emit shortcutBusyChanged();
    emit shortcutFinished(saved);
  });
  QPromise<bool> promise;
  promise.start();
  watcher->setFuture(promise.future());
  creatingKey = key;
  emit shortcutBusyChanged();
  QThreadPool::globalInstance()->start(
      [promise = std::move(promise), staging, bundle, row, viewerFile, launcher,
       image = icons.value(app)]() mutable {
        // Keep the staging folder alive even if the Viewer is closed.
        promise.addResult(staging->isValid() &&
                          prepareShortcut(bundle, row, viewerFile, launcher, image));
        promise.finish();
      });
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
