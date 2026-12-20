#include "DataControls.h"
#include "TransferCenter.h"
#include "policy.h"
#include <QDir>
#include <QFileInfo>
#include <utility>
using namespace zeph;

DataControls::DataControls(TransferCenter &files) : files(files) {
  connect(&files, &TransferCenter::closed, this, &DataControls::cancelCopy);
  connect(&files, &TransferCenter::completed, this, &DataControls::copyFinished);
  timer.setInterval(15);
  connect(&timer, &QTimer::timeout, this, &DataControls::update);
  refreshClipboard();
  refreshPorts();
}
void DataControls::bind(Peer *peer, uint32_t rights, QString folder,
                        QSettings *store, QString key, bool personal) {
  uint32_t grant = peer ? sanitize(rights) & dataRights : 0;
  if (connection != peer || root != folder || preferences != store ||
      device != key || owner != personal)
    close();
  else if (grant == scope)
    return;
  owner = personal;
  if (!connection && peer) {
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
  pasted.reset();
  tcp.reset();
  checked = false;
  owner = manuallyConfigured = false;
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
      clipboard = std::make_unique<ClipboardSync>(
          connection->port(Stream::Clipboard), false, scope);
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
void DataControls::refreshClipboard() {
  const auto s = clipboardStatus();
  QVariantMap next{{"staging", !copy.jobs.isEmpty()},
                   {"pastedFiles", finderResult == FinderResult::Ready},
                   {"copyFailed", finderResult == FinderResult::Failed},
                   {"personal", owner}, {"grants", int(scope & clipboardRights)},
                   {"ready", s.ready},
                   {"canDrag", clipboard && clipboardDevice &&
                                   clipboard->hasDelivery(*clipboardDevice)},
                   {"mode", int(s.mode)},
                   {"formats", int(s.rights)},
                   {"rich", s.rich},
                   {"sent", qint64(s.sent)},
                   {"received", qint64(s.received)},
                   {"written", qint64(s.written)},
                   {"replaced", s.delivery == ClipboardDelivery::Replaced},
                   {"writeFailed", s.delivery == ClipboardDelivery::Failed},
                   {"skipped", qint64(s.skipped)},
                   {"files", clipboard ? int(clipboard->files().size()) : 0},
                   {"fromHost", clipboard && clipboard->fromHost()}};
  if (next != clipView) {
    clipView = next;
    emit clipboardChanged();
  }
}
bool DataControls::pasteFiles() {
  if (!clipboard || clipboard->files().empty() || !(scope & ClipFile))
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
      acceptCopy();
    }
    if (!clipboard || old != clipboard->status() ||
        clipView["canDrag"].toBool() !=
            clipboard->hasDelivery(*clipboardDevice) ||
        clipView.value("files").toInt() != int(clipboard->files().size()))
      refreshClipboard();
  }
}

// Start only for a current keyboard copy on a trusted surface. A clipboard
// advertisement alone cannot initiate a download or change the pasteboard.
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
}
void DataControls::cancelCopy() {
  const bool hadResult = finderResult != FinderResult::None;
  finderResult = FinderResult::None;
  finderSequence = 0;
  auto ids = std::exchange(copy.jobs, {});
  copy = {};
  if (files.exchange)
    for (const auto id : ids)
      files.exchange->cancel(id);
  if (!ids.isEmpty() || hadResult)
    refreshClipboard();
}
void DataControls::copyFailed() {
  const auto sequence = clipboardDevice ? clipboardDevice->sequence() : 0;
  cancelCopy();
  if (!sequence || !owner || !clipboard)
    return;
  finderResult = FinderResult::Failed;
  finderSequence = sequence;
  refreshClipboard();
  emit finderCopyFailed();
}
void DataControls::acceptCopy() {
  const auto sequence = clipboardDevice->sequence();
  if (pasted && sequence != pastedSequence)
    pasted.reset();
  if (finderResult != FinderResult::None && sequence != finderSequence) {
    finderResult = FinderResult::None;
    finderSequence = 0;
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
  auto incoming = clipboard->files();
  if (!clipboard->fromHost() || incoming.empty())
    return cancelCopy();
  if (!copy.jobs.isEmpty() || incoming.size() > 32 || files.syncId ||
      files.hasWork() || !files.start())
    return copyFailed();
  auto staging = std::make_shared<QTemporaryDir>();
  if (!staging->isValid())
    return copyFailed();
  auto dir = QDir(staging->path()).canonicalPath();
  if (dir.isEmpty())
    return copyFailed();
  copy.folder = staging;
  copy.received = s.received;
  copy.waiting = QDeadlineTimer(0);
  QSet<QString> used;
  for (const auto &item : incoming) {
    auto name = QString::fromStdString(item).section('/', -1);
    const auto folded = name.normalized(QString::NormalizationForm_C).toCaseFolded();
    if (name.isEmpty() || name.startsWith('.') || used.contains(folded) ||
        folded.endsWith(".app") || folded.endsWith(".pkg"))
      return copyFailed();
    used.insert(folded);
    FileJob job{FileOp::Download, item, name.toStdString()};
    job.clipboardBudget = (512u * 1024 * 1024) / incoming.size();
    job.selection.reset(zp_files_new(dir.toUtf8().constData(), ZP_FILE_CREATE),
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
    return copyFailed();
  if (!copy.jobs.isEmpty())
    return;
  bool valid = true;
  for (const auto &path : copy.paths) {
    const auto value = QString::fromStdString(path);
    QFileInfo live(value);
    valid &= !live.isSymLink() && !live.isBundle() && live.canonicalFilePath() == value;
  }
  if (!valid || !clipboardDevice->writePaths(copy.paths, copy.sequence))
    return copyFailed();
  pasted = copy.folder;
  pastedSequence = finderSequence = clipboardDevice->sequence();
  finderResult = FinderResult::Ready;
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
