#include "DesktopShell.h"
#include "Viewer.h"
#include "build-id.h"
#include "policy.h"
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#include <QClipboard>
#include <QGuiApplication>
#include <QTimer>

namespace {
enum {
  Home = 0,
  Library = 1,
  Automation = 2,
  Settings = 3,
  Palette = 10,
  ToggleMode = 20,
  Preview,
  End,
  Pause,
  Exit,
  Background,
  BringBack,
  Restore,
  Transfer = 4
};
constexpr OSType hotkeySignature = 0x5a504e45;

bool systemShortcutAvailable(UInt32 code, UInt32 mods) {
  // A nonexclusive registration can succeed even for a system shortcut.
  CFArrayRef keys = nullptr;
  if (CopySymbolicHotKeys(&keys) != noErr || !keys)
    return false;
  NSArray *entries = CFBridgingRelease(keys);
  for (NSDictionary *entry in entries) {
    if ([entry[(__bridge NSString *)kHISymbolicHotKeyEnabled] boolValue] &&
        [entry[(__bridge NSString *)kHISymbolicHotKeyCode] unsignedIntValue] == code &&
        [entry[(__bridge NSString *)kHISymbolicHotKeyModifiers] unsignedIntValue] == mods)
      return false;
  }
  return true;
}
} // namespace

@interface ZephMenu : NSObject <NSMenuDelegate>
@property(nonatomic, assign) DesktopShell *shell;
@end
@implementation ZephMenu
- (void)runItem:(NSMenuItem *)sender {
  auto shell = self.shell;
  if (!shell)
    return;
  auto command = int(sender.tag);
  QTimer::singleShot(0, shell, [shell, command] { shell->invoke(command); });
}
- (void)menuNeedsUpdate:(NSMenu *)menu {
  if (!self.shell)
    return;
  Viewer &v = self.shell->viewer();
  auto lang = v.preferences()["language"].toString();
  auto tr = [&](NSString *zh, NSString *tw, NSString *en) {
    return lang == "en" ? en : (lang == "zh-Hant" ? tw : zh);
  };
  [menu removeAllItems];
  auto item = [&](NSString *name, int command, bool enabled = true) {
    NSMenuItem *i = [menu addItemWithTitle:name
                                    action:@selector(runItem:)
                             keyEquivalent:@""];
    i.target = self;
    i.tag = command;
    i.enabled = enabled;
  };
  item(v.connected() ? [NSString stringWithFormat:@"Zephpane  ·  %@",
                                                  v.deviceName().toNSString()]
                     : tr(@"Zephpane  ·  未连接", @"Zephpane  ·  未連線",
                          @"Zephpane  ·  Disconnected"),
       Home);
  item(tr(@"命令面板", @"命令面板", @"Command palette"), Palette);
  if (v.connected()) {
    [menu addItem:[NSMenuItem separatorItem]];
    if (v.inBackground()) {
      item(v.transfersOnly()
               ? tr(@"重新显示桌面", @"重新顯示桌面", @"Show desktop")
               : tr(@"返回画面并接管", @"返回畫面並接管",
                    @"Show windows and take over"),
           BringBack);
    } else {
      if (v.fusion())
        item(tr(@"打开应用启动器", @"開啟應用程式啟動器", @"Open app launcher"),
             Library);
      if ((v.grants() & 3) == 3)
        item(v.fusion() ? tr(@"返回整屏", @"返回整個桌面", @"Switch to desktop")
                        : tr(@"进入融合", @"進入融合", @"Switch to Fusion"),
             ToggleMode);
      if (v.fusion() && (v.grants() & zeph::Desktop))
        item(v.preview()
                 ? tr(@"收起临时桌面", @"收起暫時桌面", @"Hide desktop preview")
                 : tr(@"临时查看桌面", @"暫時檢視桌面", @"Preview desktop"),
             Preview);
      if (!v.layoutDisplay().isEmpty())
        item(tr(@"放回所有窗口", @"放回所有視窗", @"Restore window layout"),
             Restore);
    }
    item(tr(@"文件", @"檔案", @"Files"), Transfer);
    if (v.grants() & zeph::Inspect) {
      item(@"AI Agent", Automation);
      item(v.agentsPaused()
               ? tr(@"恢复 Agent", @"恢復 Agent", @"Resume agents")
               : tr(@"暂停所有 Agent", @"暫停所有 Agent", @"Pause all agents"),
           Pause);
    }
    if ((v.grants() & zeph::Background) && !v.inBackground())
      item(tr(@"仅保留后台 Agent", @"僅保留背景 Agent",
              @"Keep only background agents"),
           Background);
  }
  if (v.busy())
    item(tr(@"断开连接", @"中斷連線", @"Disconnect"), End);
  [menu addItem:[NSMenuItem separatorItem]];
  item(tr(@"设置…", @"設定…", @"Settings…"), Settings);
  item(tr(@"退出 Zephpane", @"結束 Zephpane", @"Quit Zephpane"), Exit);
}
@end

