#include "Viewer.h"
#include "policy.h"
#include "trust.h"

#include <QCursor>
#include <QDateTime>
#include <QGuiApplication>
#include <QScreen>

namespace {
QString displayText(const QVariantMap &prefs, const char *zh, const char *tw, const char *en) {
  const auto language = prefs.value("language").toString();
  return QString::fromUtf8(language == "en" ? en : language == "zh-Hant" ? tw : zh);
}
}

bool Viewer::privacyAvailable() const {
  return personalControl() && supportsPrivacy && !hiddenView && !isPreview &&
         !onSecureDesktop && (rights & zeph::Input) && (curtainOn || !suspended);
}
QString Viewer::privacyReason() const {
  if (privacyAvailable()) {
    if (curtainOn && privacyMouseOnly && privacyFailure.isEmpty())
      return displayText(prefs, "已开启 · 快捷键被占用，点击关闭", "已開啟 · 快捷鍵被佔用，點按關閉",
                         "On · Shortcut busy, click to turn off");
    if (privacyFailure == "privacy-hotkey")
      return displayText(prefs, "Ctrl+Alt+P 已被占用", "Ctrl+Alt+P 已被佔用", "Ctrl+Alt+P is in use");
    if (privacyFailure == "privacy-no-monitor")
      return displayText(prefs, "没有可遮挡的物理屏", "沒有可遮蔽的實體螢幕", "No physical display");
    if (privacyFailure == "privacy-unsupported")
      return displayText(prefs, "系统不支持隔离采集", "系統不支援隔離擷取", "Capture exclusion unavailable");
    if (privacyFailure == "privacy-denied")
      return displayText(prefs, "请在交还操作后重试", "請在交還操作後重試", "Retry after control returns");
    if (privacyFailure == "display-timeout")
      return displayText(prefs, "未收到 Windows 确认", "未收到 Windows 確認", "No reply from Windows");
    if (!privacyFailure.isEmpty())
      return displayText(prefs, "未能切换，请重试", "未能切換，請重試", "Could not switch. Retry.");
    return {};
  }
  if (!connected())
    return displayText(prefs, "尚未连接", "尚未連線", "Not connected");
  if (onSecureDesktop || desktopPause)
    return displayText(prefs, "安全桌面期间停用", "安全桌面期間停用", "Unavailable on the secure desktop");
  if (service && service->temporary())
    return displayText(prefs, "临时协助不可用", "臨時協助不可用", "Not available for assistance");
  if (watchOnly || !(rights & zeph::Input))
    return displayText(prefs, "仅观看，无法开启", "僅檢視，無法開啟", "View only");
  if (hiddenView || agentLink || isPreview)
    return displayText(prefs, "请返回控制画面", "請返回控制畫面", "Return to the control view");
  if (suspended)
    return displayText(prefs, "远程操作已暂停", "遠端操作已暫停", "Control paused");
  if (service && !accountInfo.value("personalDevices").toBool())
    return displayText(prefs, "请更新服务并重新登录", "請更新服務並重新登入", "Update server and sign in again");
  if (selfHosted() && !personalPair && remembered && trustDays == zeph::LocalGrant::indefinite)
    return displayText(prefs, "请先申请高清融合", "請先申請高畫質融合", "Request HD Fusion to update pairing");
  if (privacyBlocked)
    return displayText(prefs, "Windows 接入设置已关闭隐私屏权限", "Windows 接入設定已關閉隱私螢幕權限",
                       "Disabled in Windows access settings");
  if (!personalControl())
    return displayText(prefs, "仅限控制我的设备", "僅限控制我的裝置", "Requires My Devices control");
  return displayText(prefs, "请更新 Windows 端", "請更新 Windows 端", "Update the Windows app");
}

