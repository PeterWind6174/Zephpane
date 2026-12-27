#include "Viewer.h"
#include "policy.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <algorithm>

namespace {
constexpr int maxSets = 24, maxApps = 12;
QString pathFor(const QString &profile) { return "workspaces/" + profile; }
bool matches(const QVariant &entry, const QString &name) {
  return entry.toMap().value("name").toString().compare(name, Qt::CaseInsensitive) == 0;
}
// Keep the latest placement at the original keys for older versions. Only
// window positions vary between desks, never the set of apps to launch.
QVariantMap positionsFor(const QVariantMap &entry, const QString &layout) {
  if (layout.isEmpty() || entry.value("layout") == layout) return entry;
  for (const auto &old : entry.value("otherLayouts").toList())
    if (old.toMap().value("layout") == layout) return old.toMap();
  return entry;
}
void preservePositions(QVariantMap &entry, const QVariantMap &saved, const QString &layout) {
  if (layout.isEmpty() || entry.value("frames").toMap().isEmpty()) return;
  entry["layout"] = layout;
  QVariantList others;
  QSet<QString> seen{layout};
  auto preserve = [&](const QVariantMap &record) {
    const auto key = record.value("layout").toString();
    if (key.isEmpty() || seen.contains(key) || record.value("frames").toMap().isEmpty()) return;
    seen.insert(key);
    others.append(QVariantMap{{"layout", key}, {"frames", record.value("frames")},
                              {"outputs", record.value("outputs")}});
  };
  preserve(saved);
  for (const auto &old : saved.value("otherLayouts").toList()) {
    if (seen.size() >= 6) break;
    preserve(old.toMap());
  }
  if (!others.isEmpty()) entry["otherLayouts"] = others;
}
}

bool Viewer::workspaceAccess() const {
  return personalControl() && !oneTimePair && !peerKey.isEmpty() && !isPreview &&
         !hiddenView && !onSecureDesktop && !suspended && !desktopPause && !singleAgent() &&
         prefs.value("rememberDevices").toBool() &&
         zeph::granted(rights, zeph::Launch | zeph::Input | zeph::Fusion);
}
bool Viewer::workspaceEnabled() const { return isFusion && workspaceAccess(); }
bool Viewer::canSaveWorkspace() const { return workspaceEnabled() && work.name.isEmpty(); }
bool Viewer::canSwitchWorkspace() const {
  return !isFusion && workspaceAccess() && !fileView && !layoutChanging() && !fusionIntent &&
         work.name.isEmpty() && !launchOp && libraryRequest.app.isEmpty() &&
         !documentCenter.requestingFiles() && settings.contains(pathFor(presentationProfile()));
}

QVariantMap Viewer::workspaceProgress() const {
  if (work.name.isEmpty() || work.entries.isEmpty()) return {};
  return {{"name", work.name}, {"total", work.total}, {"done", work.total - int(work.entries.size())},
          {"waitingForPicture", bool(work.frameWait) && work.sentSlots.isEmpty()},
          {"skipped", work.skipped}, {"app", work.entries.first().toMap().value("title")}};
}

QVariantList Viewer::workspaceIssues() const {
  return canSaveWorkspace() ? workspaceMisses : QVariantList{};
}
void Viewer::clearWorkspaceIssues() {
  if (workspaceMisses.isEmpty()) return;
  workspaceMisses.clear();
  incompleteSet.clear();
  emit workspacesChanged();
}

QString Viewer::workspaceProfile(const QString &device, QString *identity) const {
  if (connected()) {
    if (!device.isEmpty() || (!workspaceEnabled() && !canSwitchWorkspace())) return {};
    if (identity) *identity = deviceKey();
    return presentationProfile();
  }
  if (!device.isEmpty() && !opening())
    for (const auto &card : menuDevices(true))
      if (card.id == device && card.control && card.launch && (!card.desktop || card.bothViews)) {
        if (identity) *identity = card.profile;
        return card.presentation;
      }
  return {};
}

