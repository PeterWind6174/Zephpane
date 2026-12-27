// A dedicated local Dock application with a private pipe to its parent.
// Everything used to draw the first frame (including search) is resident.
#import <AppKit/AppKit.h>
#include "CommandPopup.h"
#include "CatalogImage.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unistd.h>

static NSString *fold(NSString *input) {
  static NSCharacterSet *space = [NSCharacterSet.whitespaceAndNewlineCharacterSet
      mutableCopy];
  NSString *text = [input stringByFoldingWithOptions:
                                NSDiacriticInsensitiveSearch | NSWidthInsensitiveSearch
                                             locale:nil].lowercaseString;
  return [[text componentsSeparatedByCharactersInSet:space] componentsJoinedByString:@""];
}

// Rank exact names before prefixes, substrings and ordered initials. No
// dictionaries are loaded during a keystroke. The Mac already transliterates
// catalog titles once for the main application library.
static NSInteger match(NSString *query, NSString *source) {
  if (!query.length)
    return 0;
  if (query.length > source.length)
    return NSNotFound;
  auto found = [source rangeOfString:query];
  if (found.location != NSNotFound)
    return found.location == 0 ? (source.length == query.length ? 0 : 10)
                               : 50 + MIN(found.location, 45ul);
  NSUInteger next = 0, first = 0;
  for (NSUInteger i = 0; i < source.length; ++i) {
    if ([source characterAtIndex:i] != [query characterAtIndex:next])
      continue;
    if (!next)
      first = i;
    if (++next == query.length)
      return 150 + i - first - next + 1;
  }
  return NSNotFound;
}

@interface StartEntry : NSObject
@property(nonatomic, copy) NSString *key, *title, *normalized, *keywords;
@property(nonatomic, copy) NSArray<NSString *> *terms;
@property(nonatomic, strong) NSImage *icon;
@property(nonatomic) NSInteger pin, recent, frequent, rank;
@property(nonatomic) BOOL running, activeProxy, solo, canClose, adminLaunch;
@end
@implementation StartEntry
@end

static NSImage *startIcon() {
  return [NSImage imageWithSize:NSMakeSize(512, 512) flipped:NO
      drawingHandler:^BOOL(NSRect rect) {
        NSBezierPath *tile = [NSBezierPath bezierPathWithRoundedRect:
            NSInsetRect(rect, 40, 40) xRadius:96 yRadius:96];
        NSGradient *color = [[NSGradient alloc]
            initWithStartingColor:[NSColor colorWithSRGBRed:0.06 green:0.81 blue:1 alpha:1]
            endingColor:[NSColor colorWithSRGBRed:0.08 green:0.26 blue:0.88 alpha:1]];
        [color drawInBezierPath:tile angle:-65];
        [NSColor.whiteColor setFill];
        for (int i = 0; i < 4; ++i)
          [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(
              137 + (i % 2) * 127, 137 + (i / 2) * 127, 111, 111)
              xRadius:9 yRadius:9] fill];
        return YES;
      }];
}

static NSImage *symbol(NSString *name, NSString *description = nil) {
  return [NSImage imageWithSystemSymbolName:name accessibilityDescription:description];
}

@interface StartPanel : NSPanel
@property(nonatomic, copy) NSDictionary *preferences;
@end
@implementation StartPanel
- (BOOL)canBecomeKeyWindow { return YES; }
@end

static BOOL startPopup(NSView *source, NSMenu *items) {
  if (!items || ![source.window isKindOfClass:StartPanel.class]) return NO;
  auto panel = (StartPanel *)source.window;
  auto popup = [ZPCommandPopup show:items from:source in:panel.contentView
                            width:258 drawer:NO toolbar:nil preferences:panel.preferences];
  if (!popup) return NO;
  __weak StartPanel *weak = panel;
  popup.onDismiss = ^{
    if (weak.isKeyWindow && weak.visible && !weak.firstResponder)
      [weak makeFirstResponder:weak.initialFirstResponder];
  };
  return YES;
}

@interface StartEntryCell : NSTableCellView
@property(nonatomic, strong) NSMenu *contextCommands;
@end
@implementation StartEntryCell
- (BOOL)accessibilityPerformShowMenu { return startPopup(self, self.contextCommands); }
- (void)rightMouseDown:(NSEvent *)event { [self accessibilityPerformShowMenu]; }
@end

@interface StartRow : NSTableRowView
@end
@implementation StartRow
- (void)drawSelectionInRect:(NSRect)rect {
  [zpSelection(((StartPanel *)self.window).preferences, zpDarkAppearance(self)) setFill];
  [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 2, 1)
          xRadius:8 yRadius:8] fill];
}
- (NSBackgroundStyle)interiorBackgroundStyle { return NSBackgroundStyleNormal; }
@end

