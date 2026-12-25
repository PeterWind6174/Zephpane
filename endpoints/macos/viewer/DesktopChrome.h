// Surface desktop-only AppKit controls. Styled to match prototype/Zephpane.html
// (.desktopbar, .floatbar, .folded-bar) and the Windows sharing floating bar.
typedef NS_ENUM(NSInteger, ZPChromeRole) {
  ZPChromeRoleQuiet = 0,
  ZPChromeRoleInk = 1,
  ZPChromeRoleDanger = 2,
};

@interface ZPChromeButton : NSButton
@property(nonatomic) ZPChromeRole chromeRole;
@property(nonatomic) BOOL chromeActive, chromeHovered, menuOpen;
@property(nonatomic, copy) NSDictionary *preferences;
- (void)applyChromeStyle;
@end

@implementation ZPChromeButton {
  NSTrackingArea *_hoverArea;
}
- (instancetype)initWithFrame:(NSRect)frame {
  if (!(self = [super initWithFrame:frame])) return nil;
  self.title = @"";
  self.bordered = NO;
  self.wantsLayer = YES;
  self.layer.cornerRadius = 9;
  self.layer.masksToBounds = YES;
  self.font = [NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
  return self;
}
// AppKit's baseline insets vary by SF Symbol (e.g. ellipsis vs waveform).
// One fixed hit rect, independent of image metrics, also owns the hover fill.
- (NSEdgeInsets)alignmentRectInsets { return NSEdgeInsetsMake(0, 0, 0, 0); }
- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (_hoverArea) [self removeTrackingArea:_hoverArea];
  _hoverArea = [[NSTrackingArea alloc] initWithRect:NSZeroRect
      options:NSTrackingMouseEnteredAndExited | NSTrackingActiveInActiveApp | NSTrackingInVisibleRect
      owner:self userInfo:nil];
  [self addTrackingArea:_hoverArea];
}
- (void)hover:(BOOL)enter {
  if (_chromeHovered == enter) return;
  CGColorRef previous = self.layer.presentationLayer.backgroundColor ?: self.layer.backgroundColor;
  NSColor *old = previous ? [NSColor colorWithCGColor:previous] : nil;
  _chromeHovered = enter;
  [self applyChromeStyle];
  [self.layer removeAnimationForKey:@"hover"];
  if (old && !zpReduceMotion(self.preferences)) {
    // Interpolate opacity at the tint's own RGB. Interpolating from clear
    // black can otherwise leave a dark rim on the light bar mid-transition.
    NSColor *next = [NSColor colorWithCGColor:self.layer.backgroundColor];
    if (old.alphaComponent == 0) old = [next colorWithAlphaComponent:0];
    if (next.alphaComponent == 0) next = [old colorWithAlphaComponent:0];
    auto change = [CABasicAnimation animationWithKeyPath:@"backgroundColor"];
    change.fromValue = (__bridge id)old.CGColor;
    change.toValue = (__bridge id)next.CGColor;
    change.duration = .14;
    [self.layer addAnimation:change forKey:@"hover"];
  }
}
- (void)mouseEntered:(NSEvent *)event { [self hover:YES]; }
- (void)mouseExited:(NSEvent *)event { [self hover:NO]; }
- (void)viewDidChangeEffectiveAppearance {
  [super viewDidChangeEffectiveAppearance];
  [self applyChromeStyle];
}
- (void)applyChromeStyle {
  const BOOL dark = zpDarkAppearance(self);
  const BOOL hovered = self.enabled && (self.chromeHovered || self.menuOpen);
  NSColor *bg = NSColor.clearColor;
  NSColor *fg = self.chromeRole == ZPChromeRoleDanger ? zpRedColor(dark)
      : self.chromeRole == ZPChromeRoleInk || [self.preferences[@"contrast"] boolValue]
          ? zpInkColor(dark) : zpQuietColor(dark);
  if (self.chromeActive || self.menuOpen) {
    fg = zpAccent(self.preferences, dark);
    bg = hovered ? zpSelection(self.preferences, dark)
        : [[zpBarFill(dark) colorWithAlphaComponent:1] blendedColorWithFraction:dark ? .2 : .08 ofColor:fg];
  } else if (hovered) {
    bg = self.chromeRole == ZPChromeRoleDanger ? zpRedHoverColor(dark) : zpHoverColor(dark);
    if (self.chromeRole == ZPChromeRoleQuiet) fg = zpInkColor(dark);
  }
  self.alphaValue = self.enabled ? 1 : .44;
  self.layer.backgroundColor = bg.CGColor;
  self.contentTintColor = fg;
  self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)dirty {
  NSColor *ink = self.contentTintColor ?: zpInkColor(zpDarkAppearance(self));
  const CGFloat w = NSWidth(self.bounds), h = NSHeight(self.bounds);
  if (self.highlighted) {
    [[ink colorWithAlphaComponent:.10] setFill];
    NSRectFillUsingOperation(self.bounds, NSCompositingOperationSourceOver);
  }
  BOOL trailing = self.imagePosition == NSImageRight;
  BOOL label = self.imagePosition != NSImageOnly && self.title.length;
  CGFloat icon = !self.image ? 0 : trailing ? 12 : label || h < 30 ? 17 : 20;
  CGFloat gap = label && icon ? 6 : 0;
  auto para = [NSMutableParagraphStyle new];
  para.lineBreakMode = NSLineBreakByTruncatingTail;
  NSDictionary *attrs = @{NSFontAttributeName:self.font, NSForegroundColorAttributeName:ink,
                           NSParagraphStyleAttributeName:para};
  NSSize text = label ? [self.title sizeWithAttributes:attrs] : NSZeroSize;
  CGFloat width = MIN(ceil(text.width), MAX(0., w - icon - gap - 6));
  CGFloat x = (w - width - icon - gap) / 2;
  if (self.image)
    zpDrawSymbol(self.image, NSMakeRect(x + (trailing ? width + gap : 0), (h - icon) / 2, icon, icon), ink);
  if (label)
    [self.title drawInRect:NSMakeRect(x + (trailing ? 0 : icon + gap),
        round((h - text.height) / 2), width, ceil(text.height) + 1) withAttributes:attrs];
}
@end