struct DesktopShell::Native {
  NSStatusItem *status = nil;
  ZephMenu *delegate = nil;
  NSVisualEffectView *effect = nil;
  id accessibility = nil, reopen = nil;
  EventHotKeyRef key{};
  EventHandlerRef handler{};
  QString shortcut;
  UInt32 registration{};
  quint64 menuSession{};
  bool ready = false;
  static OSStatus hotkey(EventHandlerCallRef, EventRef event, void *context) {
    auto *shell = static_cast<DesktopShell *>(context);
    EventHotKeyID fired{};
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID,
                          nullptr, sizeof(fired), nullptr, &fired) != noErr ||
        fired.signature != hotkeySignature || !shell->native->key ||
        fired.id != shell->native->registration)
      return eventNotHandledErr;
    QTimer::singleShot(0, shell, [shell, fired] {
      // Do not retarget a queued keystroke after disconnect or a settings change.
      const auto &state = *shell->native;
      if (!state.key || state.registration != fired.id)
        return;
      if (state.menuSession)
        shell->model.localStartMenu().showByShortcut(state.menuSession);
      else
        shell->show(Palette);
    });
    return noErr;
  }
  void clearHotkey() {
    if (key)
      UnregisterEventHotKey(key);
    if (handler)
      RemoveEventHandler(handler);
    key = nullptr;
    handler = nullptr;
  }
  ~Native() {
    clearHotkey();
    delegate.shell = nullptr;
    if (status)
      [NSStatusBar.systemStatusBar removeStatusItem:status];
    if (accessibility)
      [NSWorkspace.sharedWorkspace.notificationCenter
          removeObserver:accessibility];
    if (reopen)
      [NSNotificationCenter.defaultCenter removeObserver:reopen];
    [effect removeFromSuperview];
  }
};

DesktopShell::DesktopShell(Viewer &model)
    : native(std::make_unique<Native>()), model(model) {}