// AppKit's recessed cell rescales template symbols and bitmap icons
// differently. Use a fixed image well so rows do not move as art arrives.
@interface StartButton : NSButton
@property(nonatomic, strong) NSTrackingArea *tracking;
@property(nonatomic) BOOL hover;
@property(nonatomic, strong) NSMenu *contextCommands;
@end
@implementation StartButton
- (BOOL)accessibilityPerformShowMenu {
  return self.enabled && startPopup(self, self.contextCommands);
}
- (void)rightMouseDown:(NSEvent *)event {
  if (![self accessibilityPerformShowMenu]) [super rightMouseDown:event];
}
- (void)mouseDown:(NSEvent *)event {
  if ((event.modifierFlags & NSEventModifierFlagControl) && [self accessibilityPerformShowMenu]) return;
  [super mouseDown:event];
}
- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (_tracking)
    [self removeTrackingArea:_tracking];
  _tracking = [[NSTrackingArea alloc] initWithRect:NSZeroRect
      options:NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow |
              NSTrackingInVisibleRect owner:self userInfo:nil];
  [self addTrackingArea:_tracking];
  _hover = NO;
}
- (void)mouseEntered:(NSEvent *)event { _hover = YES; self.needsDisplay = YES; }
- (void)mouseExited:(NSEvent *)event { _hover = NO; self.needsDisplay = YES; }
- (void)drawRect:(NSRect)rect {
  const BOOL tile = self.imagePosition == NSImageAbove;
  const BOOL heading = self.imagePosition == NSNoImage;
  const NSRect bounds = self.bounds;
  if ((_hover || self.highlighted) && self.enabled) {
    [(self.highlighted ? zpSelection(((StartPanel *)self.window).preferences, zpDarkAppearance(self))
                       : zpHoverColor(zpDarkAppearance(self))) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(bounds, 1, 1)
        xRadius:8 yRadius:8] fill];
  }
  NSColor *ink = self.enabled ? self.contentTintColor ?: NSColor.labelColor
                              : NSColor.disabledControlTextColor;
  NSMutableParagraphStyle *style = [NSMutableParagraphStyle new];
  style.alignment = heading ? NSTextAlignmentLeft : NSTextAlignmentCenter;
  style.lineBreakMode = NSLineBreakByTruncatingTail;
  NSDictionary *attributes = @{NSFontAttributeName:self.font,
      NSForegroundColorAttributeName:ink, NSParagraphStyleAttributeName:style};
  NSSize text = [self.title sizeWithAttributes:attributes];
  CGFloat width = MIN(text.width + 2, bounds.size.width - (heading || tile ? 10 : 30));
  CGFloat start = (bounds.size.width - 22 - width) * .5;
  CGFloat center = NSMidY(bounds);
  if (!heading) {
    NSRect image = tile ? NSMakeRect(NSMidX(bounds)-16, 8, 32, 32) :
                          NSMakeRect(start, center-8, 16, 16);
    if ([self.image isTemplate]) {
      auto color = [NSImageSymbolConfiguration configurationWithHierarchicalColor:ink];
      NSImage *icon = [self.image imageWithSymbolConfiguration:color];
      CGFloat scale = MIN(NSWidth(image) / MAX(1., icon.size.width),
                          NSHeight(image) / MAX(1., icon.size.height));
      NSSize size = NSMakeSize(icon.size.width * scale, icon.size.height * scale);
      image = NSMakeRect(NSMidX(image)-size.width/2, NSMidY(image)-size.height/2,
                         size.width, size.height);
      [icon drawInRect:image fromRect:NSZeroRect operation:NSCompositingOperationSourceOver
               fraction:1 respectFlipped:YES hints:nil];
    } else {
      [self.image drawInRect:image fromRect:NSZeroRect operation:NSCompositingOperationSourceOver
                    fraction:self.enabled ? 1 : .5 respectFlipped:YES hints:nil];
    }
  }
  [self.title drawInRect:NSMakeRect(heading ? 8 : tile ? (NSWidth(bounds)-width)/2 : start+22,
      tile ? 45 : round(center - text.height*.5), width, ceil(text.height)+2)
          withAttributes:attributes];
}
@end

@interface StartResults : NSTableView
@property(nonatomic, copy) NSString *pressedKey;
@end
@implementation StartResults
- (void)rightMouseDown:(NSEvent *)event {
  NSInteger row = [self rowAtPoint:[self convertPoint:event.locationInWindow fromView:nil]];
  if (row >= 0)
    [(StartEntryCell *)[self viewAtColumn:0 row:row makeIfNecessary:NO] accessibilityPerformShowMenu];
}
- (void)mouseDown:(NSEvent *)event {
  if (event.modifierFlags & NSEventModifierFlagControl) {
    [self rightMouseDown:event];
    return;
  }
  NSInteger row = [self rowAtPoint:[self convertPoint:event.locationInWindow fromView:nil]];
  self.pressedKey = row >= 0 ? [self viewAtColumn:0 row:row makeIfNecessary:NO].identifier : nil;
  [super mouseDown:event];
  self.pressedKey = nil;
}
@end

@interface StartMenu : NSObject <NSApplicationDelegate, NSSearchFieldDelegate,
                                NSTableViewDelegate, NSTableViewDataSource,
                                NSWindowDelegate>
@property(nonatomic, strong) StartPanel *panel;
@property(nonatomic, strong) NSSearchField *search;
@property(nonatomic, strong) NSTextField *caption, *empty, *allTitle;
@property(nonatomic, strong) NSScrollView *scroll;
@property(nonatomic, strong) StartResults *table;
@property(nonatomic, strong) NSButton *desktop, *files, *home, *disconnect;
@property(nonatomic, strong) NSButton *fixedHeading, *recentHeading, *frequentHeading, *backButton;
@property(nonatomic, strong) NSView *fixedTiles, *recentTiles;
@property(nonatomic, copy) NSArray<StartEntry *> *apps, *fixedApps, *recentApps, *frequentApps, *results;
@property(nonatomic, copy) NSDictionary<NSString *, StartEntry *> *byKey;
@property(nonatomic, copy) NSString *lang;
@property(nonatomic, strong) NSImage *fallback;
@property(nonatomic) BOOL paused, hasDesktop, preview, canLaunch, canPin;
@property(nonatomic, copy) NSString *chosenKey, *committedQuery;
@property(nonatomic) NSInteger group;
@property(nonatomic, copy) void (^output)(NSDictionary *);
@end

@implementation StartMenu
- (NSString *)text:(NSString *)zh traditional:(NSString *)tw english:(NSString *)en {
  return [_lang isEqual:@"en"] ? en : [_lang isEqual:@"zh-Hant"] ? tw : zh;
}
#define T(zh,tw,en) [self text:@zh traditional:@tw english:@en]

