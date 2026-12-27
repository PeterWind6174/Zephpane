#include "UpdateMac.h"
#include "build-id.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QProcess>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <cerrno>
#include <cstdio>
#include <signal.h>

namespace zeph {
namespace {
QString exe(const QString &app) { return app + "/Contents/MacOS/Zephpane"; }
QString active() {
  const auto app = QDir::cleanPath(QCoreApplication::applicationDirPath() + "/../..");
  if ((app != QDir::homePath() + "/Applications/Zephpane.app" && app != "/Applications/Zephpane.app") ||
      QFileInfo(app).canonicalFilePath() != app || !QFileInfo(app + "/..").isWritable()) return {};
  return app;
}
QString parent(const QString &path) { return QFileInfo(path).absolutePath(); }
QString backup(const QString &app) { return parent(app) + "/.Zephpane.previous/Zephpane.app"; }
bool run(const QString &path, const QStringList &args, QByteArray *out = nullptr, int ms = 10000) {
  QProcess proc;
  proc.setProcessChannelMode(QProcess::MergedChannels);
  proc.start(path, args);
  if (!proc.waitForFinished(ms) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode()) return false;
  if (out) *out = proc.readAll();
  return true;
}
bool validVersion(const QString &version) {
  static const QRegularExpression re("\\Aphase1-[a-f0-9]{12}\\z");
  return re.match(version).hasMatch();
}
QString version(const QString &app) {
  QFile file(app + "/Contents/Resources/ZephpaneVersion");
  if (!file.open(QIODevice::ReadOnly) || file.size() > 32) return {};
  const auto raw = QString::fromLatin1(file.readAll().trimmed());
  return validVersion(raw) ? raw : QString();
}
QByteArray signer(const QString &app) {
  const QString rule = "-R=identifier \"org.zephpane.viewer\" and anchor apple generic";
  if (QFileInfo(app).canonicalFilePath() != app ||
      !run("/usr/bin/codesign", {"--verify","--deep","--strict",rule,app})) return {};
  QTemporaryDir tmp;
  if (!tmp.isValid()) return {};
  const auto prefix = tmp.filePath("certificate");
  if (!run("/usr/bin/codesign", {"-d","--extract-certificates=" + prefix,app})) return {};
  QFile cert(prefix + "0");
  if (!cert.open(QIODevice::ReadOnly) || !cert.size()) return {};
  return QCryptographicHash::hash(cert.readAll(), QCryptographicHash::Sha256);
}
bool sameHelpers(const QString &app, const QString &next) {
  const auto path = QStringLiteral("/Contents/Resources/WindowHelpers.json");
  QFile source(app + path), target(next + path);
  if (!source.exists() && !target.exists()) return true;
  return source.open(QIODevice::ReadOnly) && target.open(QIODevice::ReadOnly) &&
      source.size() > 0 && source.size() < 1024*1024 && source.readAll() == target.readAll();
}
bool exchange(const QString &a, const QString &b) {
  return renamex_np(QFile::encodeName(a).constData(), QFile::encodeName(b).constData(), RENAME_SWAP) == 0;
}
bool validStaging(const QString &app, const QString &next) {
  if (next == backup(app)) return true;
  static const QRegularExpression stage("\\A\\.Zephpane-stage-[a-zA-Z0-9]{6}\\z");
  const auto dir = parent(next);
  return parent(dir) == parent(app) && stage.match(QFileInfo(dir).fileName()).hasMatch() &&
         next == dir + "/Zephpane.app";
}
} // namespace

MacAppSwap::MacAppSwap(const QString &active, const QString &next)
    : app(active), candidate(next), previous(backup(active)), prior(QFileInfo::exists(previous)) {}
bool MacAppSwap::activate() {
  if (reserved || switched || !validStaging(app, candidate)) return false;
  if (candidate != previous) {
    // Move the candidate first, while the working application is untouched.
    // The one atomic exchange below then publishes both the new application
    // and the last known working version before any launch or smoke check.
    reserved = prior ? exchange(candidate, previous) : QDir().rename(candidate, previous);
    if (!reserved) return false;
  }
  switched = exchange(app, previous);
  if (!switched) restore();
  return switched;
}
bool MacAppSwap::restore() {
  if (switched && !exchange(app, previous)) return false;
  switched = false;
  // If restoring the older archive fails, leave both copies untouched
  // and still reopen the working app. Do not discard the staging folder.
  if (reserved && (prior ? exchange(candidate, previous) : QDir().rename(previous, candidate)))
    reserved = false;
  return true;
}

QString previousMacVersion() {
  const auto app = active();
  if (app.isEmpty()) return {};
  const auto last = version(backup(app));
  return last != QString::fromLatin1(buildId()) ? last : QString();
}
int prepareMacUpdate(const QString &archive, const QString &build, PreparedMacUpdate &plan) {
  const auto app = active();
  if (app.isEmpty() || !validVersion(build) || build == QString::fromLatin1(buildId())) return -12;
  auto next = backup(app);
  if (!archive.isEmpty()) {
    plan.stage = std::make_unique<QTemporaryDir>(parent(app) + "/.Zephpane-stage-XXXXXX");
    if (!plan.stage->isValid()) return -7;
    next = plan.stage->filePath("Zephpane.app");
    if (!run("/usr/bin/ditto", {"-x","-k",archive,plan.stage->path()},nullptr,30000)) return -12;
  }
  if (!sameHelpers(app, next)) return -13;
  const auto key = signer(app);
  if (version(next) != build || key.isEmpty() || key != signer(next)) return -14;
  plan.activePath = app;
  plan.next = next;
  plan.version = build;
  return 0;
}
int startMacUpdate(PreparedMacUpdate &plan) {
  const auto app = active();
  if (app.isEmpty() || app != plan.activePath || !validStaging(app, plan.next)) return -12;
  if (!QProcess::startDetached(exe(app), {"--finish-update",QString::number(QCoreApplication::applicationPid()),
                                          plan.next,plan.version}))
    return -12;
  if (plan.stage) plan.stage->setAutoRemove(false);
  return 0;
}

// Only exchange signed siblings on the same volume. Never accept a command
// or a destination from the mirror. Wait for the old UI to exit normally.
int finishMacUpdate(const QStringList &args) {
  const auto app = active();
  const auto next = args.value(3), build = args.value(4);
  const auto old = args.value(2).toInt();
  if (args.size() != 5 || old <= 1 || app.isEmpty() || !validVersion(build) ||
      !validStaging(app,next) || build == QString::fromLatin1(buildId())) return 2;
  const auto dir = parent(backup(app));
  if (!QDir().mkpath(dir) || QFileInfo(dir).canonicalFilePath() != dir) return 2;
  QLockFile guard(dir + "/switch.lock");
  if (!guard.tryLock()) return 2;
  for (int n = 0; n < 150 && !kill(old,0); ++n) QThread::msleep(100);
  if (kill(old,0) == 0 || errno != ESRCH) return 2;
  const auto key = signer(app);
  const bool rollback = next == backup(app);
  MacAppSwap change(app, next);
  const bool prior = change.hasPrevious();
  const auto restore = [&] {
    // Delete only the failed candidate, never a manual rollback target or
    // a previously working bundle displaced into staging by a swap.
    if (!change.restore()) return 2;
    if (change.candidateInStage() && !key.isEmpty() && version(next) == build && key == signer(next) &&
        sameHelpers(app,next)) {
      QDir(next).removeRecursively();
      QDir().rmdir(parent(next));
    }
    return QProcess::startDetached(exe(app), {"--update-reverted"}) ? 1 : 2;
  };
  if (version(next) != build || key.isEmpty() || key != signer(next) || !sameHelpers(app,next)) return restore();
  if (!rollback && prior && (key != signer(backup(app)) || !sameHelpers(app,backup(app)))) return restore();
  if (!change.activate()) return restore();
  QByteArray output;
  if (!run(exe(app),{"--version"},&output) || !output.startsWith("Zephpane " + build.toLatin1() + " ") ||
      !run(exe(app),{"--smoke"},nullptr,18000)) return restore();
  const auto token = QUuid::createUuid().toString(QUuid::WithoutBraces);
  const auto flag = dir + "/" + token;
  qint64 pid{};
  bool started = QProcess::startDetached(exe(app), {"--update-startup",token}, {}, &pid);
  if (started && pid <= 1) return 2;  // Cannot safely identify the new process.
  for (int n = 0; started && n < 180; ++n) {
    if (kill(pid_t(pid), 0) && errno == ESRCH) {
      QFile::remove(flag);
      started = false;
      break;
    }
    QFile receipt(flag);
    if (receipt.open(QIODevice::ReadOnly) && receipt.read(6) == "ready") {
      receipt.close();
      QFile::remove(flag);
      if (!rollback) {
        if (prior && key == signer(next)) QDir(next).removeRecursively();
        QDir().rmdir(parent(next));
      }
      return 0;
    }
    QThread::msleep(100);
  }
  // Never kill or replace an app waiting for a macOS permission prompt.
  if (started) return 2;
  return restore();
}
void afterUpdateFrame(QQuickWindow &window, std::function<void()> ready) {
  // Loading QML alone does not prove the scene graph can present a frame.
  // Wait for a real swap and a responsive main loop. Closing the window's
  // owner cancels the queued callback, leaving the old build recoverable.
  QObject::connect(&window, &QQuickWindow::frameSwapped, &window,
      [&window, ready = std::move(ready)] {
        QTimer::singleShot(1000, &window, ready);
      }, Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
  window.update();
}
void observeMacUpdate(QQuickWindow &window, const QStringList &args) {
  if (args.size() != 3 || args[1] != "--update-startup") return;
  const auto app = active();
  if (app.isEmpty() || QUuid::fromString(args[2]).isNull() ||
      QUuid::fromString(args[2]).toString(QUuid::WithoutBraces) != args[2]) return;
  const auto dir = parent(backup(app));
  afterUpdateFrame(window, [dir, token = args[2]] {
    if (QFileInfo(dir).canonicalFilePath() != dir) return;
    QFile flag(dir + "/" + token);
    if (flag.open(QIODevice::WriteOnly | QIODevice::NewOnly)) flag.write("ready");
  });
}
} // namespace zeph