QString Viewer::hdIssue() const {
  if (!connected() || onSecureDesktop || hiddenView)
    return {};
  if (layoutState == "preparing")
    return displayText(prefs, "正在准备虚拟屏…", "正在準備虛擬螢幕…", "Preparing virtual display…");
  if (layoutState == "restoring")
    return displayText(prefs, "正在还原窗口和显示设置…", "正在還原視窗及顯示設定…", "Restoring windows and display…");
  if (layoutPending())
    return layoutLeft
        ? displayText(prefs, "还有 %1 个窗口待还原", "還有 %1 個視窗待還原",
                      "Windows still to restore: %1").arg(layoutLeft)
        : displayText(prefs, "显示设置待还原", "顯示設定待還原", "Display settings still to restore");
  if (hdFallback.isEmpty())
    return {};
  const auto mode = !isFusion ? displayText(prefs, "当前为整屏", "目前為整個桌面", "Using desktop")
      : !movedDisplay.isEmpty() ? displayText(prefs, "高清融合仍在运行", "高畫質融合仍在執行", "HD Fusion still active")
      : displayText(prefs, "当前为标准融合", "目前為標準融合", "Using standard Fusion");
  const auto reason = hdFallback == "watch" ? displayText(prefs, "仅观看不能移动窗口", "僅檢視無法移動視窗", "View only cannot move windows")
      : hdFallback == "assist" ? displayText(prefs, "临时协助未申请高清", "臨時協助未申請高畫質", "HD not requested for assistance")
      : hdFallback == "server" ? displayText(prefs, "服务未启用我的设备", "服務未啟用我的裝置", "Server lacks My Devices")
      : hdFallback == "local" ? displayText(prefs, "Windows 已停止迁移", "Windows 已停止移動", "Stopped on Windows")
      : hdFallback == "missing" ? displayText(prefs, "所选虚拟屏不可用", "所選虛擬螢幕無法使用", "Selected virtual display unavailable")
      : hdFallback == "choose" ? displayText(prefs, "未选择虚拟屏", "未選取虛擬螢幕", "No virtual display selected")
      : hdFallback == "prepare" ? displayText(prefs, "Windows 未能准备虚拟屏", "Windows 無法準備虛擬螢幕", "Virtual display setup failed")
      : hdFallback == "send" ? displayText(prefs, "未能发送高清请求", "無法傳送高畫質要求", "HD request not sent")
      : hdFallback == "timeout" ? displayText(prefs, "未收到布局回执", "未收到佈局回覆", "Layout not confirmed")
      : hdFallback == "move" ? displayText(prefs, "部分窗口无法迁移", "部分視窗無法移動", "Some windows could not move")
      : displayText(prefs, "未获高清融合权限", "未獲高畫質融合權限", "HD Fusion not granted");
  if (hdFallback == "move" && !hdUnmoved.isEmpty()) {
    QStringList labels;
    for (int id : hdUnmoved) {
      const auto key = sources.value(id)["app"].toString();
      const auto title = apps.value(key)["title"].toString().simplified().left(32);
      if (!title.isEmpty() && !labels.contains(title))
        labels.append(title);
    }
    if (!labels.isEmpty()) {
      labels.sort();
      return mode + " · " + displayText(prefs, "未迁移", "未移動", "Not moved") +
             " · " + labels.mid(0, 2).join(" / ") + (labels.size() > 2 ? "…" : "");
    }
  }
  return mode + " · " + reason;
}
void Viewer::hdMoveResult(int id, bool arrived) {
  // A delayed receipt can come from a window that has closed, arrived via
  // the host's owner-follow path, or belongs to a superseded HD choice.
  if (arrived) {
    if (!hdUnmoved.remove(id) || hdFallback != "move")
      return;
    if (hdUnmoved.isEmpty()) {
      hdFallback.clear();
      note = displayText(prefs, "高清融合", "高畫質融合", "HD Fusion");
    } else {
      note = hdIssue();
    }
    emit changed();
  } else if (!stopLayout && isFusion && sources.contains(id) &&
             !sources.value(id)["migrated"].toBool() &&
             sources.value(id)["display"].toString() != plannedDisplay) {
    hdUnmoved.insert(id);
    reportHdFallback("move");
  }
}
void Viewer::reportHdFallback(const QString &reason) {
  if (hdFallback == reason && !note.isEmpty() && note == hdIssue())
    return;
  hdFallback = reason;
  note = hdIssue();
  if (!note.isEmpty())
    emit displayNotice("hd-fallback");
  emit changed();
}

