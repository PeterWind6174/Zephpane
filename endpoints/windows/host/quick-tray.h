#pragma once
#include <QAbstractNativeEventFilter>
#include <QPointer>
#include <QWindow>
#include <functional>
#include <windows.h>
#include <shellapi.h>

// Keep a user-visible stop control even when the main window is hidden.
// No background service is required. The icon belongs to this window only.
class HostTray final : public QObject, public QAbstractNativeEventFilter {
public:
  enum Command { Show = 1, Pause, Stop, Exit, Enable, Add, Check };
  using Callback = std::function<void(Command)>;
  HostTray(QWindow *window, Callback action);
  ~HostTray() override;
  HostTray(const HostTray &) = delete;
  HostTray &operator=(const HostTray &) = delete;
  bool available() const { return installed; }
  void update(QString status, QStringList labels, bool busy, bool sharing, bool add, bool paused);
  void reveal();
  bool nativeEventFilter(const QByteArray &, void *, qintptr *) override;
  static bool atLogin();
  static bool setAtLogin(bool enabled);

private:
  QPointer<QWindow> owner;
  QPointer<QWindow> panel;
  bool availableAction(Command command) const;
  bool showPanel(POINT point);
  Callback act;
  NOTIFYICONDATAW icon{};
  UINT explorer{};
  bool installed{}, modern{}, canStop{}, canPause{}, canAdd{}, paused{};
  QStringList commands;
  void install();
  void popup(POINT point);
  bool menuOpen{};
};