- (NSButton *)button:(NSString *)icon action:(SEL)action {
  NSButton *button = [StartButton buttonWithTitle:@"" target:self action:action];
  button.bezelStyle = NSBezelStyleRecessed;
  button.accessibilityElement = YES;
  button.accessibilityRole = NSAccessibilityButtonRole;
  button.showsBorderOnlyWhileMouseInside = YES;
  button.image = icon ? symbol(icon) : nil;
  button.imagePosition = icon ? NSImageLeading : NSNoImage;
  button.imageScaling = NSImageScaleProportionallyDown;
  button.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
  return button;
}
- (void)build {
  _lang = @"zh-Hans";
  _fallback = symbol(@"macwindow");
  _panel = [[StartPanel alloc] initWithContentRect:NSMakeRect(0, 0, 548, 594)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskFullSizeContentView
        backing:NSBackingStoreBuffered defer:NO];
  _panel.titleVisibility = NSWindowTitleHidden;
  _panel.titlebarAppearsTransparent = YES;
  _panel.movable = NO;
  _panel.floatingPanel = YES;
  _panel.hidesOnDeactivate = YES;
  _panel.releasedWhenClosed = NO;
  _panel.level = NSFloatingWindowLevel;
  _panel.collectionBehavior = NSWindowCollectionBehaviorMoveToActiveSpace |
                              NSWindowCollectionBehaviorFullScreenAuxiliary |
                              NSWindowCollectionBehaviorTransient;
  _panel.delegate = self;
  for (auto kind : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton})
    [_panel standardWindowButton:kind].hidden = YES;

  NSVisualEffectView *root = [NSVisualEffectView new];
  root.material = NSVisualEffectMaterialPopover;
  root.blendingMode = NSVisualEffectBlendingModeBehindWindow;
  root.state = NSVisualEffectStateActive;
  _panel.contentView = root;
  _search = [NSSearchField new];
  _search.controlSize = NSControlSizeLarge;
  _search.font = [NSFont systemFontOfSize:16];
  _search.sendsSearchStringImmediately = YES;
  _search.focusRingType = NSFocusRingTypeNone;
  _search.delegate = self;
  _search.target = self;
  _search.action = @selector(searchAction:);
  _panel.initialFirstResponder = _search;

  _fixedHeading = [self button:nil action:@selector(chooseGroup:)];
  _recentHeading = [self button:nil action:@selector(chooseGroup:)];
  _frequentHeading = [self button:nil action:@selector(chooseGroup:)];
  _backButton = [self button:nil action:@selector(backToAllApps:)];
  _backButton.contentTintColor = NSColor.controlAccentColor;
  _fixedTiles = [NSView new];
  _recentTiles = [NSView new];
  _allTitle = [NSTextField labelWithString:@""];
  for (NSControl *header in @[_fixedHeading, _recentHeading, _frequentHeading, _backButton, _allTitle]) {
    header.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    header.alignment = NSTextAlignmentLeft;
  }
  _caption = [NSTextField labelWithString:@""];
  _caption.textColor = NSColor.secondaryLabelColor;
  _caption.alignment = NSTextAlignmentRight;
  _caption.font = [NSFont systemFontOfSize:12];
  _empty = [NSTextField labelWithString:@""];
  _empty.textColor = NSColor.secondaryLabelColor;
  _empty.alignment = NSTextAlignmentCenter;
  _table = [StartResults new];
  NSTableColumn *column = [[NSTableColumn alloc] initWithIdentifier:@"apps"];
  column.resizingMask = NSTableColumnAutoresizingMask;
  [_table addTableColumn:column];
  _table.columnAutoresizingStyle = NSTableViewUniformColumnAutoresizingStyle;
  _table.headerView = nil;
  _table.rowHeight = 36;
  _table.style = NSTableViewStyleInset;
  _table.backgroundColor = NSColor.clearColor;
  _table.allowsMultipleSelection = NO;
  _table.delegate = self;
  _table.dataSource = self;
  _table.target = self;
  _table.action = @selector(chooseRow:);
  _scroll = [NSScrollView new];
  _scroll.drawsBackground = NO;
  _scroll.hasVerticalScroller = YES;
  _scroll.autohidesScrollers = YES;
  _scroll.documentView = _table;

  _desktop = [self button:@"display" action:@selector(shortcut:)];
  _files = [self button:@"folder" action:@selector(shortcut:)];
  _home = [self button:@"macwindow" action:@selector(shortcut:)];
  _disconnect = [self button:@"power" action:@selector(shortcut:)];
  _disconnect.contentTintColor = NSColor.systemRedColor;
  NSBox *rule = [NSBox new];
  rule.boxType = NSBoxSeparator;
  rule.frame = NSMakeRect(0, 52, 548, 1);
  for (NSView *view in @[_search, _fixedHeading, _recentHeading, _frequentHeading, _fixedTiles,
                          _recentTiles, _backButton, _allTitle, _caption, _scroll, _empty,
                          rule, _desktop, _files, _home, _disconnect])
    [root addSubview:view];
  _desktop.frame = NSMakeRect(14, 10, 144, 33);
  _files.frame = NSMakeRect(160, 10, 105, 33);
  _home.frame = NSMakeRect(267, 10, 139, 33);
  _disconnect.frame = NSMakeRect(408, 10, 126, 33);
  [self filter:NO];
}

