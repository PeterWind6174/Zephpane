#include "DesktopShell.h"
#include "PictureMenu.h"
#include "Viewer.h"
#include "build-id.h"
#include "policy.h"
#import <AppKit/AppKit.h>
#include "CommandPopup.h"
#import <Carbon/Carbon.h>
#import <Network/Network.h>
#include <QPointer>
#include <QClipboard>
#include <QCursor>
#include <QGuiApplication>
#include <QScreen>
#include <QTimer>

bool zpHasExtendedDisplay() {
  for (NSScreen *screen in NSScreen.screens)
    if (screen.maximumPotentialExtendedDynamicRangeColorComponentValue > 1.)
      return true;
  return false;
}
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
  ToggleAudio,
  ToggleWindowsMute,
  TogglePrivacy,
  MoreActions,
  CheckConnection,
  SendSas,
  AddDevice,
  TransferQueue,
  PortRules,
  HoldInput,
  ResumeInput,
  RevealDialog,
  Assistance = 6,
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

@interface ZephMenu : NSObject <NSMenuDelegate> {
  QVariantList panelControls;
}
@property(nonatomic, assign) DesktopShell *shell;
@property(nonatomic, strong) NSPopover *panel;
@property(nonatomic, strong) NSMenu *commandMenu;
@property(nonatomic, strong) NSScrollView *scroll;
@property(nonatomic, weak) NSScrollView *panelBody;
@property(nonatomic) CGFloat panelHeightLimit;
@property(nonatomic, weak) NSTextField *summary;
@property(nonatomic, weak) NSTextField *pictureLabel;
@property(nonatomic, weak) NSTextField *finderState;
@property(nonatomic, weak) NSButton *transferButton;
@end
@implementation ZephMenu
- (void)answerPicture:(NSButton *)sender {
  const auto ticket = sender.tag;
  if (self.shell)
    self.shell->viewer().resolvePictureChoice(std::abs(ticket), ticket > 0);
}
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
      if (v.canHoldInput()) {
        if (v.inputHeld())
          item(tr(@"恢复控制", @"恢復控制", @"Resume control"), ResumeInput);
        else
          item(tr(@"暂停操作", @"暫停操作", @"Pause input"), HoldInput);
      }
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
      if (v.sound()->personal()) {
        item(tr(@"在 Mac 播放声音", @"在 Mac 播放音訊", @"Play audio on Mac"), ToggleAudio);
        menu.itemArray.lastObject.state = v.sound()->listening() ? NSControlStateValueOn : NSControlStateValueOff;
        item(tr(@"静音 Windows 本机", @"靜音 Windows 本機", @"Mute Windows speakers"),
             ToggleWindowsMute, v.sound()->listening());
        menu.itemArray.lastObject.state = v.sound()->muteWindows() ? NSControlStateValueOn : NSControlStateValueOff;
      }
      if (v.canAdjustPicture())
        zeph::addPictureMenu(menu, lang.toNSString(),
                             v.preferences().value("quality").toString().toNSString(),
                             self, @selector(pickPicture:));
      if (!v.layoutDisplay().isEmpty())
        item(tr(@"放回所有窗口", @"放回所有視窗", @"Restore window layout"),
             Restore);
    }
    item(tr(@"Windows 隐私屏", @"Windows 隱私螢幕", @"Windows privacy screen"),
         TogglePrivacy, v.privacyAvailable());
    menu.itemArray.lastObject.state = v.privacyOn() ? NSControlStateValueOn : NSControlStateValueOff;
    menu.itemArray.lastObject.toolTip = v.privacyReason().toNSString();
    item(tr(@"文件", @"檔案", @"Files"), Transfer);
    item(tr(@"传输队列", @"傳輸佇列", @"Transfer queue"), TransferQueue);
    if (v.grants() & zeph::Forward)
      item(tr(@"端口转发", @"連接埠轉送", @"Port forwarding"), PortRules);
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

#include "StatusPanel.h"

