#include "TransferCenter.h"
#include "policy.h"
#include "transfer.h"
#include <QUuid>
#include <utility>
using namespace zeph;

void TransferCenter::clearReview() {
  syncId = 0;
  cancelling = false;
  diff = {};
  tasks.clear();
  if (!review.isEmpty()) {
    review.clear();
    emit syncChanged();
  }
}
void TransferCenter::dismissSync() {
  if (!syncId)
    clearReview();
}

bool TransferCenter::compareFolders() {
  if (!canCompare || places.contains(panes[1].directory) || !exchange ||
      syncId || panes[0].request ||
      panes[1].request || !pastePending.isEmpty())
    return false;
  auto p = exchange->progress();
  if (p.hasWork() || p.paused)
    return false;
  clearReview();
  syncId = exchange->submit({FileOp::Compare, panes[0].directory.toStdString(),
                             panes[1].directory.toStdString()});
  lastError = syncId ? 0 : ZP_FILE_BUSY;
  review = {{"phase", syncId ? "scanning" : "error"},
            {"local", panes[0].directory},
            {"remote", panes[1].directory},
            {"error", lastError}};
  emit syncChanged();
  update();
  return syncId != 0;
}

void TransferCenter::publishDiff() {
  int count = 0, replace = 0, blocked = 0, up = 0;
  qint64 bytes = 0;
  for (const auto &r : std::as_const(diff.rows)) {
    if (r.blocked || !(r.upload || r.download))
      ++blocked;
    if (r.choice == FolderDiff::Skip)
      continue;
    ++count;
    if (r.replace)
      ++replace;
    if (r.choice == FolderDiff::ToWindows)
      ++up;
    bytes += r.choice == FolderDiff::ToMac ? r.remoteSize : r.localSize;
  }
  // Every change, new comparison or new session invalidates old UI actions.
  review = {{"phase", "ready"},
            {"token", QUuid::createUuid().toString(QUuid::Id128)},
            {"local", diff.local},
            {"remote", diff.remote},
            {"same", diff.same},
            {"excluded", diff.excluded},
            {"blocked", blocked},
            {"count", count},
            {"up", up},
            {"down", count - up},
            {"replace", replace},
            {"bytes", bytes},
            {"rows", diff.view()}};
  emit syncChanged();
}

bool TransferCenter::selectAdditions(QString token, int direction) {
  if (!exchange || !canCompare || syncId || token.isEmpty() || direction < 0 ||
      direction > 3 || review.value("phase") != "ready" ||
      review.value("token") != token)
    return false;
  for (auto &r : diff.rows) {
    r.choice = FolderDiff::Skip;
    if (!r.replace) {
      if (r.upload && (direction & 1))
        r.choice = FolderDiff::ToWindows;
      if (r.download && (direction & 2))
        r.choice = FolderDiff::ToMac;
    }
  }
  publishDiff();
  return true;
}
bool TransferCenter::chooseSync(QString token, int index, int direction) {
  if (!exchange || !canCompare || syncId || token.isEmpty() ||
      review.value("phase") != "ready" || review.value("token") != token ||
      !diff.choose(index, direction))
    return false;
  publishDiff();
  return true;
}
bool TransferCenter::applySync(QString token, bool confirmReplacements) {
  if (!exchange || !canCompare || syncId || token.isEmpty() ||
      review.value("token") != token || review.value("phase") != "ready" ||
      !review.value("count").toInt() || panes[0].request || panes[1].request ||
      panes[0].directory != diff.local || panes[1].directory != diff.remote ||
      (review.value("replace").toInt() && !(confirmReplacements && canEdit)) ||
      (review.value("up").toInt() && !(allowed & FileReceive)))
    return false;
  auto p = exchange->progress();
  if (p.hasWork() || p.paused)
    return false;
  tasks = diff.jobs();
  diff = {};
  review.remove("rows");
  review.remove("token");
  review["phase"] = "applying";
  review["done"] = 0;
  lastError = 0;
  nextSync();
  emit syncChanged();
  update();
  return syncId != 0;
}
void TransferCenter::nextSync() {
  if (tasks.empty()) {
    review["phase"] = "done";
    return;
  }
  syncId = exchange->submit(tasks.front());
  if (!syncId) {
    tasks.clear();
    review["phase"] = "error";
    review["error"] = lastError = ZP_FILE_BUSY;
    return;
  }
  tasks.pop_front();
}

void TransferCenter::syncResult(const FileResult &r) {
  syncId = 0;
  if (r.job.op != FileOp::Compare && !r.status && !r.conflict)
    review["done"] = review.value("done").toInt() + 1;
  if (r.status || cancelling || r.conflict) {
    tasks.clear();
    if (r.conflict) {
      review["phase"] = "conflict";
      review["copy"] = QString::fromStdString(r.actual);
    } else {
      review["phase"] = "error";
      review["error"] = lastError = r.status ? r.status : ZP_FILE_STOPPED;
    }
  } else if (r.job.op == FileOp::Compare) {
    if (diff.compare(r, allowed & FileReceive, canEdit)) {
      publishDiff();
      return;
    }
    diff = {};
    review["phase"] = "error";
    review["error"] = lastError = ZP_FILE_UNSAFE;
  } else {
    nextSync();
  }
  emit syncChanged();
}