- (void)updateLabels {
  _panel.title = T("Windows 开始","Windows 開始","Windows Start");
  _search.placeholderString = T("按名称或拼音搜索 Windows 应用","輸入名稱或拼音搜尋 Windows 應用程式","Search Windows apps by name or pinyin");
  _search.accessibilityLabel = _search.placeholderString;
  _fixedHeading.title = T("已固定","已釘選","Pinned");
  _recentHeading.title = T("最近使用","最近使用","Recently used");
  _frequentHeading.title = T("常用应用","常用應用程式","Frequently used");
  _frequentHeading.toolTip = T("按本次连接中应用切到前台的次数排序",
      "依本次連線中應用程式切換至前景的次數排序","Ranked by switches to each app during this session");
  _backButton.title = T("‹ 全部应用","‹ 所有應用程式","‹ All apps");
  _backButton.accessibilityLabel = T("返回全部应用","返回所有應用程式","Back to all apps");
  _backButton.toolTip = _backButton.accessibilityHelp =
      T("清空搜索并返回全部应用（Esc）","清除搜尋並返回所有應用程式（Esc）",
        "Clear search and return to all apps (Esc)");
  _desktop.title = _preview ? T("收起整屏","收起桌面","Hide preview")
                            : T("临时整屏","暫看桌面","Preview desktop");
  _desktop.enabled = _hasDesktop && !_paused;
  _desktop.toolTip = _preview
      ? T("回到融合窗口","回到融合視窗","Return to Fusion windows")
      : T("查看整个 Windows 桌面，保留融合窗口","查看完整 Windows 桌面，保留融合視窗","Show the Windows desktop and keep Fusion windows");
  _files.title = T("文件","檔案","Files");
  _home.title = T("主窗口","主視窗","Main window");
  _disconnect.title = T("断开","中斷連線","Disconnect");
}

- (void)apply:(NSDictionary *)snapshot {
  if (![snapshot isKindOfClass:NSDictionary.class] ||
      ![snapshot[@"apps"] isKindOfClass:NSArray.class] ||
      [snapshot[@"apps"] count] > 4096)
    return;
  _lang = snapshot[@"language"] ?: @"zh-Hans";
  NSDictionary *prefs = [snapshot[@"appearance"] isKindOfClass:NSDictionary.class] ? snapshot[@"appearance"] : @{};
  if (![prefs isEqual:_panel.preferences] || _paused != [snapshot[@"paused"] boolValue] ||
      _canLaunch != [snapshot[@"launch"] boolValue])
    [[ZPCommandPopup inside:_panel.contentView] dismiss];
  _panel.preferences = prefs;
  _panel.appearance = zpAppearance(snapshot);
  _paused = [snapshot[@"paused"] boolValue];
  _canLaunch = [snapshot[@"launch"] boolValue];
  _canPin = _canLaunch && !_paused && [snapshot[@"canPin"] boolValue];
  _preview = [snapshot[@"preview"] boolValue];
  _hasDesktop = [snapshot[@"desktop"] boolValue];
  NSMutableDictionary<NSString *, StartEntry *> *current = [NSMutableDictionary new];
  NSMutableArray *items = [NSMutableArray new], *pins = [NSMutableArray new],
                 *recent = [NSMutableArray new], *frequent = [NSMutableArray new];
  NSDictionary *art = snapshot[@"icons"];
  for (NSDictionary *row in snapshot[@"apps"]) {
    if (![row isKindOfClass:NSDictionary.class])
      continue;
    NSString *key = row[@"key"], *title = row[@"title"];
    if (![key isKindOfClass:NSString.class] || ![title isKindOfClass:NSString.class] ||
        !key.length || !title.length)
      continue;
    if (current[key])
      continue;
    StartEntry *entry = _byKey[key] ?: [StartEntry new];
    current[key] = entry;
    entry.key = key;
    NSString *keywords = [row[@"words"] isKindOfClass:NSString.class] ? row[@"words"] : @"";
    if (![entry.title isEqual:title] || ![entry.keywords isEqual:keywords]) {
      entry.keywords = keywords;
      entry.title = title;
      entry.normalized = fold(title);
      NSMutableArray *terms = [NSMutableArray new];
      for (NSString *part in [keywords componentsSeparatedByString:@" "]) {
        NSString *normalized = fold(part);
        if (normalized.length && ![entry.normalized isEqual:normalized] &&
            ![terms containsObject:normalized])
          [terms addObject:normalized];
      }
      entry.terms = terms;
    }
    if (art[key])
      entry.icon = catalogImage(art[key], 22);
    entry.running = [row[@"open"] boolValue];
    entry.adminLaunch = [row[@"adminLaunch"] boolValue];
    entry.activeProxy = entry.running && [row[@"active"] boolValue];
    entry.solo = [row[@"solo"] boolValue];
    entry.canClose = [row[@"canClose"] boolValue];
    entry.pin = row[@"pin"] ? [row[@"pin"] integerValue] : -1;
    entry.recent = row[@"recent"] ? [row[@"recent"] integerValue] : -1;
    entry.frequent = [row[@"frequent"] integerValue];
    [items addObject:entry];
    if (entry.pin >= 0)
      [pins addObject:entry];
    if (entry.recent >= 0)
      [recent addObject:entry];
    if (entry.frequent > 0 && entry.frequent <= 12)
      [frequent addObject:entry];
  }
  _byKey = current;
  _apps = [items sortedArrayUsingComparator:^NSComparisonResult(StartEntry *a,
                                                                StartEntry *b) {
    const auto order = [a.title localizedStandardCompare:b.title];
    return order == NSOrderedSame ? [a.key compare:b.key] : order;
  }];
  _fixedApps = [pins sortedArrayUsingDescriptors:@[
      [NSSortDescriptor sortDescriptorWithKey:@"pin" ascending:YES],
      [NSSortDescriptor sortDescriptorWithKey:@"title" ascending:YES]]];
  _recentApps = [recent sortedArrayUsingDescriptors:@[
      [NSSortDescriptor sortDescriptorWithKey:@"recent" ascending:YES]]];
  _frequentApps = [frequent sortedArrayUsingDescriptors:@[
      [NSSortDescriptor sortDescriptorWithKey:@"frequent" ascending:YES]]];
  [self filter:YES];
}