void Viewer::checkFusionTarget() {
  if (hiddenView || onSecureDesktop || agentLink)
    return;
  if (!hdFallback.isEmpty()) {
    reportHdFallback(hdFallback);
    return;
  }
  if (requestedView != "hd")
    return;
  if (!(rights & zeph::Fusion) || !(rights & zeph::Layout) || localRestore) {
    reportHdFallback(localRestore ? "local" : watchOnly ? "watch" : "grant");
    return;
  }
  if (!isFusion || (!plannedDisplay.isEmpty() && plannedDisplay != "standard"))
    return;
  // The reset is sent before the display list. Ask for the user's target
  // once per session, and do not guess a screen from its display number.
  QTimer::singleShot(350, this, [this, link = keyRequest, generation = epoch] {
    if (!connected() || link != keyRequest || generation != epoch || !isFusion ||
        hiddenView || onSecureDesktop || requestedView != "hd" || localRestore ||
        (!plannedDisplay.isEmpty() && plannedDisplay != "standard"))
      return;
    reportHdFallback("choose");
    planFusion(false);
  });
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
  curtainOn = personal && j["privacyVersion"].toInt() == 1 && j["privacyOn"].toBool();
  privacyBlocked = personal && !curtainOn && j["privacyBlocked"].toBool();
  supportsPrivacy = personal && !privacyBlocked && j["privacyVersion"].toInt() == 1;
  privacyMouseOnly = curtainOn && j["privacyShortcut"] == false;
  supportsMatch = personal && !isFusion && !multi && j["desktopMatchVersion"].toInt() == 1 &&
                  zeph::granted(rights, zeph::Desktop | zeph::Layout);
  desktopAdjusted = supportsMatch && j["desktopMatched"].toBool();
  restoreScreen = supportsMatch && j["desktopRestorePending"].toBool();
  if (prior != curtainOn) {
    privacyFailure.clear();
    emit displayNotice(curtainOn ? "privacy-on" : "privacy-off");
  }
}
void Viewer::privacyRefused(const QString &reason) {
  // Keep actionable feedback next to the switch after the menu bar hint
  // fades. Never echo arbitrary peer text or change a confirmed state.
  privacyFailure = reason == "privacy-hotkey" || reason == "privacy-no-monitor" ||
                   reason == "privacy-unsupported" || reason == "privacy-denied" ||
                   reason == "display-timeout" ? reason : QStringLiteral("privacy-failed");
  emit displayNotice(privacyFailure);
  emit changed();
}
void Viewer::requestScreenChange(QJsonObject packet) {
  // Never queue uncovering a PC behind a pending mode-switch receipt.
  const bool privacy = packet["action"] == "privacy";
  const bool uncover = privacy && packet["enabled"] == false;
  if (screenRequest && !uncover) {
    if (privacy)
      emit displayNotice("privacy-busy");
    return;
  }
  const auto sent = send(std::move(packet));
  if (!sent) {
    if (privacy)
      privacyRefused("display-timeout");
    else
      emit displayNotice("display-denied");
    return;
  }
  if (privacy)
    privacyFailure.clear();
  screenRequest = sent;
  QTimer::singleShot(4000, this, [this, command = screenRequest, link = keyRequest, privacy] {
    if (command == screenRequest && keyRequest == link) {
      screenRequest = 0;
      if (privacy)
        privacyRefused("display-timeout");
      else
        emit displayNotice("display-timeout");
    }
  });
}
void Viewer::setPrivacy(bool on) {
  if (!privacyAvailable()) {
    emit displayNotice("privacy-denied");
    return;
  }
  if (on == curtainOn)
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
  if (ack["action"] == "privacy" && !ack["ok"].toBool())
    return privacyRefused(ack["reason"].toString());
  if (!ack["ok"].toBool())
    emit displayNotice(ack["reason"].toString("display-denied"));
  else if (ack["action"] == "display" && ack.contains("matched"))
    emit displayNotice(ack["matched"].toBool() ? "display-matched" :
                       ack["matchReason"].toString("display-no-mode"));
  else if (ack["action"] == "matchDesktop")
    emit displayNotice(desktopAdjusted ? "display-matched" : "display-restored");
}

QString Viewer::hdProfile() const { return "hd/" + deviceKey() + "/"; }
static bool hdScaleOption(int scale) {
  return scale == 0 || scale == 125 || scale == 150 || scale == 175 || scale == 200;
}