QVariantList Viewer::workspaceChoices() {
  if (!workspaceEnabled()) return {};
  workspaceFrames.clear();
  QSet<QString> running;
  for (const auto &row : std::as_const(sources)) {
    if (!FusionPlacement::eligible(row)) continue;
    running.insert(row["app"].toString());
    if (prefs.value("rememberMacFrames").toBool())
      localAction("workspaceSnapshot", row["id"].toInt());
  }
  QVariantList result;
  for (const auto &item : rankedEntries()) {
    if (item.open || item.app.isEmpty() || item.name.isEmpty() ||
        !item.row["launchable"].toBool()) continue;
    result.append(QVariantMap{{"key", appKey(item.app).section('/', -1)},
                              {"title", item.name}, {"open", running.contains(item.app)},
                              {"icon", icons.value(item.app)}, {"terms", keywords.value(item.app)}});
  }
  std::stable_sort(result.begin(), result.end(), [](const QVariant &l, const QVariant &r) {
    return l.toMap().value("open").toBool() > r.toMap().value("open").toBool();
  });
  return result;
}

bool Viewer::hasSavedWorkspace(const QString &profile) const {
  if (profile.isEmpty()) return false;
  for (const auto &item : settings.value(pathFor(profile)).toList()) {
    const auto count = item.toMap().value("entries").toList().size();
    if (count > 0 && count <= maxApps) return true;
  }
  return false;
}

QVariantList Viewer::workspaces(QString device) const {
  QString identity;
  const auto profile = workspaceProfile(device, &identity);
  if (profile.isEmpty()) return {};
  QVariantList out;
  const auto sets = settings.value(pathFor(profile)).toList();
  const auto layout = macLayoutId();
  for (const auto &value : sets) {
    const auto set = value.toMap();
    const auto entries = set.value("entries").toList();
    if (entries.isEmpty() || entries.size() > maxApps) continue;
    QStringList names, keys;
    QSet<QString> layouts;
    for (const auto &entry : entries) {
      names << entry.toMap().value("title").toString();
      keys << entry.toMap().value("key").toString();
      layouts.insert(entry.toMap().value("layout").toString());
      for (const auto &old : entry.toMap().value("otherLayouts").toList())
        layouts.insert(old.toMap().value("layout").toString());
    }
    layouts.remove(QString{});
    // Menus may outlive a connection, a mode change or a same-name edit.
    // Bind the click to the visible set, not just its editable name.
    const QJsonArray choice{identity, profile, QString::number(keyRequest), QString::number(epoch),
                            QString::number(viewerGeneration), isFusion, set.value("hd").toBool(),
                            set.value("name").toString(), QJsonArray::fromStringList(names),
                            QJsonArray::fromStringList(keys)};
    const auto tag = QCryptographicHash::hash(QJsonDocument(choice).toJson(QJsonDocument::Compact),
                                              QCryptographicHash::Sha256).toHex();
    out << QVariantMap{{"name", set.value("name")}, {"names", names}, {"keys", keys},
                       {"choice", QString::fromLatin1(tag)}, {"switchView", connected() && !isFusion},
                       {"layoutCount", int(layouts.size())}, {"knownLayout", layouts.contains(layout)},
                       {"hd", set.value("hd")}};
  }
  return out;
}

