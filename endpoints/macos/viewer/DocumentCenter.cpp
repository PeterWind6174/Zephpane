#include "DocumentCenter.h"
#include "DocumentKinds.h"
#include "document-types.h"
#include "Viewer.h"
#include "policy.h"
#include "transfer.h"
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>
#include <algorithm>
#include <utility>
using namespace zeph;
namespace {
QString opaque() { return QUuid::createUuid().toString(QUuid::Id128); }
QString code(const QString &id) {
  if (id.isEmpty())
    return {};
  return QString::fromLatin1(
      QCryptographicHash::hash(id.toUtf8(), QCryptographicHash::Sha256)
          .toHex());
}
bool documentSuffix(const QString &ext) {
  static const QRegularExpression format(QStringLiteral(R"(\A[\p{L}\p{N}][\p{L}\p{N}_+\-]{0,31}\z)"));
  return format.match(ext).hasMatch() && (document::solution(ext) ||
      document::dataExtension(ext.toStdString()));
}
bool safe(const QString &path) {
  static const QRegularExpression control("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]");
  return !path.isEmpty() && path.size() <= 4096 && !path.contains(control) &&
         QDir::isAbsolutePath(path) && QDir::cleanPath(path) == path &&
         path != QDir::homePath();
}
QString below(const QString &dir, const QString &file) {
  return dir.isEmpty() ? file : dir + "/" + file;
}
} // namespace
DocumentCenter::DocumentCenter(Viewer &owner) : v(owner) {
  v.fileCenter.documents = this;
  returnQueue.setSingleShot(true);
  connect(&returnQueue, &QTimer::timeout, this, &DocumentCenter::automaticReturns);
  cleanup.setSingleShot(true);
  connect(&cleanup, &QTimer::timeout, this, [this] {
    if (!policyAvailable || !v.personalControl() || v.oneTimePair || v.fileCenter.selectedFolder) return;
    const int days = v.prefs.value("temporaryDays").toInt();
    if (!document::retentionDays(days)) return;
    if (v.hiddenView || v.suspended || v.onSecureDesktop || v.desktopPause ||
        !v.send({{"action", "temporaryRetention"}, {"days", days}})) {
      cleanup.start(30000);
      return;
    }
    if (days) cleanup.start(6 * 60 * 60 * 1000);
  });
  readiness.setInterval(200);
  connect(&readiness, &QTimer::timeout, this, &DocumentCenter::matchLaunch);
  connect(&v.fileCenter, &TransferCenter::closed, this, &DocumentCenter::reset);
  connect(&v.fileCenter, &TransferCenter::completed, this,
          &DocumentCenter::finish);
}
void DocumentCenter::configurePolicy(bool supported) {
  const bool before = policyAvailable;
  policyAvailable = supported && !v.fileCenter.selectedFolder && !v.oneTimePair;
  if (!policyAvailable) cleanup.stop();
  else if (!before || !cleanup.isActive()) {
    if (v.prefs.value("temporaryDays").toInt()) cleanup.start(1200);
  }
  if (!before && policyAvailable)
    QTimer::singleShot(1400, this, [this, generation = v.epoch] {
      if (policyAvailable && v.epoch == generation) v.refreshFinderShortcuts();
    });
  if (before != policyAvailable) emit changed();
}
void DocumentCenter::retentionChanged() {
  if (policyAvailable) cleanup.start(350);
}
QString DocumentCenter::shortcutFor(const QString &handler) const {
  return handler.size() == 64 ? code(v.deviceKey() + ":" + handler.left(32)).left(32) : QString{};
}
bool DocumentCenter::linked(const QString &ext, const QString &handler) const {
  const auto key = shortcutFor(handler);
  if (key.isEmpty()) return false;
  const auto row = v.settings.value("shortcuts/" + key).toMap();
  return row.value("device") == v.deviceKey() && row.value("app") == handler.left(32) &&
      v.shortcutTypes(row).contains(ext) && v.validShortcut(key);
}

QVariantList DocumentCenter::associations() const {
  QVariantList rows;
  if (!v.connected() || !v.trusted()) return rows;
  const auto prefix = "documents/" + v.deviceKey() + "/";
  QHash<QString, QString> handlers;
  for (auto it = v.apps.cbegin(); it != v.apps.cend(); ++it)
    if (canOpen(it.key())) handlers.insert(code(it.key()), it.key());
  for (const auto &key : v.settings.allKeys()) {
    if (!key.startsWith(prefix)) continue;
    const auto ext = key.sliced(prefix.size());
    if (!documentSuffix(ext)) continue;
    const auto row = v.settings.value(key).toMap();
    const auto handler = row.value("handler").toString();
    auto app = handlers.value(handler);
    if (document::solution(ext) && !canOpen(app, true)) app.clear();
    const auto name = v.apps.value(app)["title"].toString().simplified().left(100);
    rows << QVariantMap{{"device", v.deviceKey()}, {"extension", ext}, {"app", app},
                        {"mode", row.value("mode")}, {"application", name},
                        {"shortcut", linked(ext, handler)}, {"handler", handler},
                        {"hasApplication", !handler.isEmpty()}};
  }
  return rows;
}

QStringList DocumentCenter::suggestedTypes() const {
  QStringList result{"txt","md","pdf","docx","xlsx","pptx","csv","rtf","json","xml",
                     "html","png","jpg","log","sln","slnx"};
  for (auto it = v.apps.cbegin(); it != v.apps.cend(); ++it)
    if (canOpen(it.key())) result += document::extensions(document::profileFor(it.value()));
  for (const auto &item : associations()) result << item.toMap().value("extension").toString();
  result.removeDuplicates();
  return result;
}
QVariantMap DocumentCenter::associationChoice(QString ext) const {
  if (!v.personalControl() || v.oneTimePair || v.peerKey.isEmpty() || v.onSecureDesktop ||
      v.desktopPause || !review.isEmpty() || !v.isFusion || v.isPreview || v.hiddenView ||
      v.suspended || !supportsOpen || !granted(v.rights, Fusion | Launch | Input | FileReceive)) return {};
  ext = ext.trimmed().toLower();
  if (ext.startsWith('.')) ext.remove(0, 1);
  if (!ext.isEmpty() && !documentSuffix(ext)) return {};
  QVariantList list;
  for (auto it = v.apps.cbegin(); it != v.apps.cend(); ++it) {
    if (!canOpen(it.key(), document::solution(ext))) continue;
    const auto name = it.value()["title"].toString().simplified().left(100);
    if (name.isEmpty()) continue;
    const auto kind = document::profileFor(it.value());
    list << QVariantMap{{"name", name}, {"app", it.key()}, {"handler", code(it.key())},
                        {"suggested", document::extensions(kind).contains(ext)}};
  }
  std::sort(list.begin(), list.end(), [](const QVariant &a, const QVariant &b) {
    const auto one = a.toMap(), two = b.toMap();
    if (one["suggested"] != two["suggested"]) return one["suggested"].toBool();
    const int rank = one["name"].toString().localeAwareCompare(two["name"].toString());
    return rank ? rank < 0 : one["handler"].toString() < two["handler"].toString();
  });
  const auto device = v.deviceKey();
  const auto key = "documents/" + device + "/" + ext;
  const auto prior = v.settings.value(key).toMap();
  return {{"device", device}, {"extension", ext}, {"apps", list},
          {"epoch", QString::number(v.epoch)}, {"input", QString::number(v.inputVersion)},
          {"handler", prior.value("handler", "")}, {"mode", prior.value("mode", "")},
          {"saved", !prior.isEmpty()}, {"shortcut", linked(ext, prior.value("handler").toString())},
          {"canEdit", v.fileCenter.canEdit}};
}
QVariantList DocumentCenter::associationOptions() const {
  QVariantList rows;
  for (const auto &ext : suggestedTypes()) {
    auto row = associationChoice(ext);
    if (!row.value("apps").toList().isEmpty()) rows.append(row);
  }
  return rows;
}

