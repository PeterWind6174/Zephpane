#include "quick-tray.h"
#include <QCoreApplication>
#include <QDir>
#include <QDebug>
#include <QSettings>
#include <QTimer>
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
                      bool sharing) {
  commands = std::move(labels);
  canStop = busy;
  canPause = sharing;
  const auto message = ("Zephpane  ·  " + status).left(126).toStdWString();
  wcscpy_s(icon.szTip, message.c_str());
  if (installed && !Shell_NotifyIconW(NIM_MODIFY, &icon))
    install();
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
      !menuOpen && commands.size() == 4) {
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
  auto menu = CreatePopupMenu();
  if (!menu)
    return;
  auto item = [&](Command which) {
    AppendMenuW(menu, MF_STRING, which, commands[which - 1].toStdWString().c_str());
  };
  item(Show);
  if (canPause)
    item(Pause);
  if (canStop)
    item(Stop);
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
  if (selected >= Show && selected <= Exit)
    act(Command(selected));
}