DesktopShell::~DesktopShell() = default;
bool DesktopShell::available() const { return native->status != nil; }
bool DesktopShell::reduceMotion() const {
  return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
}
bool DesktopShell::reduceTransparency() const {
  return NSWorkspace.sharedWorkspace
      .accessibilityDisplayShouldReduceTransparency;
}
bool DesktopShell::contrast() const {
  return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldIncreaseContrast;
}
bool DesktopShell::hotkeyReady() const { return native->ready; }
QString DesktopShell::build() const { return QString::fromLatin1(zeph::buildId()); }
void DesktopShell::attach(QWindow *window) {
  model.attachDrops(window);
  if (!window || QGuiApplication::platformName() != "cocoa")
    return;
  main = window;
  NSView *view = (__bridge NSView *)reinterpret_cast<void *>(window->winId());
  NSWindow *w = view.window;
  if (w) {
    // Keep the title for accessibility and the Window menu. The sidebar
    // already provides a visible name below the window controls.
    w.titleVisibility = NSWindowTitleHidden;
    w.titlebarAppearsTransparent = YES;
    w.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
    native->effect = [[NSVisualEffectView alloc] initWithFrame:view.bounds];
    native->effect.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    native->effect.material = NSVisualEffectMaterialSidebar;
    native->effect.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    // Keep Qt's view in front. Native effects never cover or modify video.
    if (view.superview)
      [view.superview addSubview:native->effect
                      positioned:NSWindowBelow
                      relativeTo:view];
  }
  native->delegate = [ZephMenu new];
  native->delegate.shell = this;
  native->status = [NSStatusBar.systemStatusBar
      statusItemWithLength:NSSquareStatusItemLength];
  auto menu = [NSMenu new];
  menu.autoenablesItems = NO;
  menu.delegate = native->delegate;
  native->status.menu = menu;
  native->status.button.toolTip = @"Zephpane";
  native->accessibility = [NSWorkspace.sharedWorkspace.notificationCenter
      addObserverForName:
          NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
                  object:nil
                   queue:NSOperationQueue.mainQueue
              usingBlock:^(NSNotification *) {
                this->configure();
                emit this->changed();
              }];
  native->reopen = [NSNotificationCenter.defaultCenter
      addObserverForName:NSApplicationDidBecomeActiveNotification
                  object:NSApp
                   queue:NSOperationQueue.mainQueue
              usingBlock:^(NSNotification *) {
                if (this->main && !this->main->isVisible())
                  this->main->show();
              }];
  connect(&model, &Viewer::changed, this, &DesktopShell::configure);
  connect(&model.localStartMenu(), &StartMenuBridge::shortcutChanged,
          this, &DesktopShell::configure);
  connect(&model, &Viewer::showWorkspace, this, &DesktopShell::show);
  configure();
  emit changed();
}
void DesktopShell::configure() {
  if (!native->status)
    return;
  auto prefs = model.preferences();
  QGuiApplication::setQuitOnLastWindowClosed(!prefs["keepMenu"].toBool());
  native->effect.hidden = reduceTransparency() || prefs["opaque"].toBool();
  NSString *symbol =
      model.inBackground() ? @"person.crop.circle.badge.clock"
      : model.connected()
          ? (model.paused() ? @"pause.circle"
                            : @"rectangle.connected.to.line.below")
          : @"macwindow.on.rectangle";
  NSButton *btn = native->status.button;
  if (![btn.identifier isEqual:symbol]) {
    btn.identifier = symbol;
    NSImage *icon = [NSImage imageWithSystemSymbolName:symbol
                              accessibilityDescription:@"Zephpane"];
    if (!icon)
      icon = [NSImage imageWithSystemSymbolName:@"rectangle.on.rectangle"
                       accessibilityDescription:@"Zephpane"];
    [icon setTemplate:YES];
    btn.image = icon;
  }
  auto key = prefs["hotkey"].toString();
  const bool start = prefs["hotkeyTarget"] == "start";
  const auto session = start ? model.localStartMenu().shortcutSession() : 0;
  if (start && !session)
    key = "off";
  if (key == native->shortcut && session == native->menuSession)
    return;
  native->clearHotkey();
  native->shortcut = key;
  native->menuSession = session;
  native->ready = key == "off";
  if (!native->ready) {
    UInt32 code = key == "ctrlOptSpace" ? UInt32(kVK_Space) : UInt32(kVK_ANSI_K);
    UInt32 mods = key == "cmdShiftK" ? cmdKey | shiftKey : controlKey | optionKey;
    EventTypeSpec type{kEventClassKeyboard, kEventHotKeyPressed};
    if (systemShortcutAvailable(code, mods) &&
        InstallApplicationEventHandler(Native::hotkey, 1, &type, this,
                                       &native->handler) == noErr) {
      native->ready = RegisterEventHotKey(code, mods,
                          {hotkeySignature, ++native->registration},
                          GetApplicationEventTarget(), 0, &native->key) == noErr;
      if (!native->ready)
        native->clearHotkey();
    }
  }
  emit changed();
}
void DesktopShell::reveal() {
  if (!main)
    return;
  if (main->visibility() == QWindow::Minimized)
    main->showNormal();
  main->show();
  main->raise();
  main->requestActivate();
  if (@available(macOS 14.0, *))
    [NSApp activate];
}
void DesktopShell::show(int page) {
  reveal();
  emit navigate(page);
}
void DesktopShell::copyText(const QString &value) {
  if (!value.isEmpty())
    QGuiApplication::clipboard()->setText(value);
}
void DesktopShell::exitApp() {
  model.disconnectHost();
  QCoreApplication::exit(0);
}
void DesktopShell::invoke(int command) {
  switch (command) {
  case ToggleMode:
    model.switchMode();
    break;
  case Preview:
    if (model.preview())
      model.hidePreview();
    else
      model.showDesktop({}, true, false);
    break;
  case Pause:
    model.pauseAgents(!model.agentsPaused());
    break;
  case End:
    model.endSession();
    show(Home);
    break;
  case Background:
    model.setBackground(true);
    break;
  case BringBack:
    model.pauseAgents(true);
    model.setBackground(false);
    show(Home);
    break;
  case Restore:
    model.restoreLayout();
    break;
  case Exit:
    exitApp();
    break;
  default:
    show(command);
    break;
  }
}