bool DocumentCenter::setAssociation(QVariantMap choice, QString handler, QString mode) {
  return saveRule(choice, handler, mode, choice.value("saved").toBool() ? choice : QVariantMap{});
}
bool DocumentCenter::saveRule(QVariantMap choice, QString handler, QString mode, QVariantMap previous) {
  const auto ext = choice.value("extension").toString();
  const auto old = previous.value("extension").toString();
  if (!documentSuffix(ext) || handler.isEmpty() || (mode != "copy" && mode != "temporary" &&
      (mode != "edit" || !v.fileCenter.canEdit))) return false;
  // A sheet is scoped to both the original entry and the target suffix.
  // Neither switching devices nor a delayed catalog refresh can repurpose it.
  if (choice != associationChoice(ext) || (ext != old && choice.value("saved").toBool()) ||
      (!previous.isEmpty() && (!previous.value("saved").toBool() ||
                               previous != associationChoice(old)))) return false;
  const auto candidates = choice.value("apps").toList();
  if (std::none_of(candidates.begin(), candidates.end(), [&](const QVariant &app) {
        return app.toMap().value("handler") == handler;
      })) return false;
  return applyRule(old, ext, {{"handler", handler}, {"mode", mode}}, previous.value("shortcut").toBool());
}

bool DocumentCenter::applyRule(QString oldExt, QString ext, const QVariantMap &rule, bool link) {
  if (!v.trusted() || v.creatingShortcut() || (!oldExt.isEmpty() && !documentSuffix(oldExt)) ||
      (!ext.isEmpty() && !documentSuffix(ext))) return false;
  const auto device = v.deviceKey(), prefix = "documents/" + device + "/";
  const auto old = v.settings.value(prefix + oldExt);
  const auto next = v.settings.value(prefix + ext);
  const auto oldHandler = old.toMap().value("handler").toString();
  const auto handler = rule.value("handler").toString();
  const auto oldKey = shortcutFor(oldHandler), newKey = shortcutFor(handler);
  QMap<QString, QVariantMap> changes;
  auto editable = [this](QString key) {
    auto row = v.settings.value("shortcuts/" + key).toMap();
    if (!row.isEmpty()) {
      const auto links = v.shortcutTypes(row);
      if (!row.contains("pinned")) row["pinned"] = links.isEmpty();
      row["links"] = links;
      row["machine"] = v.deviceName();
    }
    return row;
  };
  if (!oldKey.isEmpty()) {
    auto row = editable(oldKey);
    auto links = row.value("links").toStringList();
    if (links.removeAll(oldExt) && (!link || ext != oldExt || handler != oldHandler)) {
      row["links"] = links;
      if (links.isEmpty() && !row.value("pinned").toBool()) row.clear();
      changes.insert(oldKey, row);
    }
  }
  QString app;
  if (link) {
    if (!v.personalControl() || v.oneTimePair || newKey.isEmpty()) return false;
    for (auto it = v.apps.cbegin(); it != v.apps.cend(); ++it)
      if (code(it.key()) == handler && canOpen(it.key(), document::solution(ext))) { app = it.key(); break; }
    if (app.isEmpty()) return false;
    auto row = changes.contains(newKey) ? changes.value(newKey) : editable(newKey);
    auto links = row.value("links").toStringList();
    if (!links.contains(ext) || !v.validShortcut(newKey)) {
      if (!links.contains(ext)) links << ext;
      links.sort();
      changes[newKey] = {{"links", links}, {"device", device}, {"key", newKey},
                         {"title", v.apps.value(app)["title"].toString().simplified().left(100)},
                         {"machine", v.deviceName()}, {"pinned", row.value("pinned", false)},
                         {"app", handler.left(32)}, {"profile", document::profileFor(v.apps.value(app))}};
    }
  }
  const auto epoch = v.epoch;
  const auto input = v.inputVersion;
  auto current = [=, this] {
    return v.trusted() && v.deviceKey() == device && epoch == v.epoch && input == v.inputVersion &&
        !v.onSecureDesktop && !v.desktopPause &&
        v.settings.value(prefix + oldExt) == old && v.settings.value(prefix + ext) == next &&
        (!link || (v.personalControl() && !v.oneTimePair && canOpen(app, document::solution(ext))));
  };
  auto commit = [=, this] {
    for (auto &d : docs)
      if (d.pendingDefault == prefix + oldExt || d.pendingDefault == prefix + ext)
        d.pendingDefault.clear();
    if (!oldExt.isEmpty() && oldExt != ext) v.settings.remove(prefix + oldExt);
    if (!ext.isEmpty()) v.settings.setValue(prefix + ext, rule);
    v.settings.sync();
    emit changed();
  };
  if (!current()) return false;
  if (!changes.isEmpty()) return v.publishShortcuts(changes, current, commit);
  commit();
  return v.settings.status() == QSettings::NoError;
}
QString DocumentCenter::associationShortcut(QString device, QString ext, QString handler) {
  if (!v.trusted() || v.deviceKey() != device || !documentSuffix(ext) ||
      handler.isEmpty() || !review.isEmpty() || v.creatingShortcut()) return {};
  const auto pref = v.settings.value("documents/" + device + "/" + ext).toMap();
  if (pref.value("handler") != handler) return {};
  const bool add = !linked(ext, handler);
  if (!applyRule(ext, ext, pref, add)) return {};
  return add ? "creating" : "removing";
}
bool DocumentCenter::forgetAssociation(QString device, QString ext) {
  if (!v.trusted() || v.deviceKey() != device || !documentSuffix(ext) ||
      !review.isEmpty() || !v.settings.contains("documents/" + device + "/" + ext)) return false;
  return applyRule(ext, {}, {}, false);
}
void DocumentCenter::receiveFiles(QList<QUrl> urls) {
  // Finder may post one QFileOpenEvent per URL. Coalesce before matching
  // a one-use shortcut handoff. An OS event alone still requires review.
  bool start = opening.isEmpty();
  for (const auto &url : std::as_const(urls)) {
    if (opening.size() > 33)
      break;
    opening.push_back(url);
  }
  if (start && !opening.isEmpty())
    QTimer::singleShot(130, this, [this] {
      auto batch = std::exchange(opening, {});
      if (batch.isEmpty())
        return;
      QString marker;
      QList<QUrl> files;
      for (auto &url : batch) {
        if (!url.isLocalFile() || !url.authority().isEmpty() ||
            url.hasQuery() || url.hasFragment()) {
          if (review.isEmpty())
            report("unsafe");
          return;
        }
        auto file = url.toLocalFile();
        if (!file.endsWith(".zplnk", Qt::CaseInsensitive)) {
          files.append(url);
        } else if (!marker.isEmpty()) {
          if (review.isEmpty())
            report("unsafe");
          return;
        } else {
          marker = file;
        }
      }
      if (marker.isEmpty()) {
        if (!offerPreference(files)) inspect(files);
      } else if (!v.requestShortcut(marker, files) && !files.isEmpty() &&
                 review.isEmpty()) {
        report("shortcut");
      }
    });
}
// Opening a plain file with Zephpane is separate from using an explicit
// shortcut. Only offer saved personal destinations. The filename alone
// cannot start a connection, read file content or authorize a transfer.
QVariantList DocumentCenter::preferredTargets(const QString &extension, const QString &chosen) const {
  QVariantList result;
  if (!documentSuffix(extension) || v.singleAgent() || !v.prefs.value("rememberDevices").toBool())
    return result;
  auto add = [&](const QString &device, const QString &name) {
    if (device.isEmpty() || name.isEmpty()) return false;
    const auto rule = v.settings.value("documents/" + device + "/" + extension).toMap();
    const auto handler = rule.value("handler").toString();
    static const QRegularExpression appDigest(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    if (!appDigest.match(handler).hasMatch() || (!v.connected() && !v.savedDocumentAccess(device)))
      return false;
    result << QVariantMap{{"id", device}, {"label", name}, {"handler", handler}};
    return true;
  };
  if (v.connected()) {
    if (canSwitchForReview(v.deviceKey())) add(v.deviceKey(), v.deviceName());
  } else if (v.canBrowseLan()) {
    // The quick menu picks one live route. Immediately after disconnect it
    // often picks the account while LAN discovery is still restarting. Use
    // both verified profiles of the same card, never copy a rule or grant
    // between routes, and keep the selected profile through a beacon change.
    const auto home = v.deviceHome();
    for (const auto &list : {"local", "remote"}) {
      const bool remote = QLatin1StringView(list) == "remote";
      for (const auto &entry : home.value(list).toList()) {
        const auto row = entry.toMap();
        if (remote && (row.value("state") != "active" || row.value("paused").toBool() ||
                       row.value("device") == v.accountInfo.value("device"))) continue;
        auto name = row.value("label").toString().simplified();
        if (name.isEmpty()) name = row.value("name").toString().simplified();
        if (!row.value("nameTag").toString().isEmpty()) name += " · " + row.value("nameTag").toString();
        const auto lan = remote ? row.value("lan").toMap() : row;
        const auto local = lan.value("direct").toBool() && lan.value("saved").toBool()
                         ? lan.value("key").toString() : QString{};
        const auto key = remote ? Viewer::accountKey(row.value("public_key").toString()) : QString{};
        const auto account = key.isEmpty() ? QString{} : v.accountPresentationId(key);
        if (!chosen.isEmpty()) {
          if (chosen == local || chosen == account) add(chosen, name);
          continue;
        }
        if (lan.value("online").toBool() && add(local, name)) continue;
        if (!add(account, name)) add(local, name);
      }
    }
  }
  return result;
}
bool DocumentCenter::offerPreference(const QList<QUrl> &urls) {
  if (urls.size() != 1 || (v.connected() && v.isFusion) || !review.isEmpty() ||
      readiness.isActive() || !v.dropCenter.offer().isEmpty()) return false;
  const auto &url = urls.front();
  if (!url.isLocalFile() || !url.authority().isEmpty() || url.hasQuery() || url.hasFragment() ||
      !safe(url.toLocalFile()) || url.fileName().startsWith('.')) return false;
  const auto ext = url.fileName().section('.', -1).toLower();
  if (!url.fileName().contains('.') || !documentSuffix(ext)) return false;
  const auto devices = preferredTargets(ext);
  if (devices.isEmpty()) return false;
  proposedLaunch = {{}, {}, {}, urls, QDeadlineTimer(120000), false, ext};
  review = {{"connectToken", opaque()}, {"app", url.fileName()}, {"targets", devices},
            {"device", devices.front().toMap().value("label")}, {"switchToFusion", v.connected()},
            {"savedFiles", !v.connected()}, {"epoch", qulonglong(v.epoch)}, {"inputVersion", v.inputVersion},
            {"viewerGeneration", v.viewerGeneration}, {"count", 1}};
  emit offerChanged();
  emit v.showWorkspace(4);
  emit presented();
  return true;
}
bool DocumentCenter::canSwitchForReview(const QString &device) const {
  return v.personalControl() && !v.oneTimePair && !v.singleAgent() && v.peer && !v.isFusion &&
         !v.isPreview && !v.hiddenView && !v.suspended && !v.onSecureDesktop && !v.desktopPause &&
         !v.layoutChanging() && !v.fusionIntent && v.work.name.isEmpty() && !v.launchOp &&
         v.libraryRequest.app.isEmpty() && !device.isEmpty() && device == v.deviceKey() &&
         (v.fileCenter.allowed & FileReceive) &&
         granted(v.rights, Fusion | Input | Launch | FileReceive);
}
bool DocumentCenter::offerShortcut(QVariantMap shortcut, QList<QUrl> urls, bool explicitOpen) {
  if (!review.isEmpty() || !v.dropCenter.offer().isEmpty())
    return false;
  const auto device = shortcut.value("device").toString();
  const bool switching = canSwitchForReview(device);
  if (readiness.isActive() || v.singleAgent() || (!switching && v.busy() && !v.idleLobby())) {
    report("busy");
    return false;
  }
  if (urls.isEmpty() || urls.size() > 32) {
    report("limit");
    return false;
  }
  for (const auto &url : urls) {
    if (!url.isValid() || !url.isLocalFile() || !url.authority().isEmpty() ||
        url.hasQuery() || url.hasFragment() ||
        !safe(QDir::cleanPath(url.toLocalFile())) ||
        url.toLocalFile().size() > 4096) {
      report("unsafe");
      return false;
    }
  }
  // Do not stat the supplied paths, launch the app or start a network
  // request just because another process posted a Finder open event.
  proposedLaunch = {shortcut.value("key").toString(),
                    shortcut.value("device").toString(),
                    v.settings.value("shortcuts/" + shortcut.value("key").toString())
                        .toMap().value("app").toString(),
                    std::move(urls), QDeadlineTimer(120000), false, {}, explicitOpen};
  review = {{"connectToken", opaque()}, {"app", shortcut.value("title")},
            {"explicitOpen", explicitOpen},
            {"device", shortcut.value("deviceName")},
            {"switchToFusion", switching}, {"savedFiles", !switching && v.savedDocumentAccess(device)},
            {"epoch", qulonglong(v.epoch)}, {"inputVersion", v.inputVersion},
            {"viewerGeneration", v.viewerGeneration},
            {"count", proposedLaunch.urls.size()}};
  emit offerChanged();
  emit v.showWorkspace(4);
  emit presented();
  return true;
}

bool DocumentCenter::connectForReview(QString ticket, QString target) {
  if (ticket.isEmpty() || review.value("connectToken") != ticket ||
      (proposedLaunch.key.isEmpty() && proposedLaunch.extension.isEmpty()) || readiness.isActive())
    return false;
  auto launch = std::exchange(proposedLaunch, {});
  if (!launch.extension.isEmpty()) {
    const auto candidates = review.value("targets").toList();
    if (target.isEmpty() && candidates.size() == 1)
      target = candidates.front().toMap().value("id").toString();
    const auto current = preferredTargets(launch.extension, target);
    for (const auto &candidate : candidates) {
      const auto row = candidate.toMap();
      if (row.value("id") != target || !current.contains(candidate)) continue;
      launch.device = target;
      launch.handler = row.value("handler").toString();
      break;
    }
    if (launch.device.isEmpty() || launch.expiry.hasExpired()) {
      report("expired");
      return false;
    }
  }
  const bool switching = review.value("switchToFusion").toBool();
  if (switching != v.connected() || (review.value("savedFiles").toBool() &&
                                     !v.savedDocumentAccess(launch.device))) {
    report("expired");
    return false;
  }
  if (switching) {
    if (launch.expiry.hasExpired() || !canSwitchForReview(launch.device) ||
        review.value("epoch").toULongLong() != v.epoch ||
        review.value("inputVersion").toUInt() != v.inputVersion ||
        review.value("viewerGeneration").toLongLong() != v.viewerGeneration ||
        (launch.extension.isEmpty() && !v.validShortcut(launch.key))) {
      report("expired");
      return false;
    }
    const auto op = v.requestModeChange();
    if (!op) {
      report("fusion");
      return false;
    }
    v.fusionIntent = Viewer::FusionIntent{op, QDeadlineTimer(8000)};
    dismiss();
    pendingLaunch = std::move(launch);
    pendingLaunch.expiry = QDeadlineTimer(8500);
    readiness.start();
    return true;
  }
  const QString result = launch.expiry.hasExpired() ? "expired" :
                         launch.extension.isEmpty() ? v.connectShortcut(launch.key, true)
                             : v.connectSavedApp(launch.device, launch.handler.left(32), true);
  if (result != "pair") {
    report(result == "missing" ? "shortcut" : result);
    return false;
  }
  dismiss();
  pendingLaunch = std::move(launch);
  pendingLaunch.expiry = QDeadlineTimer(125000);
  readiness.start();
  emit v.showWorkspace(0);
  return true;
}

void DocumentCenter::cancelOpening(bool showFailure) {
  const bool inform = showFailure && readiness.isActive() && review.isEmpty() &&
                      !v.onSecureDesktop && !v.desktopPause && v.connected();
  readiness.stop();
  pendingLaunch = {};
  if (inform) report("fusion");
}
void DocumentCenter::matchLaunch() {
  auto &launch = pendingLaunch;
  if ((launch.key.isEmpty() && launch.extension.isEmpty()) || launch.expiry.hasExpired() ||
      (!v.connected() && !v.opening()) || !review.isEmpty() ||
      !v.dropCenter.offer().isEmpty()) {
    cancelOpening(launch.expiry.hasExpired());
    return;
  }
  if (!v.connected())
    return;
  if (v.deviceKey() != launch.device || v.singleAgent() || v.hiddenView) {
    cancelOpening();
    report("device");
    return;
  }
  // A desktop-first grant may precede the requested Fusion catalog. Don't
  // turn Open With into Transfer Only just because the mode hasn't changed.
  if (!v.isFusion) {
    if (!v.fusionIntent || v.fusionIntent->expires.hasExpired()) cancelOpening(true);
    return;
  }
  // Bind resets FileCenter before the first catalog. Give the catalog
  // time to arrive, but never wait across a later connection or approval.
  if (!launch.connected) {
    launch.connected = true;
    launch.expiry = QDeadlineTimer(8000);
  }
  if (!(v.fileCenter.allowed & FileReceive)) {
    cancelOpening();
    report("offline");
    return;
  }
  bool found = false;
  for (auto it = v.apps.cbegin(); it != v.apps.cend(); ++it)
    if (code(it.key()).left(launch.handler.size()) == launch.handler) {
      found = true;
      break;
    }
  if (launch.expiry.remainingTime() > 1500 && (v.suspended || !found))
    return;
  auto ready = std::move(launch);
  cancelOpening();
  if (!ready.extension.isEmpty()) {
    const auto rule = v.settings.value("documents/" + ready.device + "/" + ready.extension).toMap();
    if (!v.personalControl() || v.oneTimePair || rule.value("handler") != ready.handler)
      report("expired");
    else
      inspect(ready.urls, {}, ready.device);
    return;
  }
  // Revalidate the dedicated link after the user confirms the connection.
  if (!v.requestShortcut(v.shortcutFile(ready.key), std::move(ready.urls), ready.explicitOpen) &&
      review.isEmpty())
    report("shortcut");
}

void DocumentCenter::report(QString error) {
  proposedLaunch = {};
  choices.clear();
  setting.clear();
  review = {{"error", error}};
  emit offerChanged();
  emit v.showWorkspace(4);
  emit presented();
}
bool DocumentCenter::preview(QList<QUrl> urls) {
  return inspect(std::move(urls), {}, {}, Delivery::Drop);
}
QString DocumentCenter::folderTicket() const {
  const auto &x = v.fileCenter;
  if (!v.connected() || v.suspended || v.hiddenView || !(x.allowed & FileReceive) ||
      !x.exchange || !x.exchange->active() || x.syncId || x.panes[1].request)
    return {};
  return QString::number(v.epoch) + "/" + QString::number(v.viewerGeneration) + "/" +
         QString::number(v.inputVersion) + "/" + x.panes[1].directory;
}
bool DocumentCenter::copyHere(QList<QUrl> urls, QString ticket) {
  if (ticket.isEmpty() || ticket != folderTicket())
    return false;
  return inspect(std::move(urls), {}, {}, Delivery::Folder);
}
bool DocumentCenter::canOpen(QString app, bool solution) const {
  if (solution && (!v.personalControl() || v.oneTimePair ||
                   v.apps.value(app)["documentProfile"].toString() != "studio" ||
                   !v.apps.value(app)["solutionReview"].toBool()))
    return false;
  return supportsOpen && v.connected() && v.isFusion && !v.hiddenView &&
         !v.isPreview && !v.suspended &&
         granted(v.rights, Fusion | Launch | Input | FileReceive) &&
         !app.isEmpty() && !v.filtered(app) &&
         v.apps.value(app)["launchable"].toBool() &&
         v.apps.value(app)["documents"].toBool();
}
bool DocumentCenter::inspect(QList<QUrl> urls, QString app,
                             QString pinnedDevice, Delivery delivery) {
  if (!v.dropCenter.offer().isEmpty())
    return false;
  if (!review.isEmpty()) {
    emit v.showWorkspace(4);
    emit presented();
    return false;
  }
  auto fail = [&](QString reason) {
    report(reason);
    return false;
  };
  if (!v.connected() || !v.peer || !(v.fileCenter.allowed & FileReceive) ||
      v.suspended || v.hiddenView)
    return fail("offline");
  if (!pinnedDevice.isEmpty() && pinnedDevice != v.deviceKey())
    return fail("device");
  if (urls.isEmpty() || urls.size() > 32 || urls.size() + docs.size() > 64)
    return fail("limit");
  QSet<QString> paths;
  QVariantList files;
  bool recursive = false;
  QString ext;
  for (const auto &u : std::as_const(urls)) {
    if (!u.isValid() || !u.isLocalFile() || !u.authority().isEmpty() ||
        u.hasQuery() || u.hasFragment())
      return fail("unsafe");
    auto path = u.toLocalFile();
    if (path.endsWith('/') && path.size() > 1)
      path.chop(1);
    if (!safe(path) || paths.contains(path))
      return fail("unsafe");
    QFileInfo f(path);
    if ((!f.isFile() && !f.isDir()) || f.isSymLink() || f.isBundle() ||
        f.canonicalFilePath() != path || !f.isReadable() ||
        f.fileName().startsWith(".") ||
        !zp_file_valid(f.fileName().toUtf8().constData()))
      return fail("unsafe");
    paths.insert(path);
    recursive |= f.isDir();
    ext = f.suffix().toLower();
    choices.append({path, f.fileName(), f.absolutePath(), f.isDir()});
    files.append(QVariantMap{
        {"path", path}, {"name", f.fileName()}, {"folder", f.isDir()}, {"bytes", f.size()}});
  }
  auto &x = v.fileCenter;
  if (x.syncId || x.panes[1].request || !x.pastePending.isEmpty())
    return fail("busy");
  const bool single = !recursive && files.size() == 1 && documentSuffix(ext);
  const bool solution = single && document::solution(ext);
  QVariantList candidates;
  auto dir = x.panes[1].directory;
  // Only an Exchange upload can be opened by a document handler. Expose
  // both destinations so the review follows the user's actual selection.
  const bool outsideExchange = x.places.contains(dir.section('/', 0, 0));
  // An explicit folder drop is a copy, independent of Finder Open With
  // associations. Neither an app nor a temporary path may redirect it.
  const bool toFolder = delivery == Delivery::Folder;
  setting = single && !toFolder && v.trusted() ? "documents/" + v.deviceKey() + "/" + ext
                                  : QString{};
  QVariantMap pref =
      setting.isEmpty() ? QVariantMap{} : v.settings.value(setting).toMap();
  const bool edit = single && !toFolder && x.canEdit;
  const QString saved = pref.value("mode").toString();
  QString mode =
      saved == "temporary" || (saved == "edit" && edit) ? saved : "copy";
  QString selected;
  if (single && !toFolder) {
    for (auto it = v.apps.cbegin(); it != v.apps.cend(); ++it) {
      if (!canOpen(it.key(), solution))
        continue;
      auto title = it.value()["title"].toString().simplified().left(100);
      if (title.isEmpty())
        continue;
      const auto kind = zeph::document::profileFor(it.value());
      candidates.append(QVariantMap{{"id", it.key()}, {"label", title}, {"app", it.key()},
           {"handler", code(it.key())}, {"suggested", zeph::document::extensions(kind).contains(ext)}});
      if ((app.isEmpty() && pref.value("handler") == code(it.key())) ||
          (!app.isEmpty() &&
           (pinnedDevice.isEmpty() ? it.key() == app
                                   : code(it.key()).left(32) == app)))
        selected = it.key();
    }
    std::sort(candidates.begin(), candidates.end(),
              [&](const QVariant &a, const QVariant &b) {
                const auto left = a.toMap(), right = b.toMap();
                const auto rank = [&](const QVariantMap &row) {
                  return row.value("id") == selected ? 0 : row.value("suggested").toBool() ? 1 : 2;
                };
                if (rank(left) != rank(right)) return rank(left) < rank(right);
                return left.value("label").toString().localeAwareCompare(
                           right.value("label").toString()) < 0;
              });
  }
  const bool matches = !selected.isEmpty() && mode == saved &&
      pref.value("handler") == code(selected);
  review = {{"token", opaque()},
            {"matches", matches},
            {"preferred", pref.value("handler")}, {"preferredMode", saved},
            {"files", files},
            {"recursive", recursive},
            {"solution", solution},
            {"folderCopy", toFolder},
            {"canEdit", edit},
            {"remember", !pref.isEmpty()},
            {"canRemember", !setting.isEmpty()},
            {"extension", ext},
            {"mode", mode},
            {"apps", candidates},
            {"selected", selected},
            {"unavailable", selected.isEmpty() && (!app.isEmpty() || !pref.value("handler").toString().isEmpty())},
            {"device", v.deviceName()},
            {"deviceKey", v.deviceKey()},
            {"remote", dir},
            {"temporaryRoot", x.selectedFolder ? dir : QString{}},
            {"openRemote", outsideExchange ? QString{} : dir},
            {"epoch", qulonglong(v.epoch)},
            {"viewerGeneration", v.viewerGeneration},
            {"inputVersion", v.inputVersion}};
  const bool explicitRule = delivery == Delivery::Finder && single && !solution && matches &&
      pinnedDevice == v.deviceKey() && !v.oneTimePair && !v.onSecureDesktop &&
      !v.desktopPause && !x.selectedFolder && linked(ext, code(selected));
  const bool localDrop = delivery == Delivery::Drop || delivery == Delivery::Folder;
  if ((explicitRule || (localDrop && !solution && pinnedDevice.isEmpty())) && v.personalControl()) {
    // Plain Open With → Zephpane, mixed batches, projects and unrecognized
    // file-open events never inherit the shortcut's one-click authorization.
    review["direct"] = true;
    if (saved.isEmpty() && edit)
      mode = "edit";
    auto token = review.value("token").toString();
    if (accept(token, mode, selected, false, recursive))
      return true;
    return fail("busy");
  }
  emit offerChanged();
  emit v.showWorkspace(4);
  emit presented();
  return true;
}
void DocumentCenter::dismiss() {
  proposedLaunch = {};
  if (review.isEmpty())
    return;
  review.clear();
  setting.clear();
  choices.clear();
  emit offerChanged();
}
void DocumentCenter::reset() {
  abortDrop();
  cleanup.stop();
  returnQueue.stop();
  policyAvailable = false;
  supportsDrop = supportsSendHere = false;
  pendingDropHint = {};
  cancelPaste();
  directWrite = 0;
  supportsPaste = false;
  opening.clear();
  dismiss();
  docs.clear();
  supportsOpen = false;
  emit changed();
}
void DocumentCenter::rememberEdits(TransferCenter::Interrupted &snapshot) const {
  if (!v.personalControl() || v.oneTimePair || v.onSecureDesktop || v.desktopPause ||
      v.suspended || v.hiddenView || v.fileCenter.connection != v.peer.get()) return;
  const auto device = v.deviceKey();
  if (device.isEmpty()) return;
  for (const auto &d : docs) {
    if (d.mode != "edit" || d.folder || !d.grant || d.job || d.op || d.remote.isEmpty() ||
        d.original.isEmpty() || d.state == "conflict") continue;
    snapshot.edits.append({d.local, d.remote, d.original, d.grant});
  }
  if (!snapshot.edits.isEmpty()) snapshot.editDevice = device;
}
int DocumentCenter::offerEdits(TransferCenter::Interrupted &snapshot) {
  if (!docs.isEmpty() || snapshot.edits.isEmpty() || snapshot.edits.size() > 64 ||
      !v.personalControl() || v.oneTimePair || v.onSecureDesktop || v.desktopPause ||
      v.suspended || v.hiddenView || v.fileCenter.connection != v.peer.get() ||
      snapshot.editDevice.isEmpty() || snapshot.editDevice != v.deviceKey()) return 0;
  for (auto &saved : snapshot.edits) {
    if (!saved.selection) continue;
    // New ticket, no staged copy. Even a former one-click drag target
    // requires separate retrieve and publish gestures after reconnect.
    Document d;
    d.id = opaque();
    d.local = saved.local;
    d.remote = saved.remote;
    d.original = saved.original;
    d.grant = std::move(saved.selection);
    d.mode = "edit";
    d.state = "reconnected";
    docs.append(std::move(d));
  }
  const int offered = int(docs.size());
  if (offered) emit changed();
  return offered;
}
QVariantList DocumentCenter::items() const {
  QVariantList out;
  for (auto &d : docs) {
    out.append(QVariantMap{{"id", d.id},
                           {"path", d.local},
                           {"target", d.remote},
                           {"mode", d.mode},
                           {"direct", d.direct},
                           {"watching", bool(d.watch || d.ready)},
                           {"automatic", d.returning},
                           {"phase", d.state},
                           {"status", d.error},
                           {"folder", d.folder},
                           {"opening", d.opening},
                           {"application", v.apps.value(d.app)["title"].toString().simplified().left(100)},
                           {"digest", d.proposed},
                           {"result", d.result},
                           {"incoming", d.incoming},
                           {"busy", bool(d.job || d.op)}});
  }
  return out;
}
DocumentCenter::Document *DocumentCenter::find(QString key) {
  for (auto &i : docs)
    if (i.id == key)
      return &i;
  return nullptr;
}
bool DocumentCenter::accept(QString token, QString mode, QString app,
                            bool remember, bool recursive) {
  auto &x = v.fileCenter;
  if (token.isEmpty() || review.value("token") != token || choices.isEmpty() ||
      review.value("deviceKey") != v.deviceKey() ||
      review.value("epoch").toULongLong() != v.epoch || x.syncId ||
      !v.connected() || v.suspended || v.hiddenView ||
      !(x.allowed & FileReceive) || x.panes[1].request ||
      x.panes[1].directory != review.value("remote").toString() ||
      (review.value("folderCopy").toBool() && (mode != "copy" || !app.isEmpty() || remember)) ||
      (review.value("recursive").toBool() && !recursive) ||
      (mode != "copy" && mode != "temporary" && mode != "edit") ||
      (mode == "edit" && !(x.canEdit && review.value("canEdit").toBool())))
    return false;
  if (!app.isEmpty()) {
    bool listed = false;
    for (const auto &a : review.value("apps").toList())
      if (a.toMap().value("id") == app)
        listed = true;
    if (!listed || !canOpen(app, review.value("solution").toBool()) ||
        review.value("viewerGeneration").toLongLong() != v.viewerGeneration ||
        review.value("inputVersion").toUInt() != v.inputVersion)
      return false;
  }
  // Capture the chosen directory identities once. The file worker verifies
  // them again on use. Only deliberately chosen editing keeps a writable
  // handle. A selected app can open only this session's verified upload in
  // Exchange. A drop onto the Files pane uses its explicit destination.
  const bool direct = review.value("direct").toBool() && v.personalControl();
  QList<Document> ready;
  QString dir = x.panes[1].directory;
  if (!app.isEmpty() && x.places.contains(dir.section('/', 0, 0)))
    dir.clear();
  if (!app.isEmpty() && dir != review.value("openRemote").toString()) return false;
  if (mode == "temporary")
    dir = x.selectedFolder ? below(dir, "Temporary/" + opaque().left(12))
                           : QStringLiteral("Temporary/Zephpane-") + opaque();
  if (review.value("recursive").toBool() && !review.value("folderCopy").toBool() && mode != "temporary")
    dir = below(dir, "Projects/" + opaque().left(12));
  for (const auto &p : std::as_const(choices)) {
    QFileInfo f(p.path);
    if (f.canonicalFilePath() != p.path || f.isSymLink() ||
        f.isDir() != p.folder || (!p.folder && !f.isFile()) || f.isBundle())
      return false;
    Document d;
    d.local = p.path;
    d.remote = below(dir, p.name);
    if (!zp_file_valid(d.remote.toUtf8().constData()))
      return false;
    uint32_t access = ZP_FILE_READ;
    if (mode == "edit")
      access |= ZP_FILE_CREATE | ZP_FILE_WRITEBACK;
    d.grant.reset(zp_files_new(p.parent.toUtf8().constData(), access),
                  zp_files_free);
    if (!d.grant)
      return false;
    d.id = opaque();
    d.mode = mode;
    d.direct = direct;
    d.autoReturn = mode == "edit" && policyAvailable && v.personalControl() && !v.oneTimePair &&
                   !app.isEmpty() && !review.value("solution").toBool() &&
                   (!direct || review.value("matches").toBool());
    d.folder = p.folder;
    d.app = app;
    d.state = "sending";
    d.epoch = v.epoch;
    d.inputVersion = v.inputVersion;
    d.viewerGeneration = v.viewerGeneration;
    ready.push_back(std::move(d));
  }
  if (!x.start())
    return false;
  x.dismissSync();
  // Queue a preference only for the latest explicit choice. Failed
  // uploads or rejected Windows handlers must not displace a working one.
  // A one-off Finder “Open With” is independent of the remembered rule.
  // Forget is an explicit action in Documents, never a side effect of sending.
  if (remember && !direct && !setting.isEmpty() && v.trusted() &&
      (!app.isEmpty() || !review.value("unavailable").toBool())) {
    for (auto &pending : docs)
      if (pending.pendingDefault == setting) pending.pendingDefault.clear();
    ready.first().pendingDefault = setting;
  }
  for (auto &d : ready) {
    FileJob job{FileOp::Upload, QFileInfo(d.local).fileName().toStdString(),
                d.remote.toStdString(), d.folder};
    job.selection = d.grant;
    d.job = x.exchange->submit(std::move(job));
    if (d.mode != "edit" || !d.job)
      d.grant.reset();
    if (!d.job) {
      d.error = ZP_FILE_BUSY;
      d.state = "error";
    }
    docs.prepend(std::move(d));
  }
  dismiss();
  x.update();
  emit changed();
  if (!direct)
    emit showDocuments();
  return true;
}
void DocumentCenter::rememberDefault(Document &d) {
  const auto key = std::exchange(d.pendingDefault, {});
  if (key.isEmpty() || !v.connected() || !v.trusted() || v.epoch != d.epoch ||
      key != "documents/" + v.deviceKey() + "/" + QFileInfo(d.local).suffix().toLower()) return;
  const auto ext = QFileInfo(d.local).suffix().toLower();
  const auto prior = v.settings.value(key).toMap();
  applyRule(prior.isEmpty() ? QString{} : ext, ext, {{"mode", d.mode}, {"handler", code(d.app)}},
            !d.app.isEmpty() && linked(ext, prior.value("handler").toString()));
}
void DocumentCenter::open(Document &d) {
  if (d.app.isEmpty())
    return;
  d.opening = "unavailable";
  const bool solution = document::solution(QFileInfo(d.local).suffix().toLower());
  // File delivery may continue with an independent data grant. Launching
  // the selected app still belongs to the original control interval.
  if (d.epoch != v.epoch || d.inputVersion != v.inputVersion ||
      d.viewerGeneration != v.viewerGeneration || !canOpen(d.app, solution) || d.folder ||
      d.original.isEmpty())
    return;
  d.op = v.send({{"action", "openDocument"},
                 {"app", d.app},
                 {"solutionReview", solution},
                 {"autoReturn", d.autoReturn},
                 {"file", d.remote},
                 {"sha256", d.original}});
  if (d.op) {
    d.opening = "waiting";
    QTimer::singleShot(15000, this, [this, op = d.op, id = d.id] {
      if (auto *record = find(id); record && record->op == op) {
        record->op = 0;
        record->opening = "unknown";
        emit changed();
      }
    });
  }
}
void DocumentCenter::reply(const QJsonObject &j) {
  if (j["type"] == "documentClosed") {
    const auto op = j["op"].toInteger();
    if (op <= 0) return;
    for (auto &d : docs) {
      if (d.watch != quint64(op) || !d.autoReturn || d.epoch != v.epoch) continue;
      d.watch = 0;
      if (j["ok"].toBool() && d.state == "sent" && d.grant) {
        d.ready = true;
        returnQueue.start(0);
      } else {
        emit directResult("manualReturn");
      }
      emit changed();
      break;
    }
    return;
  }
  if (windowDrop.op && windowDrop.op == uint64_t(j["op"].toInteger()))
    return dropReply(j);
  if (paste.op && paste.op == uint64_t(j["op"].toInteger()))
    return pasteReply(j);
  if (j["action"] != "openDocument" || j["op"].toInteger() <= 0)
    return;
  for (auto &d : docs) {
    if (d.op == uint64_t(j["op"].toInteger()) && d.epoch == v.epoch) {
      if (d.autoReturn && j["ok"].toBool()) {
        if (j["autoReturn"].toBool()) d.watch = d.op;
        else emit directResult("manualReturn");
      }
      d.op = 0;
      d.opening = j["ok"].toBool() ? "launched" :
                  j["problem"] == "unconfirmed" ? "unknown" : "unavailable";
      if (d.opening == "launched") rememberDefault(d);
      else if (d.direct) emit directResult("openFailed");
      emit changed();
      return;
    }
  }
}
bool DocumentCenter::personalEdit() const {
  const auto &x = v.fileCenter;
  return v.personalControl() && !v.suspended && (!v.hiddenView || v.transfersOnly()) && v.peer &&
         granted(v.rights, fileRights) && x.connection == v.peer.get() &&
         x.canEdit && x.exchange && x.exchange->active();
}
bool DocumentCenter::saveToWindows(QString path, QString remote) {
  auto &x = v.fileCenter;
  // Only a fresh click on a downloaded file may update its original. Use
  // the stored path and base hash, never a destination supplied by the UI.
  if (!personalEdit() || directWrite || !x.canRestore || !x.idle() ||
      remote.isEmpty() || x.originals.value(path).remote != remote.toStdString())
    return false;
  directWrite = x.submitWriteBack(path);
  return directWrite != 0;
}
bool DocumentCenter::canReturn(const Document &doc) const {
  // Only a personal drop can be returned while the desktop is hidden.
  // An ordinary background session never grants this action.
  const auto &x = v.fileCenter;
  return !doc.job && !doc.op && doc.mode == "edit" && doc.grant &&
         x.exchange && x.canEdit && !x.syncId &&
         (doc.direct ? personalEdit() : !v.suspended && !v.hiddenView);
}
bool DocumentCenter::sameView(const Document &doc) const {
  return doc.transferView == v.transfersOnly() && doc.epoch == v.epoch &&
         doc.inputVersion == v.inputVersion &&
         doc.viewerGeneration == v.viewerGeneration;
}
bool DocumentCenter::showApplication(QString key) {
  const auto *d = find(key);
  if (!d || d->opening != "launched" || !sameView(*d) || !canOpen(d->app) ||
      v.onSecureDesktop || d->remote.isEmpty())
    return false;
  // A launch receipt only confirms delivery. Never re-send the file, start
  // another process or choose arbitrarily between multiple editor windows.
  const auto name = QFileInfo(d->remote).fileName();
  int only = 0, matching = 0, count = 0;
  for (const auto &row : std::as_const(v.sources)) {
    const int id = row["id"].toInt();
    if (id <= 0 || !row["track"].toInteger() || row["owner"].toInt() ||
        row["restricted"].toBool() || row["app"].toString() != d->app)
      continue;
    only = id;
    ++count;
    if (!name.isEmpty() && row["title"].toString().contains(name, Qt::CaseInsensitive)) {
      if (matching) return false;
      matching = id;
    }
  }
  if (!matching && count != 1) return false;
  v.selectEntry({{"app", d->app}, {"id", matching ? matching : only}});
  return true;
}
void DocumentCenter::automaticReturns() {
  for (auto &d : docs) {
    if (!d.ready) continue;
    if (!policyAvailable || d.epoch != v.epoch || !v.personalControl() || v.oneTimePair ||
        v.onSecureDesktop || v.desktopPause || !d.grant || v.fileCenter.selectedFolder) {
      d.ready = false;
      emit directResult("manualReturn");
      emit changed();
      continue;
    }
    if (!personalEdit() || !v.fileCenter.idle() || d.job || d.op) {
      returnQueue.start(750);
      return;
    }
    d.ready = false;
    d.returning = true;
    if (!retrieve(d.id)) {
      d.returning = false;
      emit directResult("manualReturn");
      emit changed();
    }
  }
}
bool DocumentCenter::retrieve(QString key) {
  auto &x = v.fileCenter;
  auto *d = find(key);
  if (!d || d->original.isEmpty())
    return false;
  if (d->state == "reconnected" && (!v.personalControl() || v.oneTimePair ||
      v.onSecureDesktop || v.desktopPause || v.suspended || v.hiddenView ||
      !x.canEdit || x.selectedFolder || x.connection != v.peer.get() || !x.start()))
    return false;
  if (!canReturn(*d))
    return false;
  x.dismissSync();
  auto target =
      "Returns/" + opaque().left(12) + "/" + QFileInfo(d->local).fileName();
  d->job = x.exchange->submit(
      {FileOp::Download, d->remote.toStdString(), target.toStdString()});
  if (!d->job)
    return false;
  // The manual action takes over the pending automatic return. Either
  // starts a single transaction bound to the current view and permissions.
  d->watch = 0;
  d->ready = false;
  if (d->direct || d->returning) {
    d->transferView = v.transfersOnly();
    d->epoch = v.epoch;
    d->inputVersion = v.inputVersion;
    d->viewerGeneration = v.viewerGeneration;
  }
  d->state = "receiving";
  d->proposed.clear();
  d->error = 0;
  emit changed();
  return true;
}
bool DocumentCenter::publish(QString key, QString digest) {
  auto &x = v.fileCenter;
  auto *d = find(key);
  if (!d || d->state != "review" || d->incoming.isEmpty() ||
      d->proposed != digest || !canReturn(*d) ||
      ((d->transferView || v.transfersOnly()) && !sameView(*d)))
    return false;
  FileJob job{FileOp::PublishLocal,
              d->incoming.toStdString(),
              QFileInfo(d->local).fileName().toStdString(),
              false,
              d->original.toStdString(),
              d->proposed.toStdString(),
              d->grant};
  x.dismissSync();
  d->job = x.exchange->submit(std::move(job));
  if (!d->job)
    return false;
  x.documentRoots.insert(d->job, QFileInfo(d->local).absolutePath());
  d->state = "publishing";
  d->error = 0;
  emit changed();
  return true;
}
void DocumentCenter::finish(const FileResult &r) {
  if (!r.job.dropTicket.empty()) {
    if (!windowDrop.jobs.remove(r.id))
      return;
    if (r.status || windowDrop.epoch != v.epoch || !acceptsWindowDrop())
      return abortDrop();
    windowDrop.conflict |= r.conflict || r.actual != r.job.target;
    windowDrop.bytes += r.progress.bytes;
    ++windowDrop.count;
    v.fileCenter.waitForDelivery(r.id, windowDrop.ticket, windowDrop.count, windowDrop.bytes);
    if (windowDrop.jobs.isEmpty()) {
      windowDrop.committing = true;
      windowDrop.op = v.send({{"action", "finishDrop"}, {"ticket", windowDrop.ticket}});
      waitForDrop();
    }
    return;
  }
  if (directWrite && directWrite == r.id) {
    directWrite = 0;
    emit directResult(r.status ? "writebackError"
                               : r.conflict ? "conflict" : "savedWindows");
    return;
  }
  if (paste.jobs.remove(r.id)) {
    if (r.status || r.actual != r.job.target || !currentPaste())
      return cancelPaste();
    if (paste.jobs.isEmpty()) {
      paste.request["action"] = "pasteFiles";
      paste.committing = true;
      paste.op = v.send(paste.request);
      if (!paste.op)
        cancelPaste();
    }
    return;
  }
  for (auto &d : docs) {
    if (r.job.op == FileOp::RestoreLocal && r.job.selection && !r.status &&
        !r.conflict && d.grant == r.job.selection && !d.job) {
      d.original = QString::fromStdString(r.digest);
      d.proposed.clear();
      d.state = "restored";
      d.error = 0;
      emit changed();
      return;
    }
    if (!d.job || d.job != r.id)
      continue;
    d.job = 0;
    d.error = r.status;
    if (r.status) {
      d.state = "error";
    } else if (r.job.op == FileOp::Upload) {
      d.remote = QString::fromStdString(r.actual);
      d.original = QString::fromStdString(r.digest);
      d.state = "sent";
      if (d.app.isEmpty()) rememberDefault(d);
      open(d);
    } else if (r.job.op == FileOp::Download) {
      d.incoming = QString::fromStdString(r.actual);
      d.proposed = QString::fromStdString(r.digest);
      d.state = d.proposed == d.original ? "same" : "review";
      if ((d.direct || d.returning) && d.state == "review" && sameView(d) &&
          (!d.returning || (personalEdit() && !v.oneTimePair && !v.onSecureDesktop && !v.desktopPause)) &&
          publish(d.id, d.proposed))
        return;
    } else if (r.job.op == FileOp::PublishLocal) {
      d.result = below(QFileInfo(d.local).absolutePath(),
                       QString::fromStdString(r.actual));
      if (r.conflict) {
        d.state = "conflict";
        d.grant.reset();
      } else {
        d.original = QString::fromStdString(r.digest);
        d.state = "saved";
      }
    }
    const bool notify = d.direct || d.returning;
    d.returning = false;
    if (notify)
      emit directResult(!r.status && r.conflict ? QStringLiteral("conflict")
                                                : d.state);
    emit changed();
    return;
  }
}
bool DocumentCenter::acceptsPaste() const {
  auto s = v.dataControls.clipboardStatus();
  return supportsPaste && v.personalControl() && !v.suspended && !v.hiddenView &&
         !v.isPreview && v.peer && granted(v.rights, fileRights | Input | ClipFile) &&
         s.ready && (s.rights & ClipFile) && (s.mode & ToHost);
}
bool DocumentCenter::acceptsWindowDrop() const {
  return supportsDrop && v.personalControl() && !v.suspended && !v.hiddenView &&
         v.isFusion && !v.isPreview && !v.onSecureDesktop && v.peer &&
         granted(v.rights, Input | Fusion | FileReceive);
}
// Only the release sends a selection. A stationary hover may ask the
// foreground Explorer view which kind of directory lies under the cursor.
void DocumentCenter::previewDrop(const QJsonObject &source, const QJsonObject &location,
                                 qint64 serial) {
  const auto x = location["x"].toDouble(-1), y = location["y"].toDouble(-1);
  if (serial <= 0 || !source["dropPreview"].toBool() || !acceptsWindowDrop() ||
      droppingFiles() || pastingFiles() || v.fileCenter.syncId || source["menu"].toBool() ||
      !v.canControlSource(source) || !(x >= 0 && x < 1 && y >= 0 && y < 1))
    return;
  const auto op = v.send({{"action", "dropPreview"}, {"id", source["id"]},
                          {"track", source["track"]}, {"geometry", source["geometry"]},
                          {"x", x}, {"y", y}});
  pendingDropHint = {op, v.epoch, v.viewerGeneration, serial, v.inputVersion, source["id"].toInt()};
}
QJsonObject DocumentCenter::dropHint(const QJsonObject &source, const QJsonObject &reply) {
  const auto into = reply["dropInto"].toString();
  if (!pendingDropHint.op || reply["op"].toInteger() != qint64(pendingDropHint.op) ||
      pendingDropHint.id != source["id"].toInt() || reply["id"] != source["id"] ||
      pendingDropHint.epoch != v.epoch || pendingDropHint.generation != v.viewerGeneration ||
      pendingDropHint.input != v.inputVersion || reply["inputVersion"].toInteger(-1) != v.inputVersion ||
      reply["track"] != source["track"] || reply["geometry"] != source["geometry"] ||
      (into != "child" && into != "current" && into != "pickFolder") || !source["dropPreview"].toBool() ||
      !acceptsWindowDrop() || droppingFiles() || !v.canControlSource(source))
    return {};
  auto token = std::exchange(pendingDropHint, Preview{});
  QJsonObject hint{{"type", "dropPreview"}, {"id", token.id}, {"dropInto", into},
          {"serial", token.serial}, {"op", qint64(token.op)}, {"epoch", qint64(v.epoch)},
          {"track", source["track"]}, {"geometry", source["geometry"]},
          {"inputVersion", qint64(token.input)}, {"viewerGeneration", token.generation}};
  const int x = reply["rowLeft"].toInt(-1), y = reply["rowTop"].toInt(-1),
            endX = reply["rowRight"].toInt(-1), endY = reply["rowBottom"].toInt(-1);
  if (into == "child" && x >= 0 && y >= 0 && x < endX && y < endY &&
      endX <= source["width"].toInt() && endY <= source["height"].toInt())
    hint["row"] = QJsonArray{x, y, endX, endY};
  return hint;
}
bool DocumentCenter::dropOnWindow(const QList<QUrl> &urls, const QJsonObject &source,
                                  const QJsonObject &location) {
  const auto x = location["x"].toDouble(-1), y = location["y"].toDouble(-1);
  if (!acceptsWindowDrop() || (location["currentFolder"].toBool() && !supportsSendHere) ||
      droppingFiles() || pastingFiles() || v.fileCenter.syncId ||
      !v.canControlSource(source) || !(x >= 0 && x < 1 && y >= 0 && y < 1) ||
      source["menu"].toBool() || urls.isEmpty() || urls.size() > 32)
    return false;
  WindowDrop next;
  next.ticket = opaque();
  next.source = source["id"].toInt();
  next.epoch = v.epoch;
  QJsonArray items;
  QSet<QString> unique;
  for (const auto &url : urls) {
    if (!url.isValid() || !url.isLocalFile() || !url.authority().isEmpty() ||
        url.hasQuery() || url.hasFragment())
      return false;
    auto path = url.toLocalFile();
    if (path.size() > 1 && path.endsWith('/'))
      path.chop(1);
    QFileInfo info(path);
    auto name = info.fileName();
    if (!safe(path) || !info.isReadable() || info.isSymLink() || info.isBundle() ||
        info.canonicalFilePath() != path || (!info.isFile() && !info.isDir()) ||
        name.startsWith('.') || !zp_file_valid(name.toUtf8().constData()))
      return false;
    const auto leaf = DataControls::distinctLeaf(name, unique);
    if (!zp_file_valid(leaf.toUtf8().constData()))
      return false;
    FileJob job{FileOp::Upload, name.toStdString(), leaf.toStdString(), info.isDir()};
    job.dropTicket = next.ticket.toStdString();
    job.selection.reset(zp_files_new(info.absolutePath().toUtf8().constData(), ZP_FILE_READ),
                        zp_files_free);
    if (!job.selection)
      return false;
    items.append(QJsonObject{{"name", leaf}, {"folder", info.isDir()}});
    next.uploads << std::move(job);
  }
  if (!v.fileCenter.start())
    return false;
  QJsonObject request{{"action", "beginDrop"}, {"ticket", next.ticket}, {"items", items},
                      {"id", source["id"]}, {"track", source["track"]},
                      {"geometry", source["geometry"]}, {"x", x}, {"y", y}};
  if (location["currentFolder"].toBool())
    request["currentFolder"] = true;
  else if (location["previewOp"].toInteger() > 0 && source["dropPreview"].toBool())
    request["previewOp"] = location["previewOp"];
  pendingDropHint = {};
  next.op = v.send(request);
  if (!next.op)
    return false;
  windowDrop = std::move(next);
  const auto language = v.prefs.value("language");
  v.surfaceNotice(windowDrop.source, language == "en" ? QStringLiteral("Sending to this window…")
      : language == "zh-Hant" ? QStringLiteral("正在傳送至此視窗…") : QStringLiteral("正在发送到此窗口…"));
  emit directResult("dropSending");
  waitForDrop();
  return true;
}
void DocumentCenter::waitForDrop() {
  if (!windowDrop.op)
    return abortDrop();
  QTimer::singleShot(8000, this, [this, op = windowDrop.op, ticket = windowDrop.ticket] {
    if (windowDrop.ticket == ticket && windowDrop.op == op)
      abortDrop("timeout");
  });
}
void DocumentCenter::dropReply(const QJsonObject &ack) {
  const auto expected = windowDrop.committing ? "finishDrop" : "beginDrop";
  if (ack["action"] != expected || !ack["ok"].toBool() ||
      windowDrop.epoch != v.epoch || !v.fileCenter.exchange)
    return abortDrop(ack["dropError"].toString(windowDrop.committing ? "delivery" : "target"));
  if (windowDrop.committing) {
    bool copy = windowDrop.conflict || ack["copy"].toBool();
    v.fileCenter.windowBatch.clear();
    v.fileCenter.finishDelivery(windowDrop.ticket, true, copy, ack["dropInto"].toString());
    v.dropCenter.receipt(windowDrop.source, false, copy ? "copy" : "delivered",
                         ack["dropInto"].toString(), windowDrop.count, windowDrop.bytes);
    windowDrop = {};
    emit directResult(copy ? "dropCopy" : "dropDelivered");
    return;
  }
  if (!acceptsWindowDrop())
    return abortDrop();
  windowDrop.op = 0;
  for (auto &job : windowDrop.uploads) {
    auto id = v.fileCenter.exchange->submit(std::move(job));
    if (!id)
      return abortDrop();
    windowDrop.jobs.insert(id);
    v.fileCenter.windowBatch.append(id);
  }
  windowDrop.uploads.clear();
}
void DocumentCenter::abortDrop(const QString &reason) {
  if (!droppingFiles())
    return;
  auto old = std::exchange(windowDrop, WindowDrop{});
  const bool partial = old.count > 0 && !old.committing;
  auto &last = v.fileCenter.lastFinished;
  if (partial && v.fileCenter.windowBatch.contains(last.value("id").toULongLong()))
    last.insert("unconfirmed", true);
  v.fileCenter.windowBatch.clear();
  v.fileCenter.finishDelivery(old.ticket, false);
  if (v.fileCenter.exchange)
    for (auto job : old.jobs)
      v.fileCenter.exchange->cancel(job);
  if (v.epoch == old.epoch && v.peer) {
    v.send({{"action", "cancelDrop"}, {"ticket", old.ticket}});
    const bool invalid = reason == "delivered" || reason == "copy";
    v.dropCenter.receipt(old.source, false, partial ? QStringLiteral("partial") :
        invalid ? QStringLiteral("interrupted") : reason);
  }
  emit directResult("dropInterrupted");
}
bool DocumentCenter::currentPaste() const {
  auto &data = v.dataControls;
  return paste.board && acceptsPaste() && paste.epoch == v.epoch &&
         paste.generation == v.viewerGeneration && paste.input == v.inputVersion &&
         paste.clip == data.clipboardStatus().epoch && data.clipboardDevice &&
         paste.board == data.clipboardDevice->sequence();
}
void DocumentCenter::cancelPaste() {
  if (!paste.board)
    return;
  auto old = std::exchange(paste, Paste{});
  if (v.fileCenter.exchange)
    for (auto id : old.jobs)
      v.fileCenter.exchange->cancel(id);
  emit directResult("pasteInterrupted");
}
bool DocumentCenter::pasteFromFinder(const QJsonObject &source, uint64_t sequence) {
  if (!acceptsPaste() || !sequence || paste.board || droppingFiles() || v.fileCenter.syncId)
    return false;
  auto &data = v.dataControls;
  auto paths = pastedPaths(data.clipboardDevice.get(), sequence);
  if (paths.isEmpty() || paths.size() > 32)
    return false;
  // Accept only local Finder URLs, and only at this exact copy revision.
  // The peer gets an opaque ticket and leaf names, never source directories.
  Paste next;
  const auto ticket = opaque();
  QJsonArray names;
  QSet<QString> unique;
  for (auto path : paths) {
    QFileInfo info(path);
    auto name = info.fileName();
    if (!safe(path) || !info.isReadable() ||
        info.isSymLink() || info.isBundle() || info.canonicalFilePath() != path ||
        (!info.isFile() && !info.isDir()) || name.startsWith('.') ||
        !zp_file_valid(name.toUtf8().constData()))
      return false;
    const auto leaf = DataControls::distinctLeaf(name, unique);
    if (!zp_file_valid(leaf.toUtf8().constData()))
      return false;
    FileJob job{FileOp::Upload, name.toStdString(),
                ("Clipboard/" + ticket + "/" + leaf).toStdString(), info.isDir()};
    job.selection.reset(zp_files_new(info.absolutePath().toUtf8().constData(), ZP_FILE_READ),
                        zp_files_free);
    if (!job.selection)
      return false;
    next.uploads << std::move(job);
    names.append(leaf);
  }
  if (!v.fileCenter.start())
    return false;
  next.board = sequence;
  next.epoch = v.epoch;
  next.generation = v.viewerGeneration;
  next.input = v.inputVersion;
  next.clip = data.clipboardStatus().epoch;
  next.request = {{"action", "beginPaste"}, {"ticket", ticket},
                  {"id", source["id"]}, {"track", source["track"]},
                  {"geometry", source["geometry"]}};
  next.op = v.send(next.request);
  if (!next.op)
    return false;
  next.request["items"] = names;
  paste = std::move(next);
  emit directResult("pasteSending");
  QTimer::singleShot(90000, this, [this, ticket] {
    if (paste.request["ticket"] == ticket)
      cancelPaste();
  });
  return true;
}
void DocumentCenter::pasteReply(const QJsonObject &ack) {
  if (ack["action"] != paste.request["action"] || !ack["ok"].toBool() ||
      !currentPaste() || !v.fileCenter.exchange)
    return cancelPaste();
  if (paste.committing) {
    paste = {};
    emit directResult("pasteDelivered");
    return;
  }
  paste.op = 0;
  for (auto &job : paste.uploads) {
    const auto id = v.fileCenter.exchange->submit(std::move(job));
    if (!id)
      return cancelPaste();
    paste.jobs.insert(id);
  }
  paste.uploads.clear();
}
bool DocumentCenter::remove(QString key) {
  for (qsizetype i = 0; i < docs.size(); ++i) {
    if (docs[i].id == key && !docs[i].job && !docs[i].op) {
      docs.removeAt(i);
      emit changed();
      return true;
    }
  }
  return false;
}
bool DocumentCenter::reveal(QString key) {
  auto *d = find(key);
  auto &x = v.fileCenter;
  if (!d || !x.exchange || x.folder.isEmpty() || d->incoming.isEmpty())
    return false;
  // Reveal a directory only. Do not execute a returned file or dispatch a
  // remote-controlled association on this machine.
  const auto dir = QFileInfo(below(x.folder, d->incoming)).absolutePath();
  if (!dir.startsWith(x.folder + "/") ||
      QFileInfo(dir).canonicalFilePath() != dir || !QFileInfo(dir).isDir())
    return false;
  return QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}
