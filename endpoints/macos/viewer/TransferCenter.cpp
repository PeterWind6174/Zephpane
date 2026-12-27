#include "TransferCenter.h"
#include "DocumentCenter.h"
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
#include <chrono>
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
QString TransferCenter::menuProgress(const QString &language, bool compact) const {
  if (!info.value("open").toBool())
    return {};
  const auto tr = [&](const char *zh, const char *tw, const char *en) {
    return QString::fromUtf8(language == "en" ? en : language == "zh-Hant" ? tw : zh);
  };
  const auto finishing = [&] { return tr("正在完成…", "正在完成…", "Finishing…"); };
  // Directory listings share the same transfer engine. Neither their names
  // nor a successful staging write are user-visible delivery results.
  if (!info.value("payload").toBool())
    return info.value("saving").toInt() > 0 ? finishing() : QString{};
  const bool down = info.value("down").toBool();
  QString label = compact ? (down ? QStringLiteral("↓") : QStringLiteral("↑"))
                          : (down ? tr("接收", "接收", "Receiving") : tr("发送", "傳送", "Sending"));
  if (info.value("paused").toBool())
    return tr("传输已暂停", "傳輸已暫停", "Paused");
  const auto total = info.value("total").toULongLong();
  const auto bytes = info.value("bytes").toULongLong();
  if (total && bytes >= total)
    return finishing();
  if (info.value("waiting").toBool())
    return tr("等待传输…", "等待傳輸…", "Waiting…");
  if (info.value("batchSize").toInt() > 1)
    label += QStringLiteral(" %1/%2").arg(info.value("batchIndex").toInt())
                                      .arg(info.value("batchSize").toInt());
  return label + (total ? QStringLiteral(" %1%").arg(std::min(99, int(100.0 * bytes / total)))
                        : QStringLiteral("…"));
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
      supportsNewFolder == (version >= 6) && supportsCopyRestore == (version >= 7))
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
  supportsCopyRestore = version >= 7;
  canRecycle = recycle;
  update();
}
void TransferCenter::close() {
  tick.stop();
  retired = {};
  confirming.clear();
  windowBatch.clear();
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
  supportsNewFolder = supportsCopyRestore = false;
  copies.clear();
  paneCopies.clear();
  retries.clear();
  restoringTickets.clear();
  preview = {};
  removal.clear();
  backups.clear();
  documentRoots.clear();
  clearReview();
  cap = lastError = 0;
  lastFinished.clear();
  originals.clear();
  pastePending.clear();
  panes[0] = {};
  panes[1] = {};
  waiting.clear();
  unconfirmedFiles = 0;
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
bool TransferCenter::locateReceipt(qint64 seq) {
  // A new copy may have completed between mouse down and mouse up.
  if (seq <= 0 || lastFinished.value("seq").toLongLong() != seq ||
      !lastFinished.value("locatable").toBool())
    return false;
  for (const auto &entry : std::as_const(recent)) {
    const auto row = entry.toMap();
    if (row.value("receiptSeq").toLongLong() == seq)
      return locate(row);
  }
  return false;
}
bool TransferCenter::locate(QVariantMap record) {
  // Only navigate inside the active transfer pane, never launch a path
  // or follow a receipt from an earlier connection or an external grant.
  const auto file = record.value("target").toString();
  const bool remote = !record.value("down").toBool();
  if (file.isEmpty() || !recent.contains(record) || record.value("status").toInt() ||
      record.value("recycled").toBool() || !record.value("directory").toString().isEmpty() ||
      record.value("localEdit").toBool() || mutationId || previewId || !removal.isEmpty() ||
      !review.isEmpty() || !pastePending.isEmpty() || !zp_file_valid(file.toUtf8().constData()))
    return false;
  if (!browse(remote, file.left(std::max<qsizetype>(0, file.lastIndexOf('/'))))) return false;
  panes[remote].locateTarget = file;
  return true;
}
int TransferCenter::copyItems(bool fromHost, QStringList selection) {
  return submitCopies(fromHost, selection, true);
}
int TransferCenter::submitCopies(bool fromHost, const QStringList &selection,
                                 bool explicitCopy) {
  if (!exchange || syncId || mutationId || !(allowed & (fromHost ? FileSend : FileReceive)) ||
      selection.isEmpty() || selection.size() > 256)
    return 0;
  // A second outage must retain the previous decisions plus the new batch.
  if (explicitCopy && waiting.size() + copies.size() + selection.size() > Exchange::maxQueued) {
    lastError = ZP_FILE_BUSY;
    update();
    return 0;
  }
  auto &source = panes[fromHost];
  auto &dest = panes[!fromHost];
  if (source.request || dest.request)
    return 0;
  // A refresh can finish while the pointer is over the opposite pane.
  // Never silently turn a stale selection into a partial batch.
  QSet<QString> wanted(selection.begin(), selection.end());
  if (wanted.size() != selection.size())
    return 0;
  QSet<QString> missing = wanted;
  for (const auto &entry : std::as_const(source.entries))
    missing.remove(entry.toMap()["path"].toString());
  if (!missing.isEmpty())
    return 0;
  dismissSync();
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
    if (auto id = exchange->submit(job)) {
      // Only individual copies from the file browser may be retried. Never
      // replay a writeback, drag, folder merge or an implicit clipboard job.
      if (explicitCopy) {
        paneCopies.insert(id);
        if (!job.directory)
          copies.insert(id, job);
      }
      ++submitted;
    }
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
  return exchange->progress().hasWork() || !confirming.isEmpty() || mutationId || syncId ||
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
bool TransferCenter::retry(QString ticket) {
  if (!idle() || !retries.contains(ticket))
    return false;
  if (waiting.size() >= Exchange::maxQueued &&
      std::ranges::none_of(waiting, [&](const auto &r) {
        return r.toMap().value("retry") == ticket;
      }))
    return false;
  const auto job = retries.value(ticket);
  if (!(allowed & (job.op == FileOp::Download ? FileSend : FileReceive)))
    return false;
  const auto id = exchange->submit(job);
  if (!id)
    return false;
  copies.insert(id, job);
  paneCopies.insert(id);
  dismissSync();
  forgetTicket(ticket);
  lastError = 0;
  update();
  return true;
}
bool TransferCenter::dismissInterrupted(QString ticket) {
  if (ticket.isEmpty() || !waiting.removeIf([&](const auto &entry) {
        return entry.toMap().value("retry") == ticket;
      }))
    return false;
  retries.remove(ticket);
  emit listsChanged();
  return true;
}
void TransferCenter::dismissFileNotice() {
  if (!unconfirmedFiles) return;
  unconfirmedFiles = 0;
  emit listsChanged();
}
TransferCenter::Interrupted TransferCenter::interrupted() const {
  if (!exchange && waiting.isEmpty() && !connection)
    return retired;
  if (selectedFolder || !allowed || folder.isEmpty())
    return {};
  Interrupted result{folder, places, allowed, cap};
  result.unconfirmed = unconfirmedFiles;
  if (canEdit && documents) documents->rememberEdits(result);
  // Only ordinary single-file browser copies have IDs in copies. Keep
  // content identity once known, so a changed source is never resumed.
  const auto hints = exchange ? exchange->interruptedCopies() : std::vector<InterruptedCopy>{};
  for (const auto &hint : hints) {
    auto found = copies.constFind(hint.id);
    if (found == copies.cend())
      continue;
    auto job = found.value();
    if (!hint.digest.empty() && job.expected.empty())
      job.expected = hint.digest;
    result.items.append({std::move(job), hint.bytes, hint.total, hint.committing});
  }
  // Another brief outage must not erase a pending decision from the first.
  for (const auto &entry : waiting) {
    const auto row = entry.toMap();
    const auto ticket = row.value("retry").toString();
    if (retries.contains(ticket))
      result.items.append({retries.value(ticket), row.value("bytes").toULongLong(),
                           row.value("total").toULongLong(), row.value("committing").toBool()});
  }
  return result;
}
void TransferCenter::offerInterrupted(Interrupted saved) {
  if (saved.empty() || !waiting.isEmpty() || !recent.isEmpty()) return;
  const auto notify = [this](int count) {
    unconfirmedFiles = count;
    emit listsChanged();
    if (count) emit reviewNeeded();
  };
  if (!connection || selectedFolder || !allowed || saved.root != folder ||
      saved.locations != places || saved.grant != allowed)
    return notify(saved.count());
  // Reissue only local UI tickets. No listing or transfer starts here.
  const int edits = canEdit && documents ? documents->offerEdits(saved) : 0;
  for (auto &item : saved.items) {
    const auto &job = item.job;
    const bool down = job.op == FileOp::Download;
    if ((!down && job.op != FileOp::Upload) || job.directory || job.selection ||
        !job.dropTicket.empty() || !job.base.empty() || job.clipboardBudget ||
        !job.recycleKey.empty() || !(allowed & (down ? FileSend : FileReceive)))
      continue;
    const auto ticket = QUuid::createUuid().toString(QUuid::Id128);
    waiting.append(QVariantMap{{"name", str(job.source)}, {"retry", ticket},
                               {"destination", str(job.target)}, {"down", down},
                               {"bytes", qint64(item.bytes)}, {"total", qint64(item.total)},
                               {"sha", str(job.expected)}, {"interrupted", true},
                               {"committing", item.committing}});
    retries.insert(ticket, std::move(item.job));
  }
  if (!waiting.isEmpty()) limit(saved.rate);
  notify(saved.count() - edits - waitingCopies());
}
bool TransferCenter::restore(QString ticket, bool asCopy) {
  if (!idle() || !backups.contains(ticket))
    return false;
  auto job = backups.value(ticket);
  if (asCopy && !supportsCopyRestore && job.op != FileOp::RestoreLocal)
    return false;
  job.asCopy = asCopy;
  bool undo = job.op == FileOp::UndoRecycle;
  if (undo ? !canRecycle : !(canRestore && canEdit))
    return false;
  const auto id = exchange->submit(job);
  if (!id)
    return false;
  dismissSync();
  restoringTickets.insert(id, ticket);
  if (undo)
    mutationId = id;
  else {
    if (job.selection)
      for (const auto &event : std::as_const(recent)) {
        auto r = event.toMap();
        if (r["restore"] == ticket)
          documentRoots.insert(id, r["directory"].toString());
      }
  }
  update();
  return true;
}
void TransferCenter::forgetTicket(const QString &ticket) {
  if (ticket.isEmpty() || dismissInterrupted(ticket))
    return;
  backups.remove(ticket);
  retries.remove(ticket);
  for (auto &event : recent) {
    auto r = event.toMap();
    if (r.value("restore") == ticket || r.value("retry") == ticket) {
      r.remove("retry");
      r.remove("restore");
      event = r;
      break;
    }
  }
  emit listsChanged();
}
void TransferCenter::clearHistory() {
  lastFinished.remove("locatable");
  backups.clear();
  retries.clear();
  waiting.clear();
  recent.clear();
  emit listsChanged();
  update();
}
void TransferCenter::Rate::observe(const FileProgress &p, qint64 now) {
  if (!p.transferring() || !p.payload || p.paused) {
    *this = {};
    return;
  }
  // The verified prefix contributes to completion, not to throughput. Each
  // directory item can have a distinct prefix in the same job.
  const auto delivered = p.bytes - std::min(p.bytes, p.resumed);
  if (id != p.id || delivered < lastBytes) {
    *this = {p.id, delivered, delivered, now, now};
    return;
  }
  if (delivered != lastBytes) {
    lastBytes = delivered;
    advanced = now;
    if (waiting) {
      sampled = now;
      bytes = delivered;
      waiting = false;
    }
  }
  if (now - advanced >= 2000) {
    perSecond = 0;
    waiting = true;
  } else if (now - sampled >= 400 && delivered > bytes) {
    const double current = 1000.0 * (delivered - bytes) / (now - sampled);
    perSecond = perSecond > 0 ? 0.65 * perSecond + 0.35 * current : current;
    sampled = now;
    bytes = delivered;
  }
}
void TransferCenter::update() {
  auto p = exchange ? exchange->progress() : FileProgress{};
  using namespace std::chrono;
  rate.observe(p, duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
  auto receipt = lastFinished;
  // Finder can finish two saves in the opposite order. While either file
  // is being placed, show its own name and bytes rather than 100% on the
  // faster file. A failed save takes priority over either progress card.
  if (!confirming.isEmpty() && !receipt.value("status").toInt() &&
      !receipt.value("delivering").toBool()) {
    receipt = *std::max_element(confirming.cbegin(), confirming.cend(),
        [](const QVariantMap &a, const QVariantMap &b) {
          return a.value("seq").toLongLong() < b.value("seq").toLongLong();
        });
    receipt["seq"] = qint64(finishSeq);
  }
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
      {"restoreCopy", supportsCopyRestore},
      {"compare", canCompare && !places.contains(panes[1].directory)},
      {"syncing", bool(syncId)},
      {"open", bool(exchange && exchange->active())},
      {"local", panes[0].directory},
      {"remote", panes[1].directory},
      {"loading", bool(panes[0].request || panes[1].request)},
      {"active", p.transferring()},
      {"payload", p.transferring() && p.payload},
      {"id", qint64(p.id)},
      {"down", p.down},
      {"bytes", qint64(p.bytes)},
      {"total", qint64(p.total)},
      {"resumed", qint64(p.resumed)},
      {"bytesPerSecond", qint64(rate.perSecond)},
      {"waiting", rate.waiting},
      {"pending", int(p.queuedTransfers)},
      {"paused", p.paused},
      {"name", p.transferring() ? str(p.name) : QString{}},
      {"leaf", p.transferring() ? leaf(str(p.name)) : QString{}},
      {"lastFinished", receipt},
      {"saving", int(confirming.size())},
      {"limit", cap},
      {"error", lastError}};
  if (p.payload && windowBatch.size() > 1) {
    const auto index = windowBatch.indexOf(p.id);
    if (index >= 0) {
      next["batchId"] = qint64(windowBatch.front());
      next["batchIndex"] = int(index + 1);
      next["batchSize"] = int(windowBatch.size());
    }
  }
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
void TransferCenter::waitForDelivery(quint64 id, const QString &token, int count, quint64 total) {
  if (token.isEmpty() || lastFinished.value("id").toULongLong() != id ||
      lastFinished.value("status").toInt())
    return;
  lastFinished.insert("delivering", true);
  // The final acknowledgement covers all staged items. Show their total
  // while waiting, too, without reporting success before that acknowledgement.
  if (count > 1) {
    lastFinished.insert("items", count);
    lastFinished.insert("bytes", qint64(total));
    lastFinished.remove("name");
  }
  confirming.insert(token, lastFinished);
}
void TransferCenter::finishDelivery(const QString &token, bool saved, bool savedCopy,
                                    const QString &placed) {
  auto receipt = confirming.take(token);
  if (receipt.isEmpty())
    return;
  if (lastFinished.value("status").toInt()) {
    // A subsequent error (including a cancelled batch) must remain visible.
    update();
    return;
  }
  lastFinished = std::move(receipt);
  lastFinished.remove("delivering");
  lastFinished.insert("seq", qint64(++finishSeq));
  if (saved && savedCopy)
    lastFinished.insert("savedCopy", true);
  if (saved && lastFinished.value("drop").toBool() &&
      (placed == "child" || placed == "current"))
    lastFinished.insert("placed", placed);
  if (!saved) {
    lastFinished.insert("status", ZP_FILE_IO);
    lastFinished.insert("unconfirmed", true);
  }
  update();
}
void TransferCenter::process() {
  if (!exchange)
    return;
  if (!exchange->active()) {
    // The file worker may observe the closed channel before the control
    // channel reports its network fault. A new bind/close clears this copy.
    auto snapshot = interrupted();
    close();
    retired = std::move(snapshot);
    lastError = ZP_FILE_DENIED;
    update();
    return;
  }
  auto events = exchange->results();
  bool refresh[2] = {};
  QString requested[2];
  for (auto &r : events) {
    // The first error closes a Finder gesture. Cleanup results for its
    // remaining jobs must not hide that error or reopen a dismissed card.
    if (!r.job.dropTicket.empty() && !windowBatch.contains(r.id))
      continue;
    if (r.job.op == FileOp::PreviewRecycle && r.id != previewId)
      continue; // dismissal also discards a late cancel or error
    if (r.status)
      lastError = r.status;
    qint64 receiptSeq = 0;
    if (r.job.op == FileOp::Upload || r.job.op == FileOp::Download) {
      const bool down = r.job.op == FileOp::Download;
      const bool paneCopy = paneCopies.remove(r.id);
      // Only an ordinary copy is final at this point. A Finder promise
      // or native window drop still needs the recipient's own receipt.
      const bool savedCopy = !r.status && r.conflict &&
                             r.job.dropTicket.empty() && !r.job.selection;
      QString title = leaf(str(savedCopy && !r.actual.empty() ? r.actual : r.job.target));
      if (title.isEmpty())
        title = leaf(str(r.job.source));
      lastFinished = QVariantMap{
          {"seq", qint64(++finishSeq)},
          {"id", qint64(r.id)},
          {"name", title},
          {"down", down},
          {"bytes", qint64(r.progress.bytes)},
          {"status", r.status},
          {"drop", !r.job.dropTicket.empty()},
          {"promise", r.job.op == FileOp::Download && bool(r.job.selection)}};
      if (paneCopy)
        lastFinished["paneCopy"] = true;
      if (paneCopy && !r.status && !r.actual.empty() && !documentRoots.contains(r.id) &&
          (down || (allowed & FileSend))) {
        receiptSeq = qint64(finishSeq);
        lastFinished["locatable"] = true;
      }
      if (savedCopy)
        lastFinished["savedCopy"] = true;
      if (!r.job.dropTicket.empty() && windowBatch.size() > 1 && windowBatch.contains(r.id))
        lastFinished["batchId"] = qint64(windowBatch.front());
    }
    if (!r.job.dropTicket.empty() || (r.job.op == FileOp::Download && r.job.selection)) {
      // A native destination owns the commit. Never publish a staging path
      // or wait on a transfer whose recipient was cancelled before this tick.
      if (r.job.dropTicket.empty())
        lastError = r.status;
      const auto before = finishSeq;
      emit completed(r);
      if (!r.status && before == finishSeq && !lastFinished.value("delivering").toBool()) {
        lastFinished.insert("status", ZP_FILE_IO);
        lastFinished.insert("unconfirmed", true);
      }
      continue;
    }
    if (r.job.op == FileOp::LocalList || r.job.op == FileOp::RemoteList) {
      bool remote = r.job.op == FileOp::RemoteList;
      auto &pane = panes[remote];
      if (pane.request == r.id && !pane.locateTarget.isEmpty()) {
        requested[remote] = r.status ? QStringLiteral("") : pane.locateTarget;
        pane.locateTarget.clear();
      }
      collect(remote, r);
      if (remote == pasteFromHost && !pastePending.isEmpty()) {
        auto paths = std::exchange(pastePending, QStringList());
        if (!r.status)
          submitCopies(remote, paths, false);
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
    const auto restoredTicket = restoringTickets.take(r.id);
    if (!r.status)
      forgetTicket(restoredTicket);
    QString retry;
    if (copies.remove(r.id) && r.status && r.status != ZP_FILE_DENIED &&
        r.status != ZP_FILE_UNSAFE && r.status != ZP_FILE_INVALID && r.status != ZP_FILE_CHANGED) {
      retry = QUuid::createUuid().toString(QUuid::Id128);
      auto job = r.job;
      if (job.expected.empty())
        job.expected = r.digest;
      retries.insert(retry, std::move(job));
    }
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
                    {"receiptSeq", receiptSeq},
                    {"directory", selectedRoot},
                    {"restore", ticket},
                    {"retry", retry},
                    {"destination", str(r.job.target)},
                    {"asCopy", r.job.asCopy},
                    {"restored", restoring || recovered},
                    {"recycled", recycled},
                    {"recovered", recovered},
                    {"folderCreated", r.job.op == FileOp::RemoteFolder ||
                                          r.job.op == FileOp::LocalFolder},
                    {"localEdit", r.job.op == FileOp::PublishLocal},
                    {"target", str(r.actual)},
                    {"down", down},
                    {"bytes", qint64(r.progress.bytes)},
                    {"total", qint64(r.progress.total)},
                    {"resumed", qint64(r.progress.resumed)},
                    {"status", r.status},
                    {"conflict", r.conflict},
                    {"backup", str(r.backup)},
                    {"sha", str(r.digest)}});
    if (recent.size() > 64) {
      backups.remove(recent.last().toMap()["restore"].toString());
      retries.remove(recent.last().toMap()["retry"].toString());
      recent.removeLast();
    }
  }
  for (int i = 0; i < 2; ++i)
    if (refresh[i])
      browse(i, panes[i].directory);
  if (!events.empty())
    emit listsChanged();
  update();
  for (int side = 0; side < 2; ++side)
    if (!requested[side].isNull()) emit located(bool(side), requested[side]);
}
