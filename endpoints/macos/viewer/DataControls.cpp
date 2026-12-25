#include "DataControls.h"
#include "TransferCenter.h"
#include "policy.h"
#include <QDir>
#include <QFileInfo>
#include <algorithm>
#include <utility>
using namespace zeph;

DataControls::DataControls(TransferCenter &files) : files(files) {
  connect(&files, &TransferCenter::closed, this, &DataControls::cancelCopy);
  connect(&files, &TransferCenter::completed, this, &DataControls::copyFinished);
  connect(&files, &TransferCenter::changed, this, [this] {
    if (!copy.jobs.isEmpty())
      refreshClipboard();
  });
  pasteExpiry.setInterval(750);
  connect(&pasteExpiry, &QTimer::timeout, this, &DataControls::releaseReplacedFiles);
  timer.setInterval(15);
  connect(&timer, &QTimer::timeout, this, &DataControls::update);
  refreshClipboard();
  refreshPorts();
}
void DataControls::bind(Peer *peer, uint32_t rights, QString folder,
                        QSettings *store, QString key, bool personal, ClipboardProtocol protocol) {
  uint32_t grant = peer ? sanitize(rights) & dataRights : 0;
  if (connection != peer || root != folder || preferences != store ||
      device != key || owner != personal)
    close();
  else if (grant == scope)
    return;
  owner = personal;
  if (!connection && peer) {
    clipboardProtocol = protocol;
    preferences = store;
    device = key;
    readPorts();
  }
  if ((grant & Forward) != (scope & Forward)) {
    tcp.reset();
    checked = false;
    if (!(grant & Forward) && (!preferences || device.isEmpty()))
      rules.clear();
    for (auto &r : rules)
      r.status = TcpStatus::Idle;
    if (grant & Forward) {
      try {
        tcp = std::make_unique<PortSharing>(peer->port(Stream::Tunnel), false,
                                            rights, Targets{}, personal);
      } catch (...) {
      }
    }
  }
  const bool clipChanged = (grant & clipboardRights) != (scope & clipboardRights);
  if (clipChanged) {
    cancelCopy();
    clipboard.reset();
    clipboardDevice.reset();
  }
  connection = peer;
  scope = grant;
  root = folder;
#ifdef ZP_FIXTURE_BINARY
  // liveNearby validates a complete personal grant. Never start the
  // Windows system clipboard just because the Mac board is in memory.
  if (qEnvironmentVariableIsSet("ZP_TEST_NEARBY_AT"))
    manuallyConfigured = true;
#endif
  // A device grant may start synchronization once. A UI choice, including
  // "Off", wins across renegotiations and switches of desktop mode.
  if (clipChanged && personal && !manuallyConfigured && (grant & clipboardRights)) {
    synchronize(BothWays, int(grant & clipboardRights), false);
    manuallyConfigured = false;
  }
  refreshPorts();
  if (scope)
    timer.start();
  else
    timer.stop();
  refreshClipboard();
}
void DataControls::close() {
  timer.stop();
  cancelCopy();
  // Cancel outstanding downloads, but leave the last completed Finder copy
  // available until the user replaces it or quits Zephpane.
  releaseReplacedFiles();
  tcp.reset();
  checked = false;
  owner = manuallyConfigured = false;
  clipboardProtocol = ClipboardProtocol::Basic;
  preferences = nullptr;
  device.clear();
  rules.clear();
  clipboard.reset();
  clipboardDevice.reset();
  connection = nullptr;
  scope = 0;
  root.clear();
  refreshPorts();
  refreshClipboard();
}
bool DataControls::synchronize(int mode, int formats, bool rich) {
  if (!connection || !(scope & clipboardRights) || mode < 0 || mode > 3)
    return false;
  if (mode && (!formats || (uint32_t(formats) & ~(scope & clipboardRights))))
    return false;
  try {
    if (!clipboard) {
      if (!mode) {
        manuallyConfigured = true;
        return true;
      }
      clipboardDevice = macClipboard(root);
      ++boardGeneration;
      clipboard = std::make_unique<ClipboardSync>(
          connection->port(Stream::Clipboard), false, scope, clipboardProtocol);
    }
    if (!clipboard->configure(unsigned(mode), uint32_t(formats), rich))
      return false;
    manuallyConfigured = true;
    cancelCopy();
    refreshClipboard();
    return true;
  } catch (...) {
    clipboard.reset();
    clipboardDevice.reset();
    refreshClipboard();
    return false;
  }
}
ClipboardStatus DataControls::clipboardStatus() const {
  return clipboard ? clipboard->status() : ClipboardStatus{};
}
bool DataControls::submitDrop(Clip item, uint32_t generation) {
  return clipboard && clipboardDevice &&
         clipboard->submitDrop(*clipboardDevice, std::move(item), generation);
}
std::optional<Clip> DataControls::dragDelivery() {
  if (!clipboard || !clipboardDevice)
    return {};
  return clipboard->dragDelivery(*clipboardDevice);
}
int DataControls::visibleFileCount() const {
  // A new remote copy can be in flight while the preceding list still
  // exists. Don't offer the old paths or rebuild the same view each tick.
  return clipboard && !copy.sequence ? int(clipboard->files().size()) : 0;
}
void DataControls::refreshClipboard() {
  const auto s = clipboardStatus();
  // A single large selection deserves a progress indicator too. Don't
  // expose names or show 100% until all files are on the pasteboard.
  int percent = -1;
  if (copy.paths.size() == 1 && !copy.jobs.isEmpty() && files.exchange) {
    const auto progress = files.exchange->progress();
    if (progress.total && copy.jobs.contains(progress.id))
      percent = int(std::min<uint64_t>(99, 100 * progress.bytes / progress.total));
  }
  const bool canDrag = clipboard && clipboardDevice && clipboard->hasDelivery(*clipboardDevice);
  const auto receipt = canDrag ? QStringLiteral("%1/%2/%3").arg(boardGeneration)
                                     .arg(s.epoch).arg(s.written) : QString();
  QVariantMap next{{"staging", !copy.jobs.isEmpty()},
                   {"finderOffer", finderOffer()},
                   {"finderJob", copy.ticket},
                   {"copyPercent", percent},
                   {"copyPaused", !copy.jobs.isEmpty() && files.state().value("paused").toBool()},
                   {"pendingFiles", copy.jobs.size()},
                   {"fileCount", copy.jobs.isEmpty() ? finderCount : int(copy.paths.size())},
                   {"pastedFiles", finderResult == FinderResult::Ready},
                   {"copyFailed", finderResult != FinderResult::None && finderResult != FinderResult::Ready},
                   {"copyLimit", finderResult == FinderResult::Limit},
                   {"copyBusy", finderResult == FinderResult::Busy},
                   {"personal", owner}, {"grants", int(scope & clipboardRights)},
                   {"pasteRevision", qint64(s.pasteRevision)},
                   {"unsentRevision", qint64(s.unsentRevision)},
                   {"pasteWaiting", s.pasteResult == ClipboardDelivery::Waiting},
                   {"pasteReady", s.pasteResult == ClipboardDelivery::Written},
                   {"canDrag", canDrag},
                   {"receipt", receipt},
                   {"ready", s.ready},
                   {"mode", int(s.mode)},
                   {"formats", int(s.rights)},
                   {"rich", s.rich},
                   {"sent", qint64(s.sent)},
                   {"received", qint64(s.received)},
                   {"written", qint64(s.written)},
                   {"replaced", s.delivery == ClipboardDelivery::Replaced},
                   {"writeFailed", s.delivery == ClipboardDelivery::Failed},
                   {"skipped", qint64(s.skipped)},
                   {"files", visibleFileCount()},
                   {"fromHost", clipboard && clipboard->fromHost()}};
  if (next != clipView) {
    clipView = next;
    emit clipboardChanged();
  }
}
bool DataControls::pasteFiles() {
  if (!clipboard || copy.sequence || clipboard->files().empty() || !(scope & ClipFile))
    return false;
  QStringList paths;
  for (auto &p : clipboard->files())
    paths.append(QString::fromStdString(p));
  if (!files.paste(clipboard->fromHost(), paths))
    return false;
  clipboard->clearFiles();
  refreshClipboard();
  return true;
}
void DataControls::update() {
  if (tcp)
    pollPorts();
  if (clipboard) {
    auto old = clipboard->status();
    if (!clipboard->poll(*clipboardDevice)) {
      cancelCopy();
      clipboard.reset();
      clipboardDevice.reset();
    } else if (owner) {
      acceptCopy(old.received != clipboard->status().received);
    }
    if (!clipboard || old != clipboard->status() ||
        clipView["canDrag"].toBool() !=
            clipboard->hasDelivery(*clipboardDevice) ||
        clipView.value("files").toInt() != visibleFileCount())
      refreshClipboard();
  }
}

