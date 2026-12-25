#pragma once
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

// CSS palette shared by .floatbar, .pop and .menurow in Zephpane.html.
static inline BOOL zpDarkAppearance(NSView *view) {
  NSAppearance *appearance = view.effectiveAppearance ?: NSApp.effectiveAppearance;
  NSAppearanceName match =
      [appearance bestMatchFromAppearancesWithNames:@[
        NSAppearanceNameAqua, NSAppearanceNameDarkAqua
      ]];
  return [match isEqualToString:NSAppearanceNameDarkAqua];
}
static inline NSColor *zpSRGB(CGFloat r, CGFloat g, CGFloat b, CGFloat a = 1.) {
  return [NSColor colorWithSRGBRed:r green:g blue:b alpha:a];
}
static inline NSColor *zpBarFill(BOOL dark) {
  return dark ? zpSRGB(0x20 / 255., 0x27 / 255., 0x34 / 255., 0.93)
              : zpSRGB(1., 1., 1., 0.94);
}
static inline NSColor *zpLineColor(BOOL dark) {
  return dark ? zpSRGB(0x36 / 255., 0x41 / 255., 0x52 / 255., 1.)
              : zpSRGB(0xDE / 255., 0xE5 / 255., 0xEE / 255., 1.);
}
static inline NSColor *zpInkColor(BOOL dark) {
  return dark ? zpSRGB(0xED / 255., 0xF3 / 255., 1., 1.)
              : zpSRGB(0x19 / 255., 0x26 / 255., 0x38 / 255., 1.);
}
static inline NSColor *zpQuietColor(BOOL dark) {
  return dark ? zpSRGB(0xB3 / 255., 0xC0 / 255., 0xD3 / 255., 1.)
              : zpSRGB(0x53 / 255., 0x65 / 255., 0x7C / 255., 1.);
}
static inline NSColor *zpHoverColor(BOOL dark) {
  return dark ? zpSRGB(0x30 / 255., 0x3E / 255., 0x51 / 255., 1.)
              : zpSRGB(0xE6 / 255., 0xEC / 255., 0xF4 / 255., 1.);
}
static inline NSColor *zpTintColor(BOOL dark) {
  return dark ? zpSRGB(0x1F / 255., 0x3B / 255., 0x60 / 255., 1.)
              : zpSRGB(0xEA / 255., 0xF2 / 255., 0xFE / 255., 1.);
}
static inline NSColor *zpActiveHoverColor(BOOL dark) {
  return dark ? zpSRGB(0x28 / 255., 0x4A / 255., 0x76 / 255., 1.)
              : zpSRGB(0xDC / 255., 0xEA / 255., 1., 1.);
}
static inline NSColor *zpToneColor(BOOL dark) {
  return dark ? zpSRGB(0x8C / 255., 0xC1 / 255., 1., 1.)
              : zpSRGB(0x09 / 255., 0x69 / 255., 0xE8 / 255., 1.);
}
static inline NSColor *zpRedColor(BOOL dark) {
  return dark ? zpSRGB(1., 0x86 / 255., 0x84 / 255., 1.)
              : zpSRGB(0xD1 / 255., 0x44 / 255., 0x43 / 255., 1.);
}
static inline NSColor *zpRedHoverColor(BOOL dark) {
  return dark ? zpSRGB(0x3F / 255., 0x23 / 255., 0x29 / 255., 1.)
              : zpSRGB(0xFD / 255., 0xEC / 255., 0xEC / 255., 1.);
}
static inline NSImage *zpSymbol(NSString *name, CGFloat pt,
                         NSFontWeight weight = NSFontWeightMedium) {
  NSImage *img = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
  if (!img)
    return [NSImage imageNamed:NSImageNameActionTemplate];
  auto cfg = [NSImageSymbolConfiguration configurationWithPointSize:pt weight:weight];
  return [img imageWithSymbolConfiguration:cfg] ?: img;
}