bool Viewer::saveWorkspace(QString name, QStringList selections, QString edit, bool updateLayout) {
  name = name.simplified();
  if (!canSaveWorkspace() || name.isEmpty() || name.size() > 42 || selections.isEmpty() ||
      selections.size() > maxApps || selections.removeDuplicates()) return false;
  const auto key = pathFor(presentationProfile());
  auto sets = settings.value(key).toList();
  int index = -1;
  for (int i = 0; i < sets.size(); ++i) {
    if (!edit.isEmpty() && matches(sets[i], edit)) index = i;
    else if (matches(sets[i], name)) return false;
  }
  if ((!edit.isEmpty() && index < 0) || (index < 0 && sets.size() >= maxSets)) return false;
  const auto previous = index < 0 ? QVariantMap{} : sets.at(index).toMap();
  const auto layout = macLayoutId();
  QHash<QString, QVariantMap> retained;
  for (const auto &entry : previous.value("entries").toList()) {
    const auto item = entry.toMap();
    retained.insert(item.value("key").toString(), item);
  }
  // Persist catalog identity and local layout only. No process names, arguments,
  // document paths, window captions, input events or Windows handles.
  QHash<QString, QString> allowed;
  for (auto it = apps.cbegin(); it != apps.cend(); ++it)
    if (it->value("launchable").toBool() && !it->value("title").toString().isEmpty())
      allowed.insert(appKey(it.key()).section('/', -1), it.key());
  QVariantList entries;
  for (const auto &hash : selections) {
    const auto app = allowed.value(hash);
    const auto saved = retained.value(hash);
    // Renaming a set must not bind an old entry to an app whose catalog
    // identity changed, or erase a program while its catalog is loading.
    if (!saved.isEmpty() && (!updateLayout || app.isEmpty() ||
        saved.value("title").toString() != apps.value(app)["title"].toString())) {
      entries << saved;
      continue;
    }
    if (app.isEmpty()) return false;
    QVariantMap frames, outputs;
    const auto prior = positionsFor(saved, layout);
    const bool matching = prior.value("layout").toString().isEmpty() || prior.value("layout") == layout;
    if (prefs.value("rememberMacFrames").toBool() &&
        (!layout.isEmpty() || saved.value("layout").toString().isEmpty())) {
      for (const auto &row : std::as_const(sources)) {
        if (row["app"] != app || !FusionPlacement::eligible(row)) continue;
        const auto n = placement.windowSlot(row);
        if (n < 0) continue;
        const auto slot = QString::number(n);
        const auto current = workspaceFrames.value(row["id"].toInt());
        auto frame = current["macFrame"].toArray();
        if (current["epoch"] != row["epoch"] || current["geometry"] != row["geometry"] ||
            current["track"] != row["track"] || !FusionPlacement::validFrame(frame)) {
          // A minimized or resizing sibling may not answer the snapshot
          // request. Updating another visible window must keep that slot.
          if (!saved.isEmpty()) {
            if (!matching) continue;
            const auto previous = prior.value("frames").toMap().value(slot).toList();
            if (FusionPlacement::validFrame(QJsonArray::fromVariantList(previous))) {
              frames.insert(slot, previous);
              const auto output = prior.value("outputs").toMap().value(slot).toString();
              if (!output.isEmpty()) outputs.insert(slot, output);
            }
            continue;
          }
          frame = QJsonArray::fromVariantList(savedMacFrame(savedFrameKey(app, n))
                                                .value("bounds").toList());
        }
        if (!FusionPlacement::validFrame(frame)) continue;
        for (const auto &output : localOutputs)
          if (output.toMap().value("number").toLongLong() == frame.at(0).toInteger())
            outputs.insert(slot, output.toMap().value("key"));
        if (layout.isEmpty() || outputs.contains(slot))
          frames.insert(slot, frame.toVariantList());
      }
    }
    if (!saved.isEmpty() && frames.isEmpty()) {
      entries << saved;
      continue;
    }
    QVariantMap entry{{"key", hash}, {"title", apps.value(app)["title"].toString()},
                      {"frames", frames}, {"outputs", outputs}};
    preservePositions(entry, saved, layout);
    entries << entry;
  }
  const auto target = fusionTarget();
  const bool hd = index >= 0 && !updateLayout ? previous.value("hd").toBool()
                                               : !target.isEmpty() && target != "standard";
  QVariantMap record{{"name", name}, {"entries", entries}, {"hd", hd}};
  if (index < 0) sets.prepend(record);
  else sets[index] = record;
  settings.setValue(key, sets);
  if (!edit.isEmpty() && edit.compare(incompleteSet, Qt::CaseInsensitive) == 0)
    clearWorkspaceIssues();
  emit workspacesChanged();
  return true;
}

bool Viewer::removeWorkspace(QString name) {
  if (!canSaveWorkspace()) return false;
  const auto key = pathFor(presentationProfile());
  auto sets = settings.value(key).toList();
  auto it = std::find_if(sets.begin(), sets.end(), [&](const QVariant &v) { return matches(v, name); });
  if (it == sets.end()) return false;
  sets.erase(it);
  if (sets.isEmpty()) settings.remove(key);
  else settings.setValue(key, sets);
  if (name.compare(incompleteSet, Qt::CaseInsensitive) == 0) clearWorkspaceIssues();
  emit workspacesChanged();
  return true;
}