// A Windows-side copy can arrive without a keyboard event on the Mac.
// The menu refers to this specific selection and expires on either side's
// next copy, on renegotiation, and when the device disconnects.
QString DataControls::finderOffer() const {
  if (!owner || !clipboard || !clipboardDevice || copy.sequence ||
      !clipboard->fileOfferRevision())
    return {};
  const auto s = clipboardStatus();
  if (!s.ready || !(s.mode & ToViewer) || !(s.rights & ClipFile))
    return {};
  return QStringLiteral("%1.%2.%3").arg(boardGeneration).arg(s.epoch).arg(s.received);
}
bool DataControls::prepareFinder(const QString &offer) {
  if (offer.isEmpty() || offer != finderOffer())
    return false;
  const auto revision = clipboard->fileOfferRevision();
  if (clipboardDevice->sequence() != revision)
    return false;
  const auto s = clipboardStatus();
  finderResult = FinderResult::None;
  finderCount = 0;
  copy.sequence = revision;
  copy.epoch = s.epoch;
  stageCopy(s.received);
  return !copy.jobs.isEmpty();
}
bool DataControls::cancelFinder(const QString &ticket) {
  // Cancel only this clipboard batch, not the whole transfer queue or
  // another selection that arrived while the user was reading the menu.
  if (ticket.isEmpty() || ticket != copy.ticket || copy.jobs.isEmpty())
    return false;
  cancelCopy();
  return true;
}
// A new advertisement alone can never start a download. Only a keyboard
// copy in this session or an explicit action above can stage files.
void DataControls::expectCopy() {
  cancelCopy();
  const auto s = clipboardStatus();
  if (!owner || !clipboardDevice || !s.ready || !(s.mode & ToViewer) ||
      !(s.rights & ClipFile))
    return;
  copy.waiting = QDeadlineTimer(6000);
  copy.sequence = clipboardDevice->sequence();
  copy.received = s.received;
  copy.epoch = s.epoch;
  if (clipView.value("files").toInt())
    refreshClipboard();
}
void DataControls::cancelCopy() {
  const bool hadResult = finderResult != FinderResult::None || copy.sequence;
  finderResult = FinderResult::None;
  finderSequence = 0;
  finderCount = 0;
  auto ids = std::exchange(copy.jobs, {});
  copy = {};
  if (files.exchange)
    for (const auto id : ids)
      files.exchange->cancel(id);
  if (!ids.isEmpty() || hadResult)
    refreshClipboard();
}
void DataControls::copyFailed(FinderResult reason) {
  const auto sequence = clipboardDevice ? clipboardDevice->sequence() : 0;
  cancelCopy();
  if (!sequence || !owner || !clipboard)
    return;
  finderResult = reason;
  finderSequence = sequence;
  refreshClipboard();
  emit finderCopyFailed();
}
void DataControls::releaseReplacedFiles() {
  // Check only the change counter of the original board. This never reads
  // new clipboard contents, reconnects or publishes anything to another peer.
  if (!pastedBoard || pastedBoard->sequence() == pastedSequence)
    return;
  pasteExpiry.stop();
  pasted.reset();
  pastedBoard.reset();
  pastedSequence = 0;
}
// A single selection can contain the same leaf from different folders.
// Compare names as the destination does, but keep the original spelling.
QString DataControls::distinctLeaf(const QString &name, QSet<QString> &used) {
  const auto dot = name.lastIndexOf('.');
  const QString stem = dot > 0 ? name.left(dot) : name;
  const QString suffix = dot > 0 ? name.mid(dot) : QString{};
  QString candidate = name;
  for (int n = 2;; ++n) {
    const auto key = candidate.normalized(QString::NormalizationForm_C).toCaseFolded();
    if (!used.contains(key)) {
      used.insert(key);
      return candidate;
    }
    candidate = stem + QStringLiteral(" (%1)").arg(n) + suffix;
  }
}
void DataControls::acceptCopy(bool changedSelection) {
  if (!copy.sequence && !pastedBoard && finderResult == FinderResult::None)
    return;
  const auto sequence = clipboardDevice->sequence();
  if (pastedBoard == clipboardDevice && sequence != pastedSequence)
    releaseReplacedFiles();
  // Windows can select new paths without changing the Mac pasteboard.
  // Retain the old backing files but retire their ready/failure message.
  if (finderResult != FinderResult::None && (changedSelection || sequence != finderSequence)) {
    finderResult = FinderResult::None;
    finderSequence = 0;
    finderCount = 0;
    refreshClipboard();
  }
  if (!copy.sequence)
    return;
  auto s = clipboard->status();
  if (sequence != copy.sequence || !s.ready || s.epoch != copy.epoch ||
      (copy.jobs.isEmpty() && copy.waiting.hasExpired()))
    return cancelCopy();
  if (s.received == copy.received)
    return;
  stageCopy(s.received);
}
void DataControls::stageCopy(uint64_t received) {
  const auto incoming = clipboard->files();
  if (!clipboard->fromHost() || incoming.empty())
    return cancelCopy();
  if (incoming.size() > 32)
    return copyFailed(FinderResult::Limit);
  if (!copy.jobs.isEmpty() || files.syncId || files.hasWork())
    return copyFailed(FinderResult::Busy);
  if (!files.start())
    return copyFailed();
  auto staging = std::make_shared<QTemporaryDir>();
  if (!staging->isValid())
    return copyFailed();
  auto dir = QDir(staging->path()).canonicalPath();
  if (dir.isEmpty())
    return copyFailed();
  copy.folder = staging;
  copy.ticket = QString::number(++finderAttempt);
  copy.received = received;
  copy.waiting = QDeadlineTimer(0);
  QSet<QString> used;
  const auto budget = std::make_shared<ClipboardBudget>();
  for (const auto &item : incoming) {
    auto name = QString::fromStdString(item).section('/', -1);
    const QString original = name;
    const auto folded = name.normalized(QString::NormalizationForm_C).toCaseFolded();
    if (name.isEmpty() || name.startsWith('.') ||
        folded.endsWith(".app") || folded.endsWith(".pkg"))
      return copyFailed();
    name = distinctLeaf(original, used);
    QString target = dir;
    if (name != original) {
      // The transfer grant requires the exact original leaf. Disambiguate
      // only inside our local scratch folder, after all downloads succeed.
      target += QStringLiteral("/.copy-%1").arg(copy.paths.size());
      if (!QDir().mkdir(target))
        return copyFailed();
      copy.renames.append({target + "/" + original, dir + "/" + name});
    }
    FileJob job{FileOp::Download, item, original.toStdString()};
    job.clipboardBudget = budget;
    job.selection.reset(zp_files_new(target.toUtf8().constData(), ZP_FILE_CREATE),
                        [staging](ZpFiles *grant) { zp_files_free(grant); });
    if (!job.selection)
      return copyFailed();
    auto id = files.exchange->submit(std::move(job));
    if (!id)
      return copyFailed();
    copy.jobs.insert(id);
    copy.paths.push_back((dir + "/" + name).toStdString());
  }
  refreshClipboard();
}
void DataControls::copyFinished(const FileResult &r) {
  if (!r.job.clipboardBudget || !copy.jobs.remove(r.id))
    return;
  if (!owner || !clipboard || !clipboardDevice ||
      copy.sequence != clipboardDevice->sequence() ||
      copy.epoch != clipboard->status().epoch || copy.received != clipboard->status().received) {
    cancelCopy();
    refreshClipboard();
    return;
  }
  if (r.status || r.actual != r.job.target)
    return copyFailed(r.status == ZP_FILE_LIMIT ? FinderResult::Limit : FinderResult::Failed);
  if (!copy.jobs.isEmpty()) {
    refreshClipboard();
    return;
  }
  for (const auto &[from, to] : std::as_const(copy.renames)) {
    QFileInfo entry(from);
    if (entry.isSymLink() || entry.isBundle() || entry.canonicalFilePath() != from ||
        !QDir().rename(from, to))
      return copyFailed();
  }
  bool valid = true;
  for (const auto &path : copy.paths) {
    const auto value = QString::fromStdString(path);
    QFileInfo live(value);
    valid &= !live.isSymLink() && !live.isBundle() && live.canonicalFilePath() == value;
  }
  if (!valid || !clipboardDevice->writePaths(copy.paths, copy.sequence))
    return copyFailed();
  pasted = copy.folder;
  pastedBoard = clipboardDevice;
  pastedSequence = finderSequence = clipboardDevice->sequence();
  pasteExpiry.start();
  finderResult = FinderResult::Ready;
  finderCount = int(copy.paths.size());
  clipboard->clearFiles();
  copy = {};
  refreshClipboard();
}