static inline NSAppearance *zpAppearance(NSDictionary *prefs) {
  NSString *theme = prefs[@"theme"];
  if ([theme isEqual:@"light"] || [theme isEqual:@"dark"])
    return [NSAppearance appearanceNamed:[theme isEqual:@"dark"]
        ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
  return nil;
}

static inline BOOL zpReduceMotion(NSDictionary *prefs) {
  return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion ||
         [prefs[@"reduceMotion"] boolValue];
}
static inline BOOL zpOpaque(NSDictionary *prefs) {
  return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceTransparency ||
         NSWorkspace.sharedWorkspace.accessibilityDisplayShouldIncreaseContrast ||
         [prefs[@"opaque"] boolValue] || [prefs[@"contrast"] boolValue];
}
static inline NSColor *zpAccent(NSDictionary *prefs, BOOL dark) {
  NSColor *color = nil;
  if ([prefs[@"useSystemAccent"] boolValue])
    color = NSColor.controlAccentColor;
  else {
    NSString *hex = prefs[@"accent"];
    unsigned value;
    if (hex.length == 7 && [hex hasPrefix:@"#"] && ![hex isEqual:@"#1465e5"] &&
        [[NSScanner scannerWithString:[hex substringFromIndex:1]] scanHexInt:&value])
      color = zpSRGB((value >> 16) / 255., ((value >> 8) & 255) / 255., (value & 255) / 255.);
  }
  if (!color)
    return zpToneColor(dark);
  return dark ? [color blendedColorWithFraction:.42 ofColor:NSColor.whiteColor] ?: color : color;
}
static inline NSColor *zpSelection(NSDictionary *prefs, BOOL dark) {
  NSColor *tone = zpAccent(prefs, dark);
  if ([tone isEqual:zpToneColor(dark)])
    return dark ? zpTintColor(YES) : zpActiveHoverColor(NO);
  return [[zpBarFill(dark) colorWithAlphaComponent:1] blendedColorWithFraction:dark ? .22 : .14
                                                                       ofColor:tone];
}

static inline void zpDrawSymbol(NSImage *image, NSRect box, NSColor *ink) {
  if (!image || NSIsEmptyRect(box)) return;
  if ([image isTemplate])
    image = [image imageWithSymbolConfiguration:
        [NSImageSymbolConfiguration configurationWithPaletteColors:@[ink]]] ?: image;
  CGFloat scale = MIN(NSWidth(box) / MAX(1., image.size.width),
                      NSHeight(box) / MAX(1., image.size.height));
  NSSize sz = NSMakeSize(image.size.width * scale, image.size.height * scale);
  NSRect r = NSMakeRect(NSMidX(box) - sz.width / 2, NSMidY(box) - sz.height / 2, sz.width, sz.height);
  [image drawInRect:r fromRect:NSZeroRect operation:NSCompositingOperationSourceOver
           fraction:1 respectFlipped:YES hints:nil];
}

// NSMenuItem is only the command model. No NSMenu tracking session, second
// window or change of key window when opening a popup over a live desktop.
@interface ZPCommandItem : NSMenuItem
@property(nonatomic, copy) NSString *hint;
@property(nonatomic, copy) NSString *detail;
@property(nonatomic) BOOL destructive, heading, card;
@end
@implementation ZPCommandItem
@end
static inline ZPCommandItem *zpCommand(NSMenu *menu, NSString *title, NSString *symbol,
                                        id target, SEL action) {
  auto item = [[ZPCommandItem alloc] initWithTitle:title action:action keyEquivalent:@""];
  item.target = target;
  if (symbol.length)
    item.image = zpSymbol(symbol, 14, NSFontWeightRegular);
  [menu addItem:item];
  return item;
}
static inline void zpHeading(NSMenu *menu, NSString *title) {
  ZPCommandItem *header = zpCommand(menu, title, nil, nil, nullptr);
  header.heading = YES;
  header.enabled = NO;
}

@interface ZPCommandList : NSView
@end
@implementation ZPCommandList
- (BOOL)isFlipped { return YES; }
@end

@class ZPCommandRow;
@interface ZPCommandPopup : NSView
@property(nonatomic, weak) NSView *anchor;
@property(nonatomic, copy) NSDictionary *preferences;
@property(nonatomic, strong) NSMenu *commands;
@property(nonatomic, strong) NSMenu *rootMenu; // supermenu is a weak link
@property(nonatomic, weak) NSView *toolbar;
@property(nonatomic, strong) NSView *panel;
@property(nonatomic, strong) NSScrollView *scroll;
@property(nonatomic, strong) NSMutableArray<ZPCommandRow *> *rows;
@property(nonatomic, weak) ZPCommandRow *selected;
@property(nonatomic, weak) NSResponder *previous;
@property(nonatomic) CGFloat preferredWidth;
@property(nonatomic) BOOL drawer;
@property(nonatomic, copy) void (^onDismiss)(void);
@property(nonatomic, copy) void (^willInvoke)(void);
+ (instancetype)show:(NSMenu *)menu from:(NSView *)anchor in:(NSView *)host
               width:(CGFloat)width drawer:(BOOL)drawer toolbar:(NSView *)toolbar preferences:(NSDictionary *)prefs;
+ (instancetype)inside:(NSView *)host;
- (void)highlight:(ZPCommandRow *)row;
- (void)invoke:(ZPCommandRow *)row;
- (void)rebuild;
- (void)dismiss;
@end

@interface ZPCommandRow : NSButton
@property(nonatomic, weak) ZPCommandPopup *popup;
@property(nonatomic, strong) NSMenuItem *item;
@property(nonatomic, strong) NSTrackingArea *tracking;
@property(nonatomic) BOOL back;
@end
@implementation ZPCommandRow
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return NO; }
- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (self.tracking) [self removeTrackingArea:self.tracking];
  self.tracking = [[NSTrackingArea alloc] initWithRect:NSZeroRect
      options:NSTrackingInVisibleRect | NSTrackingActiveInActiveApp |
              NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved
      owner:self userInfo:nil];
  [self addTrackingArea:self.tracking];
}
- (void)mouseEntered:(NSEvent *)event { [self.popup highlight:self]; }
- (void)mouseMoved:(NSEvent *)event { [self.popup highlight:self]; }
- (void)mouseExited:(NSEvent *)event {
  if (self.popup.selected == self) [self.popup highlight:nil];
}
- (void)drawRect:(NSRect)dirty {
  const BOOL dark = zpDarkAppearance(self);
  const auto prefs = self.popup.preferences;
  const auto extra = [self.item isKindOfClass:ZPCommandItem.class] ? (ZPCommandItem *)self.item : nil;
  const BOOL highlight = self.enabled && (self.popup.selected == self || self.highlighted);
  const BOOL checked = self.item.state == NSControlStateValueOn;
  const BOOL card = extra.card;
  const BOOL danger = extra.destructive;
  NSColor *accent = zpAccent(prefs, dark);
  NSColor *ink = danger ? zpRedColor(dark) : highlight ? accent : zpInkColor(dark);
  NSColor *muted = [prefs[@"contrast"] boolValue] ? ink : zpQuietColor(dark);
  const CGFloat w = NSWidth(self.bounds), h = NSHeight(self.bounds);
  if (highlight || card) {
    NSColor *bg = highlight && danger ? zpRedHoverColor(dark)
        : highlight || checked ? zpSelection(prefs, dark) : zpBarFill(dark);
    [bg setFill];
    auto path = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, .5, .5)
                                                xRadius:card ? 12 : 8 yRadius:card ? 12 : 8];
    [path fill];
    if (card) {
      [(checked ? accent : zpLineColor(dark)) setStroke];
      [path stroke];
    }
  }
  auto draw = ^(NSString *s, NSRect rect, NSFont *font, NSColor *color) {
    if (!s.length || NSWidth(rect) < 1) return;
    auto style = [NSMutableParagraphStyle new];
    style.lineBreakMode = NSLineBreakByTruncatingTail;
    NSDictionary *attrs = @{NSFontAttributeName:font, NSForegroundColorAttributeName:color,
                             NSParagraphStyleAttributeName:style};
    const CGFloat height = ceil([s sizeWithAttributes:attrs].height);
    [s drawInRect:NSMakeRect(NSMinX(rect), round(NSMidY(rect) - height / 2), NSWidth(rect), height + 1)
       withAttributes:attrs];
  };
  CGFloat left = 11, right = w - 11;
  const CGFloat icon = card ? 27. : 18.;
  if (self.item.image) {
    zpDrawSymbol(self.item.image, NSMakeRect(left, (h - icon) * .5, icon, icon),
                 card ? accent : ink);
    left += icon + 10;
  }
  if (self.item.submenu || checked) {
    right -= 14;
    zpDrawSymbol(zpSymbol(self.item.submenu ? @"chevron.right" : @"checkmark", 12),
        NSMakeRect(right, (h - 13) * .5, 13, 13), checked ? accent : muted);
    right -= 8;
  }
  if (extra.hint.length && w > 160) {
    NSFont *font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
    CGFloat size = MIN(floor(w * .4), ceil([extra.hint sizeWithAttributes:@{NSFontAttributeName:font}].width) + 12);
    right -= size;
    [(dark ? zpLineColor(YES) : zpSRGB(.945, .96, .98)) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(right, h / 2 - 10, size, 20)
                                     xRadius:5 yRadius:5] fill];
    draw(extra.hint, NSMakeRect(right + 6, 0, size - 10, h), font, muted);
    right -= 9;
  }
  draw(self.title, NSMakeRect(left, extra.detail.length ? -10 : 0, right - left, h),
       [NSFont systemFontOfSize:13.5 weight:self.back || card ? NSFontWeightSemibold : NSFontWeightRegular], ink);
  if (extra.detail.length)
    draw(extra.detail, NSMakeRect(left, 10, right - left, h), [NSFont systemFontOfSize:11.5], muted);
}
@end