- (void)updateIcons:(NSDictionary *)icons {
  // A late Shell image should never replace the view under a mouse-down,
  // move the keyboard selection or disturb an in-progress IME composition.
  for (NSString *key in icons) {
    StartEntry *entry = _byKey[key];
    if (entry)
      entry.icon = catalogImage(icons[key], 22);
  }
  for (NSView *strip in @[_fixedTiles, _recentTiles]) {
    for (NSButton *tile in strip.subviews) {
      if (!icons[tile.identifier])
        continue;
      tile.image = [(_byKey[tile.identifier].icon ?: _fallback) copy];
      tile.image.size = NSMakeSize(32, 32);
      tile.needsDisplay = YES;
    }
  }
  const NSRange range = [_table rowsInRect:_table.visibleRect];
  for (NSUInteger i = range.location; i < NSMaxRange(range) && i < _results.count; ++i) {
    StartEntry *entry = _results[i];
    if (icons[entry.key]) {
      NSTableCellView *cell = [_table viewAtColumn:0 row:i makeIfNecessary:NO];
      if ([cell.identifier isEqual:entry.key])
        cell.imageView.image = entry.icon ?: _fallback;
    }
  }
}

- (NSMenu *)menuForEntry:(StartEntry *)entry {
  if (!entry || _paused || (!_canLaunch && !entry.running))
    return nil;
  NSMenu *menu = [[NSMenu alloc] initWithTitle:entry.title];
  BOOL pinned = entry.pin == 0; // Windows pins start at 1 and remain untouched.
  NSString *title = pinned ? T("从开始菜单取消固定","從開始功能表取消釘選","Unpin from Start")
                           : T("固定到开始菜单","釘選到開始功能表","Pin to Start");
  NSMenuItem *item = [menu addItemWithTitle:title action:@selector(setPin:) keyEquivalent:@""];
  item.target = self;
  item.image = symbol(pinned ? @"pin.slash" : @"pin");
  item.representedObject = @{@"action": pinned ? @"unpin" : @"pin", @"key":entry.key};
  item.hidden = !_canPin;
  NSMenuItem *open = [menu addItemWithTitle:entry.running ? T("显示窗口","顯示視窗","Show window")
                                                          : T("打开","打開","Open")
                                     action:@selector(openEntry:) keyEquivalent:@""];
  open.image = symbol(@"macwindow");
  open.target = self;
  open.representedObject = entry.key;
  NSMenuItem *options = [menu addItemWithTitle:T("应用设置…","應用程式設定…","App settings…")
                                       action:@selector(entrySettings:) keyEquivalent:@""];
  options.image = symbol(@"slider.horizontal.3");
  options.target = self;
  options.representedObject = entry.key;
  const BOOL showAdmin = _canLaunch && entry.adminLaunch;
  if (showAdmin || entry.activeProxy)
    [menu addItem:NSMenuItem.separatorItem];
  NSMenuItem *admin = [menu addItemWithTitle:T("以管理员身份运行","以系統管理員身分執行","Run as administrator")
                                      action:@selector(runAsAdministrator:) keyEquivalent:@""];
  admin.target = self;
  admin.hidden = !showAdmin;
  admin.representedObject = entry.key;
  admin.image = symbol(@"shield");
  if (entry.activeProxy) {
    if (showAdmin)
      [menu addItem:NSMenuItem.separatorItem];
    auto add = ^(NSString *action, NSString *name, NSString *icon) {
      NSMenuItem *command = [menu addItemWithTitle:name action:@selector(applicationAction:) keyEquivalent:@""];
      command.target = self;
      command.image = symbol(icon);
      command.representedObject = @{@"action": action, @"key": entry.key};
    };
    if (entry.solo)
      add(@"showAll", T("显示全部应用","顯示所有應用程式","Show all remote apps"), @"square.stack");
    else
      add(@"isolate", T("收起其他应用","收合其他應用程式","Hide other remote apps"), @"macwindow");
    add(@"quitLocal", T("退出本地代理","結束本機代理","Quit local proxy"), @"rectangle.portrait.and.arrow.right");
    if (entry.canClose)
      add(@"quitWindows", T("请求退出 Windows 应用","請求結束 Windows 應用程式","Request quit on Windows"), @"xmark.circle");
  }
  return menu;
}

- (void)applicationAction:(NSMenuItem *)sender {
  NSDictionary *choice = sender.representedObject;
  NSString *action = choice[@"action"];
  StartEntry *entry = _byKey[choice[@"key"]];
  if (_paused || !entry.activeProxy || ([action isEqual:@"quitWindows"] && !entry.canClose))
    return;
  [self dispatch:action key:entry.key];
}

- (void)openEntry:(NSMenuItem *)sender {
  [self dispatch:@"open" key:sender.representedObject];
}

- (void)entrySettings:(NSMenuItem *)sender {
  [self dispatch:@"preferences" key:sender.representedObject];
}

- (void)runAsAdministrator:(NSMenuItem *)sender {
  StartEntry *entry = _byKey[sender.representedObject];
  if (!_paused && _canLaunch && entry.adminLaunch)
    [self dispatch:@"launchAdmin" key:entry.key];
}

- (void)setPin:(NSMenuItem *)sender {
  NSDictionary *choice = sender.representedObject;
  if (_canPin && _output && _byKey[choice[@"key"]])
    _output(choice);
}

