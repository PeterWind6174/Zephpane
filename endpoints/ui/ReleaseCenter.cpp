#include "ReleaseCenter.h"
#include "build-id.h"
#include "compatibility.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThreadPool>
#include <atomic>
#include <utility>
#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <QWinEventNotifier>
#else
#include "../macos/viewer/UpdateMac.h"
#endif

extern "C" void zp_release_free(const ReleasePass *);
extern "C" int zp_release_fetch(const char *, size_t, const ReleasePass *, void *,
                              int (*)(void *, int, const void *, size_t));
namespace {
QString localVersion() { return QString::fromLatin1(zeph::buildId()); }
QSettings prefs() { return QSettings("Zephpane", "Updates"); }
QString cache() {
  auto base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
  return base.isEmpty() ? QString() : QDir(base).filePath("ZephpaneUpdates");
}
QString checkKey(const QByteArray &channel) {
  return "checkedAt/" + QString::fromLatin1(QCryptographicHash::hash(
      channel, QCryptographicHash::Sha256).toHex());
}
bool fixedApplication() {
#ifdef Q_OS_MACOS
  static const bool fixed = QFileInfo::exists(
      QCoreApplication::applicationDirPath() + "/../Resources/WindowHelpers.json");
  return fixed;
#else
  return false;
#endif
}
#ifdef Q_OS_WIN
constexpr auto platform = "windows";
QString receiptPath() {
  PWSTR folder{};
  if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &folder))) return {};
  const auto base = QDir::fromNativeSeparators(QString::fromWCharArray(folder)) + "/Zephpane";
  CoTaskMemFree(folder);
  const auto expected = base + "/versions/" + localVersion() + "/ZephpaneHost.exe";
  if (QCoreApplication::applicationFilePath().compare(expected, Qt::CaseInsensitive) ||
      QFileInfo(base).isSymLink()) return {};
  return base;
}
QString previous() {
  const auto dir = receiptPath();
  if (dir.isEmpty()) return {};
  QFile file(dir + "/installation.json");
  if (!file.open(QIODevice::ReadOnly) || file.size() > 4*1024*1024) return {};
  const auto data = QJsonDocument::fromJson(file.readAll()).object();
  const auto last = data["Previous"].toString();
  if (data["Current"].toString() != localVersion() || last == localVersion() ||
      !last.startsWith("phase1-") || last.size() != 19 ||
      QByteArray::fromHex(last.mid(7).toLatin1()).toHex() != last.mid(7).toLatin1()) return {};
  return last;
}
bool openSetup(const QString &file, bool restore, HANDLE &process) {
  QString path = file, args;
  if (restore) {
    const auto dir = receiptPath();
    if (dir.isEmpty() || previous().isEmpty()) return false;
    const auto script = dir + "/Manage-ZephpaneService.ps1";
    if (!QFileInfo(script).isFile() || QFileInfo(script).isSymLink()) return false;
    wchar_t system[MAX_PATH]{};
    const auto n = GetSystemDirectoryW(system, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    path = QString::fromWCharArray(system) + "/WindowsPowerShell/v1.0/powershell.exe";
    args = "-NoProfile -NoLogo -NonInteractive -File \"" + QDir::toNativeSeparators(script) +
           "\" -Action Rollback";
  }
  const auto native = QDir::toNativeSeparators(path).toStdWString(), params = args.toStdWString();
  SHELLEXECUTEINFOW info{};
  info.cbSize = sizeof(info);
  info.fMask = SEE_MASK_NOCLOSEPROCESS;
  info.lpVerb = restore ? L"runas" : L"open";
  info.lpFile = native.c_str();
  info.lpParameters = params.c_str();
  info.nShow = SW_SHOWNORMAL;
  if (!ShellExecuteExW(&info)) return false;
  process = info.hProcess;
  return true;
}
#else
constexpr auto platform = "mac";
QString previous() { return zeph::previousMacVersion(); }
#endif
} // namespace

bool ReleaseCenter::matchesPackage(const QString &path, const QByteArray &digest,
                                   const std::atomic_bool &cancel) {
  const QFileInfo info(path);
  if (cancel || digest.size() != 43 || !info.isFile() || info.isSymLink()) return false;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly) || file.size() <= 0) return false;
  QCryptographicHash hash(QCryptographicHash::Sha256);
  while (!file.atEnd()) {
    if (cancel) return false;
    const auto block = file.read(1024 * 1024);
    if (block.isEmpty()) return false;
    hash.addData(block);
  }
  return file.error() == QFile::NoError && !cancel &&
      hash.result().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) == digest;
}

