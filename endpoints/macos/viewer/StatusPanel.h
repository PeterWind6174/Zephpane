// AppKit only. The status item retains its full command menu on right-click.
@interface ZephPanelCanvas : NSView
@end
@implementation ZephPanelCanvas
- (BOOL)isFlipped { return YES; }
@end

@interface ZephMenu (Panel)
- (void)togglePanel:(NSStatusBarButton *)source;
- (void)presentPanel:(NSView *)source anchor:(NSRect)anchor;
- (void)refreshPanel;
- (void)refreshSummary;
- (void)drawPanel;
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
  self.pictureLabel.stringValue = picture.toNSString();
  self.pictureLabel.toolTip = self.pictureLabel.stringValue;
  self.summary.stringValue = line.toNSString();
  self.summary.toolTip = self.summary.stringValue;
}
- (void)refreshPanel {
  if (self.panel.shown && self.shell && !NSEvent.pressedMouseButtons)
    [self drawPanel];
}
- (void)panelAction:(NSButton *)sender {
  auto shell = self.shell;
  if (!shell)
    return;
  const int command = int(sender.tag);
  if (command == MoreActions) {
    [self.commandMenu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, NSMaxY(sender.bounds))
                                        inView:sender];
    [self.panel performClose:nil];
    return;
  }
  if (command == ToggleAudio || command == ToggleWindowsMute || command == TogglePrivacy) {
    // A click is only a request. Do not claim the physical display is
    // covered until the host has confirmed all monitors and its exit key.
    if (command == TogglePrivacy)
      sender.state = shell->viewer().privacyOn() ? NSControlStateValueOn : NSControlStateValueOff;
    shell->invoke(command);
    [self refreshPanel];
    return;
  }
  [self.panel performClose:nil];
  QTimer::singleShot(0, shell, [shell, command] { shell->invoke(command); });
}
- (void)pickPictureOption:(NSPopUpButton *)sender {
  if (!self.shell || !sender.selectedItem)
    return;
  const auto key = QString::fromNSString(sender.identifier);
  const auto value = QString::fromNSString(sender.selectedItem.representedObject);
  auto &viewer = self.shell->viewer();
  const auto selected = (key == "hdScale" ? QString::number(viewer.hdScale()) :
                         viewer.preferences().value(key).toString()).toNSString();
  [sender selectItemAtIndex:[sender indexOfItemWithRepresentedObject:selected]];
  if (key == "hdScale")
    viewer.setHdScale(value.toInt());
  else
    viewer.requestPictureSetting(key, value);
}
- (void)chooseHD:(NSButton *)sender {
  if (auto *shell = self.shell) {
    [self.panel performClose:nil];
    QTimer::singleShot(0, shell, [shell] {
      auto &v = shell->viewer();
      if (v.connected() && !v.secureDesktop())
        v.planFusion(!v.fusion());
    });
  }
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
  const CGFloat width = 356, margin = 15, body = width - 2 * margin;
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
    NSButton *b = [NSButton buttonWithTitle:title target:self action:@selector(panelAction:)];
    b.bezelStyle = NSBezelStyleRounded;
    b.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    b.image = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:nil];
    b.imagePosition = title.length ? NSImageLeading : NSImageOnly;
    b.imageScaling = NSImageScaleProportionallyDown;
    b.frame = frame;
    b.tag = command;
    [root addSubview:b];
    return b;
  };
  CGFloat y = 14;
  auto separate = [&] {
    auto separator = [[NSBox alloc] initWithFrame:NSMakeRect(margin, y + 7, body, 1)];
    separator.boxType = NSBoxSeparator;
    [root addSubview:separator];
    y += 17;
  };
  NSString *status = v.connected() ? v.deviceName().toNSString()
      : v.opening() ? tr(@"正在连接…", @"正在連線…", @"Connecting…") : @"Zephpane";
  auto state = caption(root, @"●", NSMakeRect(margin, y + 1, 14, 18));
  state.textColor = v.connected() ? (v.paused() ? NSColor.systemOrangeColor : NSColor.systemGreenColor)
                                  : NSColor.tertiaryLabelColor;
  caption(root, status, NSMakeRect(margin + 16, y, body - 137, 21), true);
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
  y += 24;
  self.summary = nil;
  self.pictureLabel = nil;
  if (v.connected()) {
    self.summary = caption(root, @"", NSMakeRect(margin, y, body, 18));
    y += 20;
    if (!v.inBackground()) {
      self.pictureLabel = caption(root, @"", NSMakeRect(margin, y, body, 18));
      y += 19;
    }
    [self refreshSummary];
    if (!v.hdIssue().isEmpty()) {
      auto warning = caption(root, v.hdIssue().toNSString(), NSMakeRect(margin, y, body, 18));
      warning.textColor = NSColor.systemOrangeColor;
      warning.toolTip = warning.stringValue;
      y += 20;
    }
    const bool available = v.privacyAvailable();
    const auto reason = v.privacyReason();
    auto privacy = [NSButton checkboxWithTitle:
        tr(@"Windows 隐私屏", @"Windows 隱私螢幕", @"Windows privacy screen")
                                         target:self action:@selector(panelAction:)];
    privacy.tag = TogglePrivacy;
    privacy.state = v.privacyOn() ? NSControlStateValueOn : NSControlStateValueOff;
    privacy.enabled = available;
    privacy.font = [NSFont systemFontOfSize:12];
    privacy.frame = NSMakeRect(margin, y, 178, 24);
    privacy.toolTip = reason.isEmpty() ? tr(@"遮挡 Windows 物理屏，断开自动关闭",
                                     @"遮蔽 Windows 實體螢幕，中斷時關閉",
                                     @"Cover physical displays until disconnect")
                                : reason.toNSString();
    [root addSubview:privacy];
    auto hint = caption(root, reason.isEmpty() || v.privacyOn() ?
        tr(@"本机退出  Ctrl+Alt+P", @"本機退出  Ctrl+Alt+P", @"Exit  Ctrl+Alt+P") : privacy.toolTip,
        NSMakeRect(margin + 181, y + 4, body - 179, 18));
    hint.toolTip = privacy.toolTip;
    if (available && !reason.isEmpty() && !v.privacyOn())
      hint.textColor = NSColor.systemOrangeColor;
    y += 26;
    if (v.inBackground()) {
      control(tr(@"返回画面", @"返回畫面", @"Return to screen"), @"display", BringBack,
              NSMakeRect(margin - 4, y, body + 8, 32));
      y += 32;
    } else {
      auto mode = control(v.fusion() ? tr(@"切到整屏", @"切到整個桌面", @"To desktop")
                                     : tr(@"切到融合", @"切到融合", @"To Fusion"),
                          v.fusion() ? @"display" : @"macwindow.on.rectangle", ToggleMode,
                          NSMakeRect(margin - 4, y, 158, 32));
      mode.enabled = !v.secureDesktop() &&
                      (v.grants() & (v.fusion() ? zeph::Desktop : zeph::Fusion));
      auto sas = control(@"Ctrl+Alt+Del", @"keyboard", SendSas, NSMakeRect(margin + 154, y, 176, 32));
      sas.enabled = v.canSendSas();
      y += 33;
      if (v.sound()->personal()) {
        auto check = [&](NSString *title, int command, CGFloat x, CGFloat w, bool on) {
          auto box = [NSButton checkboxWithTitle:title target:self action:@selector(panelAction:)];
          box.font = [NSFont systemFontOfSize:12];
          box.tag = command;
          box.frame = NSMakeRect(x, y, w, 24);
          box.state = on ? NSControlStateValueOn : NSControlStateValueOff;
          [root addSubview:box];
          return box;
        };
        check(tr(@"Mac 播放声音", @"Mac 播放聲音", @"Play on Mac"), ToggleAudio,
              margin, 150, v.sound()->listening());
        auto mute = check(tr(@"Windows 本机静音", @"Windows 本機靜音", @"Mute Windows"),
                          ToggleWindowsMute, margin + 158, 168, v.sound()->muteWindows());
        mute.enabled = v.sound()->listening();
        if (v.sound()->muteError()) {
          mute.contentTintColor = NSColor.systemOrangeColor;
          mute.toolTip = tr(@"静音未生效", @"靜音未生效", @"Unable to mute");
        }
        y += 26;
      }
      const auto prefs = v.preferences();
      NSString *automatic = tr(@"自动", @"自動", @"Auto");
      auto picker = [&](NSInteger column, NSString *label, NSString *key,
                        NSArray<NSString *> *names, NSArray<NSString *> *values) {
        const CGFloat step = (body + 6) / 4;
        const auto x = margin + step * column;
        caption(root, label, NSMakeRect(x, y + 3, step, 18));
        auto button = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(x - 3, y + 22, step, 23)
                                                pullsDown:NO];
        button.controlSize = NSControlSizeSmall;
        button.font = [NSFont systemFontOfSize:12];
        [button addItemsWithTitles:names];
        auto selected = prefs.value(QString::fromNSString(key)).toString().toNSString();
        for (NSUInteger i = 0; i < values.count; ++i) {
          [button itemAtIndex:i].representedObject = values[i];
          if ([selected isEqualToString:values[i]])
            [button selectItemAtIndex:i];
        }
        button.identifier = key;
        button.target = self;
        button.action = @selector(pickPictureOption:);
        button.enabled = !v.secureDesktop();
        [button setAccessibilityLabel:label];
        [root addSubview:button];
      };
      picker(0, tr(@"帧率", @"幀率", @"FPS"), @"frameRate",
             @[automatic, @"30", @"60", @"120"], @[@"0", @"30", @"60", @"120"]);
      picker(1, tr(@"色度", @"色度", @"Chroma"), @"chroma",
             @[@"4:2:0", @"4:2:2", @"4:4:4"], @[@"420", @"422", @"444"]);
      picker(2, @"HDR", @"hdr", @[automatic, tr(@"开启", @"開啟", @"On"),
             tr(@"关闭", @"關閉", @"Off")], @[@"auto", @"on", @"off"]);
      picker(3, tr(@"编码", @"編碼", @"Codec"), @"codec",
             @[automatic, @"HEVC", @"H.264", @"VP8"], @[@"auto", @"hevc", @"avc", @"vp8"]);
      y += 47;
      if (v.personalControl() && !v.secureDesktop() &&
          zeph::granted(v.grants(), zeph::Layout | zeph::Fusion)) {
        auto hd = control(tr(@"高清融合…", @"高畫質融合…", @"HD Fusion…"),
                          @"rectangle.on.rectangle", 0, NSMakeRect(margin - 4, y + 8, 160, 32));
        hd.action = @selector(chooseHD:);
        auto scale = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(margin + 168, y + 10, 154, 26)
                                               pullsDown:NO];
        auto label = tr(@"虚拟屏缩放", @"虛擬螢幕縮放", @"Scale");
        for (auto option : {0, 150, 200}) {
          auto value = option ? [NSString stringWithFormat:@"%d%%", option] : automatic;
          [scale addItemWithTitle:[NSString stringWithFormat:@"%@  %@", label, value]];
          scale.lastItem.representedObject = [NSString stringWithFormat:@"%d", option];
          if (option == v.hdScale())
            [scale selectItem:scale.lastItem];
        }
        scale.identifier = @"hdScale";
        scale.target = self;
        scale.action = @selector(pickPictureOption:);
        [scale setAccessibilityLabel:label];
        [root addSubview:scale];
        y += 48;
      }
    }
  } else {
    caption(root, v.opening() ? tr(@"正在等待画面", @"正在等候畫面", @"Waiting for the host")
                              : tr(@"从这里连接你的 Windows 设备", @"從這裡連接你的 Windows 裝置",
                                   @"Connect to a Windows device"),
            NSMakeRect(margin, y, body, 18));
    y += 20;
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
        NSButton *b = [NSButton buttonWithTitle:@"" target:self action:@selector(trayClick:)];
        b.frame = NSMakeRect((index % 7) * 44, top + (index / 7) * 42, 38, 38);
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
        b.menu = context;
        [content addSubview:b];
        ++index;
      }
      top += (index + 6) / 7 * 42;
    }
    if (!top) {
      caption(content, tr(@"暂无可用的 Windows 托盘图标", @"目前沒有 Windows 通知區圖示",
                          @"No Windows tray items available"), NSMakeRect(0, 0, body - 16, 20));
      top = 21;
    }
    const auto offset = self.scroll ? self.scroll.contentView.bounds.origin : NSZeroPoint;
    self.scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(margin, y, body, MIN(178, top))];
    self.scroll.hasVerticalScroller = YES;
    self.scroll.autohidesScrollers = YES;
    self.scroll.drawsBackground = NO;
    content.frame = NSMakeRect(0, 0, body - 14, top);
    self.scroll.documentView = content;
    [self.scroll.contentView scrollToPoint:offset];
    [root addSubview:self.scroll];
    y += self.scroll.frame.size.height;
    if (v.trayFailed() || v.openingTrayItem()) {
      caption(root, v.trayFailed() ? tr(@"应用未响应，可切到整屏查看", @"應用未回應，可切到桌面查看",
                                         @"No response. Try desktop view.")
                                    : tr(@"正在打开…", @"正在開啟…", @"Opening…"),
              NSMakeRect(margin, y, body, 18));
      y += 20;
    }
  }
  const auto cards = v.menuDevices();
  if (!cards.isEmpty()) {
    separate();
    caption(root, tr(@"我的设备", @"我的裝置", @"My devices"), NSMakeRect(margin, y, body, 18));
    y += 19;
    for (const auto &card : cards.mid(0, 3)) {
      auto device = control(card.name.toNSString(), card.control ? @"desktopcomputer" : @"eye",
                            0, NSMakeRect(margin - 4, y, body + 8, 30));
      if (card.hd && card.control && !card.desktop)
        device.title = [device.title stringByAppendingString:@"  ·  HD"];
      device.identifier = card.id.toNSString();
      device.tag = (card.control ? 0 : 2) + int(card.desktop);
      device.action = @selector(quickConnect:);
      device.toolTip = card.control ? tr(@"直接控制", @"直接控制", @"Control")
                                    : tr(@"仅观看", @"僅觀看", @"Watch only");
      y += 30;
    }
  }
  separate();
  control(tr(@"主窗口", @"主視窗", @"Home"), @"macwindow", Home, NSMakeRect(margin - 4, y, 110, 32));
  if (v.connected())
    control(tr(@"断开连接", @"中斷連線", @"Disconnect"), @"bolt.slash", End,
            NSMakeRect(margin + 106, y, 124, 32));
  else if (v.opening())
    control(tr(@"取消连接", @"取消連線", @"Cancel"), @"xmark", CancelOpening,
            NSMakeRect(margin + 106, y, 124, 32));
  control(tr(@"退出", @"結束", @"Quit"), @"power", Exit, NSMakeRect(margin + 230, y, 100, 32));
  y += 42;
  root.frame = NSMakeRect(0, 0, width, y);
  self.panel.contentViewController.view = root;
  self.panel.contentSize = root.frame.size;
}
@end