void DataControls::readPorts() {
  if (!preferences || device.isEmpty())
    return;
  for (auto &v : preferences->value("tcp/" + device).toList()) {
    auto item = v.toMap();
    auto local = item.value("local").toInt(),
         target = item.value("target").toInt();
    auto name = item.value("name").toString().simplified();
    if (name.isEmpty() || name.size() > 48 || local <= 0 || local > 65535 ||
        target <= 0 || target > 65535 || rules.contains(local) ||
        rules.size() >= 16)
      continue;
    rules[local] = {name, quint16(target), item.value("automatic").toBool()};
  }
}
void DataControls::storePorts() {
  if (preferences && !device.isEmpty()) {
    QVariantList entries;
    for (auto [local, r] : rules.asKeyValueRange())
      entries.append(QVariantMap{{"name", r.name},
                                 {"local", local},
                                 {"target", int(r.target)},
                                 {"automatic", r.automatic}});
    preferences->setValue("tcp/" + device, entries);
  }
  refreshPorts();
}
void DataControls::forget(const QString &key) {
  if (key != device)
    return;
  for (int local : rules.keys())
    if (tcp)
      tcp->remove(local);
  rules.clear();
  preferences = nullptr;
  refreshPorts();
}
bool DataControls::addPort(QString name, int local, int target) {
  name = name.simplified();
  if (!tcp || !tcp->ready() || name.isEmpty() || name.size() > 48 ||
      local <= 0 || local > 65535 || target <= 0 || target > 65535 ||
      !tcp->permits(uint16_t(target)) || rules.size() >= 16 ||
      rules.contains(local))
    return false;
  rules[local] = {name, uint16_t(target), false};
  storePorts();
  return true;
}
bool DataControls::changePort(int local, QString action) {
  if (!rules.contains(local))
    return false;
  auto &r = rules[local];
  if (action == "start") {
    if (!tcp || !tcp->ready() || tcp->stats(local).local)
      return false;
    r.status = tcp->start(local, uint16_t(local), r.target);
    refreshPorts();
  } else if (action == "stop" || action == "remove") {
    if (tcp && tcp->stats(local).local)
      tcp->remove(local);
    if (action == "remove")
      rules.remove(local);
    else
      r.status = TcpStatus::Idle;
    storePorts();
  } else if (action == "automatic" || action == "manual") {
    if (!preferences || device.isEmpty())
      return false;
    if (action == "automatic" && (!tcp || !tcp->permits(r.target)))
      return false;
    r.automatic = action == "automatic";
    storePorts();
  } else
    return false;
  return true;
}
void DataControls::pollPorts() {
  if (!tcp->poll()) {
    tcp.reset();
    for (auto &r : rules)
      r.status = TcpStatus::Network;
    refreshPorts();
    return;
  }
  if (!checked && tcp->ready()) {
    checked = true;
    // Loaded for the confirmed host key and trust domain only. A fresh,
    // matching port grant is mandatory even with an auto-start rule.
    for (auto [local, r] : rules.asKeyValueRange())
      if (r.automatic)
        r.status = tcp->start(local, uint16_t(local), r.target);
    refreshPorts();
  } else if (!portTimer.isValid() || portTimer.elapsed() >= 300)
    refreshPorts();
}
bool DataControls::listening() const {
  if (tcp)
    for (auto local : rules.keys())
      if (tcp->stats(local).local)
        return true;
  return false;
}
void DataControls::refreshPorts() {
  portTimer.start();
  QVariantList list;
  QStringList targets;
  auto granted = tcp ? tcp->targets() : Targets{};
  for (auto n : granted)
    targets.append(QString::number(n));
  for (auto [local, r] : rules.asKeyValueRange()) {
    auto s = tcp ? tcp->stats(local) : ForwardStats{};
    list.append(QVariantMap{{"name", r.name},
                            {"local", local},
                            {"target", int(r.target)},
                            {"automatic", r.automatic},
                            {"allowed", tcp && tcp->permits(r.target)},
                            {"on", s.local != 0},
                            {"status", int(s.local ? s.status : r.status)},
                            {"active", int(s.active)},
                            {"sent", qint64(s.sent)},
                            {"received", qint64(s.received)},
                            {"total", qint64(s.connections)}});
  }
  QVariantMap next{{"granted", bool(scope & Forward)},
                   {"ready", tcp && tcp->ready()},
                   {"personal", tcp && tcp->personal()},
                   {"failed", bool((scope & Forward) && !tcp)},
                   {"remember", preferences && !device.isEmpty()},
                   {"targets", targets.join(", ")},
                   {"allowedTargets", targets},
                   {"rules", list}};
  if (next != portView) {
    portView = next;
    emit portsChanged();
  }
}