@interface ZPFloatingShadowView : NSView
@end
@implementation ZPFloatingShadowView
- (NSView *)hitTest:(NSPoint)point { return nil; }
@end

@implementation Surface (DesktopChrome)
- (void)updateDesktopBanner {
  if (!self.desktopBanner || self.desktopBanner.hidden)
    return;
  auto tr = [&](NSString *zh, NSString *tw, NSString *en) {
    return word(self.config, zh, tw, en);
  };
  NSDictionary *info = self.metrics;
  NSString *route = info[@"route"] ?: @"unknown";
  NSString *transport = [[route componentsSeparatedByString:@"/"] lastObject].uppercaseString;
  NSString *kind = [route isEqual:@"unknown"] ? tr(@"正在确认线路", @"正在確認線路", @"Checking route")
      : [route containsString:@"relay"] ? tr(@"中继", @"中繼", @"Relay")
      : ([route hasPrefix:@"host/"] && [info[@"local"] boolValue])
          ? tr(@"局域网直连", @"區域網路直連", @"LAN") : tr(@"直连", @"直連", @"Direct");
  if (![route isEqual:@"unknown"])
    kind = [NSString stringWithFormat:@"%@ %@", kind, transport];
  double ms = info[@"delay"] ? [info[@"delay"] doubleValue] : -1;
  double rate = info[@"mbps"] ? [info[@"mbps"] doubleValue] : -1;
  NSString *delay = ms < 0 ? @"—" : [NSString stringWithFormat:@"%.0f ms", ms];
  NSString *speed = rate < 0 ? @"—" : rate < 1.
      ? [NSString stringWithFormat:@"%.0f Kbps", rate * 1000.]
      : [NSString stringWithFormat:@"%.2f Mbps", rate];
  NSString *mode = [self.config[@"canControl"] boolValue]
      ? tr(@"整屏", @"整個桌面", @"Desktop") : tr(@"仅观看", @"僅觀看", @"View only");
  if ([self.config[@"preview"] boolValue])
    mode = tr(@"临时查看", @"暫時檢視", @"Preview");
  if ([self.config[@"paused"] boolValue] || [self.config[@"linkPaused"] boolValue]) {
    mode = self.controlState.stringValue;
    delay = speed = @"—";
  }
  NSString *line = [NSString stringWithFormat:@"%@ %@    ·    %@ %@",
      tr(@"延迟", @"延遲", @"Latency"), delay, tr(@"码率", @"位元率", @"Bitrate"), speed];
  NSString *name = self.config[@"label"] ?: @"Windows";
  if (name.length > 30)
    name = [[name substringWithRange:[name rangeOfComposedCharacterSequencesForRange:NSMakeRange(0, 28)]]
        stringByAppendingString:@"…"];
  NSMutableArray *parts = [NSMutableArray arrayWithObjects:name, mode, kind, nil];
  if ([info[@"codec"] length])
    [parts addObject:info[@"codec"]];
  if ([self.config[@"privacyOn"] boolValue])
    [parts addObject:tr(@"防窥已开启", @"防窺已開啟", @"Privacy on")];
  [parts addObject:line];
  NSString *sep = @"    ·    ";
  NSString *full = [parts componentsJoinedByString:sep];
  NSString *shown = full;
  // Reduce detail before truncating measurements in a narrow window.
  while (parts.count > 1 &&
         [shown sizeWithAttributes:@{NSFontAttributeName:self.desktopBanner.font}].width + 24 >
         NSWidth(self.bounds)) {
    [parts removeObjectAtIndex:0];
    shown = [parts componentsJoinedByString:sep];
  }
  if (![self.desktopBanner.stringValue isEqual:shown])
    self.desktopBanner.stringValue = shown;
  if (![self.desktopBanner.toolTip isEqual:full]) {
    self.desktopBanner.toolTip = full;
    [self.desktopBanner setAccessibilityLabel:full];
  }
}
- (void)desktopShortcut:(NSButton *)sender {
  if (sender == self.foldButton) {
    [self toggleTools:sender];
  } else if (sender == self.soundButton) {
    if (![self.config[@"systemSound"] boolValue])
      return;
    emitJSON(@{@"type": @"audioControl", @"control": @"listen",
               @"enable": @(![self.config[@"listening"] boolValue]),
               @"epoch": self.meta[@"epoch"] ?: @0,
               @"viewerGeneration": self.config[@"viewerGeneration"] ?: @0});
  } else if (sender == self.endButton) {
    [self windowShouldClose:self.window];
  } else if (sender == self.screenMenuButton) {
    [self openScreenMenu:sender];
  } else if (sender.tag == 40) {
    [self openKeyboardMenu:sender];
  } else if (sender.tag == 41) {
    [self openQualityMenu:sender];
  } else if (sender.tag == 42) {
    NSMenuItem *start = [NSMenuItem new];
    start.tag = NSInteger(DeskKey::Start);
    start.action = @selector(desktopKey:);
    [self.window makeFirstResponder:self];
    if ([self validateMenuItem:start])
      [self desktopKey:start];
    else
      [self showFeedback:word(self.config, @"请先点选桌面，再打开开始菜单",
                              @"請先點選桌面，再開啟開始功能表", @"Click the desktop first.")];
  } else if (sender == self.diagButton) {
    auto details = [NSMenuItem new];
    details.representedObject = @"details";
    [self desktopDestination:details];
  } else {
    workspace(sender.tag);
  }
}
- (void)buildDesktopControls {
  // Frosted translucent deep-blue status strip matching prototype .desktopbar.
  auto bannerFx = [[NSVisualEffectView alloc] initWithFrame:NSZeroRect];
  bannerFx.material = NSVisualEffectMaterialHUDWindow;
  bannerFx.blendingMode = NSVisualEffectBlendingModeWithinWindow;
  bannerFx.state = NSVisualEffectStateActive;
  bannerFx.wantsLayer = YES;
  bannerFx.hidden = YES;
  self.bannerStrip = bannerFx;
  [self addSubview:self.bannerStrip];

  self.desktopBanner = [NSTextField labelWithString:@""];
  self.desktopBanner.textColor = NSColor.whiteColor;
  self.desktopBanner.font = [NSFont monospacedDigitSystemFontOfSize:12. weight:NSFontWeightRegular];
  self.desktopBanner.alignment = NSTextAlignmentCenter;
  self.desktopBanner.lineBreakMode = NSLineBreakByTruncatingTail;
  self.desktopBanner.hidden = YES;
  [self.bannerStrip addSubview:self.desktopBanner];

  self.floatingShadow = [[ZPFloatingShadowView alloc] initWithFrame:NSZeroRect];
  self.floatingShadow.wantsLayer = YES;
  self.floatingShadow.layer.cornerRadius = 14;
  self.floatingShadow.layer.cornerCurve = kCACornerCurveContinuous;
  self.floatingShadow.layer.masksToBounds = NO;
  self.floatingShadow.hidden = YES;
  [self addSubview:self.floatingShadow];

  auto icon = [&](NSString *name, NSInteger tag, ZPChromeRole role = ZPChromeRoleQuiet) {
    auto b = [[ZPChromeButton alloc] initWithFrame:NSMakeRect(0, 0, 33, 33)];
    b.image = zpSymbol(name, 15, NSFontWeightMedium);
    b.imagePosition = NSImageOnly;
    b.target = self;
    b.action = @selector(desktopShortcut:);
    b.tag = tag;
    b.chromeRole = role;
    return b;
  };
  auto divider = []() {
    auto line = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 1, 16)];
    line.wantsLayer = YES;
    return line;
  };
  self.backButton = icon(@"sidebar.left", 0);
  self.modeButton = icon(@"chevron.down", 0, ZPChromeRoleInk);
  self.modeButton.action = @selector(openModeMenu:);
  self.barDividerLeft = divider();
  self.screenMenuButton = icon(@"display", 43);
  self.startMenuButton = icon(@"square.grid.2x2", 42);
  self.keyboardButton = icon(@"keyboard", 40);
  self.soundButton = icon(@"speaker.wave.2", 25);
  self.qualityButton = icon(@"speedometer", 41);
  self.privacyButton = icon(@"shield", 27);
  self.privacyButton.action = @selector(togglePrivacy:);
  self.privacyButton.imagePosition = NSImageLeading;
  self.filesButton = icon(@"folder", 4);
  self.diagButton = icon(@"waveform.path.ecg", 7);
  self.moreButton = icon(@"ellipsis", 0);
  self.moreButton.action = @selector(openTools:);
  self.barDividerRight = divider();
  self.endButton = icon(@"bolt.slash", 23, ZPChromeRoleDanger);
  self.foldButton = icon(@"chevron.up", 31);
  self.buttons = [NSView new];
  self.toolItems = [NSView new];
  for (NSView *item in @[self.backButton, self.modeButton, self.barDividerLeft,
        self.screenMenuButton, self.startMenuButton, self.keyboardButton, self.soundButton,
        self.qualityButton, self.privacyButton, self.filesButton, self.diagButton,
        self.moreButton, self.barDividerRight, self.endButton])
    [self.toolItems addSubview:item];
  [self.buttons addSubview:self.toolItems];
  [self.buttons addSubview:self.foldButton];
  self.pinned = YES;
}
- (void)styleChromeAppearance {
  NSAppearance *appearance = zpAppearance(self.config);
  self.floating.appearance = self.floatingShadow.appearance = appearance;
  const BOOL dark = zpDarkAppearance(self.floating);
  const BOOL opaque = zpOpaque(self.config);
  self.bannerStrip.layer.backgroundColor =
      zpSRGB(0x18 / 255., 0x35 / 255., 0x58 / 255., opaque ? 1. : .68).CGColor;
  CGColorRef lineCG = zpLineColor(dark).CGColor;
  self.barDividerLeft.layer.backgroundColor = lineCG;
  self.barDividerRight.layer.backgroundColor = lineCG;
  if (self.floating) {
    self.floating.material = dark ? NSVisualEffectMaterialHUDWindow
                                  : NSVisualEffectMaterialPopover;
    self.floating.layer.backgroundColor = (opaque ? [zpBarFill(dark) colorWithAlphaComponent:1]
                                                  : zpBarFill(dark)).CGColor;
    self.floating.layer.borderColor = lineCG;
  }
  if (self.floatingShadow) {
    self.floatingShadow.layer.backgroundColor = NSColor.clearColor.CGColor;
    self.floatingShadow.layer.shadowColor =
        (dark ? zpSRGB(0x05 / 255., 0x0B / 255., 0x17 / 255., 1.)
              : zpSRGB(0x0D / 255., 0x27 / 255., 0x40 / 255., 1.)).CGColor;
    self.floatingShadow.layer.shadowOpacity = dark ? 0.45f : 0.19f;
    self.floatingShadow.layer.shadowRadius = dark ? 22. : 18.;
    self.floatingShadow.layer.shadowOffset = NSMakeSize(0, -6);
  }
  NSArray *allButtons = @[
    self.backButton, self.modeButton, self.screenMenuButton,
    self.startMenuButton, self.keyboardButton, self.soundButton,
    self.qualityButton, self.privacyButton, self.filesButton,
    self.diagButton, self.moreButton, self.endButton, self.foldButton
  ];
  for (id item in allButtons) {
    ZPChromeButton *button = item;
    button.preferences = self.config;
    [button applyChromeStyle];
  }
}
- (void)refreshToolbar {
  if (!self.tools)
    return;
  auto tr = [&](NSString *zh, NSString *tw, NSString *en) {
    return word(self.config, zh, tw, en);
  };
  auto label = [](NSButton *button, NSString *s) {
    button.toolTip = s;
    [button setAccessibilityLabel:s];
  };
  const BOOL secure = [self.config[@"secureDesktop"] boolValue];
  self.toolItems.hidden = self.collapsed;

  self.foldButton.image = zpSymbol(self.collapsed != self.bottom ? @"chevron.down" : @"chevron.up", 13);
  label(self.foldButton, self.collapsed ? tr(@"展开控制条", @"展開控制列", @"Expand controls")
                                       : tr(@"折叠控制条", @"收合控制列", @"Collapse controls"));

  // Mode switcher label matching prototype .switching button.
  NSString *modeTitle = secure
      ? @"Ctrl+Alt+Del"
      : [self.config[@"preview"] boolValue]
          ? tr(@"临时查看", @"暫時檢視", @"Preview")
          : ![self.config[@"canControl"] boolValue]
              ? tr(@"仅观看", @"僅觀看", @"View only")
              : ([self.config[@"paused"] boolValue] || [self.config[@"linkPaused"] boolValue])
                  ? self.controlState.stringValue
                  : tr(@"整屏", @"整個桌面", @"Desktop");
  if (!modeTitle.length)
    modeTitle = tr(@"整屏", @"整個桌面", @"Desktop");
  self.modeButton.title = modeTitle;
  self.modeButton.image = secure ? nil : zpSymbol(@"chevron.down", 10.5, NSFontWeightSemibold);
  self.modeButton.imagePosition = secure ? NSNoImage : NSImageRight;
  self.modeButton.enabled = secure ? [self.config[@"sas"] boolValue] : YES;
  label(self.modeButton, secure ? @"Ctrl+Alt+Del"
                                : tr(@"切换视图与缩放", @"切換檢視與縮放", @"Switch view & scaling"));

  // Display picker icon (shown when 2+ screens exist).
  NSArray *screens = self.config[@"screens"];
  self.screenMenuButton.hidden = secure || screens.count < 2;
  label(self.screenMenuButton, tr(@"选择显示器", @"選擇顯示器", @"Choose display"));

  // Sound button with soft-blue active tint when listening.
  const bool listen = [self.config[@"listening"] boolValue];
  self.soundButton.image = zpSymbol(listen ? @"speaker.wave.2" : @"speaker.slash", 14.5);
  if ([self.soundButton isKindOfClass:ZPChromeButton.class])
    ((ZPChromeButton *)self.soundButton).chromeActive = listen;
  label(self.soundButton, listen ? tr(@"停止声音", @"停止音訊", @"Stop audio")
                                  : tr(@"播放声音", @"播放音訊", @"Play audio"));
  self.soundButton.enabled = [self.config[@"systemSound"] boolValue];

  // Keyboard active highlight when raw keys or desktop IME override is active.
  if ([self.keyboardButton isKindOfClass:ZPChromeButton.class]) {
    ((ZPChromeButton *)self.keyboardButton).chromeActive =
        [self desktopKeyOverride] != DeskKey::Default || [self.config[@"rawKeys"] boolValue];
  }

  // Privacy pill button matching prototype .privacycmd.
  const bool privateScreen = [self.config[@"privacyOn"] boolValue];
  const bool canUsePrivacy = [self.config[@"privacyAvailable"] boolValue];
  NSString *privacyLabel = tr(@"Windows 隐私屏", @"Windows 隱私螢幕", @"Windows privacy screen");
  self.privacyButton.hidden = secure;
  self.privacyButton.image = zpSymbol(privateScreen ? @"eye.slash" : @"shield", 14.);
  self.privacyButton.title = privateScreen ? tr(@"关闭防窥", @"關閉防窺", @"Turn off privacy")
                                           : tr(@"隐私屏", @"隱私螢幕", @"Privacy");
  self.privacyButton.toolTip =
      (!canUsePrivacy || (!privateScreen && [self.config[@"privacyReason"] length]))
          ? [NSString stringWithFormat:@"%@ · %@", privacyLabel,
                                       self.config[@"privacyReason"] ?: @"—"]
          : (privateScreen ? tr(@"关闭隐私屏", @"關閉隱私螢幕", @"Turn off privacy screen")
                           : tr(@"开启 Windows 隐私屏", @"開啟 Windows 隱私螢幕",
                                @"Turn on Windows privacy screen"));
  self.privacyButton.enabled = canUsePrivacy;
  self.privacyButton.state = privateScreen ? NSControlStateValueOn : NSControlStateValueOff;
  if ([self.privacyButton isKindOfClass:ZPChromeButton.class])
    ((ZPChromeButton *)self.privacyButton).chromeActive = privateScreen;
  [self.privacyButton setAccessibilityLabel:privacyLabel];
  [self.privacyButton setAccessibilityHelp:self.privacyButton.toolTip];

  label(self.backButton, tr(@"返回设备面板", @"返回裝置面板", @"Devices"));
  label(self.startMenuButton, tr(@"Windows 开始菜单", @"Windows 開始功能表", @"Windows Start menu"));
  self.startMenuButton.enabled =
      [self.config[@"canControl"] boolValue] && ![self.config[@"paused"] boolValue];
  label(self.keyboardButton, tr(@"键盘与输入法", @"鍵盤與輸入法", @"Keyboard & input"));
  label(self.qualityButton, tr(@"画质与帧率", @"畫質與影格率", @"Picture & frame rate"));
  self.qualityButton.enabled = [self.config[@"pictureMenu"] boolValue];
  label(self.filesButton, tr(@"文件", @"檔案", @"Files"));
  label(self.diagButton, tr(@"连接诊断", @"連線診斷", @"Connection diagnostics"));
  label(self.moreButton, tr(@"更多会话操作", @"更多連線操作", @"More session actions"));
  label(self.endButton, [self.config[@"preview"] boolValue]
      ? tr(@"收起临时桌面", @"收起臨時桌面", @"Hide preview")
      : tr(@"断开连接", @"中斷連線", @"Disconnect"));

  [self styleChromeAppearance];
  [self placeTools];
}
- (void)toggleTools:(id)sender {
  self.manualFold = YES;
  self.collapsed = !self.collapsed;
  [self refreshToolbar];
  [self showTools];
}
- (void)placeTools {
  if (!self.tools)
    return;
  if (!self.desktopBanner.hidden) {
    if (NSWidth(self.desktopBanner.frame) != NSWidth(self.bounds))
      [self updateDesktopBanner];
    self.bannerStrip.frame = NSMakeRect(0, NSHeight(self.bounds) - 26, NSWidth(self.bounds), 26);
    const auto textHeight = MIN(26., ceil(self.desktopBanner.intrinsicContentSize.height));
    self.desktopBanner.frame = NSMakeRect(0, floor((26 - textHeight) / 2), NSWidth(self.bounds), textHeight);
  }
  if (!self.floating) {
    self.floatingShadow.hidden = YES;
    return;
  }
  const CGFloat W = NSWidth(self.bounds);
  const CGFloat available = MAX(1., W - (W <= 710 ? 12 : 20));
  const BOOL secure = [self.config[@"secureDesktop"] boolValue];
  const BOOL small = W <= 710;
  const CGFloat gap = small ? 2. : W <= 920 ? 3. : 6.;
  const CGFloat pad = small ? 6. : 9.;
  const CGFloat height = self.collapsed ? 24. : 47.;
  const CGFloat radius = self.collapsed ? 12. : 14.;
  auto measure = [](NSButton *b, NSString *text) {
    return ceil([text sizeWithAttributes:@{NSFontAttributeName:b.font}].width);
  };
  CGFloat modeWidth = MIN(small ? 120. : 190.,
      measure(self.modeButton, self.modeButton.title) + (small ? 29 : 33));
  // Reserve space for both privacy states. A host acknowledgement must not
  // move the disconnect button while the pointer is still over the bar.
  const CGFloat privacyWidth = MAX(
      measure(self.privacyButton, word(self.config, @"隐私屏", @"隱私螢幕", @"Privacy")),
      measure(self.privacyButton, word(self.config, @"关闭防窥", @"關閉防窺", @"Turn off privacy"))) + 41;
  self.backButton.hidden = NO;
  self.screenMenuButton.hidden = W <= 510 || secure || [self.config[@"screens"] count] < 2;
  self.barDividerLeft.hidden = self.barDividerRight.hidden = small;
  self.startMenuButton.hidden = self.keyboardButton.hidden = self.qualityButton.hidden = small || secure;
  self.diagButton.hidden = self.filesButton.hidden = W <= 920 || secure;
  self.soundButton.hidden = secure;
  self.privacyButton.hidden = W <= 345 || secure;
  self.modeButton.hidden = NO;
  self.moreButton.hidden = self.endButton.hidden = NO;
  auto sizeOf = [&](NSView *v) -> CGFloat {
    if (v == self.modeButton) return modeWidth;
    if (v == self.privacyButton) return privacyWidth;
    return [v isKindOfClass:NSButton.class] ? 33. : 1.;
  };
  CGFloat needed = 2 * pad + 33;
  for (NSView *v in self.toolItems.subviews)
    if (!v.hidden) needed += sizeOf(v) + gap;
  for (NSView *v in @[self.backButton, self.privacyButton, self.soundButton, self.screenMenuButton,
        self.diagButton, self.filesButton, self.modeButton, self.moreButton]) {
    if (needed <= available) break;
    if (!v.hidden) {
      v.hidden = YES;
      needed -= sizeOf(v) + gap;
    }
  }
  const CGFloat width = MIN(available, self.collapsed ? 59. : needed);
  const NSRect frame = NSMakeRect(round((W - width) / 2),
      self.bottom ? 10 : [self canvasHeight] - height - 10, width, height);
  if (!NSEqualRects(frame, self.floating.frame)) [self.commandPopup dismiss];
  self.floating.frame = self.floatingShadow.frame = frame;
  self.floating.layer.cornerRadius = self.floatingShadow.layer.cornerRadius = radius;
  self.floatingShadow.hidden = self.floating.hidden;
  auto shadow = CGPathCreateWithRoundedRect(self.floatingShadow.bounds, radius, radius, nullptr);
  self.floatingShadow.layer.shadowPath = shadow;
  CGPathRelease(shadow);
  self.buttons.frame = self.floating.bounds;
  self.foldButton.layer.cornerRadius = self.collapsed ? 12 : 9;
  if (self.collapsed) {
    self.foldButton.frame = self.buttons.bounds;
    return;
  }
  self.toolItems.frame = NSMakeRect(pad, 7, MAX(1., width - 2 * pad - gap - 33), 33);
  CGFloat x = 0;
  for (NSView *v in self.toolItems.subviews) {
    if (v.hidden) continue;
    const CGFloat h = [v isKindOfClass:NSButton.class] ? 33 : 16;
    v.frame = NSMakeRect(x, floor((33 - h) / 2), sizeOf(v), h);
    x += sizeOf(v) + gap;
  }
  self.foldButton.frame = NSMakeRect(pad + x, 7, 33, 33);
}
@end
