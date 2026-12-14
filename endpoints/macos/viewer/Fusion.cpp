#include "Viewer.h"
#include "policy.h"

// A choice belongs to one authenticated device. It never changes the Windows
// display configuration, and cannot grant the host-side Layout capability.
QString Viewer::fusionTarget() const {
  if (!connected() || device.isEmpty())
    return {};
  if (requestedView == "standard" ||
      (!requestedView.isEmpty() && !zeph::granted(rights, zeph::Layout)))
    return "standard";
  return settings.value("fusion/" + deviceKey()).toString();
}
void Viewer::planFusion(bool enter) {
  if (!connected() || !(rights & zeph::Fusion) || hiddenView)
    return;
  choiceEpoch = epoch;
  enterAfterChoice = enter;
  emit showWorkspace(enter ? 0 : 3);
  emit fusionChoiceNeeded(enter);
}
bool Viewer::chooseFusion(QString screen) {
  if (!connected() || choiceEpoch != epoch || device.isEmpty() ||
      !(rights & zeph::Fusion) || hiddenView)
    return false;
  if (screen.isEmpty())
    screen = "standard";
  const bool standard = screen == "standard";
  if (!standard && (!zeph::granted(rights, zeph::Layout) || localRestore ||
                    !displayInfo.value(screen)["virtualScreen"].toBool() ||
                    (!movedDisplay.isEmpty() && movedDisplay != screen)))
    return false;
  choiceEpoch = 0;
  requestedView = standard ? "standard" : "hd";
  settings.setValue("fusion/" + deviceKey(), screen);
  plannedDisplay = screen;
  stopLayout = standard;
  considered.clear();
  if (standard && !movedDisplay.isEmpty() && !restoreLayout()) {
    emit changed();
    return false;
  }
  if (enterAfterChoice && !isFusion)
    switchMode();
  else if (isFusion) {
    scheduling = true;
    layoutDue = QDeadlineTimer(700);
    saveView();
  }
  emit changed();
  return true;
}
int Viewer::nextMovable(const QString &target) const {
  if (!isFusion || !connected() || target.isEmpty() || target == "standard" ||
      !zeph::granted(rights, zeph::Layout) || suspended || isPreview ||
      hiddenView || stopLayout || localRestore ||
      !displayInfo.value(target)["virtualScreen"].toBool() ||
      (!movedDisplay.isEmpty() && movedDisplay != target))
    return 0;
  for (auto it = sources.cbegin(); it != sources.cend(); ++it) {
    const auto &s = it.value();
    const auto app = s["app"].toString();
    if (!it.key() || considered.contains(it.key()) || !s["movable"].toBool() ||
        app.isEmpty() || !apps.contains(app) || s["owner"].toInt() ||
        !s["track"].toInteger() || s["migrated"].toBool() ||
        s["display"].toString() == target || parked.contains(app) ||
        filtered(app) ||
        settings.value(appKey(app) + "/skipHD", false).toBool())
      continue;
    return it.key();
  }
  return 0;
}
void Viewer::autoLayout() {
  if (!isFusion || stopLayout || plannedDisplay.isEmpty() ||
      plannedDisplay == "standard") {
    scheduling = false;
    return;
  }
  if (layoutOp || !layoutDue.hasExpired() || pending.writing || activationOp ||
      launchOp)
    return;
  int id = nextMovable(plannedDisplay);
  if (!id) {
    scheduling = false;
    return;
  }
  // One acknowledgement at a time. A successful move invalidates the input
  // generation. Never retry a window that the host refused, the user put back,
  // or the local operator already restored.
  considered.insert(id);
  layoutOp = layoutAction(id, plannedDisplay, true);
  layoutDue = QDeadlineTimer(350);
}
