#include "TransferCenter.h"
#include "filecopy.h"
#include "policy.h"
#include "transfer.h"
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QUrl>
#include <QUuid>
#include <algorithm>
#include <utility>
using namespace zeph;
namespace {
QString str(const std::string &v) { return QString::fromStdString(v); }
QString leaf(const QString &p) { return p.section('/', -1); }
QString below(QString dir, QString name) {
  return dir.isEmpty() ? name : dir + "/" + name;
}
} // namespace
TransferCenter::TransferCenter() {
  tick.setInterval(100);
  connect(&tick, &QTimer::timeout, this, &TransferCenter::process);
  update();
}
void TransferCenter::bind(Peer *peer, uint32_t bits, bool edit, QString root,
                          int version, bool selected, bool recycle,
                          QStringList locations) {
  auto grant = sanitize(bits) & fileRights;
  if (!grant || !peer || (selected && version < 5)) {
    if (connection)
      close();
    return;
  }
  edit = edit && grant == fileRights;
  recycle = recycle && grant == fileRights && version >= 6;
  if (version < 6 || grant != fileRights || selected)
    locations.clear();
  locations.removeIf([](const QString &id) {
    return id != "@home" && !(id.size() == 7 && id.startsWith("@disk-") &&
        id.back() >= u'A' && id.back() <= u'Z');
  });
  locations.removeDuplicates();
  locations.sort();
  if (locations.removeOne("@home"))
    locations.prepend("@home");
  const bool compare = version >= 2 && (grant & FileSend);
  const bool restores = version >= 3 && edit;
  if (connection == peer && grant == allowed && canEdit == edit &&
      canCompare == compare && canRestore == restores && folder == root &&
      selectedFolder == selected && canRecycle == recycle && places == locations &&
      supportsNewFolder == (version >= 6))
    return;
  close();
  connection = peer;
  folder = root;
  allowed = grant;
  canEdit = edit;
  canCompare = compare;
  canRestore = restores;
  selectedFolder = selected;
  places = std::move(locations);
  supportsNewFolder = version >= 6;
  canRecycle = recycle;
  update();
}
void TransferCenter::close() {
  tick.stop();
  emit closed();
  if (exchange)
    exchange->revoke();
  exchange.reset();
  folder.clear();
  places.clear();
  connection = nullptr;
  allowed = 0;
  canEdit = canCompare = canRestore = selectedFolder = canRecycle = false;
  mutationId = previewId = 0;
  supportsNewFolder = false;
  preview = {};
  removal.clear();
  backups.clear();
  documentRoots.clear();
  clearReview();
  cap = lastError = 0;
  originals.clear();
  pastePending.clear();
  panes[0] = {};
  panes[1] = {};
  recent.clear();
  emit listsChanged();
  update();
}
bool TransferCenter::start() {
  if (!connection || !allowed || folder.isEmpty())
    return false;
  if (exchange)
    return exchange->active();
  // Refuse symbolic links. The Rust grant also re-opens each ancestor
  // without following links and verifies identity on every operation.
  if (!QDir::isAbsolutePath(folder) || QFileInfo(folder).isSymLink() ||
      !QDir().mkpath(folder, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                 QFileDevice::ExeOwner) ||
      QFileInfo(folder).canonicalFilePath() != folder) {
    lastError = ZP_FILE_UNSAFE;
    update();
    return false;
  }
  try {
    exchange = std::make_unique<Exchange>(connection->port(Stream::Files),
                                          false, allowed, folder.toStdString(),
                                          canEdit, canRecycle);
  } catch (...) {
    lastError = ZP_FILE_IO;
    update();
    return false;
  }
  exchange->limit(cap);
  lastError = 0;
  tick.start();
  browse(false, {});
  if (allowed & FileSend)
    browse(true, {});
  update();
  return true;
}
bool TransferCenter::reveal() {
  if (!exchange || !exchange->active() ||
      QFileInfo(folder).canonicalFilePath() != folder)
    return false;
  return QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}
