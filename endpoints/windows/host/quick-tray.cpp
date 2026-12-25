#include "quick-tray.h"
#include <QCoreApplication>
#include <QCursor>
#include <QDir>
#include <QDebug>
#include <QGuiApplication>
#include <QScreen>
#include <QSettings>
#include <QTimer>
#include <QVariant>
#include <algorithm>

namespace {
constexpr UINT callback = WM_APP + 719;
constexpr auto workspaceProperty = L"Zephpane.Host.Workspace";
UINT revealMessage() {
  static const UINT msg = RegisterWindowMessageW(L"Zephpane.Host.ShowWorkspace");
  return msg;
}
QString loginCommand() {
  const auto app = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
  return QStringLiteral("\"%1\" --login").arg(app);
}
const QString startup = QStringLiteral(
    "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run");
} // namespace

// A second local launch shows the existing workspace. Only the reveal
// command crosses processes. No session or consent data travels with it.
bool revealQuickWorkspace() {
  const auto message = revealMessage();
  if (!message)
    return false;
  HWND current = nullptr;
  while ((current = FindWindowExW(nullptr, current, nullptr, nullptr))) {
    if (GetPropW(current, workspaceProperty))
      return PostMessageW(current, message, 0, 0);
  }
  return false;
}

bool HostTray::atLogin() {
  QSettings settings(startup, QSettings::NativeFormat);
  return settings.value("Zephpane").toString() == loginCommand();
}
bool HostTray::setAtLogin(bool enabled) {
  // Explicit user setting. Never replace or remove another installation.
  QSettings settings(startup, QSettings::NativeFormat);
  if (settings.contains("Zephpane") &&
      settings.value("Zephpane").toString() != loginCommand())
    return false;
  if (enabled)
    settings.setValue("Zephpane", loginCommand());
  else
    settings.remove("Zephpane");
  settings.sync();
  return settings.status() == QSettings::NoError && atLogin() == enabled;
}
HostTray::HostTray(QWindow *window, Callback action)
    : owner(window), act(std::move(action)) {
  panel = window->findChild<QWindow *>("hostTrayMenu");
  if (panel) {
    connect(panel, &QWindow::visibleChanged, this, [this](bool visible) {
      if (visible || !panel || !installed)
        return;
      const int code = panel->property("selectedCommand").toInt();
      panel->setProperty("selectedCommand", 0);
      if (code >= Show && code <= Check && availableAction(Command(code))) {
        if (qEnvironmentVariableIsSet("ZP_QA_TRAY"))
          qInfo() << "tray-command" << code;
        act(Command(code));
      } else {
        Shell_NotifyIconW(NIM_SETFOCUS, &icon);
      }
    });
  }
  icon.cbSize = sizeof(icon);
  icon.hWnd = reinterpret_cast<HWND>(window->winId());
  icon.uID = 1;
  // Non-native windows (e.g. the offscreen Qt platform) have no shell.
  if (!IsWindow(icon.hWnd))
    return;
  SetPropW(icon.hWnd, workspaceProperty, reinterpret_cast<HANDLE>(1));
  icon.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
  icon.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
  icon.uCallbackMessage = callback;
  wcscpy_s(icon.szTip, L"Zephpane");
  explorer = RegisterWindowMessageW(L"TaskbarCreated");
  QCoreApplication::instance()->installNativeEventFilter(this);
  install();
}
void HostTray::install() {
  installed = Shell_NotifyIconW(NIM_ADD, &icon);
  icon.uVersion = NOTIFYICON_VERSION_4;
  modern = installed && Shell_NotifyIconW(NIM_SETVERSION, &icon);
  if (!installed && owner && !owner->isVisible())
    reveal();
}
HostTray::~HostTray() {
  if (owner && IsWindow(icon.hWnd))
    RemovePropW(icon.hWnd, workspaceProperty);
  QCoreApplication::instance()->removeNativeEventFilter(this);
  if (installed)
    Shell_NotifyIconW(NIM_DELETE, &icon);
}
void HostTray::update(QString status, QStringList labels, bool busy,
                      bool sharing, bool add, bool pausedNow) {
  if (panel && panel->isVisible() &&
      (commands != labels || canStop != busy || canPause != sharing ||
       canAdd != add || paused != pausedNow))
    panel->hide();
  paused = pausedNow;
  canAdd = add;
  commands = std::move(labels);
  canStop = busy;
  canPause = sharing;
  const auto message = ("Zephpane  ·  " + status).left(126).toStdWString();
  wcscpy_s(icon.szTip, message.c_str());
  if (installed && !Shell_NotifyIconW(NIM_MODIFY, &icon))
    install();
}
bool HostTray::availableAction(Command command) const {
  switch (command) {
  case Show: case Check: case Exit: return true;
  case Pause: return canPause;
  case Stop: return canStop;
  case Enable: return !canStop;
  case Add: return canAdd;
  }
  return false;
}
bool HostTray::showPanel(POINT point) {
  if (!panel || commands.size() != Check)
    return false;
  if (panel->isVisible()) {
    panel->hide();
    return true;
  }
  // Explorer sends native monitor coordinates. Keep each monitor's global
  // origin and only scale the distance from it (including negative origins).
  QPoint pos = QCursor::pos();
  QScreen *screen = QGuiApplication::screenAt(pos);
  MONITORINFOEXW monitor{};
  monitor.cbSize = sizeof(monitor);
  if (GetMonitorInfoW(MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST), &monitor)) {
    for (auto *candidate : QGuiApplication::screens()) {
      if (candidate->name() != QString::fromWCharArray(monitor.szDevice))
        continue;
      screen = candidate;
      pos = screen->geometry().topLeft() +
            QPoint(point.x - monitor.rcMonitor.left, point.y - monitor.rcMonitor.top) /
                screen->devicePixelRatio();
      break;
    }
  }
  if (!screen)
    return false;
  QVariantList items;
  bool divider = false;
  auto item = [&](Command code, const char *glyph) {
    if (!availableAction(code))
      return;
    items.append(QVariantMap{{"code", int(code)}, {"label", commands[code - 1]},
                             {"glyph", QString::fromLatin1(glyph)}, {"divider", divider},
                             {"danger", code == Exit || code == Stop}});
    divider = false;
  };
  item(Show, "panel");
  item(Pause, paused ? "play" : "pause");
  item(canStop ? Stop : Enable, canStop ? "off" : "shield");
  divider = true;
  item(Add, "plus");
  item(Check, "pulse");
  divider = true;
  item(Exit, "exit");
  panel->setScreen(screen);
  panel->setProperty("selectedCommand", 0);
  if (!panel->setProperty("commands", items))
    return false;
  const auto area = screen->availableGeometry().adjusted(3, 3, -3, -3);
  const auto size = panel->size();
  if (size.width() > area.width() || size.height() > area.height() ||
      size.height() < items.size() * 30)
    return false;
  const int x = std::clamp(pos.x() - size.width() / 2, area.left(),
                           area.right() + 1 - size.width());
  const int top = pos.y() - size.height() - 3;
  const int y = std::clamp(top < area.top() ? pos.y() + 3 : top,
                           area.top(), area.bottom() + 1 - size.height());
  panel->setPosition(x, y);
  panel->show();
  panel->requestActivate();
  return panel->isVisible();
}
void HostTray::reveal() {
  if (!owner)
    return;
  if (owner->visibility() == QWindow::Minimized)
    owner->showNormal();
  else
    owner->show();
  owner->raise();
  owner->requestActivate();
}
bool HostTray::nativeEventFilter(const QByteArray &, void *message,
                                 qintptr *result) {
  const auto *msg = static_cast<const MSG *>(message);
  if (!msg || msg->hwnd != icon.hWnd || !owner)
    return false;
  // Posted messages can reach the dispatcher without a window-procedure
  // result slot. Consume them even then (notably a second launch's reveal).
  if (revealMessage() && msg->message == revealMessage()) {
    if (result)
      *result = 0;
    reveal();
    return true;
  }
  if (explorer && msg->message == explorer) {
    install();
    return false;
  }
  if (msg->message != callback ||
      (modern ? HIWORD(msg->lParam) : msg->wParam) != icon.uID)
    return false;
  if (result)
    *result = 0;
  const auto event = modern ? LOWORD(msg->lParam) : UINT(msg->lParam);
  if (event != WM_MOUSEMOVE && qEnvironmentVariableIsSet("ZP_QA_TRAY"))
    qInfo() << "tray-event" << event << "v4" << modern;
  if (event == NIN_SELECT || event == NIN_KEYSELECT ||
      (!modern && event == WM_LBUTTONUP)) {
    reveal();
    return true;
  }
  if ((event == WM_CONTEXTMENU || (!modern && event == WM_RBUTTONUP)) &&
      !menuOpen && commands.size() == Check) {
    POINT point{};
    if (modern)
      point = {SHORT(LOWORD(msg->wParam)), SHORT(HIWORD(msg->wParam))};
    if (!modern || (point.x == -1 && point.y == -1))
      GetCursorPos(&point);
    menuOpen = true;
    // Take foreground permission during the shell callback, even if the
    // workspace is hidden. Return to Explorer before the nested menu loop.
    SetForegroundWindow(icon.hWnd);
    QTimer::singleShot(0, this, [this, point] {
      popup(point);
      menuOpen = false;
    });
  }
  return true;
}
void HostTray::popup(POINT point) {
  if (!owner || !installed)
    return;
  if (showPanel(point))
    return;
  // Keep a native stop/quit path if the custom window cannot fit or open.
  auto menu = CreatePopupMenu();
  if (!menu)
    return;
  auto item = [&](Command which) {
    AppendMenuW(menu, MF_STRING, which, commands[which - 1].toStdWString().c_str());
  };
  item(Show);
  if (canPause)
    item(Pause);
  item(canStop ? Stop : Enable);
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  if (canAdd)
    item(Add);
  item(Check);
  SetMenuDefaultItem(menu, Show, FALSE);
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  item(Exit);
  SetForegroundWindow(icon.hWnd);
  auto selected = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY |
                                            TPM_RIGHTBUTTON | TPM_WORKAREA,
                                   point.x, point.y, icon.hWnd, nullptr);
  PostMessageW(icon.hWnd, WM_NULL, 0, 0);
  DestroyMenu(menu);
  if (qEnvironmentVariableIsSet("ZP_QA_TRAY"))
    qInfo() << "tray-command" << selected;
  if (!selected)
    Shell_NotifyIconW(NIM_SETFOCUS, &icon);
  if (selected >= Show && selected <= Check)
    act(Command(selected));
}
