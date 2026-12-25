#include "DocumentCenter.h"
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
  static const QSet<QString> types = {
      "txt",  "log", "md",   "csv",  "tsv",  "rtf", "docx", "xlsx",
      "pptx", "odt", "ods",  "odp",  "pdf",  "png", "jpg",  "jpeg",
      "bmp",  "tif", "tiff", "webp", "json", "xml"};
  return types.contains(ext);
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
  readiness.setInterval(200);
  connect(&readiness, &QTimer::timeout, this, &DocumentCenter::matchLaunch);
  connect(&v.fileCenter, &TransferCenter::closed, this, &DocumentCenter::reset);
  connect(&v.fileCenter, &TransferCenter::completed, this,
          &DocumentCenter::finish);
}
void DocumentCenter::receiveFiles(QList<QUrl> urls) {
  // Finder may post one QFileOpenEvent per URL. Never transfer in response to
  // an OS event alone. Coalesce the batch for a single local review.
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
        inspect(files);
      } else if (!v.requestShortcut(marker, files) && !files.isEmpty() &&
                 review.isEmpty()) {
        report("shortcut");
      }
    });
}
bool DocumentCenter::offerShortcut(QVariantMap shortcut, QList<QUrl> urls) {
  if (!review.isEmpty() || !v.dropCenter.offer().isEmpty())
    return false;
  if (readiness.isActive() || v.singleAgent() || (v.busy() && !v.idleLobby())) {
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
                    std::move(urls), QDeadlineTimer(120000), false};
  review = {{"connectToken", opaque()}, {"app", shortcut.value("title")},
            {"device", shortcut.value("deviceName")},
            {"count", proposedLaunch.urls.size()}};
  emit offerChanged();
  emit v.showWorkspace(4);
  emit presented();
  return true;
}

