#include "Viewer.h"
#include "policy.h"

#include <QCursor>
#include <QGuiApplication>
#include <QScreen>

bool Viewer::privacyAvailable() const {
  return personalControl() && supportsPrivacy && !hiddenView && !isPreview &&
         !onSecureDesktop && (rights & zeph::Input) && (curtainOn || !suspended);
}
bool Viewer::desktopMatchAvailable() const {
  return personalControl() && supportsMatch && !hiddenView && !isPreview && !isFusion &&
         !multi && !onSecureDesktop && !localRestore &&
         zeph::granted(rights, zeph::Desktop | zeph::Input | zeph::Layout) &&
         (desktopAdjusted || restoreScreen || (!suspended &&
          !displayInfo.value(displayedScreen)["displayKey"].toString().isEmpty()));
}
void Viewer::applyScreenState(const QJsonObject &j) {
  const bool prior = curtainOn;
  const bool personal = personalControl() && !onSecureDesktop && !hiddenView && !isPreview &&
                        (rights & zeph::Input);
  supportsPrivacy = personal && j["privacyVersion"].toInt() == 1;
  curtainOn = supportsPrivacy && j["privacyOn"].toBool();
  supportsMatch = personal && !isFusion && !multi && j["desktopMatchVersion"].toInt() == 1 &&
                  zeph::granted(rights, zeph::Desktop | zeph::Layout);
  desktopAdjusted = supportsMatch && j["desktopMatched"].toBool();
  restoreScreen = supportsMatch && j["desktopRestorePending"].toBool();
  if (prior != curtainOn)
    emit displayNotice(curtainOn ? "privacy-on" : "privacy-off");
}
void Viewer::requestScreenChange(QJsonObject packet) {
  // Never queue uncovering a PC behind a pending mode-switch receipt.
  const bool uncover = packet["action"] == "privacy" && packet["enabled"] == false;
  if (screenRequest && !uncover)
    return;
  const auto sent = send(std::move(packet));
  if (!sent) {
    emit displayNotice("display-denied");
    return;
  }
  screenRequest = sent;
  QTimer::singleShot(4000, this, [this, command = screenRequest, link = keyRequest] {
    if (command == screenRequest && keyRequest == link) {
      screenRequest = 0;
      emit displayNotice("display-timeout");
    }
  });
}
void Viewer::setPrivacy(bool on) {
  if (!privacyAvailable() || on == curtainOn)
    return;
  requestScreenChange({{"action", "privacy"}, {"enabled", on}});
}
bool Viewer::addDesktopTarget(QJsonObject &packet, const QString &target, bool virtualOnly) const {
  const auto info = displayInfo.value(target);
  if (info["displayKey"].toString().isEmpty() || !personalControl() || hiddenView ||
      isPreview || suspended || onSecureDesktop || localRestore || !movedDisplay.isEmpty() ||
      !zeph::granted(rights, zeph::Desktop | zeph::Input | zeph::Layout) ||
      (virtualOnly && (info["primary"].toBool() || !info["virtualScreen"].toBool())))
    return false;
  auto *screen = QGuiApplication::screenAt(QCursor::pos());
  if (!screen)
    screen = QGuiApplication::primaryScreen();
  if (!screen)
    return false;
  packet["displayKey"] = info["displayKey"];
  packet["logicalWidth"] = screen->geometry().width();
  packet["logicalHeight"] = screen->geometry().height();
  packet["backing"] = qRound(screen->devicePixelRatio() * 100);
  return true;
}
void Viewer::setDesktopMatch(bool on) {
  if (!desktopMatchAvailable() || on == (desktopAdjusted || restoreScreen))
    return;
  QJsonObject request{{"action", "matchDesktop"}, {"enabled", on}, {"display", displayedScreen}};
  if (on && !addDesktopTarget(request, displayedScreen, false))
    return;
  requestScreenChange(request);
}
void Viewer::confirmScreenChange(const QJsonObject &ack) {
  if (!screenRequest || qint64(screenRequest) != ack["op"].toInteger())
    return;
  screenRequest = 0;
  if (!ack["ok"].toBool())
    emit displayNotice(ack["reason"].toString("display-denied"));
  else if (ack["action"] == "display" && ack.contains("matched"))
    emit displayNotice(ack["matched"].toBool() ? "display-matched" :
                       ack["matchReason"].toString("display-no-mode"));
  else if (ack["action"] == "matchDesktop")
    emit displayNotice(desktopAdjusted ? "display-matched" : "display-restored");
}