@implementation ZPCommandPopup
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
+ (instancetype)inside:(NSView *)host {
  for (NSView *child in host.subviews)
    if ([child isKindOfClass:self]) return (ZPCommandPopup *)child;
  return nil;
}
+ (instancetype)show:(NSMenu *)menu from:(NSView *)anchor in:(NSView *)host
               width:(CGFloat)width drawer:(BOOL)drawer toolbar:(NSView *)toolbar preferences:(NSDictionary *)prefs {
  if (!host || !anchor || !menu.numberOfItems) return nil;
  auto old = [self inside:host];
  BOOL same = old && old.anchor == anchor;
  [old dismiss];
  if (same) return nil;
  auto overlay = [[self alloc] initWithFrame:host.bounds];
  overlay.identifier = @"zephpane.commandPopup";
  overlay.anchor = anchor;
  overlay.toolbar = toolbar;
  overlay.preferences = prefs ?: @{};
  overlay.commands = menu;
  overlay.rootMenu = menu;
  overlay.preferredWidth = width;
  overlay.drawer = drawer;
  overlay.appearance = zpAppearance(prefs);
  overlay.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  overlay.wantsLayer = YES;
  overlay.layer.zPosition = 80;
  overlay.previous = host.window.firstResponder;
  if ([overlay.previous isKindOfClass:NSTextView.class] && [(NSTextView *)overlay.previous isFieldEditor])
    overlay.previous = (NSResponder *)[(NSTextView *)overlay.previous delegate];
  [host addSubview:overlay positioned:NSWindowAbove relativeTo:nil];
  [host.window makeFirstResponder:overlay];
  [overlay rebuild];
  if (!zpReduceMotion(prefs)) {
    auto animation = [CABasicAnimation animationWithKeyPath:@"opacity"];
    animation.fromValue = @0;
    animation.toValue = @1;
    animation.duration = .12;
    [overlay.panel.layer addAnimation:animation forKey:@"reveal"];
  }
  [[NSNotificationCenter defaultCenter] addObserver:overlay selector:@selector(windowLeaving:)
      name:NSWindowDidResignKeyNotification object:host.window];
  [[NSNotificationCenter defaultCenter] addObserver:overlay selector:@selector(windowLeaving:)
      name:NSWindowWillCloseNotification object:host.window];
  return overlay;
}
- (void)windowLeaving:(NSNotification *)note { [self dismiss]; }
- (void)dismiss {
  if (!self.superview) return;
  [[NSNotificationCenter defaultCenter] removeObserver:self];
  if (self.window.firstResponder == self && (!self.previous ||
      ([self.previous isKindOfClass:NSView.class] && [(NSView *)self.previous window] == self.window)))
    [self.window makeFirstResponder:self.previous];
  auto close = self.onDismiss;
  self.onDismiss = nil;
  [self removeFromSuperview];
  if (close) close();
}
- (void)highlight:(ZPCommandRow *)row {
  if (self.selected == row || (row && !row.enabled)) return;
  self.selected.needsDisplay = YES;
  self.selected = row;
  row.needsDisplay = YES;
}
- (void)invoke:(ZPCommandRow *)row {
  if (!row.enabled || !self.superview || row.popup != self || ![self.rows containsObject:row]) return;
  NSMenuItem *item = row.item;
  if (row.back || item.submenu) {
    self.commands = row.back ? self.commands.supermenu : item.submenu;
    [self rebuild];
    return;
  }
  if (!item.action || !item.enabled || !item.target) return;
  id target = item.target;
  const BOOL returnToDrawer = self.drawer && self.commands.supermenu;
  auto before = self.willInvoke;
  if (returnToDrawer) {
    self.commands = self.rootMenu;
    [self rebuild];
  } else {
    [self dismiss];
  }
  if ([target respondsToSelector:@selector(validateMenuItem:)] && ![target validateMenuItem:item])
    return;
  if (before) before();
  [NSApp sendAction:item.action to:target from:item];
}
- (void)appendRow:(NSMenuItem *)item to:(NSView *)body y:(CGFloat *)y back:(BOOL)back {
  if (item.hidden) return;
  CGFloat width = NSWidth(body.frame);
  auto extra = [item isKindOfClass:ZPCommandItem.class] ? (ZPCommandItem *)item : nil;
  if (item.separatorItem) {
    auto line = [[NSView alloc] initWithFrame:NSMakeRect(5, *y + 5, width - 10, 1)];
    line.wantsLayer = YES;
    line.layer.backgroundColor = zpLineColor(zpDarkAppearance(self)).CGColor;
    [body addSubview:line];
    *y += 11;
    return;
  }
  if (extra.heading) {
    auto caption = [NSTextField labelWithString:item.title];
    caption.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
    caption.textColor = zpQuietColor(zpDarkAppearance(self));
    caption.frame = NSMakeRect(11, *y + 6, width - 22, 17);
    [body addSubview:caption];
    *y += 27;
    return;
  }
  const CGFloat height = extra.card ? 67 : extra.detail.length ? 55 : 35;
  auto row = [[ZPCommandRow alloc] initWithFrame:NSMakeRect(0, *y, width, height)];
  row.popup = self;
  row.item = item;
  row.back = back;
  row.title = item.title;
  row.bordered = NO;
  row.target = self;
  row.action = @selector(invoke:);
  row.enabled = back || (item.enabled && (item.submenu || (item.action && item.target)));
  row.alphaValue = row.enabled ? 1 : item.state == NSControlStateValueOn ? 1 : .48;
  row.toolTip = item.toolTip ?: item.title;
  row.accessibilityLabel = item.title;
  row.accessibilityHelp = extra.detail ?: item.toolTip;
  if (item.state == NSControlStateValueOn) {
    row.accessibilityValue = @YES;
    row.accessibilitySelected = YES;
  }
  [self.rows addObject:row];
  [body addSubview:row];
  *y += height + (extra.card ? 7 : 0);
}
- (void)rebuild {
  self.selected = nil;
  [self.panel removeFromSuperview];
  self.rows = [NSMutableArray array];
  const BOOL dark = zpDarkAppearance(self);
  const CGFloat w = MIN(self.preferredWidth, MAX(60., NSWidth(self.bounds) - (self.drawer ? 0 : 18)));
  auto body = [[ZPCommandList alloc] initWithFrame:NSMakeRect(0, 0, w - 14, 1)];
  CGFloat y = 0;
  if (self.commands.supermenu) {
    auto back = [[NSMenuItem alloc] initWithTitle:self.commands.title action:nullptr keyEquivalent:@""];
    back.image = zpSymbol(@"chevron.left", 12);
    [self appendRow:back to:body y:&y back:YES];
    [self appendRow:NSMenuItem.separatorItem to:body y:&y back:NO];
  }
  for (NSMenuItem *item in self.commands.itemArray)
    [self appendRow:item to:body y:&y back:NO];
  [body setFrameSize:NSMakeSize(w - 14, y)];
  NSRect trigger = [self convertRect:self.anchor.bounds fromView:self.anchor];
  // Align to the clicked glyph horizontally, but keep the full bar's
  // padding and a separate shadow gap above or below the popup.
  NSRect strip = self.toolbar ? [self convertRect:self.toolbar.bounds fromView:self.toolbar] : trigger;
  const CGFloat below = NSMaxY(strip) + 7;
  const CGFloat above = NSMinY(strip) - 7;
  const CGFloat H = NSHeight(self.bounds);
  const BOOL drop = H - below >= y + 22 || H - below >= above;
  const CGFloat limit = MAX(60., (drop ? H - below : above) - 8);
  const CGFloat height = self.drawer ? H : MIN(y + 14, MIN(H - 12, limit));
  const CGFloat x = self.drawer ? NSWidth(self.bounds) - w :
      round(MAX(8., MIN(NSMidX(trigger) - w / 2, NSWidth(self.bounds) - w - 8)));
  const CGFloat top = self.drawer ? 0 : MAX(6., MIN(drop ? below : above - height, H - height - 6));
  auto panel = [[ZPCommandList alloc] initWithFrame:NSMakeRect(x, top, w, height)];
  panel.wantsLayer = YES;
  panel.layer.backgroundColor = [zpBarFill(dark) colorWithAlphaComponent:1].CGColor;
  panel.layer.cornerRadius = self.drawer ? 19 : 14;
  if (self.drawer)
    panel.layer.maskedCorners = kCALayerMinXMinYCorner | kCALayerMinXMaxYCorner;
  panel.layer.borderWidth = 1;
  panel.layer.borderColor = zpLineColor(dark).CGColor;
  panel.layer.shadowColor = zpSRGB(.05, .15, .25).CGColor;
  panel.layer.shadowOffset = NSMakeSize(0, -6);
  panel.layer.shadowRadius = 18;
  panel.layer.shadowOpacity = dark ? .5 : .2;
  self.panel = panel;
  [self addSubview:panel];
  CGFloat insetTop = 7;
  if (self.drawer) {
    self.layer.backgroundColor = zpSRGB(.07, .14, .25, .22).CGColor;
    auto label = [NSTextField labelWithString:self.commands.title];
    label.font = [NSFont systemFontOfSize:17 weight:NSFontWeightSemibold];
    label.textColor = zpInkColor(dark);
    label.frame = NSMakeRect(22, 18, MAX(1., w - 78), 25);
    [panel addSubview:label];
    auto close = [[NSButton alloc] initWithFrame:NSMakeRect(w - 48, 13, 34, 34)];
    close.bordered = NO;
    close.title = @"";
    close.image = zpSymbol(@"xmark", 13);
    close.imagePosition = NSImageOnly;
    close.target = self;
    close.action = @selector(closeDrawer:);
    close.accessibilityLabel = [self.preferences[@"language"] isEqual:@"en"] ? @"Close"
        : [self.preferences[@"language"] isEqual:@"zh-Hant"] ? @"關閉" : @"关闭";
    [panel addSubview:close];
    insetTop = 54;
  }
  NSScrollView *scroll = [[NSScrollView alloc]
      initWithFrame:NSMakeRect(7, insetTop, w - 14, MAX(1., height - insetTop - 7))];
  scroll.drawsBackground = NO;
  scroll.hasVerticalScroller = YES;
  scroll.scrollerStyle = NSScrollerStyleOverlay;
  scroll.autohidesScrollers = YES;
  scroll.documentView = body;
  [panel addSubview:scroll];
  self.scroll = scroll;
  [self setAccessibilityLabel:self.commands.title];
}
- (void)closeDrawer:(id)sender { [self dismiss]; }
- (void)mouseDown:(NSEvent *)event {
  if (NSPointInRect([self convertPoint:event.locationInWindow fromView:nil], self.panel.frame)) return;
  // Switch between neighbouring toolbar menus in one click. Swallow clicks
  // on the desktop itself so dismissing a menu cannot also click Windows.
  NSView *bar = self.toolbar;
  NSView *hit = bar ? [bar hitTest:[bar.superview convertPoint:event.locationInWindow fromView:nil]] : nil;
  BOOL invoke = !self.drawer && hit != self.anchor && [hit isKindOfClass:NSButton.class];
  [self dismiss];
  if (invoke) [(NSButton *)hit performClick:nil];
}
- (void)rightMouseDown:(NSEvent *)event { [self dismiss]; }
- (void)otherMouseDown:(NSEvent *)event { [self dismiss]; }
- (void)mouseUp:(NSEvent *)event {}
- (void)rightMouseUp:(NSEvent *)event {}
- (void)otherMouseUp:(NSEvent *)event {}
- (void)mouseDragged:(NSEvent *)event {}
- (void)rightMouseDragged:(NSEvent *)event {}
- (void)otherMouseDragged:(NSEvent *)event {}
- (void)mouseMoved:(NSEvent *)event {}
- (void)scrollWheel:(NSEvent *)event {}
- (void)magnifyWithEvent:(NSEvent *)event {}
- (void)flagsChanged:(NSEvent *)event {
  if (self.toolbar) [self.superview flagsChanged:event];
}
- (void)keyUp:(NSEvent *)event {
  if (self.toolbar) [self.superview keyUp:event];
}
- (void)keyDown:(NSEvent *)event {
  const auto c = event.keyCode;
  if (c == 53) { [self dismiss]; return; }
  if (c == 123 && self.commands.supermenu) {
    [self invoke:self.rows.firstObject];
    return;
  }
  if (c == 36 || c == 76 || c == 49 || (c == 124 && self.selected.item.submenu)) {
    if (self.selected) [self invoke:self.selected];
    return;
  }
  if (c != 125 && c != 126 && c != 48) return;
  NSInteger direction = c == 126 || (c == 48 && (event.modifierFlags & NSEventModifierFlagShift)) ? -1 : 1;
  NSInteger count = self.rows.count;
  NSInteger pos = self.selected ? (NSInteger)[self.rows indexOfObjectIdenticalTo:self.selected]
                                : direction < 0 ? 0 : -1;
  for (NSInteger i = 0; i < count; ++i) {
    pos = (pos + direction + count) % count;
    ZPCommandRow *row = self.rows[pos];
    if (row.enabled) {
      [self highlight:row];
      [row scrollRectToVisible:row.bounds];
      break;
    }
  }
}
@end
