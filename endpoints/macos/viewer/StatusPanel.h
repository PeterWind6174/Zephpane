// AppKit only. The status item retains its full command menu on right-click.
@interface ZephPanelCanvas : NSView
@end
@implementation ZephPanelCanvas
- (BOOL)isFlipped { return YES; }
@end

// Keep native buttons for keyboard navigation and VoiceOver, with the
// same light hover treatment as the main workspace on both appearances.
@interface ZephPanelButton : NSButton
@property(nonatomic, strong) NSTrackingArea *hoverArea;
@property(nonatomic) BOOL hovered;
@property(nonatomic) BOOL tile, selectedMode;
@property(nonatomic, copy) NSDictionary *preferences;
@property(nonatomic, strong) NSMenu *choices, *contextCommands;
@end
@implementation ZephPanelButton
- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (self.hoverArea)
    [self removeTrackingArea:self.hoverArea];
  self.hoverArea = [[NSTrackingArea alloc] initWithRect:NSZeroRect
      options:NSTrackingActiveAlways | NSTrackingInVisibleRect | NSTrackingMouseEnteredAndExited
      owner:self userInfo:nil];
  [self addTrackingArea:self.hoverArea];
}
- (void)mouseEntered:(NSEvent *)event { self.hovered = YES; self.needsDisplay = YES; }
- (void)mouseExited:(NSEvent *)event { self.hovered = NO; self.needsDisplay = YES; }
- (BOOL)accessibilityPerformShowMenu {
  if (!self.contextCommands || !self.enabled) return NO;
  return [NSApp sendAction:@selector(panelPicker:) to:self.target from:self];
}
- (void)rightMouseDown:(NSEvent *)event {
  if (![self accessibilityPerformShowMenu]) [super rightMouseDown:event];
}
- (void)mouseDown:(NSEvent *)event {
  if ((event.modifierFlags & NSEventModifierFlagControl) && [self accessibilityPerformShowMenu]) return;
  [super mouseDown:event];
}
- (void)drawRect:(NSRect)dirty {
  const BOOL dark = zpDarkAppearance(self), active = self.enabled && (self.hovered || self.highlighted);
  const BOOL danger = self.tag == End;
  const BOOL selected = self.selectedMode || self.highlighted;
  auto accent = zpAccent(self.preferences, dark);
  auto foreground = !self.enabled ? NSColor.disabledControlTextColor :
      danger ? zpRedColor(dark) : selected || active ? accent :
      self.title.length ? zpInkColor(dark) : zpQuietColor(dark);
  auto box = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, .5, .5) xRadius:8 yRadius:8];
  if (selected || active || self.tile) {
    NSColor *fill = danger && active ? zpRedHoverColor(dark) : selected || active
        ? zpSelection(self.preferences, dark) : [foreground colorWithAlphaComponent:.055];
    [fill setFill];
    [box fill];
  }
  if (self.choices) {
    [(active ? accent : zpLineColor(dark)) setStroke];
    [box stroke];
    zpDrawSymbol(zpSymbol(@"chevron.down", 11), NSMakeRect(NSWidth(self.bounds) - 21,
                 NSMidY(self.bounds) - 5.5, 11, 11), foreground);
  }
  auto style = [NSMutableParagraphStyle new];
  style.alignment = self.alignment;
  style.lineBreakMode = NSLineBreakByTruncatingTail;
  const BOOL iconOnly = !self.title.length;
  const CGFloat gap = self.image && !iconOnly ? 6. : 0.;
  const CGFloat icon = self.image ? self.contextCommands ? 26. : 16. : 0.;
  const CGFloat padding = self.choices ? 10. : iconOnly ? 0. : self.tile ? 6. : 2.;
  const CGFloat area = NSWidth(self.bounds) - 2 * padding - (self.choices ? 17 : 0);
  NSDictionary *attrs = @{NSFontAttributeName:self.font, NSForegroundColorAttributeName:foreground,
                           NSParagraphStyleAttributeName:style};
  const NSSize textSize = [self.title sizeWithAttributes:attrs];
  CGFloat textWidth = MIN(ceil(textSize.width) + 1, area - icon - gap);
  CGFloat left = self.alignment == NSTextAlignmentLeft ? padding :
      round(padding + (area - icon - gap - (iconOnly ? 0. : textWidth)) * .5);
  if (self.image)
    zpDrawSymbol(self.image, NSMakeRect(left, NSMidY(self.bounds) - icon * .5, icon, icon), foreground);
  if (!iconOnly)
    [self.title drawInRect:NSMakeRect(left + icon + gap, round(NSMidY(self.bounds) - textSize.height * .5),
                                     textWidth, ceil(textSize.height) + 1) withAttributes:attrs];
}
@end

// RTT, stream activity and bitrate update in place. Replacing a popover's
// view on every stats sample cancels a press and invalidates keyboard focus.
static QVariantList controlSnapshot(Viewer &v) {
  const auto prefs = v.preferences();
  QVariantList fields{prefs.value("language"), prefs.value("theme"), prefs.value("contrast"),
                      prefs.value("reduceMotion"), prefs.value("opaque"), prefs.value("accent"),
                      prefs.value("useSystemAccent"), v.connected(), v.opening(),
                      v.canBrowseLan(), v.deviceName()};
  if (v.connected()) {
    fields << v.fusion() << v.inBackground() << v.secureDesktop() << v.transfersOnly()
           << v.hasPendingDialog()
           << v.paused() << v.inputHeld() << v.canHoldInput() << v.grants() << v.personalControl() << v.canSendSas()
           << v.hdIssue() << v.layoutDisplay() << v.hdScale() << v.privacyOn()
           << v.privacyAvailable() << v.privacyReason() << v.sound()->personal()
           << v.sound()->listening() << v.sound()->muteWindows() << v.sound()->muteError()
           << v.selectedScreen() << v.allScreens() << QVariant(v.monitors())
           << v.trayAvailable() << v.trayFailed() << v.openingTrayItem();
    if (!v.secureDesktop() && !v.inBackground()) {
      const auto clip = qobject_cast<DataControls *>(v.sharing())->clip();
      for (const auto key : {"finderOffer", "finderJob", "copyFailed", "pastedFiles"})
        fields << clip.value(key);
    }
    for (const auto key : {"frameRate", "codec", "chroma", "hdr"})
      fields << prefs.value(key);
    if (v.trayAvailable())
      for (auto it = v.trayItems().cbegin(); it != v.trayItems().cend(); ++it)
        fields << it.key() << it->label << it->image << it->fallback;
  }
  fields << QVariant(v.workspaceProgress()) << QVariant(v.workspaces()) << v.requestedApp();
  for (const auto &card : v.menuDevices().mid(0, 3))
    fields << card.id << card.name << card.control << card.desktop << card.hd
           << QVariant(v.workspaces(card.id));
  return fields;
}