QString Viewer::hdProfile() const { return "hd/" + deviceKey() + "/"; }
int Viewer::hdScale() const {
  if (!connected())
    return 0;
  const int scale = settings.value(hdProfile() + "scale", 0).toInt();
  return scale == 150 || scale == 200 ? scale : 0;
}
void Viewer::setHdScale(int scale) {
  if (!personalControl() || !zeph::granted(rights, zeph::Layout) ||
      (scale != 0 && scale != 150 && scale != 200) || scale == hdScale())
    return;
  settings.setValue(hdProfile() + "scale", scale);
  preparedKey.clear();
  considered.clear();
  if (isFusion && !stopLayout && !localRestore) {
    scheduling = true;
    layoutDue = QDeadlineTimer(200);
  }
  emit changed();
}
void Viewer::useStandardFusion() {
  if (connected() && isFusion && !hiddenView) {
    choiceEpoch = epoch;
    enterAfterChoice = false;
    chooseFusion("standard");
  }
}
// The stored name is only a hint. Before migration, match the identity
// from this session's display list and re-check the Windows layout grant.
QString Viewer::fusionTarget() const {
  if (!connected() || device.isEmpty())
    return {};
  if (requestedView == "standard" ||
      (!requestedView.isEmpty() && !zeph::granted(rights, zeph::Layout)))
    return "standard";
  const auto screen = settings.value("fusion/" + deviceKey()).toString();
  if (screen != "standard" && !screen.isEmpty() && personalControl()) {
    const auto key = settings.value(hdProfile() + "key").toString();
    if (!key.isEmpty())
      for (auto it = displayInfo.cbegin(); it != displayInfo.cend(); ++it)
        if (it.value()["virtualScreen"].toBool() && it.value()["virtualKey"].toString() == key)
          return it.key();
  }
  return screen;
}
void Viewer::planFusion(bool enter) {
  if (!connected() || !(rights & zeph::Fusion) || hiddenView)
    return;
  choiceEpoch = epoch;
  enterAfterChoice = enter;
  emit showWorkspace(enter ? 0 : 3);
  emit fusionChoiceNeeded(enter);
}
bool Viewer::chooseFusion(QString screen, int scale) {
  if (!connected() || choiceEpoch != epoch || device.isEmpty() ||
      !(rights & zeph::Fusion) || hiddenView)
    return false;
  if (screen.isEmpty())
    screen = "standard";
  const bool standard = screen == "standard";
  const auto target = displayInfo.value(screen);
  const bool native = target["nativeCanvas"].toBool() && target["virtualOutput"].toBool() &&
                      target["primary"].toBool() && displays.size() == 1;
  if (!standard && ((!QList<int>{-1,0,150,200}.contains(scale)) ||
                    !zeph::granted(rights, zeph::Layout) || localRestore ||
                    (target["primary"].toBool() && !native) ||
                    !target["virtualScreen"].toBool() ||
                    (!movedDisplay.isEmpty() && movedDisplay != screen)))
    return false;
  if (standard && (!movedDisplay.isEmpty() || !preparedKey.isEmpty()) && !restoreLayout())
    return false;
  choiceEpoch = 0;
  if (!standard && personalControl()) {
    settings.setValue(hdProfile() + "key", displayInfo.value(screen)["virtualKey"].toString());
    if (!native && scale >= 0)
      setHdScale(scale);
  }
  preparedKey.clear();
  requestedView = standard ? "standard" : "hd";
  settings.setValue("fusion/" + deviceKey(), screen);
  plannedDisplay = screen;
  stopLayout = standard;
  considered.clear();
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
      displayInfo.value(target)["primary"].toBool() ||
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
bool Viewer::prepareHD() {
  if (!personalControl())
    return true; // A one-session Layout grant cannot change a display mode.
  if (isPreview || suspended || hiddenView || localRestore || !(rights & zeph::Layout))
    return false;
  const auto expected = settings.value(hdProfile() + "key").toString();
  if (!expected.isEmpty())
    for (auto it = displayInfo.cbegin(); it != displayInfo.cend(); ++it)
      if (it.value()["virtualKey"].toString() == expected && it.value()["virtualScreen"].toBool())
        plannedDisplay = it.key();
  auto monitor = displayInfo.value(plannedDisplay);
  const auto identity = monitor["virtualKey"].toString();
  if (monitor["nativeCanvas"].toBool() && monitor["primary"].toBool() &&
      monitor["virtualScreen"].toBool() && monitor["virtualOutput"].toBool() &&
      displays.size() == 1 && (expected.isEmpty() || expected == identity)) {
    // The virtual screen is already the only work area. Never relocate
    // windows to themselves or tune the primary display in HD Fusion.
    scheduling = false;
    preparedKey.clear();
    return false;
  }
  if (!monitor["virtualScreen"].toBool() || monitor["primary"].toBool() ||
      (!expected.isEmpty() && identity != expected)) {
    if (!displays.isEmpty() && layoutDue.hasExpired()) {
      note = "已选的虚拟副屏不可用，当前保留标准融合";
      emit changed();
    }
    scheduling = false;
    return false;
  }
  if (identity.isEmpty())
    return true; // Older hosts can migrate windows without tuning the screen.
  if (preparedKey == identity)
    return true;
  auto *screen = QGuiApplication::screenAt(QCursor::pos());
  if (!screen)
    screen = QGuiApplication::primaryScreen();
  if (!screen) {
    scheduling = false;
    return false;
  }
  const auto size = screen->geometry().size();
  layoutOp = send({{"action", "prepareHD"}, {"display", plannedDisplay}, {"virtualKey", identity},
                   {"logicalWidth", size.width()}, {"logicalHeight", size.height()},
                   {"backing", qRound(screen->devicePixelRatio() * 100)}, {"scale", hdScale()},
                   {"delay", qBound(0, prefs.value("restoreDelay").toInt(), 120)}});
  if (layoutOp) {
    preparedKey = identity;
    if (expected.isEmpty())
      settings.setValue(hdProfile() + "key", identity);
  } else {
    layoutDue = QDeadlineTimer(450);
  }
  return false;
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
  if (!prepareHD())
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
  layoutDue = QDeadlineTimer(220);
}