bool Viewer::restoreWorkspace(QString name, QString device, QString choice) {
  if (!choice.isEmpty() || (connected() && !isFusion)) {
    const auto rows = workspaces(device);
    if (choice.isEmpty() || std::none_of(rows.cbegin(), rows.cend(), [&](const auto &entry) {
          return matches(entry, name) && entry.toMap().value("choice").toString() == choice;
        })) return false;
  }
  return startWorkspace(name, device, {});
}

bool Viewer::retryWorkspaceApp(QString key) {
  if (!canSaveWorkspace() || key.isEmpty() || incompleteSet.isEmpty()) return false;
  for (const auto &failure : std::as_const(workspaceMisses))
    if (failure.toMap().value("key").toString() == key)
      return startWorkspace(incompleteSet, {}, key);
  return false;
}

bool Viewer::startWorkspace(const QString &name, const QString &device, const QString &only) {
  if (name.isEmpty() || !work.name.isEmpty() || launchOp || !libraryRequest.app.isEmpty()) return false;
  QString identity;
  const auto profile = workspaceProfile(device, &identity);
  if (profile.isEmpty() || identity.isEmpty()) return false;
  const auto sets = settings.value(pathFor(profile)).toList();
  for (const auto &value : sets) {
    if (!matches(value, name)) continue;
    const auto set = value.toMap();
    auto entries = set.value("entries").toList();
    if (entries.isEmpty() || entries.size() > maxApps) return false;
    if (!only.isEmpty()) {
      entries.removeIf([&](const QVariant &entry) { return entry.toMap().value("key").toString() != only; });
      if (entries.size() != 1) return false;
      work.issues = workspaceMisses;
      work.issues.removeIf([&](const QVariant &entry) { return entry.toMap().value("key").toString() == only; });
    }
    if (!connected()) {
      openMenuDevice(device, false, false, set.value("hd").toBool() ? "hd" : "standard");
      if (!opening()) return false;
    } else if (!isFusion) {
      // The user explicitly chose "Switch to Fusion and restore". Keep
      // their current display preference, then wait for a fresh catalog.
      if (!only.isEmpty() || !canSwitchWorkspace() || !peer) return false;
      const auto op = requestModeChange();
      if (!op) return false;
      fusionIntent = FusionIntent{op, QDeadlineTimer(8000)};
    }
    work.profile = identity;
    work.presentation = profile;
    work.name = name;
    if (only.isEmpty()) {
      workspaceMisses.clear();
      incompleteSet.clear();
    }
    work.epoch = isFusion ? epoch : 0;
    work.entries = entries;
    work.total = int(entries.size());
    work.deadline = QDeadlineTimer(connected() ? 90000 : 30000);
    work.catalog = QDeadlineTimer(connected() ? 1000 : 0);
    work.next = QDeadlineTimer(0);
    emit workspacesChanged();
    emit changed();
    return true;
  }
  return false;
}

void Viewer::cancelWorkspace() {
  if (work.name.isEmpty()) return;
  fusionIntent.reset();
  const bool waitingForLaunch = work.ticket && launchOp == work.ticket;
  work = WorkspaceJob{};
  if (waitingForLaunch) finishLaunch();
  emit workspacesChanged();
  emit changed();
}