- (CGFloat)tiles:(NSView *)strip heading:(NSButton *)heading
           items:(NSArray<StartEntry *> *)items top:(CGFloat)top
          hidden:(BOOL)hidden {
  hidden |= !items.count;
  strip.hidden = heading.hidden = hidden;
  for (NSView *child in strip.subviews.copy)
    [child removeFromSuperview];
  if (hidden)
    return top;
  if (items.count > 6)
    heading.title = [heading.title stringByAppendingFormat:@"  ·  %lu  ›",
                                  (unsigned long)items.count];
  heading.frame = NSMakeRect(18, top - 24, 178, 24);
  strip.frame = NSMakeRect(16, top - 97, 516, 71);
  for (NSUInteger i = 0; i < MIN(items.count, 6ul); ++i) {
    StartEntry *entry = items[i];
    NSButton *tile = [self button:nil action:@selector(chooseTile:)];
    tile.identifier = entry.key;
    tile.image = [(entry.icon ?: _fallback) copy];
    tile.image.size = NSMakeSize(32, 32);
    tile.imagePosition = NSImageAbove;
    tile.title = entry.title;
    tile.font = [NSFont systemFontOfSize:11.5];
    tile.lineBreakMode = NSLineBreakByTruncatingTail;
    tile.toolTip = entry.title;
    ((StartButton *)tile).contextCommands = [self menuForEntry:entry];
    tile.frame = NSMakeRect(86 * i, 1, 84, 69);
    tile.enabled = !_paused;
    [strip addSubview:tile];
  }
  return top - 104;
}