struct ReleaseCenter::Task {
  std::unique_ptr<const ReleasePass, decltype(&zp_release_free)> pass{nullptr, zp_release_free};
  QByteArray args, metadata;
  QString destination;
  std::atomic<bool> cancelled{};
  std::atomic<bool> resuming{};
  std::atomic<qint64> written{};
  std::atomic<int> result{1};
  QSaveFile *out{};
  bool installing{}, restore{}, reusable{};
  QString build, archive, priorPhase;
  QByteArray expected;
#ifdef Q_OS_WIN
  HANDLE held = INVALID_HANDLE_VALUE;
#else
  zeph::PreparedMacUpdate plan;
#endif
  ~Task() {
#ifdef Q_OS_WIN
    if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
#endif
    // Cleanup also works if the application closes before the next poll.
    if (!destination.isEmpty()) {
      QFile::remove(destination);
      QDir().rmdir(QFileInfo(destination).absolutePath());
    }
  }
  int verify() {
    if (cancelled) return -9;
    if (!restore) {
      if (archive.isEmpty() || QFileInfo(archive).isSymLink()) return -8;
#ifdef Q_OS_WIN
      // Keep the verified file read-only until the native wizard starts.
      held = CreateFileW(QDir::toNativeSeparators(archive).toStdWString().c_str(),
                         GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
      BY_HANDLE_FILE_INFORMATION info{};
      if (held == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(held, &info) ||
          (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) return -8;
#endif
      if (!matchesPackage(archive, expected, cancelled)) return cancelled ? -9 : -8;
    }
#ifdef Q_OS_WIN
    return 0;
#else
    return zeph::prepareMacUpdate(archive, build, plan);
#endif
  }
  static int collect(void *ptr, int type, const void *data, size_t size) {
    auto &job = *static_cast<Task *>(ptr);
    if (job.cancelled) return 0;
    if (type == 0) return 1;
    if (type == 3 && job.out) {
      job.resuming = true;
      return 1;
    }
    if (type == 1 && !job.out && size <= 32768) {
      job.metadata = QByteArray(static_cast<const char *>(data), qsizetype(size));
      return 1;
    }
    if (type != 2 || !job.out || job.out->write(static_cast<const char *>(data), qint64(size)) != qint64(size))
      return -1;
    job.written += qint64(size);
    job.resuming = false;
    return 1;
  }
  void run() {
    QSaveFile temp(destination);
    if (!destination.isEmpty()) {
      if (!temp.open(QIODevice::WriteOnly)) { result = -7; return; }
      out = &temp;
    }
    int code = zp_release_fetch(args.constData(), size_t(args.size()), pass.get(), this, collect);
    // A previous download can outlive a session. A new offer may refer
    // to a newer build, or the same build with a renewed signed manifest.
    if (!code && !out && !archive.isEmpty() && !cancelled) {
      const auto index = QJsonDocument::fromJson(metadata).object();
      const auto item = index.value(platform).toObject();
      reusable = index.value("build").toString() == build &&
                 QFileInfo(archive).size() == item.value("bytes").toInteger(-1) &&
                 matchesPackage(archive, item.value("sha256").toString().toLatin1(), cancelled);
    }
    if (cancelled) code = -9;
    if (out && !code && !temp.commit()) code = -7;
    result = code;
  }
};

ReleaseCenter::ReleaseCenter() {
  autoCheck = prefs().value("automatic", true).toBool();
  poll.setInterval(120);
  connect(&poll, &QTimer::timeout, this, &ReleaseCenter::finish);
  reply.setSingleShot(true);
  connect(&reply, &QTimer::timeout, this, [this] { receipt(request, false); });
  progressTimeout.setSingleShot(true);
  connect(&progressTimeout, &QTimer::timeout, this, [this] {
    if (!accepted || remote != "sent" || !waitingForProgress) return;
    // Keep the operation id. A late receipt can still replace the warning.
    peerStep = "unconfirmed";
    peerPercent = 0;
    Q_EMIT changed();
  });
  connect(&schedule, &QTimer::timeout, this, [this] {
    schedule.setInterval(3600000);
    if (!automatic() || task || request || accepted || phase == "wizard" || !wanted.isEmpty() ||
        !staged.isEmpty() || channel().isEmpty()) return;
    const auto now = QDateTime::currentSecsSinceEpoch();
    const auto key = checkKey(channel());
    const auto last = prefs().value(key).toLongLong();
    const auto pending = prefs().value(key + "-offered").toString();
    if (last <= now && now - last < 86400 &&
        (phase != "idle" || pending.isEmpty() || pending == localVersion())) return;
    // Login can finish after the first timer tick. Don't ask the mirror
    // anonymously or turn that race into a persistent sign-in error.
    if (access) {
      const auto *pass = access();
      if (!pass) { schedule.setInterval(60000); return; }
      zp_release_free(pass);
    }
    check();
  });
}
ReleaseCenter::~ReleaseCenter() {
  cancel();
  if (phase != "wizard") discard();
}
void ReleaseCenter::configure(Source profile, bool background) {
  source = std::move(profile);
  selected = channel();
  backgroundChecks = background;
  if (background) schedule.start(12000);
#ifdef Q_OS_WIN
  // A running installer can keep its image open while the host restarts.
  // Only revisit files that this updater previously handed to the wizard.
  if (background) QTimer::singleShot(30000, this, [] {
    const auto root = cache();
    if (root.isEmpty()) return;
    QThreadPool::globalInstance()->start([root] {
      auto receipts = prefs();
      receipts.beginGroup("handoff");
      for (const auto &record : receipts.childKeys()) {
        const auto entry = receipts.value(record).toMap();
        if (removeSetup(root, entry.value("package").toString(), entry.value("digest").toByteArray()))
          receipts.remove(record);
      }
    });
  });
#endif
#ifdef Q_OS_MACOS
  if (background && QCoreApplication::arguments().value(1) == "--update-reverted") {
    QTimer::singleShot(300, this, [this] {
      if (task) return;
      rollbackBuild = previous();
      fail(-16);
      Q_EMIT present();
    });
  }
#endif
}
bool ReleaseCenter::removeSetup(const QString &root, const QString &relative, const QByteArray &digest) {
  static const QRegularExpression setup(
      R"(\Arelease-[A-Za-z0-9]{6}/ZephpaneSetup-phase1-[0-9a-f]{12}\.exe\z)");
  // Forget malformed or replaced entries without deleting anything. A
  // locked original remains on the list for the next normal app launch.
  if (!setup.match(relative).hasMatch() || digest.size() != 43 || !QDir::isAbsolutePath(root))
    return true;
  const QFileInfo base(root), package(QDir(root).filePath(relative)), dir(package.absolutePath());
  for (const auto &node : {base, dir, package})
    if (!node.exists() || node.isSymLink() || node.isJunction()) return true;
  if (!package.isFile() || package.size() < 1 || package.size() > 1073741824 ||
      base.canonicalFilePath().isEmpty() ||
      package.canonicalFilePath() != QDir(base.canonicalFilePath()).filePath(relative)) return true;
  QFile file(package.absoluteFilePath());
  if (!file.open(QIODevice::ReadOnly)) return false;
  QCryptographicHash check(QCryptographicHash::Sha256);
  if (!check.addData(&file)) return false;
  if (check.result().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) != digest)
    return true;
  file.close();
  if (!file.remove()) return false;
  QDir().rmdir(dir.absoluteFilePath()); // only if empty
  return true;
}
void ReleaseCenter::profileChanged() {
  const auto next = channel();
  if (selected == next) return;
  ++revision;
  previousRange = {};
  previousCompanion.clear();
  published.clear();
  selected = next;
  cancel();
  request = 0;
  accepted = 0;
  peerStep.clear();
  peerPercent = 0;
  reply.stop();
  progressTimeout.stop();
  remote.clear();
  if (!task && phase != "wizard" && phase != "restart") {
    discard();
    phase = "idle";
    error = 0;
    binding.clear();
  }
  if (backgroundChecks) {
    if (next.isEmpty()) schedule.stop();
    else schedule.start(12000);
  }
  Q_EMIT changed();
}
void ReleaseCenter::setAutomatic(bool enabled) {
  autoCheck = enabled;
  prefs().setValue("automatic", enabled);
  if (enabled && backgroundChecks) schedule.start(12000);
  else schedule.stop();
  Q_EMIT changed();
}
QByteArray ReleaseCenter::channel() const {
  if (!source) return {};
  auto profile = source();
  auto origin = profile.value("origin").toString(), pin = profile.value("pin").toString();
  if (origin.isEmpty() || pin.size() != 43) return {};
  return QJsonDocument(QJsonObject{{"origin",origin},{"pin",pin}}).toJson(QJsonDocument::Compact);
}
bool ReleaseCenter::current() const {
  return !manifest.isEmpty() && channel() == binding &&
         manifest.value("expires").toLongLong() > QDateTime::currentSecsSinceEpoch();
}
bool ReleaseCenter::peerBusy() const {
  return request || (accepted && waitingForProgress &&
                     (peerStep.isEmpty() || peerStep == "checking" ||
                      peerStep == "downloading" || peerStep == "verifying"));
}
bool ReleaseCenter::refreshOnOpen() const {
  if (task || peerBusy() || phase == "restart" || phase == "wizard") return false;
  if (phase == "idle" || phase == "error" || !current()) return true;
  // A valid signature says nothing about whether a later release was
  // published. An explicit check refreshes the list, but reopening a
  // download or its Windows receipt should keep that operation on screen.
  return (phase == "current" || phase == "available") &&
         remote.isEmpty() && wanted.isEmpty() && staged.isEmpty();
}
// A different build can be perfectly usable. Check both upgrade orders
// against the signed target's range, without inferring it from a build hash.
// -1 means no range was supplied, 0 means a known mismatch.
int ReleaseCenter::targetProtocol(ProtocolRange other) const {
  const auto lo = manifest.value("protoMin").toInt();
  const auto hi = manifest.value("protoMax").toInt();
  if (!lo || !hi || !other.first || !other.second) return -1;
  const int agreed = qMin(hi, other.second);
  return qMax(lo, other.first) <= agreed ? agreed : 0;
}
// A build id is a content hash. An index re-signed for the same build
// renews its expiry, not its position in the release history. This bounded
// history is for labels only, never for accepting a package or a rollback.
void ReleaseCenter::recordPublication(QVariantMap dates, const QString &build, qint64 issued) {
  if (dates.size() > 32) dates.clear();
  const auto earlier = dates.value(build).toLongLong();
  if (earlier <= 0 || issued < earlier) dates.insert(build, issued);
  if (dates.size() > 32) {
    auto oldest = dates.end();
    for (auto it = dates.begin(); it != dates.end(); ++it) {
      if (it.key() == build || it.key() == localVersion() || it.key() == companion) continue;
      if (oldest == dates.end() || it.value().toLongLong() < oldest.value().toLongLong())
        oldest = it;
    }
    if (oldest != dates.end()) dates.erase(oldest);
  }
  published = std::move(dates);
}
int ReleaseCenter::publicationOrder(const QString &installed) const {
  const auto target = manifest.value("build").toString();
  if (target.isEmpty() || installed.isEmpty() || target == installed) return 0;
  const auto before = published.value(installed).toLongLong();
  const auto after = published.value(target).toLongLong();
  if (before <= 0 || after <= 0 || before == after) return 0;
  return after > before ? 1 : -1;
}
QVariantMap ReleaseCenter::state() const {
  const auto pace = downloadPace();
  const auto other = peerStep == "downloading" ? peerPace : ReleasePace{};
  return {{"phase",phase},{"error",error},{"local",localVersion()},{"peer",companion},
          {"order",publicationOrder(localVersion())},{"peerOrder",publicationOrder(companion)},
          {"revision",QString::number(revision)},
          {"previousIncompatible",companion.isEmpty() && targetProtocol(previousRange) == 0
                                    ? previousCompanion : QString{}},
          {"lastOffer",lastOffer},
          {"protocol",companionRange.first ?
              int(zeph::commonProtocol(companionRange.first, companionRange.second)) : -1},
          {"afterLocal",targetProtocol(companionRange)},
          {"afterPeer",targetProtocol({zeph::protocolMin, zeph::protocolMax})},
          {"canOffer",canOffer},{"remote",remote},{"wanted",wanted},{"progress",done},
          {"canStage",canOffer && canStagePeer && canStagePeer()},
          {"speed",pace.bytesPerSecond},{"secondsLeft",pace.secondsLeft},{"resuming",pace.resuming},
          {"peerSpeed",other.bytesPerSecond},{"peerSecondsLeft",other.secondsLeft},
          {"peerResuming",other.resuming},
          {"peerStep",peerStep},{"peerPercent",peerPercent},{"peerBusy",peerBusy()},
          {"total",manifest.value(platform).toMap().value("bytes",0)},
          {"available",manifest.value("build",QString())},{"notes",manifest.value("notes",QString())},
          {"issued",manifest.value("issued",0)},{"previous",rollbackBuild},
          {"fixed",fixedApplication()},{"checking",bool(task)},{"configured",!channel().isEmpty()}};
}
void ReleaseCenter::discard() {
  ++revision;
  if (!staged.isEmpty()) {
    QFile::remove(staged);
    QDir().rmdir(QFileInfo(staged).absolutePath());
  }
  staged.clear();
  manifest.clear();
  done = 0;
}
void ReleaseCenter::fail(int code) {
  requestedTicket.clear();
  error = code;
  phase = "error";
  Q_EMIT changed();
}
void ReleaseCenter::show() {
  rollbackBuild = previous();
  refreshPeer();
  if (refreshOnOpen()) check();
  Q_EMIT present();
}
void ReleaseCenter::check() {
  if (task || peerBusy() || phase == "restart" || phase == "wizard") return;
  remote.clear();
  accepted = 0;
  progressTimeout.stop();
  peerStep.clear();
  peerPercent = 0;
  // Leave the verified file in place until the new signed listing
  // arrives. Never carry a file between accounts on different services.
  if (staged.isEmpty() || channel() != binding) discard();
  else ++revision;
  binding = channel();
  if (binding.isEmpty()) { fail(-10); return; }
  launch(false);
}
void ReleaseCenter::download() {
  if (task || phase != "available") return;
  if (!current()) { fail(-6); return; }
  launch(true);
}
void ReleaseCenter::launch(bool package) {
  auto job = std::make_shared<Task>();
  if (access) job->pass.reset(access());
  auto args = QJsonDocument::fromJson(binding).object();
  if (package) {
    const auto path = cache();
    if (path.isEmpty() || !QDir().mkpath(path) || QFileInfo(path).isSymLink()) { fail(-7); return; }
    QTemporaryDir tmp(path + "/release-XXXXXX");
    if (!tmp.isValid()) { fail(-7); return; }
    tmp.setAutoRemove(false);
    job->destination = tmp.filePath(QString(platform) == "mac" ? "Zephpane-mac-arm64.zip" :
        "ZephpaneSetup-" + manifest.value("build").toString() + ".exe");
    args["ticket"] = manifest.value("ticket").toString();
  } else if (!staged.isEmpty()) {
    job->priorPhase = phase;
    job->archive = staged;
    job->build = manifest.value("build").toString();
  }
  job->args = QJsonDocument(args).toJson(QJsonDocument::Compact);
  task = job;
  phase = package ? "downloading" : "checking";
  error = 0;
  done = sampleBytes = lastSample = rate = 0;
  resuming = false;
  if (package) downloadTime.start();
  QThreadPool::globalInstance()->start([job] { job->run(); });
  poll.start();
  Q_EMIT changed();
}
void ReleaseCenter::updateProgress(qint64 bytes, qint64 elapsed) {
  if (phase != "downloading" || bytes < done || elapsed < lastSample) return;
  const auto delta = elapsed - lastSample;
  const auto prior = rate;
  if (delta >= 1000 && bytes > sampleBytes) {
    const auto sample = (bytes - sampleBytes) * 1000 / delta;
    rate = rate ? (rate * 3 + sample) / 4 : sample;
    sampleBytes = bytes;
    lastSample = elapsed;
  } else if (delta >= 3500 && bytes == sampleBytes) {
    rate = 0;
  }
  if (done != bytes || rate != prior) {
    done = bytes;
    Q_EMIT changed();
  }
}
void ReleaseCenter::finish() {
  if (!task) return;
  int rc = task->result;
  if (rc == 1) {
    if (phase == "downloading") {
      const auto bytes = task->written.load(), elapsed = downloadTime.elapsed();
      const bool retrying = task->resuming.load();
      if (retrying != resuming) {
        resuming = retrying;
        sampleBytes = done = bytes;
        rate = 0;
        lastSample = elapsed;
        Q_EMIT changed();
      } else updateProgress(bytes, elapsed);
    }
    return;
  }
  poll.stop();
  auto job = std::move(task);
  if (job->cancelled) rc = -9;
  if (job->installing) {
    finishInstall(*job, rc);
    return;
  }
  if (binding != channel()) {
    discard();
    binding.clear();
    phase = "idle";
    error = 0;
    Q_EMIT changed();
    return;
  }
  if (rc) {
    if (rc == -9) {
      if (!staged.isEmpty() && (job->priorPhase != "ready" || !current())) discard();
      phase = !staged.isEmpty() ? "ready" : manifest.isEmpty() ? "idle" : "available";
      Q_EMIT changed();
    } else fail(rc);
    return;
  }
  if (!job->destination.isEmpty()) {
    if (!current()) { fail(-6); return; }
    done = job->written.load();
    staged = std::exchange(job->destination, QString{});
    phase = "ready";
  } else {
    auto result = QJsonDocument::fromJson(job->metadata).toVariant().toMap();
    const auto issued = result.value("issued").toLongLong();
    auto store = prefs();
    const auto highest = store.value("highest").toLongLong();
    if (!issued || issued < highest ||
        (issued == highest && result.value("ticket") != store.value("ticket"))) {
      fail(-5); return;
    }
    store.setValue("ticket",result.value("ticket"));
    store.setValue("highest",issued);
    const auto key = checkKey(binding);
    const auto history = key + "-published";
    recordPublication(store.value(history).toMap(), result.value("build").toString(), issued);
    store.setValue(history, published);
    store.setValue(key, QDateTime::currentSecsSinceEpoch());
    if (result.value("build").toString() == localVersion()) store.remove(key + "-offered");
    else store.setValue(key + "-offered", result.value("build"));
    store.sync();
    if (store.status() != QSettings::NoError) { fail(-7); return; }
    if ((!wanted.isEmpty() && wanted != result.value("build").toString()) ||
        (!requestedTicket.isEmpty() && requestedTicket != result.value("ticket").toString())) {
      fail(-6); return;
    }
    if (!staged.isEmpty() && (!job->reusable || job->archive != staged)) discard();
    manifest = result;
    phase = !staged.isEmpty() ? "ready" :
        manifest.value("build").toString() == localVersion() ? "current" : "available";
    if (phase == "ready") done = manifest.value(platform).toMap().value("bytes").toLongLong();
    if (!requestedTicket.isEmpty()) {
      applyRequestedDownload();
      return;
    }
  }
  Q_EMIT changed();
}
void ReleaseCenter::cancel() {
  if (task) task->cancelled = true;
  requestedTicket.clear();
  if (wanted.isEmpty()) return;
  wanted.clear();
  Q_EMIT changed();
}
void ReleaseCenter::dismiss() {
  requestedTicket.clear();
  if (!wanted.isEmpty() && phase == "checking") cancel();
  if (wanted.isEmpty()) return;
  wanted.clear();
  Q_EMIT changed();
}
void ReleaseCenter::install() {
  if (task || phase != "ready" || staged.isEmpty()) return;
  if (!current()) { fail(-6); return; }
  if (!targetProtocol(companionRange)) { error = -17; Q_EMIT changed(); return; }
  if (!mayInstall || !mayInstall()) { error = -11; Q_EMIT changed(); return; }
  prepare(false);
}
void ReleaseCenter::rollback() {
  if (task || phase == "wizard" || phase == "restart" || rollbackBuild.isEmpty() ||
      rollbackBuild != previous()) return;
  if (!mayInstall || !mayInstall()) { error = -11; Q_EMIT changed(); return; }
  prepare(true);
}
void ReleaseCenter::prepare(bool restore) {
  auto job = std::make_shared<Task>();
  job->installing = true;
  job->restore = restore;
  job->priorPhase = phase;
  job->build = restore ? rollbackBuild : manifest.value("build").toString();
  if (!restore) {
    job->archive = staged;
    job->expected = manifest.value(platform).toMap().value("sha256").toByteArray();
  }
  task = job;
  phase = "verifying";
  error = 0;
  QThreadPool::globalInstance()->start([job] { job->result = job->verify(); });
  poll.start();
  Q_EMIT changed();
}
void ReleaseCenter::finishInstall(Task &job, int rc) {
  phase = job.priorPhase;
  if (!job.restore && binding != channel()) {
    discard();
    binding.clear();
    phase = "idle";
    error = 0;
    Q_EMIT changed();
    return;
  }
  if (rc == -9) { Q_EMIT changed(); return; }
  if (rc) { fail(rc); return; }
  if (job.restore ? (job.build != previous()) :
      (!current() || staged != job.archive || manifest.value("build").toString() != job.build)) {
    fail(-6); return;
  }
  if (!job.restore && !targetProtocol(companionRange)) { error = -17; Q_EMIT changed(); return; }
  if (!mayInstall || !mayInstall()) { error = -11; Q_EMIT changed(); return; }
#ifdef Q_OS_WIN
  HANDLE process{};
  if (!openSetup(job.archive, job.restore, process)) { error = -12; Q_EMIT changed(); return; }
  if (!job.restore) {
    const auto relative = QDir(cache()).relativeFilePath(job.archive);
    const auto key = relative.section('/', 0, 0);
    prefs().setValue("handoff/" + key, QVariantMap{{"package", relative}, {"digest", job.expected}});
  }
  // A successful install replaces this workspace. If the wizard exits
  // while we are still running, the user can retry without downloading
  // the same package. Never infer an installed version from an exit code.
  if (process) {
    phase = "wizard";
    const std::shared_ptr<void> handle(process, [](HANDLE h) { CloseHandle(h); });
    auto *watch = new QWinEventNotifier(process, this);
    connect(watch, &QWinEventNotifier::activated, this, [this, watch, handle, prior = job.priorPhase] {
      watch->setEnabled(false);
      watch->deleteLater();
      setupClosed(prior);
    });
  }
#else
  rc = zeph::startMacUpdate(job.plan);
  if (rc) { error = rc; Q_EMIT changed(); return; }
  phase = "restart";
  Q_EMIT restart();
#endif
  error = 0;
  Q_EMIT changed();
}
#ifdef Q_OS_WIN
void ReleaseCenter::setupClosed(const QString &prior) {
  if (phase != "wizard") return;
  ++revision;
  rollbackBuild = previous();
  if (!current()) {
    discard();
    binding.clear();
    phase = "idle";
    error = 0;
  } else {
    phase = prior;
    error = -18;
  }
  Q_EMIT changed();
}
#endif
void ReleaseCenter::refreshPeer() {
  const auto info = peer ? peer() : QPair<QString,bool>{};
  const auto range = peerRange ? peerRange() : ProtocolRange{};
  const auto id = !info.first.isEmpty() && peerIdentity ? peerIdentity() : QString{};
  if (info.first == companion && info.second == canOffer && range == companionRange &&
      id == companionId) return;
  ++revision;
  // Installing on the Mac requires disconnecting first. Keep a warning
  // about the last personal PC in memory, never a stale update target.
  previousCompanion = info.first.isEmpty() && !companionId.isEmpty() ? companion : QString{};
  previousRange = previousCompanion.isEmpty() ? ProtocolRange{} : companionRange;
  if (id != companionId || companion != info.first) {
    companionId = id;
    lastOffer = !id.isEmpty() && previousOffer ? previousOffer(id) : QVariantMap{};
  }
  companionRange = range;
  if (error == -17 && targetProtocol(range) != 0) error = 0;
  companion = info.first;
  canOffer = info.second;
  remote.clear();
  accepted = 0;
  peerStep.clear();
  peerPercent = 0;
  if (companion.isEmpty()) {
    wanted.clear();
    requestedTicket.clear();
  }
  request = 0;
  reply.stop();
  progressTimeout.stop();
  Q_EMIT changed();
}
void ReleaseCenter::requestPeer() { sendRequest(false, QString::number(revision)); }
void ReleaseCenter::downloadOnPeer(QString confirmation) { sendRequest(true, confirmation); }
void ReleaseCenter::dismissOfferResult() {
  if (lastOffer.isEmpty()) return;
  if (!companionId.isEmpty() && saveOffer && peerIdentity && peerIdentity() == companionId)
    saveOffer(companionId, {});
  lastOffer.clear();
  Q_EMIT changed();
}
void ReleaseCenter::sendRequest(bool download, const QString &confirmation) {
  refreshPeer();
  if (confirmation != QString::number(revision)) return;
  const auto version = manifest.value("build").toString();
  if (task || peerBusy() || error || !canOffer || !offer || !current() ||
      version.isEmpty() || version == companion) return;
  const auto ticket = download ? manifest.value("ticket").toString() : QString();
  waitingForProgress = canStagePeer && canStagePeer();
  if (download && (!waitingForProgress || ticket.size() != 43 ||
      !targetProtocol({zeph::protocolMin, zeph::protocolMax}))) return;
  progressTimeout.stop();
  request = offer(version, ticket);
  accepted = 0;
  peerStep.clear();
  peerPercent = 0;
  remote = request ? "waiting" : "failed";
  if (request) reply.start(8000);
  Q_EMIT changed();
}
void ReleaseCenter::receipt(quint64 id, bool ok) {
  if (!request || request != id) return;
  reply.stop();
  request = 0;
  accepted = ok ? id : 0;
  remote = ok ? "sent" : "failed";
  if (accepted && waitingForProgress) progressTimeout.start(15000);
  Q_EMIT changed();
}
QPair<QString, int> ReleaseCenter::outgoingStatus() const {
  // The Mac only sees the progress for its own request. No local paths,
  // account state, arbitrary messages or installer parameters cross over.
  if (wanted.isEmpty()) return {"dismissed", 0};
  if (error == -15 || error == -10) return {"account", 0};
  if (error == -6 || error == -3) return {"channel", 0};
  if (error == -1) return {"network", 0};
  if (error == -8 || error == -4 || error == -2 || error == -5) return {"invalid", 0};
  if (error || phase == "error") return {"error", 0};
  if (phase == "checking") return {phase, 0};
  if (!current() || manifest.value("build").toString() != wanted) return {"channel", 0};
  if (phase == "downloading") {
    const auto total = manifest.value(platform).toMap().value("bytes").toLongLong();
    return {phase, total > 0 ? qBound(0, int(100.0 * done / total), 99) : 0};
  }
  return {phase, 0};
}
ReleasePace ReleaseCenter::downloadPace() const {
  if (phase != "downloading") return {};
  if (resuming) return {0, 0, true};
  const auto left = manifest.value(platform).toMap().value("bytes").toLongLong() - done;
  if (left <= 0 || rate <= 0 || rate > 1073741824) return {};
  const auto seconds = 1 + (left - 1) / rate;
  return {int(rate), seconds <= 3600 ? int(seconds) : 0, false};
}
void ReleaseCenter::peerStatus(quint64 id, const QString &step, int percent, ReleasePace pace) {
  if (!id || id != accepted || !canOffer || remote != "sent" ||
      percent < 0 || percent > 100 || !current()) return;
  static const QStringList allowed{"checking", "available", "downloading", "ready",
                                   "account", "channel", "network", "invalid",
                                   "verifying", "wizard", "error", "dismissed", "busy"};
  if (!allowed.contains(step) || (step != "downloading" && percent)) return;
  if (waitingForProgress && (step == "checking" || step == "downloading" || step == "verifying"))
    progressTimeout.start(15000);
  else
    progressTimeout.stop();
  // Optional telemetry only. Progress and the installation receipt must
  // still work with earlier hosts or a missing/invalid speed sample.
  if (step != "downloading") pace = {};
  else if (pace.resuming) pace = {0, 0, true};
  else if (pace.bytesPerSecond <= 0 || pace.bytesPerSecond > 1073741824) pace = {};
  else if (pace.secondsLeft < 0 || pace.secondsLeft > 3600) pace.secondsLeft = 0;
  if (peerStep == step && peerPercent == percent && peerPace == pace) return;
  peerPace = pace;
  peerStep = step;
  peerPercent = percent;
  // A download receipt is not proof of installation. Only compare it to
  // the running build supplied on the next verified personal connection.
  if ((step == "ready" || step == "wizard") && !companionId.isEmpty() &&
      peerIdentity && peerIdentity() == companionId && saveOffer) {
    lastOffer.clear();
    saveOffer(companionId, {{"from", companion}, {"target", manifest.value("build")},
                            {"at", QDateTime::currentSecsSinceEpoch()}});
  }
  if (step == "dismissed" || step == "busy" || step == "wizard") accepted = 0;
  Q_EMIT changed();
}
void ReleaseCenter::applyRequestedDownload() {
  const auto ticket = std::exchange(requestedTicket, QString());
  if (ticket.isEmpty() || wanted.isEmpty() || !allowRequestedDownload || !allowRequestedDownload()) {
    wanted.clear();
    Q_EMIT changed();
    return;
  }
  if ((phase != "available" && phase != "ready") || !current() || manifest.value("build").toString() != wanted ||
      ticket != manifest.value("ticket").toString()) {
    fail(-6);
    return;
  }
  // Windows fetches from its own mirror. A request cannot open the
  // installer, provide arguments or grant a future download permission.
  if (phase == "ready") { Q_EMIT changed(); return; }
  download();
}
void ReleaseCenter::endPeerRequest() {
  requestedTicket.clear();
  if (wanted.isEmpty()) return;
  wanted.clear();
  Q_EMIT changed();
}
bool ReleaseCenter::requested(const QString &build, QString downloadTicket) {
  if (build == localVersion() || phase == "wizard" || phase == "restart" ||
      phase == "verifying" || (task && !wanted.isEmpty() && wanted != build)) return false;
  if (!downloadTicket.isEmpty() && (downloadTicket.size() != 43 ||
      !allowRequestedDownload || !allowRequestedDownload())) return false;
  rollbackBuild = previous();
  if (task && phase != "checking") {
    if (!current() || manifest.value("build").toString() != build ||
        (!downloadTicket.isEmpty() && downloadTicket != manifest.value("ticket").toString()))
      return false;
    wanted = build;
    Q_EMIT changed();
    Q_EMIT present();
    return true;
  }
  if (task && binding != channel()) return false;
  wanted = build;
  requestedTicket = std::move(downloadTicket);
  if (!task) check();
  else Q_EMIT changed();
  Q_EMIT present();
  return true;
}
