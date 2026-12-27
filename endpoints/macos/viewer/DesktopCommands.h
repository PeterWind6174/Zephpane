// Commands in the desktop overlay share the normal Surface actions. Keep
// changing views, selecting quality and sending keys on their existing paths.
@implementation Surface (DesktopCommands)
- (void)showCommands:(NSMenu *)menu anchor:(NSButton *)anchor width:(CGFloat)width drawer:(BOOL)drawer {
  if (!self.floating || self.floating.hidden || self.collapsed ||
      [self.config[@"secureDesktop"] boolValue]) return;
  [self cancelHover];
  [self.dismiss invalidate];
  if (![anchor isKindOfClass:ZPChromeButton.class] || anchor.hidden) anchor = self.moreButton;
  if ([self.config[@"language"] isEqual:@"en"] && !drawer) width = MAX(width, 286.);
  auto popup = [ZPCommandPopup show:menu from:anchor in:self width:width
                             drawer:drawer toolbar:self.floating preferences:self.config];
  if (!popup) return;
  self.commandPopup = popup;
  ZPChromeButton *button = (ZPChromeButton *)anchor;
  button.menuOpen = YES;
  [button applyChromeStyle];
  __weak Surface *weak = self;
  __weak ZPChromeButton *source = button;
  popup.onDismiss = ^{
    Surface *s = weak;
    s.commandPopup = nil;
    source.menuOpen = NO;
    source.chromeHovered = NO;
    [source applyChromeStyle];
    [s showTools];
  };
}
- (void)pickScreenMenu:(NSMenuItem *)sender {
  NSArray *screens = self.config[@"screens"];
  NSString *display = sender.representedObject;
  const BOOL all = !display.length;
  if ([self.config[@"secureDesktop"] boolValue] || (!all && ![screens containsObject:display]) ||
      (all && screens.count < 2) || (all == [self.config[@"allScreens"] boolValue] &&
       (all || [display isEqual:self.config[@"display"]]))) return;
  emitJSON(@{@"type":@"view", @"kind":@"screen", @"display":display, @"all":@(all),
             @"epoch":self.meta[@"epoch"] ?: @0,
             @"viewerGeneration":self.config[@"viewerGeneration"] ?: @0});
}
- (void)openScreenMenu:(NSButton *)sender {
  NSArray<NSString *> *screens = self.config[@"screens"];
  if (!screens.count || [self.config[@"secureDesktop"] boolValue]) return;
  auto tr = [&](NSString *cn, NSString *tw, NSString *en) { return word(self.config, cn, tw, en); };
  auto menu = [[NSMenu alloc] initWithTitle:tr(@"选择显示器", @"選擇顯示器", @"Choose display")];
  zpHeading(menu, menu.title);
  BOOL all = [self.config[@"allScreens"] boolValue];
  for (NSString *key in screens) {
    BOOL virt = [self.config[@"virtualDisplays"] containsObject:key];
    NSString *label = screenName(self.config, key);
    NSDictionary *info = self.config[@"screenDetails"][key] ?: self.config[@"virtualInfo"][key];
    NSString *name = self.config[@"virtualInfo"][key][@"name"];
    if (name.length)
      label = [NSString stringWithFormat:@"%@ · %@", label, name];
    auto row = zpCommand(menu, label, virt ? @"display.2" : @"display", self, @selector(pickScreenMenu:));
    row.card = YES;
    row.representedObject = key;
    NSMutableArray *spec = [NSMutableArray array];
    if ([info[@"width"] intValue] && [info[@"height"] intValue])
      [spec addObject:[NSString stringWithFormat:@"%@ × %@", info[@"width"], info[@"height"]]];
    if ([info[@"hz"] intValue]) [spec addObject:[NSString stringWithFormat:@"%@ Hz", info[@"hz"]]];
    if (info[@"hdr"]) [spec addObject:[info[@"hdr"] boolValue] ? @"HDR" : @"SDR"];
    row.detail = [spec componentsJoinedByString:@"  ·  "];
    if (!all && [key isEqual:self.config[@"display"]]) row.state = NSControlStateValueOn;
    if ([self.config[@"virtualInfo"][key][@"fit"] boolValue])
      row.toolTip = tr(@"切换并匹配 Mac 比例", @"切換並符合 Mac 比例", @"Switch and match Mac aspect");
  }
  if (screens.count > 1) {
    auto multi = zpCommand(menu, tr(@"查看全部显示器", @"檢視所有顯示器", @"Show all displays"),
                           @"rectangle.on.rectangle", self, @selector(pickScreenMenu:));
    multi.representedObject = @"";
    multi.state = all ? NSControlStateValueOn : NSControlStateValueOff;
  }
  if ([self.config[@"canArrangeScreens"] boolValue])
    zpCommand(menu, tr(@"屏幕排列…", @"螢幕排列…", @"Display layout…"), @"rectangle.split.2x1", self,
              @selector(desktopDestination:)).representedObject = @"routes";
  if ([self.config[@"desktopMatchAvailable"] boolValue]) {
    [menu addItem:NSMenuItem.separatorItem];
    const bool matched = [self.config[@"desktopMatched"] boolValue] || [self.config[@"desktopRestorePending"] boolValue];
    zpCommand(menu, matched ? tr(@"还原 Windows 分辨率", @"還原 Windows 解析度", @"Restore Windows resolution")
                            : tr(@"匹配 Mac 比例", @"符合 Mac 比例", @"Match Mac aspect"),
              @"aspectratio", self, @selector(toggleAspect:)).state = matched;
  }
  [self showCommands:menu anchor:sender width:336 drawer:NO];
}
- (void)selectFusion:(NSMenuItem *)item {
  if (![self.config[@"canFusion"] boolValue] || [self.config[@"secureDesktop"] boolValue]) return;
  emitJSON(@{@"type":@"view", @"kind":item.representedObject,
             @"epoch":self.meta[@"epoch"] ?: @0,
             @"viewerGeneration":self.config[@"viewerGeneration"] ?: @0});
}
- (void)openModeMenu:(NSButton *)sender {
  if ([self.config[@"secureDesktop"] boolValue]) {
    [self toggleFusion:sender];
    return;
  }
  auto tr = [&](NSString *cn, NSString *tw, NSString *en) { return word(self.config, cn, tw, en); };
  auto menu = [[NSMenu alloc] initWithTitle:tr(@"切换视图", @"切換檢視", @"Switch view")];
  zpHeading(menu, menu.title);
  if ([self.config[@"preview"] boolValue]) {
    zpCommand(menu, tr(@"回到融合窗口", @"返回融合視窗", @"Back to Fusion"), @"macwindow.on.rectangle",
              self, @selector(toggleFusion:)).enabled = [self.config[@"canFusion"] boolValue];
  } else {
    auto standard = zpCommand(menu, tr(@"标准融合", @"標準融合", @"Standard Fusion"),
                               @"macwindow", self, @selector(selectFusion:));
    standard.enabled = [self.config[@"canFusion"] boolValue];
    standard.representedObject = @"standard";
    zpCommand(menu, tr(@"整屏", @"整個桌面", @"Desktop"), @"display", nil, nullptr).state = NSControlStateValueOn;
    auto hd = zpCommand(menu, tr(@"高清融合", @"高畫質融合", @"HD Fusion"), @"rectangle.on.rectangle",
                         self, @selector(selectFusion:));
    hd.enabled = [self.config[@"canHdFusion"] boolValue];
    hd.representedObject = @"hd";
    if (!hd.enabled)
      hd.toolTip = tr(@"需要本人控制和窗口布局权限", @"需要本人控制及視窗配置權限",
                      @"Requires personal control and layout permission");
  }
  [menu addItem:NSMenuItem.separatorItem];
  zpCommand(menu, tr(@"选择显示器", @"選擇顯示器", @"Choose display"), @"display.2",
            self, @selector(openScreenMenu:)).enabled = [self.config[@"screens"] count] > 0;
  const bool pixel = self.desktopPixels || self.zoom != 1.;
  zpCommand(menu, tr(@"适配窗口大小", @"符合視窗大小", @"Fit to window"), @"arrow.down.right.and.arrow.up.left",
            self, @selector(resetZoom:)).state = !pixel;
  zpCommand(menu, tr(@"1:1 原始像素", @"1:1 原始像素", @"1:1 Actual pixels"), @"1.magnifyingglass",
            self, @selector(actualPixels:)).state = pixel;
  [self showCommands:menu anchor:sender width:218 drawer:NO];
}
- (void)openKeyboardMenu:(NSButton *)sender {
  if (self.window.isKeyWindow && self.window.firstResponder != self)
    [self.window makeFirstResponder:self];
  auto tr = [&](NSString *cn, NSString *tw, NSString *en) { return word(self.config, cn, tw, en); };
  auto menu = [[NSMenu alloc] initWithTitle:tr(@"键盘与输入法", @"鍵盤與輸入法", @"Keyboard & input")];
  auto add = [&](DeskKey key, NSString *name, NSString *icon, NSString *hint = nil) {
    auto item = zpCommand(menu, name, icon, self, @selector(desktopKey:));
    item.tag = NSInteger(key);
    item.hint = hint;
    item.enabled = [self validateMenuItem:item];
    if ([self desktopKeyOverride] == DeskKey::Default) {
      bool windows = [self.config[@"desktopIme"] isEqual:@"windows"];
      if ((key == DeskKey::Mac && !windows) || (key == DeskKey::Windows && windows) ||
          (key == DeskKey::Raw && [self.config[@"rawKeys"] boolValue]))
        item.state = NSControlStateValueOn;
    }
  };
  zpHeading(menu, tr(@"本次输入法", @"本次輸入法", @"Input for this session"));
  add(DeskKey::Mac, tr(@"macOS 输入法", @"macOS 輸入法", @"macOS input"), @"keyboard");
  add(DeskKey::Windows, tr(@"Windows 输入法", @"Windows 輸入法", @"Windows input"), @"keyboard");
  add(DeskKey::Raw, tr(@"临时直通普通按键", @"暫時直通一般按鍵", @"Pass through keystrokes"), @"arrow.right");
  add(DeskKey::Default, tr(@"释放按键并恢复默认", @"釋放按鍵並還原預設", @"Release and reset keys"),
      @"arrow.counterclockwise", @"⌃⌥ Esc");
  [menu addItem:NSMenuItem.separatorItem];
  zpHeading(menu, tr(@"发送到 Windows", @"傳送至 Windows", @"Send to Windows"));
  add(DeskKey::Switch, tr(@"切换应用", @"切換應用程式", @"Switch apps"), @"command", @"Alt + Tab");
  add(DeskKey::Tasks, tr(@"任务视图", @"工作檢視", @"Task view"), @"command", @"Win + Tab");
  add(DeskKey::Start, tr(@"打开开始", @"開啟開始", @"Open Start"), @"command", @"Ctrl + Esc");
  [menu addItem:NSMenuItem.separatorItem];
  zpCommand(menu, tr(@"键鼠与快捷键", @"鍵鼠與快速鍵", @"Keyboard & shortcuts"), @"slider.horizontal.3",
            self, @selector(desktopDestination:)).representedObject = @"keyboard";
  [self showCommands:menu anchor:sender width:260 drawer:NO];
}
- (void)pickQuality:(NSMenuItem *)item {
  if (![self.config[@"pictureMenu"] boolValue] || [self.config[@"secureDesktop"] boolValue]) return;
  emitJSON(@{@"type":@"pictureOption", @"key":item.identifier, @"value":item.representedObject,
             @"epoch":self.meta[@"epoch"] ?: @0,
             @"viewerGeneration":self.config[@"viewerGeneration"] ?: @0});
}
- (NSMenu *)qualityCommands {
  auto tr = [&](NSString *cn, NSString *tw, NSString *en) { return word(self.config, cn, tw, en); };
  auto menu = [[NSMenu alloc] initWithTitle:tr(@"画质与性能", @"畫質與效能", @"Picture & performance")];
  auto group = [&](NSString *title, NSString *key, NSString *symbol, NSArray *names, NSArray *values) {
    auto entry = zpCommand(menu, title, symbol, nil, nullptr);
    entry.submenu = [[NSMenu alloc] initWithTitle:title];
    for (NSUInteger i = 0; i < values.count; ++i) {
      auto choice = zpCommand(entry.submenu, names[i], nil, self,
          [key isEqual:@"quality"] ? @selector(pickPicture:) : @selector(pickQuality:));
      choice.representedObject = values[i];
      choice.identifier = key;
      if ([[self.config[key] description] isEqual:values[i]]) {
        choice.state = NSControlStateValueOn;
        entry.detail = names[i];
      }
    }
  };
  NSString *automatic = tr(@"自动", @"自動", @"Auto");
  zpHeading(menu, tr(@"画面设置", @"畫面設定", @"Picture settings"));
  NSMenu *profiles = [NSMenu new];
  zeph::addPictureMenu(profiles, self.config[@"language"], self.config[@"quality"], self, @selector(pickPicture:));
  auto presets = profiles.itemArray.firstObject.submenu.itemArray;
  group(tr(@"画质预设", @"畫質預設", @"Quality preset"), @"quality", @"speedometer",
        [presets valueForKey:@"title"], [presets valueForKey:@"representedObject"]);
  group(tr(@"编码", @"編碼", @"Codec"), @"codec", @"film",
        @[automatic, @"H.264", @"HEVC", @"VP8"], @[@"auto", @"avc", @"hevc", @"vp8"]);
  group(tr(@"帧率", @"影格率", @"Frame rate"), @"frameRate", @"timer",
        @[automatic, @"30 fps", @"60 fps", @"120 fps"], @[@"0", @"30", @"60", @"120"]);
  group(tr(@"色度采样", @"色度取樣", @"Chroma"), @"chroma", @"paintpalette",
        @[@"4:2:0", @"4:2:2", @"4:4:4"], @[@"420", @"422", @"444"]);
  group(@"HDR", @"hdr", @"sun.max", @[automatic, tr(@"开启", @"開啟", @"On"), tr(@"关闭", @"關閉", @"Off")],
        @[@"auto", @"on", @"off"]);
  [menu addItem:NSMenuItem.separatorItem];
  zpHeading(menu, tr(@"实际画面", @"實際畫面", @"Current picture"));
  auto detail = zpCommand(menu, tr(@"详细诊断", @"詳細診斷", @"Diagnostics"), @"waveform.path.ecg",
                          self, @selector(desktopDestination:));
  detail.representedObject = @"details";
  detail.detail = self.metrics[@"codec"];
  return menu;
}
- (void)openQualityMenu:(NSButton *)sender {
  if ([self.config[@"pictureMenu"] boolValue])
    [self showCommands:[self qualityCommands] anchor:sender width:440 drawer:YES];
}
- (void)openTools:(id)sender {
  if ([self.config[@"secureDesktop"] boolValue]) return;
  if (self.window.isKeyWindow && self.window.firstResponder != self)
    [self.window makeFirstResponder:self];
  auto tr = [&](NSString *zh, NSString *tw, NSString *en) { return word(self.config, zh, tw, en); };
  auto root = [[NSMenu alloc] initWithTitle:tr(@"更多操作", @"更多操作", @"More actions")];
  NSMenu *menu = root;
  auto group = [&](NSString *title, NSString *symbol) {
    auto parent = zpCommand(root, title, symbol, nil, nullptr);
    menu = parent.submenu = [[NSMenu alloc] initWithTitle:title];
  };
  auto destination = [&](NSString *target, NSString *title, NSString *symbol) {
    auto row = zpCommand(menu, title, symbol, self, @selector(desktopDestination:));
    row.representedObject = target;
  };
  auto item = [&](NSInteger tag, NSString *title, NSString *symbol) {
    auto opt = zpCommand(menu, title, symbol, self, @selector(toolsAction:));
    opt.tag = tag;
    return opt;
  };
  item(0, tr(@"返回主窗口", @"返回主視窗", @"Main window"), @"sidebar.left");
  auto start = zpCommand(menu, tr(@"Windows 开始菜单", @"Windows 開始功能表", @"Windows Start"),
                          @"square.grid.2x2", self, @selector(desktopKey:));
  start.tag = NSInteger(DeskKey::Start);
  start.enabled = [self validateMenuItem:start];
  zpCommand(menu, tr(@"键盘与输入法", @"鍵盤與輸入法", @"Keyboard & input"), @"keyboard",
            self, @selector(openKeyboardMenu:));
  if (self.modeButton.hidden)
    zpCommand(menu, tr(@"切换视图", @"切換檢視", @"Switch view"), @"macwindow", self, @selector(openModeMenu:));
  zpCommand(menu, tr(@"切换显示器", @"切換顯示器", @"Choose display"), @"display",
            self, @selector(openScreenMenu:)).enabled = [self.config[@"screens"] count] > 0;
  group(tr(@"显示与缩放", @"顯示與縮放", @"Display & scaling"), @"aspectratio");
  bool actual = self.desktopPixels || self.zoom != 1.;
  zpCommand(menu, tr(@"适配窗口", @"符合視窗", @"Fit to window"), @"rectangle", self, @selector(resetZoom:)).state = !actual;
  zpCommand(menu, tr(@"1:1 原始像素", @"1:1 原始像素", @"1:1 Actual pixels"), @"1.magnifyingglass",
            self, @selector(actualPixels:)).state = actual;
  if ([self.config[@"desktopMatchAvailable"] boolValue]) {
    const BOOL matched = [self.config[@"desktopMatched"] boolValue] || [self.config[@"desktopRestorePending"] boolValue];
    item(28, tr(@"保持原分辨率", @"保留原解析度", @"Original resolution"), @"display").state = !matched;
    item(29, tr(@"匹配 Mac 比例", @"符合 Mac 比例", @"Match Mac aspect"), @"aspectratio").state = matched;
  }
  if ([self.config[@"canArrangeScreens"] boolValue])
    destination(@"routes", tr(@"屏幕排列…", @"螢幕排列…", @"Display layout…"), @"rectangle.split.2x1");
  destination(@"display", tr(@"显示器与缩放设置", @"顯示器與縮放設定", @"Display settings"), @"gearshape");
  menu = root;
  item(22, (self.window.styleMask & NSWindowStyleMaskFullScreen)
      ? tr(@"退出全屏", @"離開全螢幕", @"Exit full screen") : tr(@"进入全屏", @"進入全螢幕", @"Enter full screen"),
      @"arrow.up.left.and.arrow.down.right");
  [root addItem:NSMenuItem.separatorItem];
  zpCommand(menu, tr(@"画质与帧率", @"畫質與影格率", @"Picture & frame rate"), @"speedometer",
            self, @selector(openQualityMenu:)).enabled = [self.config[@"pictureMenu"] boolValue];
  group(tr(@"文件与剪贴板", @"檔案與剪貼簿", @"Files & clipboard"), @"folder");
  item(4, tr(@"文件", @"檔案", @"Files"), @"folder");
  destination(@"queue", tr(@"传输队列", @"傳輸佇列", @"Transfer queue"), @"arrow.up.arrow.down");
  destination(@"clipboard", tr(@"剪贴板", @"剪貼簿", @"Clipboard"), @"doc.on.clipboard");
  menu = root;
  if ([self.config[@"systemSound"] boolValue]) {
    group(tr(@"声音设置", @"音訊設定", @"Sound"), @"speaker.wave.2");
    BOOL listening = [self.config[@"listening"] boolValue];
    item(25, tr(@"在 Mac 播放声音", @"在 Mac 播放音訊", @"Play audio on Mac"), @"speaker.wave.2").state = listening;
    if (listening)
      item(26, [self.config[@"muteError"] boolValue]
          ? tr(@"本机静音未生效", @"本機靜音未生效", @"Speaker mute unavailable")
          : tr(@"静音 Windows 本机", @"靜音 Windows 本機", @"Mute Windows speakers"),
          @"speaker.slash").state = [self.config[@"muteWindows"] boolValue];
    destination(@"sound", tr(@"更多声音设置", @"更多音訊設定", @"More sound settings"), @"slider.horizontal.3");
    menu = root;
  }
  destination(@"panel", tr(@"快捷面板与 Windows 托盘", @"快速面板與 Windows 通知區", @"Quick panel & Windows tray"), @"menubar.rectangle");
  destination(@"details", tr(@"连接诊断", @"連線診斷", @"Connection details"), @"waveform.path.ecg");
  item(7, tr(@"连接体检", @"連線檢查", @"Connection check"), @"stethoscope");
  item(2, @"AI Agent", @"cpu");
  auto privacy = item(27, tr(@"Windows 隐私屏", @"Windows 隱私螢幕", @"Windows privacy screen"), @"shield");
  privacy.enabled = [self.config[@"privacyAvailable"] boolValue];
  privacy.toolTip = self.config[@"privacyReason"];
  privacy.state = [self.config[@"privacyOn"] boolValue];
  if ([self.config[@"sas"] boolValue])
    item(24, tr(@"发送 Ctrl+Alt+Del", @"傳送 Ctrl+Alt+Del", @"Send Ctrl+Alt+Del"), @"keyboard");
  [root addItem:NSMenuItem.separatorItem];
  item(30, self.desktopBanner.hidden ? tr(@"显示状态条", @"顯示狀態列", @"Show status bar")
                                    : tr(@"隐藏状态条", @"隱藏狀態列", @"Hide status bar"), @"chart.xyaxis.line");
  item(20, self.bottom ? tr(@"浮栏放到顶部", @"浮動列置於頂部", @"Toolbar at top")
                      : tr(@"浮栏放到底部", @"浮動列置於底部", @"Toolbar at bottom"),
      self.bottom ? @"rectangle.topthird.inset.filled" : @"rectangle.bottomthird.inset.filled");
  item(21, self.pinned ? tr(@"取消固定浮栏", @"取消固定浮動列", @"Unpin toolbar")
                      : tr(@"固定浮栏", @"固定浮動列", @"Pin toolbar"), self.pinned ? @"pin.slash" : @"pin");
  item(31, tr(@"折叠控制条", @"收合控制列", @"Collapse controls"), self.bottom ? @"chevron.down" : @"chevron.up");
  if ([self.config[@"canHoldInput"] boolValue]) {
    if ([self.config[@"inputHeld"] boolValue])
      destination(@"resumeInput", tr(@"恢复控制", @"恢復控制", @"Resume control"), @"play");
    else
      destination(@"pauseInput", tr(@"暂停操作", @"暫停操作", @"Pause input"), @"pause");
  }
  [root addItem:NSMenuItem.separatorItem];
  if ([self.config[@"filesOnlyAvailable"] boolValue])
    destination(@"filesOnly", tr(@"仅保留文件与端口转发", @"僅保留檔案和連接埠轉送", @"Keep only files and ports"), @"folder.badge.gearshape");
  item(23, [self.config[@"preview"] boolValue]
      ? tr(@"收起临时桌面", @"收起臨時桌面", @"Hide preview")
      : tr(@"断开连接", @"中斷連線", @"Disconnect"), @"bolt.slash").destructive = YES;
  [self showCommands:root anchor:self.moreButton width:254 drawer:NO];
}
@end