@interface ZephMenu (Panel)
- (void)togglePanel:(NSStatusBarButton *)source;
- (void)presentPanel:(NSView *)source anchor:(NSRect)anchor;
- (void)refreshPanel;
- (void)refreshSummary;
- (void)drawPanel;
- (void)panelPicker:(ZephPanelButton *)source;
- (void)chooseWorkspace:(NSMenuItem *)item;
- (void)stopWorkspace:(NSButton *)sender;
- (void)stopPendingApp:(NSButton *)sender;
@end

@implementation ZephMenu (Panel)
- (void)togglePanel:(NSStatusBarButton *)source {
  if (!self.shell)
    return;
  const bool auxiliary = NSApp.currentEvent.type == NSEventTypeRightMouseUp ||
                         (NSApp.currentEvent.modifierFlags & NSEventModifierFlagControl);
  if (self.panel.shown || auxiliary) {
    [self.panel performClose:nil];
    if (auxiliary) {
      [self.commandMenu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, NSMinY(source.bounds))
                                          inView:source];
    }
    return;
  }
  [self presentPanel:source anchor:source.bounds];
}
- (void)presentPanel:(NSView *)source anchor:(NSRect)anchor {
  if (!self.shell || self.panel.shown)
    return;
  if (!self.panel) {
    self.panel = [NSPopover new];
    self.panel.behavior = NSPopoverBehaviorTransient;
    self.panel.animates = !self.shell->reduceMotion();
    self.panel.contentViewController = [NSViewController new];
  }
  self.scroll = nil;
  self.panelBody = nil;
  // Leave room for the popover arrow on the side of the anchor with more space.
  NSScreen *screen = source.window.screen ?: NSScreen.mainScreen;
  const auto visible = screen.visibleFrame;
  const auto rect = [source.window convertRectToScreen:[source convertRect:anchor toView:nil]];
  const auto available = MAX(NSMinY(rect) - NSMinY(visible), NSMaxY(visible) - NSMaxY(rect));
  self.panelHeightLimit = MAX(250., floor(MIN(NSHeight(visible), available) - 34.));
  panelControls = controlSnapshot(self.shell->viewer());
  [self drawPanel];
  [self.panel showRelativeToRect:anchor ofView:source preferredEdge:NSRectEdgeMinY];
  self.shell->viewer().refreshTray();
}
- (void)refreshSummary {
  if (!self.shell || !self.summary)
    return;
  auto &v = self.shell->viewer();
  auto line = v.connectionSummary();
  const auto picture = v.video().value("pictureLabel").toString();
  if (self.pictureLabel && ![self.pictureLabel.stringValue isEqual:picture.toNSString()])
    self.pictureLabel.stringValue = self.pictureLabel.toolTip = picture.toNSString();
  if (![self.summary.stringValue isEqual:line.toNSString()])
    self.summary.stringValue = self.summary.toolTip = line.toNSString();
  if (self.transferButton) {
    const auto language = v.preferences().value("language").toString();
    const auto label = qobject_cast<TransferCenter *>(v.transfers())->menuProgress(language, false);
    NSString *title = !label.isEmpty() ? label.toNSString() :
        language == "en" ? @"Transfers" : language == "zh-Hant" ? @"傳輸佇列" : @"传输队列";
    if (![self.transferButton.title isEqualToString:title])
      self.transferButton.title = title;
  }
  if (self.finderState) {
    const auto state = qobject_cast<DataControls *>(v.sharing())->clip();
    const auto language = v.preferences().value("language").toString();
    auto tr = [&](NSString *cn, NSString *tw, NSString *en) {
      return language == "en" ? en : language == "zh-Hant" ? tw : cn;
    };
    NSString *message;
    if (state.value("pastedFiles").toBool())
      message = tr(@"访达可粘贴 · ⌘V", @"Finder 可貼上 · ⌘V", @"Ready in Finder · ⌘V");
    else if (state.value("copyPaused").toBool())
      message = tr(@"复制已暂停", @"複製已暫停", @"Copy paused");
    else if (state.value("staging").toBool()) {
      int percent = state.value("copyPercent", -1).toInt();
      message = percent >= 0 ? [NSString stringWithFormat:tr(@"复制到访达 · %d%%", @"複製到 Finder · %d%%", @"Copy to Finder · %d%%"), percent]
          : [NSString stringWithFormat:tr(@"还剩 %d 项", @"剩餘 %d 個項目", @"%d items left"), state.value("pendingFiles").toInt()];
    } else if (state.value("copyFailed").toBool())
      message = state.value("copyLimit").toBool() ?
          tr(@"文件过大，请用文件传输", @"檔案過大，請用檔案傳輸", @"Too large. Use Files.") :
          tr(@"复制未完成", @"複製未完成", @"Copy incomplete");
    else
      message = [NSString stringWithFormat:tr(@"已复制 %d 项", @"已複製 %d 個項目", @"%d items copied"), state.value("files").toInt()];
    if (![self.finderState.stringValue isEqual:message])
      self.finderState.stringValue = self.finderState.toolTip = message;
  }
}
- (void)copyFromPanel:(NSButton *)sender {
  if (!self.shell || !sender.identifier.length)
    return;
  auto *sharing = qobject_cast<DataControls *>(self.shell->viewer().sharing());
  const auto ticket = QString::fromNSString(sender.identifier);
  if (sender.tag)
    sharing->cancelFinder(ticket);
  else
    sharing->prepareFinder(ticket);
  [self refreshPanel];
}
- (void)refreshPanel {
  if (!self.panel.shown || !self.shell || NSEvent.pressedMouseButtons)
    return;
  auto current = controlSnapshot(self.shell->viewer());
  if (current == panelControls) {
    [self refreshSummary];
    return;
  }
  panelControls = std::move(current);
  [self drawPanel];
}
- (void)panelAction:(id)sender {
  auto shell = self.shell;
  if (!shell)
    return;
  const int command = int([sender tag]);
  if (command == MoreActions) {
    [self panelPicker:sender];
    return;
  }
  if (command == ToggleAudio || command == ToggleWindowsMute || command == TogglePrivacy ||
      command == HoldInput || command == ResumeInput) {
    // Only the host can confirm that all physical displays are covered.
    if (command == TogglePrivacy)
      [sender setState:shell->viewer().privacyOn() ? NSControlStateValueOn : NSControlStateValueOff];
    shell->invoke(command);
    [self refreshPanel];
    return;
  }
  [self.panel performClose:nil];
  QTimer::singleShot(0, shell, [shell, command] { shell->invoke(command); });
}
- (void)panelPicker:(ZephPanelButton *)source {
  if (!self.shell || !source.enabled) return;
  NSMenu *choices = source.choices ?: source.contextCommands;
  if (!choices && source.tag == MoreActions) {
    choices = [[NSMenu alloc] initWithTitle:source.toolTip];
    choices.autoenablesItems = NO;
    [self menuNeedsUpdate:choices];
  }
  if (!choices) return;
  CGFloat width = source.contextCommands ? 234 : source.choices ? 206 : 316;
  if (source.action == @selector(panelPicker:) && !source.identifier) width = 285;
  auto popup = [ZPCommandPopup show:choices from:source in:self.panel.contentViewController.view
                            width:width drawer:NO toolbar:nil preferences:source.preferences];
  if (!popup) return;
  __weak ZephPanelButton *weakButton = source;
  source.selectedMode = YES;
  source.needsDisplay = YES;
  popup.onDismiss = ^{
    weakButton.selectedMode = weakButton.hovered = NO;
    weakButton.needsDisplay = YES;
  };
  if (source.tag == MoreActions) {
    __weak NSPopover *panel = self.panel;
    popup.willInvoke = ^{ [panel performClose:nil]; };
  }
}
- (void)pickPictureOption:(NSMenuItem *)sender {
  if (!self.shell || !sender.identifier || ![sender.representedObject isKindOfClass:NSString.class]) return;
  const auto key = QString::fromNSString(sender.identifier);
  const auto value = QString::fromNSString(sender.representedObject);
  auto &viewer = self.shell->viewer();
  if (!viewer.connected() || viewer.secureDesktop() || viewer.inBackground()) return;
  if (key == "hdScale")
    viewer.setHdScale(value.toInt());
  else
    viewer.requestPictureSetting(key, value);
}
- (void)chooseView:(NSButton *)sender {
  auto *shell = self.shell;
  if (!shell)
    return;
  const auto mode = sender.tag;
  [self.panel performClose:nil];
  QTimer::singleShot(0, shell, [shell, mode] {
    auto &v = shell->viewer();
    if (!v.connected() || v.secureDesktop() || v.inBackground())
      return;
    if (mode == 2)
      v.planFusion(!v.fusion());
    else if (mode == 1 && v.fusion())
      v.switchMode();
    else if (mode == 0 && (!v.fusion() || !v.layoutDisplay().isEmpty() || !v.hdIssue().isEmpty()))
      v.useStandardFusion();
  });
}
- (void)pickDisplay:(NSMenuItem *)item {
  auto *shell = self.shell;
  if (!shell)
    return;
  const bool all = item.tag == 1;
  const auto id = QString::fromNSString(item.representedObject);
  [self.panel performClose:nil];
  QTimer::singleShot(0, shell, [shell, id, all] {
    auto &v = shell->viewer();
    if (v.connected() && !v.secureDesktop() && !v.inBackground() && !v.paused() &&
        (all || (!id.isEmpty() && v.screens().contains(id))))
      v.showDesktop(id, false, all);
  });
}
- (void)chooseWorkspace:(NSMenuItem *)item {
  if (!self.shell || ![item.representedObject isKindOfClass:NSDictionary.class]) return;
  const auto device = QString::fromNSString(item.identifier ?: @"");
  NSDictionary *selection = item.representedObject;
  const auto name = QString::fromNSString(selection[@"name"]);
  const auto choice = QString::fromNSString(selection[@"choice"]);
  // Resolve the selected set against current grants. A disconnected
  // device button must never turn into an action on a newly opened peer.
  auto &viewer = self.shell->viewer();
  if (device.isEmpty() != viewer.connected()) return;
  if (!choice.isEmpty() && viewer.restoreWorkspace(name, device, choice)) [self.panel performClose:nil];
}
- (void)stopWorkspace:(NSButton *)sender {
  if (!self.shell) return;
  auto &viewer = self.shell->viewer();
  if (viewer.restoringWorkspace() == QString::fromNSString(sender.identifier ?: @""))
    viewer.cancelWorkspace();
}
- (void)stopPendingApp:(NSButton *)sender {
  if (!self.shell) return;
  auto &viewer = self.shell->viewer();
  if (viewer.requestedApp() == QString::fromNSString(sender.identifier ?: @""))
    viewer.cancelLibraryLaunch();
}
- (void)quickConnect:(NSButton *)sender {
  auto shell = self.shell;
  if (!shell)
    return;
  const auto id = QString::fromNSString(sender.identifier);
  bool watch = sender.tag >= 2, desktop = sender.tag % 2;
  [self.panel performClose:nil];
  QTimer::singleShot(0, shell, [shell, id, watch, desktop] {
    shell->viewer().openMenuDevice(id, watch, desktop);
  });
}
- (void)trayClick:(id)sender {
  if (!self.shell)
    return;
  NSString *key = [sender isKindOfClass:NSButton.class]
                    ? [(NSButton *)sender identifier] : [(NSMenuItem *)sender representedObject];
  if (key)
    self.shell->viewer().openTray(QString::fromNSString(key));
}
- (void)goDesktop:(id)sender {
  [self.panel performClose:nil];
  if (self.shell && self.shell->viewer().fusion())
    self.shell->invoke(ToggleMode);
}
- (void)drawPanel {
  auto &v = self.shell->viewer();
  const auto language = v.preferences().value("language").toString();
  auto tr = [&](NSString *cn, NSString *tw, NSString *en) {
    return language == "en" ? en : language == "zh-Hant" ? tw : cn;
  };
  const auto prefs = v.preferences();
  NSDictionary *style = @{@"theme":prefs.value("theme").toString().toNSString(),
                          @"language":language.toNSString(), @"accent":prefs.value("accent").toString().toNSString(),
                          @"useSystemAccent":@(prefs.value("useSystemAccent").toBool()),
                          @"reduceMotion":@(prefs.value("reduceMotion").toBool()),
                          @"contrast":@(prefs.value("contrast").toBool()), @"opaque":@(prefs.value("opaque").toBool())};
  [[ZPCommandPopup inside:self.panel.contentViewController.view] dismiss];
  const CGFloat width = 382, margin = 18, body = width - 2 * margin;
  const CGFloat footerHeight = 19 + 48;
  const CGFloat bodyLimit = self.panelHeightLimit - footerHeight;
  auto root = [[ZephPanelCanvas alloc] initWithFrame:NSMakeRect(0, 0, width, 300)];
  auto caption = [](NSView *view, NSString *title, NSRect frame, bool primary = false) {
    auto label = [NSTextField labelWithString:title ?: @""];
    label.font = [NSFont systemFontOfSize:primary ? 14 : 12
                                   weight:primary ? NSFontWeightSemibold : NSFontWeightRegular];
    label.textColor = primary ? NSColor.labelColor : NSColor.secondaryLabelColor;
    label.frame = frame;
    label.lineBreakMode = NSLineBreakByTruncatingTail;
    [view addSubview:label];
    return label;
  };
  auto control = [&](NSString *title, NSString *symbol, NSInteger command, NSRect frame) {
    auto b = [[ZephPanelButton alloc] initWithFrame:frame];
    b.title = title;
    b.bordered = NO;
    b.tile = title.length > 0;
    b.preferences = style;
    b.alignment = NSTextAlignmentCenter;
    b.target = self;
    b.action = @selector(panelAction:);
    b.contentTintColor = command == End ? NSColor.systemRedColor :
                         title.length ? NSColor.labelColor : NSColor.secondaryLabelColor;
    b.cell.lineBreakMode = NSLineBreakByTruncatingTail;
    b.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    b.image = symbol.length ? [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:nil] : nil;
    b.imagePosition = title.length ? NSImageLeading : NSImageOnly;
    b.imageScaling = NSImageScaleProportionallyDown;
    b.tag = command;
    if (title.length)
      [b setAccessibilityLabel:title];
    [root addSubview:b];
    return b;
  };
  CGFloat y = 17;
  auto separate = [&] {
    auto separator = [[NSBox alloc] initWithFrame:NSMakeRect(margin, y + 7, body, 1)];
    separator.boxType = NSBoxSeparator;
    [root addSubview:separator];
    y += 19;
  };
  NSString *status = v.connected() ? v.deviceName().toNSString()
      : v.opening() ? tr(@"正在连接…", @"正在連線…", @"Connecting…") : @"Zephpane";
  auto state = caption(root, @"●", NSMakeRect(margin, y + 1, 14, 18));
  state.textColor = v.connected() ? (v.paused() ? NSColor.systemOrangeColor : NSColor.systemGreenColor)
                                  : NSColor.tertiaryLabelColor;
  caption(root, status, NSMakeRect(margin + 16, y, body - 137, 21), true).toolTip = status;
  auto more = control(@"", @"ellipsis", MoreActions, NSMakeRect(width - margin - 36, y - 5, 39, 30));
  more.toolTip = tr(@"所有操作", @"所有操作", @"All actions");
  [more setAccessibilityLabel:more.toolTip];
  auto checkup = control(@"", @"stethoscope", CheckConnection,
                         NSMakeRect(width - margin - 114, y - 5, 39, 30));
  checkup.toolTip = tr(@"连接体检", @"連線檢查", @"Connection check");
  [checkup setAccessibilityLabel:checkup.toolTip];
  auto settings = control(@"", @"gearshape", Settings, NSMakeRect(width - margin - 75, y - 5, 39, 30));
  settings.toolTip = tr(@"设置", @"設定", @"Settings");
  [settings setAccessibilityLabel:settings.toolTip];
  y += 27;
  self.summary = nil;
  self.pictureLabel = nil;
  self.finderState = nil;
  self.transferButton = nil;
  if (v.connected()) {
    self.summary = caption(root, @"", NSMakeRect(margin, y, body, 18));
    y += 20;
    if (!v.inBackground()) {
      self.pictureLabel = caption(root, @"", NSMakeRect(margin, y, body, 18));
      y += 19;
    }
    [self refreshSummary];
    if (v.inputHeld() && v.canHoldInput()) {
      control(tr(@"恢复控制", @"恢復控制", @"Resume control"), @"play.fill", ResumeInput,
              NSMakeRect(margin, y + 4, body, 29));
      y += 37;
    }
    if (!v.hdIssue().isEmpty()) {
      auto warning = caption(root, v.hdIssue().toNSString(), NSMakeRect(margin, y, body, 18));
      warning.textColor = v.layoutChanging() ? NSColor.secondaryLabelColor : NSColor.systemOrangeColor;
      warning.toolTip = warning.stringValue;
      y += 20;
    }
    if (v.inBackground()) {
      separate();
      control(v.transfersOnly() ? tr(@"恢复画面", @"恢復畫面", @"Resume desktop")
                                : tr(@"返回画面并接管", @"返回畫面並接管", @"Show and take over"),
              @"display", BringBack, NSMakeRect(margin, y, body, 32));
      y += 39;
      const bool ports = v.grants() & zeph::Forward;
      self.transferButton = control(tr(@"传输队列", @"傳輸佇列", @"Transfers"), @"folder", TransferQueue,
              NSMakeRect(margin, y, ports ? 169 : body, 31));
      if (ports)
        control(tr(@"端口转发", @"連接埠轉送", @"Port forwarding"), @"cable.connector",
                PortRules, NSMakeRect(margin + 177, y, 169, 31));
      y += 35;
    } else {
      const bool secure = v.secureDesktop();
      if (v.hasPendingDialog()) {
        control(tr(@"显示 Windows 弹窗", @"顯示 Windows 彈窗", @"Show Windows dialog"),
                @"macwindow.on.rectangle", RevealDialog, NSMakeRect(margin, y, body, 31));
        y += 39;
      }
      const bool hd = !v.layoutPending() && v.personalControl() && !secure &&
                      zeph::granted(v.grants(), zeph::Layout | zeph::Fusion);
      const bool normal = v.fusion() && v.layoutDisplay().isEmpty();
      NSArray *modes = @[tr(@"标准融合", @"標準融合", @"Fusion"),
          tr(@"整屏", @"整個桌面", @"Desktop"), tr(@"高清融合", @"高畫質融合", @"HD Fusion")];
      const int current = !v.fusion() ? 1 : (v.layoutPending() || v.layoutChanging()) ? -1 : normal ? 0 : 2;
      const CGFloat segment = (body - 10) / 3;
      for (int i = 0; i < 3; ++i) {
        auto mode = control(modes[i], nil, i, NSMakeRect(margin + i * (segment + 5), y + 4, segment, 32));
        mode.action = @selector(chooseView:);
        mode.enabled = !v.layoutChanging() &&
                       (i == 2 ? hd : !secure && (v.grants() & (i ? zeph::Desktop : zeph::Fusion)));
        mode.selectedMode = i == current;
        mode.accessibilityValue = @(mode.selectedMode);
        if (v.layoutChanging() || (v.layoutPending() && i == 2))
          mode.toolTip = v.hdIssue().toNSString();
        else if (i == 0 && v.layoutPending())
          mode.toolTip = tr(@"重试还原", @"重試還原", @"Retry restore");
        else if (i == 2)
          mode.toolTip = hd ? tr(@"选择虚拟屏和缩放", @"選擇虛擬螢幕和縮放", @"Choose virtual display and scale")
                           : tr(@"需要本人控制和窗口布局权限", @"需要本人控制及視窗配置權限",
                                @"Requires personal control and window layout permission");
      }
      y += 47;
      auto toggle = [&](NSString *title, NSInteger command, bool on, bool available, NSString *detail) {
        auto label = control(title, @"", command, NSMakeRect(margin, y, body - 56, 23));
        label.image = nil;
        label.imagePosition = NSNoImage;
        label.tile = NO;
        label.alignment = NSTextAlignmentLeft;
        label.enabled = available;
        label.font = [NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
        label.toolTip = detail;
        NSSwitch *button = [[NSSwitch alloc] initWithFrame:NSMakeRect(width - margin - 41,
            y + (detail.length ? 8 : 0), 41, 24)];
        button.target = self;
        button.action = @selector(panelAction:);
        button.tag = command;
        button.state = on ? NSControlStateValueOn : NSControlStateValueOff;
        button.enabled = available;
        button.toolTip = detail;
        [button setAccessibilityLabel:title];
        if (detail.length) {
          auto hint = caption(root, detail, NSMakeRect(margin, y + 23, body - 47, 18));
          hint.toolTip = detail;
          if (available && command == TogglePrivacy && !on && !v.privacyReason().isEmpty())
            hint.textColor = NSColor.systemOrangeColor;
        }
        [root addSubview:button];
        y += detail.length ? 48 : 31;
      };
      const auto reason = v.privacyReason();
      toggle(tr(@"Windows 隐私屏", @"Windows 隱私螢幕", @"Windows privacy screen"),
             TogglePrivacy, v.privacyOn(), v.privacyAvailable(),
             !reason.isEmpty() ? reason.toNSString()
               : v.privacyOn() ? tr(@"已开启 · 点击关闭", @"已開啟 · 點按關閉", @"On · Click to turn off")
                               : tr(@"遮挡实体屏，断开时自动关闭", @"遮蔽實體螢幕，中斷時自動關閉",
                                    @"Cover physical displays until disconnect"));
      if (v.sound()->personal()) {
        toggle(tr(@"在 Mac 播放系统声音", @"在 Mac 播放系統聲音", @"Play system audio on Mac"),
               ToggleAudio, v.sound()->listening(), true, nil);
        toggle(tr(@"静音 Windows 本机", @"靜音 Windows 本機", @"Mute Windows speakers"),
               ToggleWindowsMute, v.sound()->muteWindows(), v.sound()->listening(),
               v.sound()->muteError() ? tr(@"静音未生效", @"靜音未生效", @"Unable to mute") : nil);
      }
      auto selector = [&](NSString *label, NSString *key, NSRect frame) {
        auto b = control(label, nil, 0, frame);
        b.identifier = key;
        b.choices = [[NSMenu alloc] initWithTitle:label];
        b.choices.autoenablesItems = NO;
        b.tile = NO;
        b.action = @selector(panelPicker:);
        b.accessibilityRole = NSAccessibilityPopUpButtonRole;
        return b;
      };
      auto display = selector(tr(@"选择显示器", @"選擇顯示器", @"Choose display"), nil,
                              NSMakeRect(margin, y + 3, 185, 30));
      auto addDisplay = [&](NSString *title, QString id, bool all) {
        auto item = zpCommand(display.choices, title, @"display", self, @selector(pickDisplay:));
        item.tag = all;
        item.representedObject = id.toNSString();
        if (!v.fusion() && v.allScreens() == all && (all || v.selectedScreen() == id))
          item.state = NSControlStateValueOn;
      };
      int index = 0;
      for (const auto &m : v.monitors()) {
        const auto info = m.toMap();
        NSString *name = info.value("virtualOutput").toBool() || info.value("virtualScreen").toBool()
            ? tr(@"虚拟屏", @"虛擬螢幕", @"Virtual")
            : info.value("primary").toBool() ? tr(@"主屏", @"主螢幕", @"Primary")
                                               : tr(@"显示器", @"顯示器", @"Display");
        ++index;
        auto title = [NSString stringWithFormat:@"%@ %d   ·   %d × %d", name,
                       info.value("displayNumber", index).toInt(),
                       info.value("width").toInt(), info.value("height").toInt()];
        addDisplay(title, info.value("display").toString(), false);
      }
      if (index > 1)
        addDisplay(tr(@"全部显示器", @"所有顯示器", @"All displays"), {}, true);
      display.enabled = index && !secure && !v.paused() && (v.grants() & zeph::Desktop);
      auto sas = control(@"Ctrl+Alt+Del", @"keyboard", SendSas, NSMakeRect(margin + 193, y + 3, 153, 30));
      sas.enabled = v.canSendSas();
      y += 41;
      NSString *automatic = tr(@"自动", @"自動", @"Auto");
      auto addChoice = [&](ZephPanelButton *button, NSString *name, NSString *value, BOOL selected) {
        auto choice = zpCommand(button.choices, name, nil, self, @selector(pickPictureOption:));
        choice.identifier = button.identifier;
        choice.representedObject = value;
        if (selected) {
          button.title = button.accessibilityValue = name;
          choice.state = NSControlStateValueOn;
        }
      };
      auto picker = [&](NSInteger column, NSString *label, NSString *key,
                        NSArray<NSString *> *names, NSArray<NSString *> *values) {
        const CGFloat step = (body + 6) / 4;
        const auto x = margin + step * column;
        caption(root, label, NSMakeRect(x, y + 3, step, 18));
        auto button = selector(label, key, NSMakeRect(x, y + 24, step - 6, 29));
        auto selected = prefs.value(QString::fromNSString(key)).toString().toNSString();
        for (NSUInteger i = 0; i < values.count; ++i)
          addChoice(button, names[i], values[i], [selected isEqualToString:values[i]]);
        button.enabled = !secure;
      };
      picker(0, tr(@"帧率", @"幀率", @"FPS"), @"frameRate",
             @[automatic, @"30", @"60", @"120"], @[@"0", @"30", @"60", @"120"]);
      picker(1, tr(@"色度", @"色度", @"Chroma"), @"chroma",
             @[@"4:2:0", @"4:2:2", @"4:4:4"], @[@"420", @"422", @"444"]);
      picker(2, @"HDR", @"hdr", @[automatic, tr(@"开启", @"開啟", @"On"),
             tr(@"关闭", @"關閉", @"Off")], @[@"auto", @"on", @"off"]);
      picker(3, tr(@"编码", @"編碼", @"Codec"), @"codec",
             @[automatic, @"HEVC", @"H.264", @"VP8"], @[@"auto", @"hevc", @"avc", @"vp8"]);
      y += 55;
      if (hd) {
        auto label = tr(@"虚拟屏缩放", @"虛擬螢幕縮放", @"Virtual scale");
        auto scale = selector(label, @"hdScale", NSMakeRect(margin, y + 8, 185, 28));
        for (auto option : {0, 125, 150, 175, 200}) {
          auto value = option ? [NSString stringWithFormat:@"%d%%", option] : automatic;
          addChoice(scale, [NSString stringWithFormat:@"%@  %@", label, value],
                    [NSString stringWithFormat:@"%d", option], option == v.hdScale());
        }
      }
      self.transferButton = control(tr(@"传输队列", @"傳輸佇列", @"Transfers"), @"folder", TransferQueue,
              NSMakeRect(margin + (hd ? 193 : 0), y + 8, hd ? 153 : body, 28));
      [self refreshSummary];
      y += 42;
    }
  } else {
    caption(root, v.opening() ? tr(@"正在等待画面", @"正在等候畫面", @"Waiting for the host")
                              : tr(@"从这里连接你的 Windows 设备", @"從這裡連接你的 Windows 裝置",
                                   @"Connect to a Windows device"),
            NSMakeRect(margin, y, body, 18));
    y += 20;
  }
  if (v.connected() && !v.inBackground() && !v.secureDesktop()) {
    const auto clip = qobject_cast<DataControls *>(v.sharing())->clip();
    const auto offer = clip.value("finderOffer").toString();
    const auto job = clip.value("finderJob").toString();
    const bool copying = !job.isEmpty();
    const bool ready = clip.value("pastedFiles").toBool();
    const bool request = !copying && !ready && !offer.isEmpty();
    if (copying || request || ready || clip.value("copyFailed").toBool()) {
      separate();
      self.finderState = caption(root, @"", NSMakeRect(margin, y + 6, body - 160, 18));
      [self refreshSummary];
      auto title = copying ? tr(@"取消复制", @"取消複製", @"Cancel copy")
                 : request ? tr(@"准备在访达粘贴", @"準備在 Finder 貼上", @"Prepare for Finder")
                           : tr(@"查看文件", @"檢視檔案", @"Show files");
      auto action = control(title, copying ? @"xmark.circle" : @"doc.on.clipboard",
                            Transfer, NSMakeRect(width - margin - 152, y, 152, 30));
      if (copying || request) {
        action.identifier = (copying ? job : offer).toNSString();
        action.tag = copying;
        action.action = @selector(copyFromPanel:);
      }
      y += 34;
    }
  }
  if (v.trayAvailable()) {
    separate();
    auto content = [[ZephPanelCanvas alloc] initWithFrame:NSMakeRect(0, 0, body - 14, 60)];
    CGFloat top = 0;
    for (bool fallback : {false, true}) {
      int index = 0;
      for (auto i = v.trayItems().cbegin(); i != v.trayItems().cend(); ++i) {
        if (i->fallback != fallback)
          continue;
        if (!index) {
          auto title = fallback ? tr(@"其他隐藏窗口", @"其他隱藏視窗", @"Other hidden windows")
                                : tr(@"Windows 托盘", @"Windows 通知區", @"Windows system tray");
          caption(content, title, NSMakeRect(0, top, body - 16, 18));
          top += 21;
        }
        auto b = [[ZephPanelButton alloc] initWithFrame:
            NSMakeRect((index % 8) * 41, top + (index / 8) * 42, 38, 38)];
        b.title = @"";
        b.target = self;
        b.action = @selector(trayClick:);
        b.bezelStyle = NSBezelStyleRegularSquare;
        b.bordered = NO;
        b.imagePosition = NSImageOnly;
        b.imageScaling = NSImageScaleProportionallyDown;
        b.identifier = i.key().toNSString();
        b.toolTip = i->label.toNSString();
        [b setAccessibilityLabel:b.toolTip];
        auto image = i->image.isEmpty() ? nil : [[NSImage alloc] initWithData:i->image.toNSData()];
        image.size = NSMakeSize(26, 26);
        b.image = image ?: [NSImage imageWithSystemSymbolName:@"app.dashed" accessibilityDescription:b.toolTip];
        b.enabled = !v.openingTrayItem();
        auto context = [[NSMenu alloc] initWithTitle:b.toolTip];
        auto open = [context addItemWithTitle:tr(@"在融合中打开", @"在融合中打開", @"Open in Fusion")
                                        action:@selector(trayClick:) keyEquivalent:@""];
        open.target = self;
        open.representedObject = b.identifier;
        if (v.fusion() && (v.grants() & zeph::Desktop)) {
          auto show = [context addItemWithTitle:tr(@"查看 Windows 整屏", @"查看 Windows 桌面", @"Show desktop")
                                          action:@selector(goDesktop:) keyEquivalent:@""];
          show.target = self;
        }
        b.preferences = style;
        b.contextCommands = context;
        [content addSubview:b];
        ++index;
      }
      top += (index + 7) / 8 * 42;
    }
    if (!top) {
      caption(content, tr(@"暂无可用的 Windows 托盘图标", @"目前沒有 Windows 通知區圖示",
                          @"No Windows tray items available"), NSMakeRect(0, 0, body - 16, 20));
      top = 21;
    }
    const bool showMessage = v.trayFailed() || v.openingTrayItem();
    const auto trayHeight = MIN(130, top);
    if (y + trayHeight + (showMessage ? 20 : 0) > bodyLimit) {
      // The whole panel will scroll. Avoid trapping gestures inside a nested tray.
      self.scroll = nil;
      content.frame = NSMakeRect(margin, y, body - 14, top);
      [root addSubview:content];
      y += top;
    } else {
      const auto offset = self.scroll ? self.scroll.contentView.bounds.origin : NSZeroPoint;
      self.scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(margin, y, body, trayHeight)];
      self.scroll.hasVerticalScroller = YES;
      self.scroll.autohidesScrollers = YES;
      self.scroll.drawsBackground = NO;
      content.frame = NSMakeRect(0, 0, body - 14, top);
      self.scroll.documentView = content;
      [self.scroll.contentView scrollToPoint:offset];
      [root addSubview:self.scroll];
      y += trayHeight;
    }
    if (showMessage) {
      caption(root, v.trayFailed() ? tr(@"应用未响应，可切到整屏查看", @"應用未回應，可切到桌面查看",
                                         @"No response. Try desktop view.")
                                    : tr(@"正在打开…", @"正在開啟…", @"Opening…"),
              NSMakeRect(margin, y, body, 18));
      y += 20;
    }
  }
  auto workspaceButton = [&](const QVariantList &sets, const QString &device, NSRect frame) {
    auto label = device.isEmpty() && v.connected() && !v.fusion() ?
        tr(@"切到融合并恢复工作区", @"切到融合並還原工作區", @"Switch to Fusion and restore workspace") :
        tr(@"恢复工作区", @"還原工作區", @"Restore workspace");
    auto button = control(device.isEmpty() ? label : @"", @"rectangle.3.group", 0, frame);
    [button setAccessibilityLabel:label];
    button.toolTip = label;
    button.action = @selector(panelPicker:);
    button.choices = [[NSMenu alloc] initWithTitle:label];
    button.choices.autoenablesItems = NO;
    for (const auto &entry : sets) {
      const auto row = entry.toMap();
      auto name = row.value("name").toString().toNSString();
      auto choice = [[NSMenuItem alloc] initWithTitle:name action:@selector(chooseWorkspace:) keyEquivalent:@""];
      choice.identifier = device.toNSString();
      choice.representedObject = @{@"name":name, @"choice":row.value("choice").toString().toNSString()};
      choice.target = self;
      choice.toolTip = row.value("names").toStringList().join(" · ").toNSString();
      [button.choices addItem:choice];
    }
  };
  const auto progress = v.workspaceProgress();
  const auto saved = v.workspaces();
  if (!v.requestedApp().isEmpty() && !v.secureDesktop() && !v.inBackground()) {
    separate();
    NSString *title = v.requestedApp() == "@start"
        ? tr(@"Windows 开始", @"Windows 開始", @"Windows Start") : v.requestedApp().toNSString();
    caption(root, title, NSMakeRect(margin, y, body-100, 19), true);
    caption(root, tr(@"准备打开应用", @"準備打開應用程式", @"Preparing to open"),
            NSMakeRect(margin, y+20, body-100, 18));
    auto stop = control(tr(@"取消打开", @"取消開啟", @"Cancel"), @"xmark.circle", 0,
                        NSMakeRect(width - margin - 95, y + 3, 95, 30));
    stop.identifier = v.requestedApp().toNSString();
    stop.action = @selector(stopPendingApp:);
    y += 39;
  } else if (!progress.isEmpty() && !v.secureDesktop() && !v.inBackground()) {
    separate();
    const auto count = QString("%1/%2   ·   %3").arg(progress.value("done").toInt() + 1)
        .arg(progress.value("total").toInt()).arg(progress.value("app").toString());
    caption(root, progress.value("name").toString().toNSString(), NSMakeRect(margin, y, body-100, 19), true);
    caption(root, count.toNSString(), NSMakeRect(margin, y+20, body-100, 18));
    auto stop = control(tr(@"停止恢复", @"停止還原", @"Stop"), @"stop.circle", 0,
                        NSMakeRect(width - margin - 95, y + 3, 95, 30));
    stop.identifier = v.restoringWorkspace().toNSString();
    stop.action = @selector(stopWorkspace:);
    y += 39;
  } else if (!saved.isEmpty()) {
    separate();
    workspaceButton(saved, {}, NSMakeRect(margin, y, body, 32));
    y += 34;
  }
  const auto cards = v.menuDevices();
  if (!cards.isEmpty()) {
    separate();
    caption(root, tr(@"快速连接", @"快速連線", @"Quick connect"), NSMakeRect(margin, y, body, 18));
    y += 19;
    for (const auto &card : cards.mid(0, 3)) {
      const auto sets = v.workspaces(card.id);
      if (!sets.isEmpty())
        workspaceButton(sets, card.id, NSMakeRect(width - margin - 34, y, 34, 33));
      auto device = control(card.name.toNSString(), card.control ? @"desktopcomputer" : @"eye",
                            0, NSMakeRect(margin, y, sets.isEmpty() ? body : body - 40, 33));
      device.tile = NO;
      device.alignment = NSTextAlignmentLeft;
      if (card.hd && card.control && !card.desktop)
        device.title = [device.title stringByAppendingString:@"  ·  HD"];
      [device setAccessibilityLabel:device.title];
      device.identifier = card.id.toNSString();
      device.tag = (card.control ? 0 : 2) + int(card.desktop);
      device.action = @selector(quickConnect:);
      device.toolTip = card.control ? tr(@"直接控制", @"直接控制", @"Control")
                                    : tr(@"仅观看", @"僅觀看", @"Watch only");
      y += 36;
    }
  }
  if (!v.connected() && !v.opening()) {
    separate();
    control(tr(@"添加设备", @"加入裝置", @"Add device"), @"plus", AddDevice,
            NSMakeRect(margin, y, 169, 32)).enabled = v.canBrowseLan();
    control(tr(@"远程协助", @"遠端協助", @"Assistance"), @"person.2", Assistance,
            NSMakeRect(margin + 177, y, 169, 32));
    y += 36;
  }
  if (y > bodyLimit) {
    // Keep Home, Disconnect and Quit visible even on a small secondary screen.
    const CGFloat offset = self.panelBody ? self.panelBody.contentView.bounds.origin.y : 0.;
    auto clip = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, width, bodyLimit)];
    clip.hasVerticalScroller = YES;
    clip.drawsBackground = NO;
    clip.autohidesScrollers = YES;
    root.frame = NSMakeRect(0, 0, width, y);
    clip.documentView = root;
    self.panelBody = clip;
    root = [[ZephPanelCanvas alloc] initWithFrame:NSMakeRect(0, 0, width, self.panelHeightLimit)];
    [root addSubview:clip];
    [clip.contentView scrollToPoint:NSMakePoint(0, MIN(y - bodyLimit, MAX(0., offset)))];
    [clip reflectScrolledClipView:clip.contentView];
    y = bodyLimit;
  }
  separate();
  control(tr(@"主窗口", @"主視窗", @"Home"), @"macwindow", Home, NSMakeRect(margin, y, v.connected() || v.opening() ? 105 : 169, 32));
  if (v.connected())
    control(tr(@"断开连接", @"中斷連線", @"Disconnect"), @"bolt.slash", End,
            NSMakeRect(margin + 113, y, 127, 32));
  else if (v.opening())
    control(tr(@"取消连接", @"取消連線", @"Cancel"), @"xmark", CancelOpening,
            NSMakeRect(margin + 113, y, 127, 32));
  const int quitWidth = v.connected() || v.opening() ? 98 : 169;
  control(tr(@"退出", @"結束", @"Quit"), @"power", Exit,
          NSMakeRect(width - margin - quitWidth, y, quitWidth, 32));
  y += 48;
  root.frame = NSMakeRect(0, 0, width, y);
  root.appearance = zpAppearance(style);
  root.wantsLayer = YES;
  root.layer.backgroundColor = [zpBarFill(zpDarkAppearance(root)) colorWithAlphaComponent:1].CGColor;
  self.panel.contentViewController.view = root;
  self.panel.contentSize = root.frame.size;
}
@end