bool Viewer::workspacePresented(const QString &app, const QJsonObject &row) const {
  const auto track = row["track"].toInteger();
  if (!track || row["app"] != app || row["epoch"].toInteger() != qint64(epoch) ||
      !FusionPlacement::eligible(row) || !interest.value(track, 2) ||
      retiredForWake.contains(track)) return false;
  const auto agent = agents.find(app);
  return agent != agents.end() && !agent->second->starting &&
         agent->second->process.state() == QProcess::Running && agent->second->displayed.contains(track);
}
bool Viewer::placeWorkspaceWindows(const QString &app, const QVariantMap &entry) {
  const auto positions = positionsFor(entry, macLayoutId());
  const auto frames = positions.value("frames").toMap();
  if (frames.isEmpty() || !prefs.value("rememberMacFrames").toBool()) return true;
  auto agent = agents.find(app);
  if (agent == agents.end() || agent->second->starting ||
      agent->second->process.state() != QProcess::Running) return false;
  for (const auto &row : std::as_const(sources)) {
    if (row["app"].toString() != app || !FusionPlacement::eligible(row)) continue;
    const auto slot = QString::number(placement.windowSlot(row));
    if (work.sentSlots.contains(slot) || !workspacePresented(app, row))
      continue;
    auto bounds = QJsonArray::fromVariantList(frames.value(slot).toList());
    if (!FusionPlacement::validFrame(bounds)) continue;
    const auto screenKey = positions.value("outputs").toMap().value(slot).toString();
    if (!screenKey.isEmpty()) {
      bounds[0] = 0;
      for (const auto &output : localOutputs)
        if (output.toMap().value("key").toString() == screenKey)
          bounds[0] = output.toMap().value("number").toLongLong();
    }
    work.sentSlots.insert(slot);
    work.pendingFrames.insert(row["id"].toInt());
    QJsonObject packet{{"type", "local"}, {"kind", "workspaceFrame"}, {"id", row["id"]},
                       {"serial", workspaceFrameSerial}, {"viewerGeneration", viewerGeneration},
                       {"track", row["track"]}, {"geometry", row["geometry"]},
                       {"epoch", row["epoch"]}, {"frame", bounds}};
    write(*agent->second, QJsonDocument(packet).toJson(QJsonDocument::Compact));
  }
  return !work.refusedPlacement && work.pendingFrames.isEmpty() && work.sentSlots.size() == frames.size();
}

void Viewer::workspaceReceipt(const QString &app, const QJsonObject &receipt) {
  const auto id = receipt["id"].toInt();
  if (!work.frameWait || !work.pendingFrames.contains(id) || !workspaceEnabled() ||
      receipt["serial"].toInteger() != workspaceFrameSerial || epoch != work.epoch) return;
  const auto row = sources.value(id);
  if (row["app"] != app || row["epoch"] != receipt["epoch"] ||
      row["track"] != receipt["track"] || row["geometry"] != receipt["geometry"]) return;
  work.pendingFrames.remove(id);
  work.refusedPlacement |= !receipt["ok"].toBool();
  // The next wake, route change or mode switch must not jump back to the
  // last manual drag from before this restore. Never replay a launch.
  if (receipt["ok"].toBool() && prefs.value("rememberMacFrames").toBool() &&
      FusionPlacement::validFrame(receipt["macFrame"].toArray()))
    rememberMacFrame(row, receipt, app);
  work.next = QDeadlineTimer(0);
}

void Viewer::selectForWorkspace(const QString &app, int id) {
  work.selecting = true;
  selectEntry({{"app", app}, {"id", id}});
  work.selecting = false;
}