bool TransferCenter::browse(bool remote, QString target) {
  auto &pane = panes[remote];
  if (!exchange || syncId || pane.request || (remote && !(allowed & FileSend)))
    return false;
  if (remote && (previewId || !removal.isEmpty()))
    dismissRecycle();
  if (target != pane.directory || review.value("phase") == "ready")
    dismissSync();
  pane.request = exchange->submit(
      {remote ? FileOp::RemoteList : FileOp::LocalList, target.toStdString()});
  if (!pane.request)
    lastError = ZP_FILE_BUSY;
  update();
  return pane.request;
}
int TransferCenter::copyItems(bool fromHost, QStringList selection) {
  if (!exchange || syncId || !(allowed & (fromHost ? FileSend : FileReceive)) ||
      selection.size() > 256)
    return 0;
  auto &source = panes[fromHost];
  auto &dest = panes[!fromHost];
  if (source.request || dest.request)
    return 0;
  dismissSync();
  QSet<QString> wanted(selection.begin(), selection.end());
  int submitted = 0;
  for (const auto &entry : std::as_const(source.entries)) {
    auto row = entry.toMap();
    auto name = row["path"].toString();
    if (!wanted.remove(name))
      continue;
    FileJob job{fromHost ? FileOp::Download : FileOp::Upload,
                name.toStdString(),
                below(dest.directory, leaf(name)).toStdString(),
                row["folder"].toBool()};
    if (exchange->submit(job))
      ++submitted;
  }
  lastError = submitted == selection.size() ? 0 : ZP_FILE_BUSY;
  update();
  return submitted;
}
bool TransferCenter::paste(bool fromHost, const QStringList &paths) {
  if (!exchange || paths.isEmpty() || paths.size() > 256 ||
      !pastePending.isEmpty() || panes[0].request || panes[1].request ||
      allowed != fileRights)
    return false;
  auto parent = [](const QString &p) {
    return p.left(std::max<qsizetype>(0, p.lastIndexOf('/')));
  };
  auto dir = parent(paths.first());
  for (auto &p : paths)
    if (parent(p) != dir)
      return false;
  if (!browse(fromHost, dir))
    return false;
  pastePending = paths;
  pasteFromHost = fromHost;
  return true;
}
bool TransferCenter::hasWork() const {
  if (!exchange || !exchange->active())
    return false;
  return exchange->progress().hasWork() || mutationId || syncId ||
         !pastePending.isEmpty();
}
bool TransferCenter::idle() const {
  if (!exchange || !exchange->active() || previewId || panes[0].request ||
      panes[1].request)
    return false;
  return !hasWork() && !exchange->progress().paused;
}
bool TransferCenter::validFolderName(bool remote, QString parent,
                                     QString name) const {
  const auto &pane = panes[remote];
  if ((remote && !supportsNewFolder) ||
      !(allowed & (remote ? FileReceive : FileSend)) ||
      parent != pane.directory || name.contains('/') ||
      name.contains(QChar::Null) || name.isEmpty() || name.trimmed() != name)
    return false;
  auto key = name.normalized(QString::NormalizationForm_C).toCaseFolded();
  for (const auto &e : std::as_const(pane.entries))
    if (e.toMap()["name"]
            .toString()
            .normalized(QString::NormalizationForm_C)
            .toCaseFolded() == key)
      return false;
  return zp_file_valid(below(parent, name).toStdString().c_str());
}
bool TransferCenter::createFolder(bool remote, QString parent, QString name) {
  if (!idle() || !validFolderName(remote, parent, name))
    return false;
  auto path = below(parent, name).toStdString();
  FileJob job{remote ? FileOp::RemoteFolder : FileOp::LocalFolder, path, path,
              true};
  job.newFolder = true;
  mutationId = exchange->submit(std::move(job));
  if (!mutationId)
    return false;
  dismissSync();
  dismissRecycle();
  lastError = 0;
  update();
  return true;
}
bool TransferCenter::previewRecycle(QString path) {
  if (!canRecycle || !idle() || path.isEmpty())
    return false;
  for (const auto &e : std::as_const(panes[1].entries)) {
    auto entry = e.toMap();
    if (entry["path"].toString() != path || entry["folder"].toBool())
      continue;
    dismissSync();
    dismissRecycle();
    previewId = exchange->submit({FileOp::PreviewRecycle, path.toStdString()});
    if (!previewId)
      return false;
    removal = {{"path", path}, {"waiting", true}};
    lastError = 0;
    update();
    return true;
  }
  return false;
}
void TransferCenter::dismissRecycle() {
  if (exchange && previewId)
    exchange->cancel(previewId);
  previewId = 0;
  preview = {};
  removal.clear();
  update();
}
bool TransferCenter::confirmRecycle(QString token) {
  if (!canRecycle || token.isEmpty() ||
      token != removal.value("token").toString() || !idle() ||
      preview.op != FileOp::Recycle)
    return false;
  mutationId = exchange->submit(preview);
  if (!mutationId)
    return false;
  dismissSync();
  dismissRecycle();
  return true;
}
bool TransferCenter::writeBack(QString path) {
  return submitWriteBack(path) != 0;
}
uint64_t TransferCenter::submitWriteBack(const QString &path) {
  if (!exchange || syncId || !canEdit || !originals.contains(path))
    return 0;
  dismissSync();
  auto base = originals.value(path);
  const auto id = exchange->submit(
      {FileOp::Upload, path.toStdString(), base.remote, false, base.hash});
  if (id)
    update();
  return id;
}
void TransferCenter::pause(bool value) {
  if (exchange && !mutationId)
    exchange->pause(value);
  update();
}
void TransferCenter::cancel() {
  // Once submitted, an atomic rename must receive its result. A dropped
  // connection still leaves the file recoverable on the host.
  if (mutationId)
    return;
  if (exchange && syncId) {
    cancelling = true;
    tasks.clear();
    exchange->cancel(syncId);
  } else if (exchange) {
    const auto p = exchange->progress();
    if (p.transferring())
      exchange->cancel(p.id);
  }
  update();
}
void TransferCenter::limit(int kib) {
  cap = std::clamp(kib, 0, 1048576);
  if (exchange)
    exchange->limit(cap);
  update();
}
bool TransferCenter::restore(QString ticket) {
  if (!idle() || !backups.contains(ticket))
    return false;
  auto job = backups.value(ticket);
  bool undo = job.op == FileOp::UndoRecycle;
  if (undo ? !canRecycle : !(canRestore && canEdit))
    return false;
  const auto id = exchange->submit(job);
  if (!id)
    return false;
  dismissSync();
  if (undo)
    mutationId = id;
  else {
    if (job.selection)
      for (const auto &event : std::as_const(recent)) {
        auto r = event.toMap();
        if (r["restore"] == ticket)
          documentRoots.insert(id, r["directory"].toString());
      }
    forgetTicket(ticket);
  }
  update();
  return true;
}
void TransferCenter::forgetTicket(const QString &ticket) {
  if (ticket.isEmpty())
    return;
  backups.remove(ticket);
  for (auto &event : recent) {
    auto r = event.toMap();
    if (r.value("restore") == ticket) {
      r.remove("restore");
      event = r;
      break;
    }
  }
  emit listsChanged();
}
void TransferCenter::clearHistory() {
  backups.clear();
  recent.clear();
  emit listsChanged();
}
void TransferCenter::update() {
  auto p = exchange ? exchange->progress() : FileProgress{};
  QVariantMap next{
      {"allowed", bool(allowed)},
      {"selectedFolder", selectedFolder},
      {"locations", places},
      {"recycle", canRecycle},
      {"newFolder", supportsNewFolder && bool(allowed & FileReceive)},
      {"removal", removal},
      {"mutating", bool(mutationId)},
      {"download", bool(allowed & FileSend)},
      {"upload", bool(allowed & FileReceive)},
      {"writeback", canEdit},
      {"canRestore", canRestore},
      {"compare", canCompare && !places.contains(panes[1].directory)},
      {"syncing", bool(syncId)},
      {"open", bool(exchange && exchange->active())},
      {"local", panes[0].directory},
      {"remote", panes[1].directory},
      {"loading", bool(panes[0].request || panes[1].request)},
      {"active", p.transferring()},
      {"bytes", qint64(p.bytes)},
      {"total", qint64(p.total)},
      {"resumed", qint64(p.resumed)},
      {"pending", int(p.queuedTransfers)},
      {"paused", p.paused},
      {"name", p.transferring() ? str(p.name) : QString{}},
      {"limit", cap},
      {"error", lastError}};
  if (next != info) {
    info = next;
    emit changed();
  }
}
void TransferCenter::collect(int side, FileResult &r) {
  auto &p = panes[side];
  if (p.request != r.id)
    return;
  p.request = 0;
  if (r.status)
    return;
  p.directory = str(r.job.source);
  std::sort(r.entries.begin(), r.entries.end(), [](auto &a, auto &b) {
    if (a.directory != b.directory)
      return a.directory;
    return a.path < b.path;
  });
  p.entries.clear();
  for (auto &e : r.entries) {
    auto path = str(e.path);
    auto edit = originals.constFind(path);
    auto writable =
        canEdit && !side && !e.directory && edit != originals.constEnd();
    p.entries.append(
        QVariantMap{{"path", path},
                    {"name", leaf(path)},
                    {"folder", e.directory},
                    {"size", qint64(e.size)},
                    {"edit", writable},
                    {"origin", writable ? str(edit->remote) : QString{}}});
  }
}
void TransferCenter::process() {
  if (!exchange)
    return;
  if (!exchange->active()) {
    close();
    lastError = ZP_FILE_DENIED;
    update();
    return;
  }
  auto events = exchange->results();
  bool refresh[2] = {};
  for (auto &r : events) {
    if (r.job.op == FileOp::PreviewRecycle && r.id != previewId)
      continue; // dismissal also discards a late cancel or error
    if (r.status)
      lastError = r.status;
    if (!r.job.dropTicket.empty()) {
      // Direct window drops are outside the exchange pane and never become
      // editable originals or upload-history paths.
      emit completed(r);
      continue;
    }
    if (r.job.op == FileOp::Download && r.job.selection) {
      // A Finder promise lives outside both panes. Never create a writeback
      // record, history path or a pane refresh for the private staging file.
      lastError = r.status;
      emit completed(r);
      continue;
    }
    if (r.job.op == FileOp::LocalList || r.job.op == FileOp::RemoteList) {
      bool remote = r.job.op == FileOp::RemoteList;
      collect(remote, r);
      if (remote == pasteFromHost && !pastePending.isEmpty()) {
        auto paths = std::exchange(pastePending, QStringList());
        if (!r.status)
          copyItems(remote, paths);
      }
      continue;
    }
    if (r.job.op == FileOp::PreviewRecycle) {
      if (r.id == previewId) {
        previewId = 0;
        removal["waiting"] = false;
        if (!r.status && canRecycle) {
          preview = r.job;
          preview.op = FileOp::Recycle;
          removal["token"] = QUuid::createUuid().toString(QUuid::Id128);
          removal["sha"] = str(r.digest);
          removal["bytes"] = qint64(r.progress.total);
        } else
          removal["error"] = r.status;
      }
      continue;
    }
    bool recycled = r.job.op == FileOp::Recycle;
    bool recovered = r.job.op == FileOp::UndoRecycle;
    if (mutationId == r.id)
      mutationId = 0;
    bool syncJob = syncId && r.id == syncId;
    if (syncJob) {
      syncResult(r);
      if (!syncId && r.job.op != FileOp::Compare) {
        refresh[0] = true;
        refresh[1] = bool(allowed & FileSend);
      }
    }
    if (r.job.op == FileOp::Compare)
      continue;
    const auto selectedRoot = documentRoots.take(r.id);
    emit completed(r);
    bool restoring =
        r.job.op == FileOp::RestoreLocal || r.job.op == FileOp::RestoreRemote;
    auto down =
        r.job.op == FileOp::Download || r.job.op == FileOp::LocalFolder ||
        r.job.op == FileOp::RestoreLocal || r.job.op == FileOp::PublishLocal;
    if (!r.status) {
      if (!syncJob) {
        lastError = 0;
        refresh[!down] = true;
      }
      if (recycled || recovered) {
        originals.removeIf([&](QHash<QString, Original>::iterator i) {
          return i.value().remote == r.actual;
        });
        refresh[0] = true;
        if (recovered)
          forgetTicket(str(r.job.recycleKey));
      } else if (!r.job.selection && restoring && !r.conflict) {
        if (down)
          originals.remove(str(r.actual));
        else
          originals.removeIf([&](QHash<QString, Original>::iterator i) {
            return i.value().remote == r.actual;
          });
        refresh[0] = true;
      } else if (!r.job.selection && !restoring && !r.job.directory &&
                 canEdit) {
        if (down)
          originals[str(r.actual)] = {r.job.source, r.digest};
        else if (!r.job.base.empty()) {
          if (r.conflict)
            originals.remove(str(r.job.source));
          else
            originals[str(r.job.source)] = {r.job.target, r.digest};
          refresh[0] = true;
        }
      }
    }
    QString ticket;
    if (recycled && canRecycle && !r.status) {
      auto undo = r.job;
      undo.op = FileOp::UndoRecycle;
      ticket = str(undo.recycleKey);
      backups.insert(ticket, std::move(undo));
    } else if (canRestore && !r.status && !r.conflict && !r.backup.empty() &&
               r.job.target == r.actual) {
      FileJob undo{down ? FileOp::RestoreLocal : FileOp::RestoreRemote,
                   r.backup,
                   r.actual,
                   false,
                   r.digest,
                   r.job.base,
                   down ? r.job.selection : nullptr};
      if (validRestore(undo)) {
        ticket = QUuid::createUuid().toString(QUuid::Id128);
        backups.insert(ticket, std::move(undo));
      }
    }
    recent.prepend(
        QVariantMap{{"name", str(r.job.source)},
                    {"directory", selectedRoot},
                    {"restore", ticket},
                    {"restored", restoring || recovered},
                    {"recycled", recycled},
                    {"recovered", recovered},
                    {"folderCreated", r.job.op == FileOp::RemoteFolder ||
                                          r.job.op == FileOp::LocalFolder},
                    {"localEdit", r.job.op == FileOp::PublishLocal},
                    {"target", str(r.actual)},
                    {"down", down},
                    {"bytes", qint64(r.progress.bytes)},
                    {"resumed", qint64(r.progress.resumed)},
                    {"status", r.status},
                    {"conflict", r.conflict},
                    {"backup", str(r.backup)},
                    {"sha", str(r.digest)}});
    if (recent.size() > 64) {
      backups.remove(recent.last().toMap()["restore"].toString());
      recent.removeLast();
    }
  }
  for (int i = 0; i < 2; ++i)
    if (refresh[i])
      browse(i, panes[i].directory);
  if (!events.empty())
    emit listsChanged();
  update();
}
