#include "DesktopShell.h"
#include "PictureMenu.h"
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
  WindowsStart,
  CancelOpening,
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
- (void)pickPicture:(NSMenuItem *)sender {
  auto shell = self.shell;
  if (!shell || ![sender.representedObject isKindOfClass:NSString.class])
    return;
  auto key = QString::fromNSString(sender.representedObject);
  QTimer::singleShot(0, shell, [shell, key] { shell->viewer().selectPicturePreset(key); });
}
- (void)openDevice:(NSMenuItem *)sender {
  auto shell = self.shell;
  if (!shell || ![sender.representedObject isKindOfClass:NSString.class])
    return;
  const auto key = QString::fromNSString(sender.representedObject);
  const bool watch = sender.tag >= 2;
  const bool desktop = sender.tag % 2;
  QTimer::singleShot(0, shell, [shell, key, watch, desktop] {
    shell->show(Home);
    shell->viewer().openMenuDevice(key, watch, desktop);
  });
}
- (void)prepareFinder:(NSMenuItem *)sender {
  if (!self.shell || ![sender.representedObject isKindOfClass:NSString.class])
    return;
  auto data = qobject_cast<DataControls *>(self.shell->viewer().sharing());
  const auto token = QString::fromNSString(sender.representedObject);
  const bool cancel = sender.tag == 1;
  QTimer::singleShot(0, data, [data, token, cancel] {
    if (cancel)
      data->cancelFinder(token);
    else
      data->prepareFinder(token);
  });
}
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
  const bool online = v.selfHosted() && v.account().value("state") == "online";
  NSString *status = v.connected() ? v.deviceName().toNSString()
                     : v.opening() ? tr(@"正在连接", @"正在連線", @"Connecting")
                     : online ? tr(@"账号在线", @"帳號上線", @"Signed in")
                     : tr(@"未连接", @"未連線", @"Disconnected");
  item([NSString stringWithFormat:@"Zephpane  ·  %@", status], Home);
  auto shortcutLabel = [&](NSString *name, QString target) -> NSString * {
    const auto prefs = v.preferences();
    if (!self.shell->hotkeyReady() || prefs["hotkeyTarget"] != target)
      return name;
    const auto key = prefs["hotkey"].toString();
    NSString *binding = key == "optSpace" ? @"⌥ Space"
                         : key == "ctrlOptSpace" ? @"⌃⌥ Space"
                         : key == "ctrlOptK" ? @"⌃⌥ K"
                         : key == "cmdShiftK" ? @"⇧⌘ K" : nil;
    return binding ? [NSString stringWithFormat:@"%@    %@", name, binding] : name;
  };
  if (v.connected() && !v.connectionSummary().isEmpty())
    item(v.connectionSummary().toNSString(), Home, false);
  item(shortcutLabel(tr(@"命令面板", @"命令面板", @"Command palette"), "palette"), Palette);
  if (v.connected()) {
    [menu addItem:[NSMenuItem separatorItem]];
    if (v.inBackground()) {
      item(v.transfersOnly()
               ? tr(@"重新显示桌面", @"重新顯示桌面", @"Show desktop")
               : tr(@"返回画面并接管", @"返回畫面並接管",
                    @"Show windows and take over"),
           BringBack);
    } else {
      if (v.localStartMenu().activeSession())
        item(shortcutLabel(tr(@"Windows 开始菜单", @"Windows 開始功能表", @"Windows Start"), "start"), WindowsStart);
      else if (v.fusion())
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
      if (v.canAdjustPicture())
        zeph::addPictureMenu(menu, lang.toNSString(),
                             v.preferences().value("quality").toString().toNSString(),
                             self, @selector(pickPicture:));
      if (!v.layoutDisplay().isEmpty())
        item(tr(@"放回所有窗口", @"放回所有視窗", @"Restore window layout"),
             Restore);
    }
    item(tr(@"文件", @"檔案", @"Files"), Transfer);
    const auto clip = qobject_cast<DataControls *>(v.sharing())->clip();
    const auto offer = clip.value("finderOffer").toString();
    const auto job = clip.value("finderJob").toString();
    if (!offer.isEmpty() || !job.isEmpty()) {
      auto title = !job.isEmpty() ? tr(@"取消复制到访达", @"取消複製到 Finder", @"Cancel Finder copy")
          : [NSString stringWithFormat:tr(@"准备在访达粘贴 · %d 项", @"準備在 Finder 貼上 · %d 個項目",
                                          @"Prepare for Finder · %d"), clip.value("files").toInt()];
      auto entry = [menu addItemWithTitle:title action:@selector(prepareFinder:) keyEquivalent:@""];
      entry.target = self;
      entry.tag = job.isEmpty() ? 0 : 1;
      entry.representedObject = (job.isEmpty() ? offer : job).toNSString();
    } else if (clip.value("pastedFiles").toBool()) {
      // The transient hint may have faded before the user reached Finder.
      item(tr(@"访达可粘贴 · ⌘V", @"Finder 可貼上 · ⌘V", @"Ready in Finder · ⌘V"), Transfer, false);
    }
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
  const auto cards = v.menuDevices();
  if (!cards.isEmpty()) {
    [menu addItem:[NSMenuItem separatorItem]];
    item(tr(@"我的设备", @"我的裝置", @"My devices"), Home, false);
    for (const auto &card : cards) {
      auto parent = [menu addItemWithTitle:card.name.toNSString() action:nullptr keyEquivalent:@""];
      auto actions = [[NSMenu alloc] initWithTitle:parent.title];
      actions.autoenablesItems = NO;
      auto add = [&](NSString *title, bool watch, bool desktop) {
        auto entry = [actions addItemWithTitle:title action:@selector(openDevice:) keyEquivalent:@""];
        entry.target = self;
        entry.tag = (watch ? 2 : 0) + int(desktop);
        entry.representedObject = card.id.toNSString();
      };
      if (card.control) {
        auto control = [&](bool desktop) {
          add(desktop ? tr(@"整屏", @"整個桌面", @"Desktop")
                      : tr(@"标准融合", @"標準融合", @"Fusion"), false, desktop);
        };
        control(card.desktop);
        if (card.bothViews)
          control(!card.desktop);
      }
      if (card.control)
        [actions addItem:[NSMenuItem separatorItem]];
      auto watch = [&](bool desktop) {
        add(desktop ? tr(@"仅观看整屏", @"僅觀看整個桌面", @"View desktop only")
                    : tr(@"仅观看融合窗口", @"僅觀看融合視窗", @"View Fusion windows only"),
            true, desktop);
      };
      watch(card.desktop);
      if (card.bothViews)
        watch(!card.desktop);
      parent.submenu = actions;
    }
  }
  if (v.connected())
    item(tr(@"断开连接", @"中斷連線", @"Disconnect"), End);
  else if (v.opening())
    item(tr(@"取消连接", @"取消連線", @"Cancel connection"), CancelOpening);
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
  bool ready = true;
  bool anotherViewer{};
  QElapsedTimer lastMenuPress;
  int filePhase{}, pendingFiles{}, copyPercent{-1};
  bool showingLaunch{};
  QTimer clearFileHint;
  static OSStatus hotkey(EventHandlerCallRef, EventRef event, void *context) {
    auto *shell = static_cast<DesktopShell *>(context);
    EventHotKeyID fired{};
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID,
                          nullptr, sizeof(fired), nullptr, &fired) != noErr ||
        fired.signature != hotkeySignature || !shell->native->key ||
        fired.id != shell->native->registration)
      return eventNotHandledErr;
    auto &last = shell->native->lastMenuPress;
    if (shell->native->menuSession) {
      if (last.isValid() && last.elapsed() < 250)
        return noErr;
      last.start();
    }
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
    lastMenuPress.invalidate();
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
bool DesktopShell::anotherViewer() const { return native->anotherViewer; }
void DesktopShell::checkOtherViewer() {
  // A development build and the installed app may both be open. Look only
  // for our own bundle and leave the other session entirely alone.
  NSString *bundle = NSBundle.mainBundle.bundleIdentifier;
  if (![bundle isEqualToString:@"org.zephpane.viewer"])
    return;
  bool found = false;
  for (NSRunningApplication *app in
       [NSRunningApplication runningApplicationsWithBundleIdentifier:bundle]) {
    if (app.processIdentifier != NSProcessInfo.processInfo.processIdentifier && !app.terminated) {
      found = true;
      break;
    }
  }
  if (found != native->anotherViewer) {
    native->anotherViewer = found;
    emit changed();
  }
}
QString DesktopShell::build() const { return QString::fromLatin1(zeph::buildId()); }
void DesktopShell::attach(QWindow *window) {
  model.attachDrops(window);
  if (!window || QGuiApplication::platformName() != "cocoa")
    return;
  main = window;
  checkOtherViewer();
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
  auto updateTooltip = [this] {
    const auto line = model.connectionSummary();
    native->status.button.toolTip = line.isEmpty() ? @"Zephpane" : line.toNSString();
  };
  connect(&model, &Viewer::connectionSummaryChanged, this, updateTooltip);
  updateTooltip();
  // Finder can be frontmost with the viewer tucked away. Show a short,
  // filename-free menu bar hint without activating any window.
  auto clearHint = [this] {
    native->showingLaunch = false;
    native->status.button.title = @"";
    native->status.length = NSSquareStatusItemLength;
  };
  native->clearFileHint.setSingleShot(true);
  connect(&native->clearFileHint, &QTimer::timeout, this, clearHint);
  auto showHint = [this](NSString *hint, bool ongoing) {
    native->showingLaunch = false;
    native->clearFileHint.stop();
    native->status.length = NSVariableStatusItemLength;
    native->status.button.imagePosition = NSImageLeft;
    native->status.button.title = hint;
    if (!ongoing)
      native->clearFileHint.start(3500);
  };
  auto *documents = qobject_cast<DocumentCenter *>(model.documents());
  connect(&model, &Viewer::launchActivity, this,
          [this, documents, clearHint, showHint](bool opening, bool missingWindow) {
    if (!opening && !missingWindow) {
      if (native->showingLaunch)
        clearHint();
      return;
    }
    if (native->filePhase == 1 || native->filePhase == 4 || documents->pastingFiles())
      return;
    const auto lang = model.preferences().value("language").toString();
    const bool en = lang == "en", tw = lang == "zh-Hant";
    NSString *message = opening
        ? (en ? @" Opening app…" : tw ? @" 正在開啟應用程式…" : @" 正在打开应用…")
        : (en ? @" No new window" : tw ? @" 尚未看到新視窗" : @" 暂未看到新窗口");
    showHint(message, opening);
    native->showingLaunch = true;
  });
  connect(documents, &DocumentCenter::directResult, this,
          [this, showHint](const QString &phase) {
    if (!phase.startsWith("paste"))
      return;
    const auto lang = model.preferences().value("language").toString();
    const bool en = lang == "en", tw = lang == "zh-Hant";
    if (phase == "pasteSending")
      showHint(en ? @" Sending files…" : tw ? @" 傳送檔案中…" : @" 正在发送文件…", true);
    else if (phase == "pasteDelivered")
      showHint(en ? @" Sent to Windows" : tw ? @" 已傳至 Windows" : @" 已发到 Windows", false);
    else if (phase == "pasteRejected")
      showHint(en ? @" Check selection" : tw ? @" 請檢查檔案" : @" 请检查所选文件", false);
    else if (phase == "pasteInterrupted")
      showHint(en ? @" Check paste" : tw ? @" 請確認貼上結果" : @" 请确认粘贴结果", false);
  });
  auto *sharing = qobject_cast<DataControls *>(model.sharing());
  connect(sharing, &DataControls::clipboardChanged, this,
          [this, sharing, documents, clearHint, showHint] {
    if (documents->pastingFiles())
      return;
    const auto view = sharing->clip();
    const int phase = view.value("copyPaused").toBool() ? 4 :
                      view.value("staging").toBool() ? 1 :
                      view.value("pastedFiles").toBool() ? 2 :
                      view.value("copyFailed").toBool() ? 3 : 0;
    const int pending = view.value("pendingFiles").toInt();
    const int percent = view.value("copyPercent", -1).toInt();
    if (phase == native->filePhase && pending == native->pendingFiles &&
        percent == native->copyPercent)
      return;
    native->copyPercent = percent;
    native->pendingFiles = pending;
    native->filePhase = phase;
    native->clearFileHint.stop();
    if (!phase)
      return clearHint();
    const auto lang = model.preferences().value("language").toString();
    const int count = view.value("fileCount").toInt();
    NSString *hint;
    if (phase == 1) {
      NSString *copy = lang == "en" ? @"Copying" : lang == "zh-Hant" ? @"複製中" : @"复制中";
      hint = count > 1 ? [NSString stringWithFormat:@" %@ %d/%d", copy, count - pending, count]
                       : percent >= 0 ? [NSString stringWithFormat:@" %@ %d%%", copy, percent]
                                      : [NSString stringWithFormat:@" %@…", copy];
    } else if (phase == 2) {
      hint = lang == "en" ? @" Finder · ⌘V" : lang == "zh-Hant" ? @" Finder 可貼上 · ⌘V" : @" 访达可粘贴 · ⌘V";
    } else if (phase == 4) {
      hint = lang == "en" ? @" Copy paused" : lang == "zh-Hant" ? @" 複製已暫停" : @" 复制已暂停";
    } else if (view.value("copyLimit").toBool()) {
      hint = lang == "en" ? @" Use Files" : lang == "zh-Hant" ? @" 請用檔案傳輸" : @" 请用文件传输";
    } else if (view.value("copyBusy").toBool()) {
      hint = lang == "en" ? @" Transfer busy" : lang == "zh-Hant" ? @" 另有傳輸進行中" : @" 正在传其他文件";
    } else {
      hint = lang == "en" ? @" Copy failed" : lang == "zh-Hant" ? @" 複製失敗" : @" 复制失败";
    }
    showHint(hint, phase == 1 || phase == 4);
  });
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
                this->checkOtherViewer();
                // A conflicting shortcut may have been freed in System Settings.
                if (!this->native->ready) {
                  this->native->shortcut.clear();
                  this->configure();
                }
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
    const bool space = key == "optSpace" || key == "ctrlOptSpace";
    const UInt32 code = space ? UInt32(kVK_Space) : UInt32(kVK_ANSI_K);
    const UInt32 mods = key == "optSpace" ? optionKey
                        : key == "cmdShiftK" ? cmdKey | shiftKey
                                            : controlKey | optionKey;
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
  case WindowsStart:
    if (!model.localStartMenu().showFromMenu())
      show(Library);
    break;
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
  case CancelOpening:
    if (!model.connected() && model.opening())
      model.cancelOpening();
    show(Home);
    break;
  case End:
    if (model.connected())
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