- (void)filter:(BOOL)preserve {
  // Track only explicit navigation. As the first catalog arrives, a better
  // match may supersede the automatic suggestion but never a user's choice.
  if (!preserve)
    _chosenKey = nil;
  if (!preserve || ![(NSTextView *)_search.currentEditor hasMarkedText])
    _committedQuery = fold(_search.stringValue);
  NSString *query = _committedQuery ?: @"";
  auto source = _apps;
  if (_group == 1)
    source = _fixedApps;
  else if (_group == 2)
    source = _recentApps;
  else if (_group == 3)
    source = _frequentApps;
  if (!query.length) {
    _results = source;
  } else {
    NSMutableArray *matches = [NSMutableArray new];
    for (StartEntry *item in source) {
      NSInteger score = match(query, item.normalized);
      for (NSString *term in item.terms) {
        NSInteger alt = match(query, term);
        if (alt != NSNotFound)
          score = MIN(score, alt + (alt == 0 ? 2 : 20));
      }
      if (score != NSNotFound) {
        item.rank = score;
        [matches addObject:item];
      }
    }
    _results = [matches sortedArrayWithOptions:NSSortStable
                               usingComparator:^NSComparisonResult(StartEntry *a, StartEntry *b) {
      if (a.rank != b.rank)
        return a.rank < b.rank ? NSOrderedAscending : NSOrderedDescending;
      if (a.running != b.running)
        return a.running ? NSOrderedAscending : NSOrderedDescending;
      if ((a.pin >= 0) != (b.pin >= 0))
        return a.pin >= 0 ? NSOrderedAscending : NSOrderedDescending;
      // Keep the alphabetical list stable. Resolve equally good searches
      // by usage, so two editions of the same app need fewer keystrokes.
      if (a.recent != b.recent)
        return a.recent >= 0 && (b.recent < 0 || a.recent < b.recent)
            ? NSOrderedAscending : NSOrderedDescending;
      if (a.frequent != b.frequent)
        return a.frequent > 0 && (b.frequent <= 0 || a.frequent < b.frequent)
            ? NSOrderedAscending : NSOrderedDescending;
      return NSOrderedSame;
    }];
  }
  [self updateLabels];
  CGFloat top = _panel.contentView.bounds.size.height;
  _search.frame = NSMakeRect(21, top - 57, 506, 37);
  top -= 70;
  BOOL hide = query.length || _group || top < 360;
  top = [self tiles:_fixedTiles heading:_fixedHeading items:_fixedApps top:top hidden:hide];
  // Keep the app list tall and avoid duplicating recent tiles. The full
  // frequent ranking opens alongside Recent with the same keyboard controls.
  _recentHeading.hidden = _frequentHeading.hidden = YES;
  _frequentHeading.contentTintColor = nil;
  if (_recentApps.count && _frequentApps.count && !hide && top >= 360) {
    _frequentHeading.title = [_frequentHeading.title stringByAppendingFormat:@"  ·  %lu  ›",
                                    (unsigned long)_frequentApps.count];
    _frequentHeading.contentTintColor = NSColor.controlAccentColor;
    CGFloat width = ceil([_frequentHeading.title sizeWithAttributes:
        @{NSFontAttributeName:_frequentHeading.font}].width) + 20;
    _frequentHeading.frame = NSMakeRect(530 - width, top - 24, width, 24);
    _frequentHeading.hidden = NO;
  }
  top = [self tiles:_recentTiles heading:_recentApps.count ? _recentHeading : _frequentHeading
              items:_recentApps.count ? _recentApps : _frequentApps top:top hidden:hide || top < 360];
  _allTitle.stringValue = _group == 1 ? T("已固定","已釘選","Pinned") :
      _group == 2 ? T("最近使用","最近使用","Recently used") :
      _group == 3 ? T("常用应用","常用應用程式","Frequently used") :
      query.length ? T("搜索结果","搜尋結果","Search results") :
                     T("全部应用","所有應用程式","All apps");
  _caption.stringValue = _paused ? T("已暂停","已暫停","Paused") :
      _group ? T("Esc 返回","Esc 返回","Esc to go back") :
      [NSString stringWithFormat:@"%lu", (unsigned long)_results.count];
  CGFloat titleLeft = 25;
  _backButton.hidden = !_group;
  if (_group) {
    CGFloat width = ceil([_backButton.title sizeWithAttributes:
        @{NSFontAttributeName:_backButton.font}].width) + 20;
    _backButton.frame = NSMakeRect(17, top - 22, width, 24);
    titleLeft = NSMaxX(_backButton.frame) + 8;
  }
  _allTitle.frame = NSMakeRect(titleLeft, top - 20, 325 - titleLeft, 20);
  _caption.frame = NSMakeRect(326, top - 20, 195, 20);
  _scroll.frame = NSMakeRect(10, 60, 528, MAX(35, top - 88));
  _scroll.hidden = !_results.count;
  _empty.hidden = _results.count != 0;
  _empty.frame = NSMakeRect(20, NSMidY(_scroll.frame) - 11, 508, 22);
  _empty.stringValue = _apps.count ? T("没有匹配的应用","沒有符合的應用程式","No matching apps")
                                   : T("暂无可用应用","暫無可用應用程式","No apps available");
  [_table sizeLastColumnToFit];
  [_table reloadData];
  if (_results.count) {
    StartEntry *chosen = _chosenKey ? _byKey[_chosenKey] : nil;
    NSUInteger row = chosen ? [_results indexOfObjectIdenticalTo:chosen] : _chosenKey ? NSNotFound : 0;
    if (row == NSNotFound) {
      // A selected instance closed. Return must not open its neighbour.
      [_table deselectAll:nil];
      return;
    }
    [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
    if (!preserve || query.length)
      [_table scrollRowToVisible:row];
  }
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)table {
  return _results.count;
}

- (NSTableRowView *)tableView:(NSTableView *)table rowViewForRow:(NSInteger)row {
  return [StartRow new];
}

- (NSView *)tableView:(NSTableView *)table viewForTableColumn:(NSTableColumn *)column
                  row:(NSInteger)row {
  if (row < 0 || row >= (NSInteger)_results.count)
    return nil;
  StartEntry *entry = _results[row];
  StartEntryCell *cell = [[StartEntryCell alloc] initWithFrame:
      NSMakeRect(0, 0, column.width, 36)];
  cell.identifier = entry.key;
  NSImageView *image = [NSImageView imageViewWithImage:entry.icon ?: _fallback];
  image.frame = NSMakeRect(6, 6, 24, 24);
  image.imageScaling = NSImageScaleProportionallyUpOrDown;
  [cell addSubview:image];
  cell.imageView = image;
  NSTextField *title = [NSTextField labelWithString:entry.title];
  title.font = [NSFont systemFontOfSize:13.5];
  title.lineBreakMode = NSLineBreakByTruncatingTail;
  title.frame = NSMakeRect(41, 8, MAX(40, column.width - 150), 20);
  title.autoresizingMask = NSViewWidthSizable;
  [cell addSubview:title];
  cell.textField = title;
  cell.toolTip = entry.title;
  cell.contextCommands = [self menuForEntry:entry];
  if (entry.pin == 0) {
    NSImageView *pin = [NSImageView imageViewWithImage:
        symbol(@"pin.fill", T("已固定到开始菜单","已釘選到開始功能表","Pinned to Start"))];
    pin.frame = NSMakeRect(column.width - (entry.running ? 105 : 29), 11, 13, 13);
    pin.autoresizingMask = NSViewMinXMargin;
    pin.contentTintColor = NSColor.secondaryLabelColor;
    [cell addSubview:pin];
  }
  if (entry.running) {
    NSTextField *status = [NSTextField labelWithString:T("运行中","執行中","Running")];
    status.font = [NSFont systemFontOfSize:11];
    status.textColor = NSColor.secondaryLabelColor;
    status.alignment = NSTextAlignmentRight;
    status.frame = NSMakeRect(column.width - 108, 9, 94, 17);
    status.autoresizingMask = NSViewMinXMargin;
    [cell addSubview:status];
  }
  return cell;
}

- (void)dispatch:(NSString *)action key:(NSString *)key {
  if (_paused && ([action isEqual:@"open"] || [action isEqual:@"desktop"]))
    return;
  if (key && !_byKey[key])
    return;
  [_panel orderOut:nil];
  if (_output)
    _output(key ? @{@"action": action, @"key": key} : @{@"action": action});
}

- (void)chooseTile:(NSButton *)button {
  if (button.identifier.length)
    [self dispatch:@"open" key:button.identifier];
}
- (void)chooseGroup:(NSButton *)button {
  _group = button == _fixedHeading ? 1 : button == _recentHeading ? 2 : 3;
  [self filter:NO];
  [_panel makeFirstResponder:_search];
}
- (void)backToAllApps:(id)sender {
  _group = 0;
  _search.stringValue = @"";
  [self filter:NO];
  [_panel makeFirstResponder:_search];
}
- (void)chooseRow:(NSTableView *)sender {
  auto row = sender.clickedRow;
  if (row >= 0 && row < (NSInteger)_results.count &&
      [_results[row].key isEqual:_table.pressedKey])
    [self dispatch:@"open" key:_results[row].key];
}
- (void)shortcut:(NSButton *)button {
  if (button == _desktop && _hasDesktop)
    [self dispatch:@"desktop" key:nil];
  else if (button == _files)
    [self dispatch:@"files" key:nil];
  else if (button == _home)
    [self dispatch:@"home" key:nil];
  else if (button == _disconnect)
    [self dispatch:@"disconnect" key:nil];
}
- (void)dismissMenu {
  [[ZPCommandPopup inside:_panel.contentView] dismiss];
  // Give focus back through AppKit. Never activate a cached application
  // or send a synthetic key to the previous window.
  [_panel orderOut:nil];
  if (NSApp.active)
    [NSApp hide:nil];
}
- (void)controlTextDidChange:(NSNotification *)n {
  if (![(NSTextView *)[_search currentEditor] hasMarkedText])
    [self filter:NO];
}
- (void)searchAction:(id)sender {
  // The system clear button sends an action as well as Return.
  if (!_search.stringValue.length)
    [self filter:NO];
}
- (BOOL)control:(NSControl *)control textView:(NSTextView *)view
    doCommandBySelector:(SEL)sel {
  if (view.hasMarkedText)
    return NO;
  const auto count = (NSInteger)_results.count;
  const auto row = _table.selectedRow;
  if (sel == @selector(insertNewline:)) {
    if (row >= 0 && row < count)
      [self dispatch:@"open" key:_results[row].key];
    return YES;
  }
  if (sel == @selector(moveDown:) || sel == @selector(moveUp:)) {
    if (count) {
      NSInteger next = std::clamp<NSInteger>(
          row + (sel == @selector(moveDown:) ? 1 : -1), 0, count - 1);
      _chosenKey = _results[next].key;
      [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:next] byExtendingSelection:NO];
      [_table scrollRowToVisible:next];
    }
    return YES;
  }
  if (sel == @selector(cancelOperation:)) {
    if (_group || _search.stringValue.length) {
      [self backToAllApps:nil];
    } else {
      [self dismissMenu];
    }
    return YES;
  }
  return NO;
}