void Viewer::workspaceTick() {
  if (work.name.isEmpty() || !work.next.hasExpired()) return;
  const auto record = [this](const QVariantMap &item, const QString &reason) {
    work.issues << QVariantMap{{"title", item.value("title")}, {"key", item.value("key")},
                               {"reason", reason}, {"name", work.name}};
  };
  const auto finish = [this, &record] {
    const int total = work.total, skipped = work.skipped + int(work.entries.size());
    // Keep just the labels and catalog keys for this live session. A retry
    // must reread the saved set and pass all current launch checks again.
    if (workspaceEnabled() && work.epoch == epoch && work.profile == deviceKey() &&
        work.presentation == presentationProfile()) {
      for (qsizetype i = 0; i < work.entries.size(); ++i)
        record(work.entries.at(i).toMap(), !i && work.ticket ? "unconfirmed" : "pending");
      workspaceMisses = work.issues;
      incompleteSet = work.issues.isEmpty() ? QString() : work.name;
    }
    cancelWorkspace();
    emit workspaceResult(total, skipped);
  };
  if (work.deadline.hasExpired()) return finish();
  if (!connected()) {
    if (work.epoch || !opening()) finish();
    return;
  }
  if (!work.epoch && !isFusion && fusionIntent && !fusionIntent->expires.hasExpired()) return;
  if (!workspaceEnabled() || deviceKey() != work.profile || work.presentation != presentationProfile() ||
      (work.epoch && work.epoch != epoch))
    return finish();
  if (!work.epoch) {
    work.epoch = epoch;
    work.deadline = QDeadlineTimer(90000);
    work.catalog = QDeadlineTimer(6000);
    work.next = QDeadlineTimer(650);
    return;
  }
  if (work.entries.isEmpty()) return finish();
  if (launchOp && launchOp != work.ticket) return finish();
  if (launchOp) return;
  const auto item = work.entries.constFirst().toMap();
  const auto hash = item.value("key").toString();
  QString app;
  for (auto it = apps.cbegin(); it != apps.cend(); ++it)
    if (it->value("launchable").toBool() && it->value("title").toString() == item.value("title") &&
        appKey(it.key()).section('/', -1) == hash) {
      app = it.key();
      break;
    }
  // A cold connection delivers application metadata in chunks. Share
  // a single bounded grace period across missing entries, never per app.
  if (app.isEmpty() && !work.catalog.hasExpired()) {
    work.next = QDeadlineTimer(120);
    return;
  }
  bool seen = false;
  int target = 0, best = -1;
  for (const auto &row : std::as_const(sources)) {
    if (app.isEmpty() || row["app"].toString() != app) continue;
    seen = true;
    const int id = row["id"].toInt();
    if (work.selectedWindow && id != work.selectedWindow) continue;
    if (row["epoch"].toInteger() != qint64(epoch) || !FusionPlacement::eligible(row) ||
        !row["track"].toInteger()) continue;
    // Prefer an already visible window over a minimized sibling. Keep that
    // choice until the first frame or timeout even if catalog order changes.
    const int rank = (workspacePresented(app, row) ? 4 : 0) + interest.value(row["track"].toInteger(), 2);
    if (rank > best || (rank == best && id < target)) {
      target = id;
      best = rank;
    }
  }
  if (target) {
    if (!work.frameWait) {
      ++workspaceFrameSerial;
      work.selectedWindow = target;
      work.frameWait.emplace(3500);
      if (!work.ticket) selectForWorkspace(app, target);
      emit workspacesChanged();
    }
    if (work.name.isEmpty()) return;
    const bool shown = workspacePresented(app, sources.value(target));
    if (!shown || !placeWorkspaceWindows(app, item)) {
      if (!work.refusedPlacement && !work.frameWait->hasExpired()) {
        work.next = QDeadlineTimer(80);
        return;
      }
      record(item, shown ? "placement" : "track");
      ++work.skipped;
    }
  } else if (work.selectedWindow) {
    const bool present = !app.isEmpty() && sources.value(work.selectedWindow)["app"] == app;
    if (present && work.frameWait && !work.frameWait->hasExpired()) {
      work.next = QDeadlineTimer(80);
      return;
    }
    // The selected window disappeared while waiting for its first frame.
    // Respect a user close, and never open a new instance in its place.
    record(item, present ? "track" : "closed");
    ++work.skipped;
  } else if (!app.isEmpty() && !seen && !work.ticket) {
    // One request at a time. A lost receipt, a missing app or a changed
    // catalog entry never leads to a second launch or a name-only match.
    selectForWorkspace(app, 0);
    if (work.name.isEmpty()) return;
    if (launchOp) {
      work.ticket = launchOp;
      work.next = QDeadlineTimer(180);
      return;
    }
    record(item, "launch");
    ++work.skipped;
  } else {
    // The catalog and the first video track can arrive on different ticks.
    // Wait for a source without launching a second copy of the program.
    if (!app.isEmpty() && (seen || work.ticket)) {
      if (!work.sourceWait) work.sourceWait.emplace(1500);
      if (!work.sourceWait->hasExpired()) {
        work.next = QDeadlineTimer(100);
        return;
      }
    }
    record(item, app.isEmpty() ? "missing" : seen ? "track" : "unconfirmed");
    ++work.skipped;
  }
  work.entries.removeFirst();
  work.ticket = 0;
  work.selectedWindow = 0;
  work.frameWait.reset();
  work.sourceWait.reset();
  work.sentSlots.clear();
  work.pendingFrames.clear();
  work.refusedPlacement = false;
  work.next = QDeadlineTimer(180);
  if (work.entries.isEmpty()) finish();
  else emit workspacesChanged();
}