struct DesktopShell::Native {
  QTimer updatePanel, refreshTray;
  NSStatusItem *status = nil;
  NSPanel *pictureNotice = nil, *pictureDecision = nil;
  ZephMenu *delegate = nil;
  NSVisualEffectView *effect = nil;
  id accessibility = nil, reopen = nil, willSleep = nil, didWake = nil;
  nw_path_monitor_t pathMonitor = nil;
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
  QString transferHint;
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
    if (pathMonitor) nw_path_monitor_cancel(pathMonitor);
    clearHotkey();
    [delegate.panel close];
    [pictureNotice close];
    [pictureDecision close];
    delegate.shell = nullptr;
    if (status)
      [NSStatusBar.systemStatusBar removeStatusItem:status];
    if (accessibility)
      [NSWorkspace.sharedWorkspace.notificationCenter
          removeObserver:accessibility];
    if (reopen)
      [NSNotificationCenter.defaultCenter removeObserver:reopen];
    if (willSleep)
      [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:willSleep];
    if (didWake)
      [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:didWake];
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
  // A Finder drop can happen in another Space, including a full-screen
  // workspace. Keep the non-activating card with the user, not the main UI.
  if (auto *card = window->findChild<QWindow *>("transferProgressWindow")) {
    connect(card, &QWindow::visibleChanged, card, [card](bool visible) {
      if (!visible)
        return;
      NSView *content = (__bridge NSView *)reinterpret_cast<void *>(card->winId());
      NSWindow *receipt = content.window;
      receipt.hidesOnDeactivate = NO;
      receipt.collectionBehavior = NSWindowCollectionBehaviorMoveToActiveSpace |
                                   NSWindowCollectionBehaviorFullScreenAuxiliary |
                                   NSWindowCollectionBehaviorIgnoresCycle;
    });
  }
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
  native->delegate.commandMenu = menu;
  auto button = native->status.button;
  button.target = native->delegate;
  button.action = @selector(togglePanel:);
  [button setAccessibilityLabel:@"Zephpane"];
  [button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];
  // The workspace can be tucked away and a remote document can still own
  // keyboard focus. A non-activating panel also keeps the heartbeat running
  // for the entire time a picture adjustment is on screen.
  auto showPicture = [this](NSPanel *__strong &panel, const QString &details, qint64 ticket, bool soft) {
    [panel close];
    panel = nil;
    if (details.isEmpty() || (!ticket && !model.canAdjustPicture()))
      return;
    const auto lang = model.preferences().value("language").toString();
    const auto label = [NSTextField wrappingLabelWithString:details.toNSString()];
    label.font = [NSFont systemFontOfSize:13];
    label.textColor = NSColor.labelColor;
    const CGFloat body = 332;
    const CGFloat height = ceil([label sizeThatFits:NSMakeSize(body, 600)].height) + 4;
    panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, body + 98, height + 86)
                                      styleMask:NSWindowStyleMaskTitled |
                                                (ticket ? 0 : NSWindowStyleMaskClosable) |
                                                NSWindowStyleMaskNonactivatingPanel
                                        backing:NSBackingStoreBuffered defer:NO];
    panel.title = lang == "en" ? @"Picture settings adjusted" :
                  lang == "zh-Hant" ? @"已調整畫質設定" : @"已调整画质设置";
    const bool en = lang == "en", tw = lang == "zh-Hant";
    if (ticket)
      panel.title = soft ? (en ? @"Use software encoding?" : tw ? @"改用軟體編碼？" : @"改用软件编码？")
                         : (en ? @"Setting unavailable" : tw ? @"目前不支援此功能" : @"当前不支持该功能");
    panel.level = NSFloatingWindowLevel;
    panel.hidesOnDeactivate = NO;
    panel.releasedWhenClosed = NO;
    panel.collectionBehavior = NSWindowCollectionBehaviorMoveToActiveSpace |
                               NSWindowCollectionBehaviorFullScreenAuxiliary;
    auto icon = [NSImageView imageViewWithImage:NSApp.applicationIconImage];
    icon.frame = NSMakeRect(18, height + 21, 44, 44);
    [panel.contentView addSubview:icon];
    label.frame = NSMakeRect(76, 63, body, height);
    [panel.contentView addSubview:label];
    auto done = [NSButton buttonWithTitle:lang == "en" ? @"Got it" : @"知道了"
                                   target:panel action:@selector(orderOut:)];
    if (ticket) {
      done.tag = soft ? ticket : -ticket;
      done.target = native->delegate;
      done.action = @selector(answerPicture:);
      done.keyEquivalent = @"\r";
      if (soft) {
        done.title = en ? @"Use software" : tw ? @"繼續使用軟編" : @"继续使用软编";
        auto cancel = [NSButton buttonWithTitle:en ? @"Cancel" : tw ? @"取消（恢復原設定）" : @"取消（恢复原设置）"
                                      target:native->delegate action:@selector(answerPicture:)];
        cancel.tag = -ticket;
        cancel.keyEquivalent = @"\033";
        cancel.frame = NSMakeRect(body - 230, 15, 162, 32);
        [panel.contentView addSubview:cancel];
      }
    }
    done.frame = NSMakeRect(body - 60, 15, 140, 32);
    done.bezelColor = NSColor.controlAccentColor;
    [panel.contentView addSubview:done];
    [panel center];
    // An explicit change deserves a reachable confirmation, even when the
    // new video track brings its own document window to the front. A later
    // automatic adjustment must leave the remote document's focus alone.
    if (ticket || model.justAdjustedPicture()) {
      [panel makeFirstResponder:done];
      panel.defaultButtonCell = done.cell;
      [panel makeKeyAndOrderFront:nil];
    }
    [panel orderFrontRegardless];
  };
  connect(&model, &Viewer::pictureNoticeChanged, this, [this, showPicture](const QString &text) {
    showPicture(native->pictureNotice, text, 0, false);
  });
  connect(&model, &Viewer::pictureDecisionRequired, this,
          [this, showPicture](qint64 ticket, bool soft, const QString &text) {
    if (ticket) {
      [native->delegate.panel performClose:nil];
      [native->pictureNotice close];
    }
    showPicture(native->pictureDecision, text, ticket, soft);
  });
  native->updatePanel.setSingleShot(true);
  auto queuePanel = [this] {
    if (native->delegate.panel.shown && !native->updatePanel.isActive())
      native->updatePanel.start(100);
  };
  connect(&native->updatePanel, &QTimer::timeout, this, [this] {
    if (native->delegate.panel.shown && NSEvent.pressedMouseButtons)
      native->updatePanel.start(150);
    else
      [native->delegate refreshPanel];
  });
  connect(&model, &Viewer::trayActivated, this, [this] {
    [native->delegate.panel performClose:nil];
  });
  connect(&model, &Viewer::trayChanged, this, queuePanel);
  connect(&model, &Viewer::catalogChanged, this, queuePanel);
  connect(&model, &Viewer::workspacesChanged, this, queuePanel);
  connect(&model, &Viewer::libraryRequestChanged, this, queuePanel);
  connect(&model, &Viewer::changed, this, queuePanel);
  connect(&model, &Viewer::devicesChanged, this, queuePanel);
  connect(model.sound(), &SoundCenter::controlsChanged, this, queuePanel);
  connect(&native->refreshTray, &QTimer::timeout, this, [this] {
    if (native->delegate.panel.shown)
      model.refreshTray();
  });
  native->refreshTray.start(4000);
  auto updateTooltip = [this] {
    [native->delegate refreshSummary];
    const auto line = model.connectionSummary();
    native->status.button.toolTip = line.isEmpty() ? @"Zephpane" : line.toNSString();
  };
  connect(&model, &Viewer::connectionSummaryChanged, this, updateTooltip);
  connect(&model, &Viewer::videoChanged, this, [this] {
    [native->delegate refreshSummary];
  });
  updateTooltip();
  // Finder can be frontmost with the viewer tucked away. Show a short,
  // filename-free menu bar hint without activating any window.
  auto clearHint = [this] {
    native->showingLaunch = false;
    const auto &progress = native->transferHint;
    native->status.length = progress.isEmpty() ? NSSquareStatusItemLength : NSVariableStatusItemLength;
    native->status.button.imagePosition = progress.isEmpty() ? NSImageOnly : NSImageLeft;
    native->status.button.title = progress.isEmpty() ? @"" : progress.toNSString();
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
  connect(&model, &Viewer::displayNotice, this, [this, showHint](const QString &reason) {
    const auto language = model.preferences().value("language").toString();
    auto tr = [&](NSString *zh, NSString *tw, NSString *en) {
      return language == "en" ? en : language == "zh-Hant" ? tw : zh;
    };
    NSString *text =
        reason == "hd-fallback" ? model.hdIssue().toNSString() :
        reason == "display-missing" ? tr(@"显示器已变化，已保留当前屏幕", @"顯示器已變更，已保留目前螢幕", @"Monitor setup changed. Kept the current screen.") :
        reason == "privacy-busy" ? tr(@"正在等待 Windows 确认", @"正在等候 Windows 確認", @"Waiting for Windows") :
        reason == "privacy-on" ? tr(@"隐私屏已开启", @"隱私螢幕已開啟", @"Privacy on") :
        reason == "privacy-off" ? tr(@"隐私屏已关闭", @"隱私螢幕已關閉", @"Privacy off") :
        reason == "privacy-hotkey" ? tr(@"旧版主机需要空闲快捷键，请更新 Windows 端", @"舊版主機需要可用的快捷鍵，請更新 Windows 端", @"Update the Windows host to turn on privacy without a shortcut") :
        reason == "privacy-no-monitor" ? tr(@"没有物理屏可遮挡", @"沒有實體螢幕可遮蔽", @"No physical display") :
        reason == "privacy-unsupported" ? tr(@"当前系统不支持隐私屏", @"目前系統不支援隱私螢幕", @"Privacy screen unavailable") :
        reason == "privacy-denied" ? tr(@"请在交还操作后重试", @"請在交還操作後重試", @"Retry after control returns") :
        reason.startsWith("privacy-") ? tr(@"隐私屏切换失败", @"隱私螢幕切換失敗", @"Privacy switch failed") :
        reason == "display-matched" ? tr(@"已匹配 Mac 比例", @"已符合 Mac 比例", @"Matched to Mac") :
        reason == "display-restored" ? tr(@"已还原分辨率", @"已還原解析度", @"Resolution restored") :
        reason == "display-restore" ? tr(@"等待还原显示器", @"等待還原顯示器", @"Display restore pending") :
        reason == "display-no-mode" ? tr(@"无兼容模式，保留原分辨率", @"無相容模式，保留原解析度", @"No compatible resolution") :
        reason == "display-timeout" ? tr(@"未收到显示状态", @"未收到顯示狀態", @"Display not confirmed") :
        tr(@"显示设置未更改", @"顯示設定未變更", @"Display unchanged");
    if (reason.startsWith("privacy-") || reason == "display-timeout")
      model.surfaceNotice(0, QString::fromNSString(text));
    showHint([@" " stringByAppendingString:text], false);
  });
  connect(&model, &Viewer::adminNotice, this, [this, showHint](const QString &reason) {
    if (!native->transferHint.isEmpty()) return;
    const auto lang = model.preferences().value("language").toString();
    const bool en = lang == "en", tw = lang == "zh-Hant";
    showHint(reason == "cancelled" ? (en ? @" Launch cancelled" : tw ? @" 已取消啟動" : @" 已取消启动") :
             reason == "busy" || reason == "timeout" ? (en ? @" Check Windows" : tw ? @" 請查看 Windows" : @" 请查看 Windows") :
             (en ? @" Admin launch failed" : tw ? @" 管理員啟動失敗" : @" 管理员启动失败"), false);
  });
  connect(&model, &Viewer::workspaceResult, this, [this, showHint](int, int skipped) {
    if (!skipped || !native->transferHint.isEmpty() || model.workspaceIssues().isEmpty()) return;
    const auto language = model.preferences().value("language").toString();
    showHint(language == "en" ? @" Check Workspaces" : language == "zh-Hant" ?
             @" 請查看工作區" : @" 请查看工作区", false);
  });
  auto *documents = qobject_cast<DocumentCenter *>(model.documents());
  connect(&model, &Viewer::launchActivity, this,
          [this, documents, clearHint, showHint](bool opening, bool missingWindow) {
    if (!opening && !missingWindow) {
      if (native->showingLaunch)
        clearHint();
      return;
    }
    if (native->filePhase == 1 || native->filePhase == 4 || documents->pastingFiles() || documents->droppingFiles())
      return;
    const auto lang = model.preferences().value("language").toString();
    const bool en = lang == "en", tw = lang == "zh-Hant";
    NSString *message = opening
        ? (en ? @" Opening app…" : tw ? @" 正在開啟應用程式…" : @" 正在打开应用…")
        : (en ? @" No new window" : tw ? @" 尚未看到新視窗" : @" 暂未看到新窗口");
    showHint(message, opening);
    native->showingLaunch = true;
  });
  auto *transfers = qobject_cast<TransferCenter *>(model.transfers());
  connect(transfers, &TransferCenter::reviewNeeded, this, [this, showHint] {
    if (!native->transferHint.isEmpty()) return;
    const auto language = model.preferences().value("language").toString();
    showHint(language == "en" ? @" Check files" : language == "zh-Hant" ?
             @" 請核對檔案" : @" 请核对文件", false);
  });
  connect(transfers, &TransferCenter::changed, this, [this, transfers, clearHint] {
    auto label = transfers->menuProgress(model.preferences().value("language").toString(), true);
    if (!label.isEmpty())
      label.prepend(' ');
    if (label == native->transferHint)
      return;
    const bool owned = [native->status.button.title isEqualToString:native->transferHint.toNSString()];
    native->transferHint = label;
    if (native->delegate.panel.shown)
      [native->delegate refreshSummary];
    // Do not erase a concurrent result or privacy warning. Its timer will
    // reveal the current progress again if a transfer is still running.
    if (!native->showingLaunch && !native->clearFileHint.isActive() &&
        (owned || !label.isEmpty()))
      clearHint();
  });
  connect(documents, &DocumentCenter::directResult, this,
          [this, showHint](const QString &phase) {
    if (!phase.startsWith("paste") && !phase.startsWith("drop"))
      return;
    const auto lang = model.preferences().value("language").toString();
    const bool en = lang == "en", tw = lang == "zh-Hant";
    if (phase == "dropSending")
      showHint(en ? @" Sending to window…" : tw ? @" 傳至視窗…" : @" 正在拖入…", true);
    else if (phase == "dropDelivered")
      showHint(en ? @" Delivered" : tw ? @" 已送達" : @" 已送达", false);
    else if (phase == "dropCopy")
      showHint(en ? @" Saved a copy" : tw ? @" 已另存副本" : @" 已另存副本", false);
    else if (phase == "dropRejected")
      showHint(en ? @" Check files or current transfer" : tw ? @" 請檢查檔案與傳送狀態" : @" 请检查文件和传输状态", false);
    else if (phase == "dropInterrupted")
      showHint(en ? @" Check destination" : tw ? @" 請確認目標視窗" : @" 请确认目标窗口", false);
    else if (phase == "pasteSending")
      showHint(en ? @" Sending files…" : tw ? @" 傳送檔案中…" : @" 正在发送文件…", true);
    else if (phase == "pasteDelivered")
      showHint(en ? @" Sent to Windows" : tw ? @" 已傳至 Windows" : @" 已发到 Windows", false);
    else if (phase == "pasteRejected")
      showHint(en ? @" Check selection" : tw ? @" 請檢查檔案" : @" 请检查所选文件", false);
    else if (phase == "pasteInterrupted")
      showHint(en ? @" Check paste" : tw ? @" 請確認貼上結果" : @" 请确认粘贴结果", false);
  });
  auto *sharing = qobject_cast<DataControls *>(model.sharing());
  connect(sharing, &DataControls::clipboardChanged, this, queuePanel);
  connect(sharing, &DataControls::clipboardChanged, this,
          [this, sharing, documents, clearHint, showHint] {
    if (documents->pastingFiles() || documents->droppingFiles())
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
  auto workspace = NSWorkspace.sharedWorkspace.notificationCenter;
  native->willSleep = [workspace addObserverForName:NSWorkspaceWillSleepNotification
      object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
        this->model.workspaceWillSleep();
      }];
  native->didWake = [workspace addObserverForName:NSWorkspaceDidWakeNotification
      object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
        this->model.workspaceDidWake();
      }];
  // Only passive path flags. Never poll an outside host, record an SSID,
  // tear down healthy ICE, or use a network notification to start a session.
  if (QGuiApplication::platformName() == "cocoa") {
    native->pathMonitor = nw_path_monitor_create();
    if (native->pathMonitor) {
      QPointer<Viewer> viewer(&model);
      nw_path_monitor_set_queue(native->pathMonitor, dispatch_get_main_queue());
      nw_path_monitor_set_update_handler(native->pathMonitor, ^(nw_path_t path) {
        if (!viewer) return;
        const bool available = nw_path_get_status(path) != nw_path_status_unsatisfied;
        viewer->networkChanged(available, available && nw_path_is_constrained(path));
      });
      nw_path_monitor_start(native->pathMonitor);
    }
  }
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
  connect(&model, &Viewer::desktopDestination, this, [this](const QString &target) {
    if (target == "panel") {
      auto button = native->status.button;
      if (button.window && native->delegate) {
        [native->delegate presentPanel:button anchor:button.bounds];
        return;
      }
      show(Home);
    } else {
      reveal();
    }
  });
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
void DesktopShell::showQuickPanel(QPointF anchor) {
  if (!main || !main->isVisible() || !native->delegate)
    return;
  NSView *view = (__bridge NSView *)reinterpret_cast<void *>(main->winId());
  if (!view.window)
    return;
  const auto y = view.isFlipped ? anchor.y() : NSHeight(view.bounds) - anchor.y();
  [native->delegate presentPanel:view anchor:NSMakeRect(anchor.x(), y, 1, 1)];
}

QRect DesktopShell::transferArea() const {
  // The workspace can be hidden or on another monitor during a Finder drop.
  auto *screen = QGuiApplication::screenAt(QCursor::pos());
  if (!screen)
    screen = main ? main->screen() : QGuiApplication::primaryScreen();
  return screen ? screen->availableGeometry() : QRect{};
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
QVariantList DesktopShell::localApplications() const {
  // Only displayed on the local application-scope tab. Never publish a
  // running app name through the paired session, recent list or shortcuts.
  QVariantList result;
  if (QGuiApplication::platformName() != "cocoa")
    return result;
  QStringList titles;
  QMap<QString, QString> icons;
  for (NSRunningApplication *app in NSWorkspace.sharedWorkspace.runningApplications) {
    if (app.activationPolicy != NSApplicationActivationPolicyRegular || app.terminated ||
        !app.localizedName.length || [app.bundleIdentifier hasPrefix:@"org.zephpane."])
      continue;
    const auto title = QString::fromNSString(app.localizedName);
    if (titles.contains(title))
      continue;
    titles << title;
    // Render a small local-only thumbnail. Avoid materializing all the sizes
    // of a multi-resolution bundle icon in the QML list.
    @autoreleasepool {
      NSImage *image = app.icon;
      if (!image)
        continue;
      NSBitmapImageRep *bitmap = [[NSBitmapImageRep alloc]
          initWithBitmapDataPlanes:nullptr pixelsWide:64 pixelsHigh:64
          bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
          colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
      NSGraphicsContext *target = bitmap ? [NSGraphicsContext graphicsContextWithBitmapImageRep:bitmap] : nil;
      if (!target)
        continue;
      [NSGraphicsContext saveGraphicsState];
      NSGraphicsContext.currentContext = target;
      [image drawInRect:NSMakeRect(0, 0, 64, 64) fromRect:NSZeroRect
              operation:NSCompositingOperationCopy fraction:1.];
      [NSGraphicsContext restoreGraphicsState];
      NSData *png = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
      if (png.length)
        icons[title] = "data:image/png;base64," +
                       QString::fromNSString([png base64EncodedStringWithOptions:0]);
    }
  }
  titles.sort(Qt::CaseInsensitive);
  for (const auto &title : titles)
    result << QVariantMap{{"label", title}, {"live", true}, {"art", icons.value(title)}};
  return result;
}
void DesktopShell::copyText(const QString &value) {
  if (!value.isEmpty())
    QGuiApplication::clipboard()->setText(value);
}
bool DesktopShell::copyAgentConfig(const QString &key) {
  // Read only live credentials. Mark this local configuration so our
  // clipboard channel never forwards it to the remote desktop.
  for (const auto &item : model.clients()) {
    const auto client = item.toMap();
    if (key.isEmpty() || client["key"] != key)
      continue;
    const auto value = client["configuration"].toString();
    if (value.isEmpty())
      return false;
    NSPasteboardItem *record = [NSPasteboardItem new];
    if (![record setString:value.toNSString() forType:NSPasteboardTypeString] ||
        ![record setString:@"1" forType:@"org.nspasteboard.ConcealedType"])
      return false;
#ifdef ZP_VIEWER_BINARY
    // The headless sandbox has no pasteboard service. Exercise the same
    // payload and exclusion marker locally; AppKit tests use a private board.
    if (qEnvironmentVariableIntValue("ZP_TEST_MEMORY_BOARD") &&
        !qEnvironmentVariableIsSet("ZP_TEST_PRIVATE_BOARD"))
      return [[record stringForType:NSPasteboardTypeString] isEqualToString:value.toNSString()] &&
             [record.types containsObject:@"org.nspasteboard.ConcealedType"];
    NSPasteboard *board = [NSPasteboard pasteboardWithUniqueName];
#else
    NSPasteboard *board = NSPasteboard.generalPasteboard;
#endif
    [board clearContents];
    const bool copied = [board writeObjects:@[record]];
#ifdef ZP_VIEWER_BINARY
    [board releaseGlobally];
#endif
    return copied;
  }
  return false;
}
void DesktopShell::exitApp() {
  model.disconnectHost();
  QCoreApplication::exit(0);
}
void DesktopShell::invoke(int command) {
  switch (command) {
  case RevealDialog:
    if (!model.showPendingDialog())
      show(Home);
    break;
  case AddDevice:
    show(Home);
    emit openDevicePicker();
    break;
  case TransferQueue:
  case PortRules:
    show(Transfer);
    emit openFileTab(command == TransferQueue ? 1 : 3);
    break;
  case CheckConnection:
    reveal();
    model.checkConnection();
    break;
  case WindowsStart:
    if (!model.localStartMenu().showFromMenu())
      show(Library);
    break;
  case SendSas:
    if (model.canSendSas())
      model.sendSas();
    break;
  case ToggleAudio:
    model.sound()->setListening(!model.sound()->listening());
    break;
  case ToggleWindowsMute:
    model.sound()->setWindowsMute(!model.sound()->muteWindows());
    break;
  case TogglePrivacy:
    model.setPrivacy(!model.privacyOn());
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
  case HoldInput:
  case ResumeInput:
    model.holdInput(command == HoldInput);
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