bool DocumentCenter::connectForReview(QString ticket) {
  if (ticket.isEmpty() || review.value("connectToken") != ticket ||
      proposedLaunch.key.isEmpty() || v.connected() || readiness.isActive())
    return false;
  auto launch = std::exchange(proposedLaunch, {});
  const QString result = launch.expiry.hasExpired() ? "expired" :
                         v.connectShortcut(launch.key, true);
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

void DocumentCenter::cancelOpening() {
  readiness.stop();
  pendingLaunch = {};
}
void DocumentCenter::matchLaunch() {
  auto &launch = pendingLaunch;
  if (launch.key.isEmpty() || launch.expiry.hasExpired() ||
      (!v.connected() && !v.opening()) || !review.isEmpty() ||
      !v.dropCenter.offer().isEmpty()) {
    cancelOpening();
    return;
  }
  if (!v.connected())
    return;
  if (v.deviceKey() != launch.device || v.singleAgent() || v.hiddenView) {
    cancelOpening();
    report("device");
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
    if (code(it.key()).left(32) == launch.handler) {
      found = true;
      break;
    }
  if (launch.expiry.remainingTime() > 1500 && (v.suspended || !found))
    return;
  auto ready = std::move(launch);
  cancelOpening();
  // Resolve the trusted marker again, then perform the normal fresh
  // per-file inspection. A second confirmation is required to transmit.
  if (!v.requestShortcut(v.shortcutFile(ready.key), std::move(ready.urls)) &&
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
  return inspect(std::move(urls), {}, {}, true);
}
bool DocumentCenter::canOpen(QString app) const {
  return supportsOpen && v.connected() && v.isFusion && !v.hiddenView &&
         !v.isPreview && !v.suspended &&
         granted(v.rights, Fusion | Launch | Input | FileReceive) &&
         !app.isEmpty() && !v.filtered(app) &&
         v.apps.value(app)["launchable"].toBool() &&
         v.apps.value(app)["documents"].toBool();
}
bool DocumentCenter::inspect(QList<QUrl> urls, QString app,
                             QString pinnedDevice, bool explicitDrop) {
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
        {"path", path}, {"folder", f.isDir()}, {"bytes", f.size()}});
  }
  auto &x = v.fileCenter;
  if (x.syncId || x.panes[1].request || !x.pastePending.isEmpty())
    return fail("busy");
  const bool single = !recursive && files.size() == 1 && documentSuffix(ext);
  QVariantList candidates;
  auto dir = x.panes[1].directory;
  setting = single && v.trusted() ? "documents/" + v.deviceKey() + "/" + ext
                                  : QString{};
  QVariantMap pref =
      setting.isEmpty() ? QVariantMap{} : v.settings.value(setting).toMap();
  const bool edit = single && x.canEdit;
  const QString saved = pref.value("mode").toString();
  QString mode =
      saved == "temporary" || (saved == "edit" && edit) ? saved : "copy";
  QString selected;
  if (single) {
    for (auto it = v.apps.cbegin(); it != v.apps.cend(); ++it) {
      if (!canOpen(it.key()))
        continue;
      auto title = it.value()["title"].toString().simplified().left(100);
      if (title.isEmpty())
        continue;
      candidates.append(QVariantMap{{"id", it.key()}, {"label", title}});
      if ((app.isEmpty() && pref.value("handler") == code(it.key())) ||
          (!app.isEmpty() &&
           (pinnedDevice.isEmpty() ? it.key() == app
                                   : code(it.key()).left(32) == app)))
        selected = it.key();
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const QVariant &a, const QVariant &b) {
                return a.toMap().value("label").toString().localeAwareCompare(
                           b.toMap().value("label").toString()) < 0;
              });
  }
  review = {{"token", opaque()},
            {"files", files},
            {"recursive", recursive},
            {"canEdit", edit},
            {"remember", !pref.isEmpty()},
            {"canRemember", !setting.isEmpty()},
            {"extension", ext},
            {"mode", mode},
            {"apps", candidates},
            {"selected", selected},
            {"unavailable", !app.isEmpty() && selected.isEmpty()},
            {"device", v.deviceName()},
            {"deviceKey", v.deviceKey()},
            {"remote", dir},
            {"epoch", qulonglong(v.epoch)},
            {"viewerGeneration", v.viewerGeneration},
            {"inputVersion", v.inputVersion}};
  if (explicitDrop && pinnedDevice.isEmpty() && v.personalControl()) {
    // Finder open events and shortcuts still enter review. Only an actual
    // local drop chooses a delivery and may skip the extra sheet.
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
QVariantList DocumentCenter::items() const {
  QVariantList out;
  for (auto &d : docs) {
    out.append(QVariantMap{{"id", d.id},
                           {"path", d.local},
                           {"target", d.remote},
                           {"mode", d.mode},
                           {"direct", d.direct},
                           {"phase", d.state},
                           {"status", d.error},
                           {"folder", d.folder},
                           {"opening", d.opening},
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
      (review.value("recursive").toBool() && !recursive) ||
      (mode != "copy" && mode != "temporary" && mode != "edit") ||
      (mode == "edit" && !(x.canEdit && review.value("canEdit").toBool())))
    return false;
  if (!app.isEmpty()) {
    bool listed = false;
    for (const auto &a : review.value("apps").toList())
      if (a.toMap().value("id") == app)
        listed = true;
    if (!listed || !canOpen(app) ||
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
  if (mode == "temporary")
    dir = below(dir, "Temporary/" + opaque().left(12));
  if (review.value("recursive").toBool() && mode != "temporary")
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
  if (!direct && !setting.isEmpty() && v.trusted()) {
    if (remember)
      v.settings.setValue(setting,
                          QVariantMap{{"mode", mode}, {"handler", code(app)}});
    else
      v.settings.remove(setting);
  }
  dismiss();
  x.update();
  emit changed();
  if (!direct)
    emit showDocuments();
  return true;
}
void DocumentCenter::open(Document &d) {
  if (d.app.isEmpty())
    return;
  d.opening = "unavailable";
  // File delivery may continue with an independent data grant. Launching
  // the selected app still belongs to the original control interval.
  if (d.epoch != v.epoch || d.inputVersion != v.inputVersion ||
      d.viewerGeneration != v.viewerGeneration || !canOpen(d.app) || d.folder ||
      d.original.isEmpty())
    return;
  d.op = v.send({{"action", "openDocument"},
                 {"app", d.app},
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
  if (windowDrop.op && windowDrop.op == uint64_t(j["op"].toInteger()))
    return dropReply(j);
  if (paste.op && paste.op == uint64_t(j["op"].toInteger()))
    return pasteReply(j);
  if (j["action"] != "openDocument" || j["op"].toInteger() <= 0)
    return;
  for (auto &d : docs) {
    if (d.op == uint64_t(j["op"].toInteger()) && d.epoch == v.epoch) {
      d.op = 0;
      d.opening = j["ok"].toBool() ? "launched" : "unavailable";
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
bool DocumentCenter::retrieve(QString key) {
  auto &x = v.fileCenter;
  auto *d = find(key);
  if (!d || d->original.isEmpty() || !canReturn(*d))
    return false;
  x.dismissSync();
  auto target =
      "Returns/" + opaque().left(12) + "/" + QFileInfo(d->local).fileName();
  d->job = x.exchange->submit(
      {FileOp::Download, d->remote.toStdString(), target.toStdString()});
  if (!d->job)
    return false;
  // The explicit Save to Mac click starts a new operation. A previous view
  // switch is fine, but any change during this download stops auto-publish.
  if (d->direct) {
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
      open(d);
    } else if (r.job.op == FileOp::Download) {
      d.incoming = QString::fromStdString(r.actual);
      d.proposed = QString::fromStdString(r.digest);
      d.state = d.proposed == d.original ? "same" : "review";
      if (d.direct && d.state == "review" && sameView(d) &&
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
    if (d.direct)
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
      (into != "child" && into != "current") || !source["dropPreview"].toBool() ||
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
  v.surfaceNotice(windowDrop.source, QStringLiteral("正在发送到此窗口…"));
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
    v.fileCenter.finishDelivery(windowDrop.ticket, true, copy);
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