- (void)show {
  [[ZPCommandPopup inside:_panel.contentView] dismiss];
  NSPoint cursor = NSEvent.mouseLocation;
  NSScreen *screen = NSScreen.mainScreen;
  for (NSScreen *candidate in NSScreen.screens)
    if (NSPointInRect(cursor, candidate.frame))
      screen = candidate;
  auto visible = NSInsetRect(screen.visibleFrame, 9, 9);
  CGFloat width = 548;
  CGFloat height = MIN(594., NSHeight(visible));
  CGFloat x = cursor.x - width / 2;
  CGFloat y = NSMinY(visible);
  if (cursor.x < NSMinX(visible) || cursor.x > NSMaxX(visible))
    y = cursor.y - height / 2;
  x = MAX(NSMinX(visible), MIN(x, NSMaxX(visible) - width));
  y = MAX(NSMinY(visible), MIN(y, NSMaxY(visible) - height));
  [_panel setFrame:NSMakeRect(x, y, width, height) display:NO];
  // Reopening an already visible panel must also reset its field editor.
  [_search abortEditing];
  _group = 0;
  _search.stringValue = @"";
  [self filter:NO];
  [_panel makeKeyAndOrderFront:nil];
  [_panel makeFirstResponder:_search];
}
- (void)windowDidResignKey:(NSNotification *)notice {
  if (notice.object == _panel)
    [_panel orderOut:nil];
}
- (BOOL)applicationShouldHandleReopen:(NSApplication *)app
                   hasVisibleWindows:(BOOL)visible {
  [self show];
  return NO;
}
- (void)receive:(NSDictionary *)packet {
  if (![packet isKindOfClass:NSDictionary.class])
    return;
  if (packet.count == 1 && [packet[@"icons"] isKindOfClass:NSDictionary.class]) {
    [self updateIcons:packet[@"icons"]];
    return;
  }
  BOOL toggle = [packet isEqual:@{@"toggle":@YES}];
  if (!toggle && ![packet isEqual:@{@"show":@YES}]) {
    [self apply:packet];
    return;
  }
  // Only this helper's parent can issue a local reveal. A Dock click
  // remains available for other actions, including files and disconnect.
  if (_paused || !_canLaunch)
    return;
  if (toggle && _panel.keyWindow && _panel.visible) {
    [self dismissMenu];
    return;
  }
  if (NSApp.hidden)
    [NSApp unhideWithoutActivation];
  if (@available(macOS 14.0, *))
    [NSApp activate];
  else
    [NSApp activateIgnoringOtherApps:YES];
  [self show];
}
- (void)applicationDidResignActive:(NSNotification *)n {
  [_panel orderOut:nil];
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)app {
  return NO;
}

- (void)applicationDidFinishLaunching:(NSNotification *)n {
  NSApp.applicationIconImage = startIcon();
  [self build];
  _output = ^(NSDictionary *value) {
    NSData *data = [NSJSONSerialization dataWithJSONObject:value options:0 error:nil];
    if (data && data.length < 1023) {
      fwrite(data.bytes, 1, data.length, stdout);
      fputc('\n', stdout);
      fflush(stdout);
    }
  };
  // The parent owns both ends of the lifetime. The menu never opens a
  // socket, queries Windows on demand or writes application data to disk.
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    char *line = nullptr;
    size_t capacity = 0;
    ssize_t n;
    while ((n = getline(&line, &capacity, stdin)) > 0) {
      @autoreleasepool {
        if (n > 48 * 1024 * 1024 || line[n - 1] != '\n')
          break;
        auto data = [NSData dataWithBytesNoCopy:line length:n freeWhenDone:NO];
        NSDictionary *packet = [NSJSONSerialization JSONObjectWithData:data
                                                         options:0 error:nil];
        if (!packet)
          break;
        dispatch_sync(dispatch_get_main_queue(), ^{ [self receive:packet]; });
      }
    }
    free(line);
    dispatch_async(dispatch_get_main_queue(), ^{ [NSApp terminate:nil]; });
  });
}
@end
#undef T

#ifdef ZP_START_FIXTURE
#include "../../../tests/e2e/StartMenuFixture.h"
#endif
int main(int argc, char **argv) {
  @autoreleasepool {
    [NSApplication sharedApplication];
#ifdef ZP_START_FIXTURE
    return testStartMenu();
#else
    if (argc != 2 || strcmp(argv[1], "--catalog-stdio") ||
        isatty(STDIN_FILENO))
      return 2;
    StartMenu *menu = [StartMenu new];
    NSApp.delegate = menu;
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    [NSApp run];
#endif
  }
  return 0;
}
