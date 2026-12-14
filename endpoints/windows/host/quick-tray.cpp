#include "quick-tray.h"
#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <algorithm>

namespace {
constexpr UINT callback = WM_APP + 719;
QString loginCommand() {
  const auto app = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
  return QStringLiteral("\"%1\" --login").arg(app);
}
const QString startup = QStringLiteral(
    "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run");
} // namespace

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
  icon.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
  icon.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
  icon.uCallbackMessage = callback;
  wcscpy_s(icon.szTip, L"Zephpane");
  explorer = RegisterWindowMessageW(L"TaskbarCreated");
  QCoreApplication::instance()->installNativeEventFilter(this);
  install();
}
void HostTray::install() {
  installed = Shell_NotifyIconW(NIM_ADD, &icon);
  if (!installed && owner && !owner->isVisible())
    reveal();
}
HostTray::~HostTray() {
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
  auto *msg = static_cast<MSG *>(message);
  if (msg->hwnd != icon.hWnd || !owner)
    return false;
  if (explorer && msg->message == explorer) {
    install();
    return false;
  }
  if (msg->message != callback || msg->wParam != icon.uID)
    return false;
  *result = 0;
  if (msg->lParam == WM_LBUTTONUP) {
    reveal();
    return true;
  }
  if (msg->lParam != WM_RBUTTONUP || commands.size() != 4)
    return true;
  auto menu = CreatePopupMenu();
  if (!menu)
    return true;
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
  POINT point{};
  GetCursorPos(&point);
  SetForegroundWindow(icon.hWnd);
  auto selected = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY |
                                            TPM_RIGHTBUTTON,
                                   point.x, point.y, icon.hWnd, nullptr);
  PostMessageW(icon.hWnd, WM_NULL, 0, 0);
  DestroyMenu(menu);
  if (selected >= Show && selected <= Exit)
    act(Command(selected));
  return true;
}