int Viewer::hdScale() const {
  if (!connected())
    return 0;
  const int scale = settings.value(hdProfile() + "scale", 0).toInt();
  return hdScaleOption(scale) ? scale : 0;
}
void Viewer::setHdScale(int scale) {
  if (layoutChanging() || layoutPending() || !personalControl() || !zeph::granted(rights, zeph::Layout) ||
      !hdScaleOption(scale) || scale == hdScale())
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
  if (connected() && !hiddenView && !onSecureDesktop && (rights & zeph::Fusion)) {
    choiceEpoch = epoch;
    enterAfterChoice = !isFusion;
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
  if (!connected() || layoutChanging() || layoutPending() || !(rights & zeph::Fusion) || hiddenView)
    return;
  choiceEpoch = epoch;
  enterAfterChoice = enter;
  emit fusionChoiceNeeded(enter);
}
bool Viewer::chooseFusion(QString screen, int scale) {
  if (!connected() || layoutChanging() || choiceEpoch != epoch || device.isEmpty() ||
      !(rights & zeph::Fusion) || hiddenView)
    return false;
  if (screen.isEmpty())
    screen = "standard";
  const bool standard = screen == "standard";
  const auto target = displayInfo.value(screen);
  const bool native = target["nativeCanvas"].toBool() && target["virtualOutput"].toBool() &&
                      target["primary"].toBool() && displays.size() == 1;
  if (!standard && (layoutPending() || (scale != -1 && !hdScaleOption(scale)) ||
                    !zeph::granted(rights, zeph::Layout) || localRestore ||
                    (target["primary"].toBool() && !native) ||
                    !target["virtualScreen"].toBool() ||
                    (!movedDisplay.isEmpty() && movedDisplay != screen)))
    return false;
  if (standard && (layoutPending() || !movedDisplay.isEmpty() || !preparedKey.isEmpty()) && !restoreLayout())
    return false;
  choiceEpoch = 0;
  if (!standard && personalControl()) {
    settings.setValue(hdProfile() + "key", displayInfo.value(screen)["virtualKey"].toString());
    if (!native && scale >= 0)
      setHdScale(scale);
  }
  preparedKey.clear();
  hdUnmoved.clear();
  hdFallback.clear();
  note = standard ? "标准融合" : "高清融合";
  requestedView = standard ? "standard" : "hd";
  settings.setValue("fusion/" + deviceKey(), screen);
  if (personalControl() && remembered && !oneTimePair && prefs.value("rememberDevices").toBool() &&
      (!selfHosted() || zeph::deviceId(expectedBinding.toStdString()))) {
    if (!standard)
      settings.setValue(hdProfile() + "chosenAt", QDateTime::currentMSecsSinceEpoch());
    storeViewChoice(selfHosted() ? expectedBinding : deviceKey(), requestedView);
  }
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
    scheduling = false;
    if (layoutDue.hasExpired())
      reportHdFallback("missing");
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
    reportHdFallback("missing");
    return false;
  }
  const auto size = screen->geometry().size();
  layoutOp = send({{"action", "prepareHD"}, {"display", plannedDisplay}, {"virtualKey", identity},
                   {"logicalWidth", size.width()}, {"logicalHeight", size.height()},
                   {"backing", qRound(screen->devicePixelRatio() * 100)}, {"scale", hdScale()},
                   {"delay", qBound(0, prefs.value("restoreDelay").toInt(), 120)}});
  if (layoutOp) {
    preparedKey = identity;
    QTimer::singleShot(6000, this, [this, link = keyRequest, op = layoutOp] {
      if (keyRequest == link && op == layoutOp && isFusion && !stopLayout) {
        layoutOp = 0;
        stopLayout = true;
        reportHdFallback("timeout");
      }
    });
    if (expected.isEmpty())
      settings.setValue(hdProfile() + "key", identity);
  } else {
    scheduling = false;
    reportHdFallback("send");
  }
  return false;
}
void Viewer::autoLayout() {
  if (!isFusion || stopLayout || plannedDisplay.isEmpty() ||
      plannedDisplay == "standard") {
    scheduling = false;
    return;
  }
  if (layoutChanging() || layoutPending() || layoutOp || !layoutDue.hasExpired() || pending.writing || activationOp ||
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
  if (!layoutOp)
    hdMoveResult(id, false);
  layoutDue = QDeadlineTimer(220);
}
