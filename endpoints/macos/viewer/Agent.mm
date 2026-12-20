// Each process owns the NSWindows of exactly one remote app. The parent
// alone owns the WebRTC session. Pipes close when either process exits.
#include "AccessibilityRefresh.h"
#include "ActivationIntent.h"
#include "CaptionGesture.h"
#include "CursorStyle.h"
#include "FrameMemory.h"
#include "KeyBindings.h"
#include "LayerFrame.h"
#include "RemoteAccessibility.h"
#include "ResizePreview.h"
#include "Viewport.h"
#include "pointer-trace.h"
#include "window-corners.h"
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#include <arpa/inet.h>
#include <cmath>
#include <unistd.h>

static zeph::FrameMemory sharedPixels;
namespace zk = zeph::keys;
static void emitJSON(NSDictionary *j) {
  NSData *data = [NSJSONSerialization dataWithJSONObject:j options:0 error:nil];
  if (!data)
    return;
  fwrite(data.bytes, 1, data.length, stdout);
  fputc('\n', stdout);
  fflush(stdout);
}
static CGImageRef bitmap(NSData *data, int w, int h) {
  if (w < 1 || h < 1 || (uint64_t)w * h * 4 != data.length)
    return nil;
  CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
  CGDataProviderRef provider =
      CGDataProviderCreateWithCFData((__bridge CFDataRef)data);
  CGImageRef img =
      CGImageCreate(w, h, 8, 32, w * 4, space,
                    (uint32_t)kCGBitmapByteOrder32Little |
                        (uint32_t)kCGImageAlphaPremultipliedFirst,
                    provider, nil, false, kCGRenderingIntentDefault);
  CGDataProviderRelease(provider);
  CGColorSpaceRelease(space);
  return img;
}
static NSString *word(NSDictionary *preferences, NSString *zh, NSString *tw,
                      NSString *en) {
  NSString *language = preferences[@"language"];
  return [language isEqual:@"en"]        ? en
         : [language isEqual:@"zh-Hant"] ? tw
                                         : zh;
}
static void workspace(NSInteger section) {
  emitJSON(@{@"type" : @"workspace", @"section" : @(section)});
}
@interface RemoteWindow : NSWindow
@property(nonatomic) BOOL restoreFusionEdges;
@property(nonatomic, weak) RemoteWindow *dialogOwner;
- (void)finishFullscreenResize;
@end
@implementation RemoteWindow
- (BOOL)canBecomeKeyWindow {
  return YES;
}
- (BOOL)canBecomeMainWindow {
  return YES;
}
- (void)toggleFullScreen:(id)sender {
  // AppKit decides the full-screen size before calling the transition
  // delegate. Let it resize a borderless window only while in that Space.
  if (!(self.styleMask &
        (NSWindowStyleMaskFullScreen | NSWindowStyleMaskResizable))) {
    self.restoreFusionEdges = YES;
    self.styleMask |= NSWindowStyleMaskResizable;
  }
  [super toggleFullScreen:sender];
}
- (void)finishFullscreenResize {
  if (self.restoreFusionEdges) {
    self.styleMask &= ~NSWindowStyleMaskResizable;
    self.restoreFusionEdges = NO;
  }
}
@end

static RemoteWindow *makeRemoteWindow(BOOL desktop, NSRect content) {
  // A second, invisible AppKit title bar can intercept Windows tab controls
  // and clip the source twice. Keep system chrome on whole desktops only.
  // Only the desktop uses native frame resizing. In a borderless fusion
  // window AppKit can claim the outermost few points before Surface sees
  // mouseDown. Give that entire strip to the same remote resize gesture.
  NSWindowStyleMask mask = NSWindowStyleMaskMiniaturizable;
  if (desktop)
    mask |= NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
            NSWindowStyleMaskResizable;
  RemoteWindow *w =
      [[RemoteWindow alloc] initWithContentRect:content
                                      styleMask:NSWindowStyleMask(mask)
                                        backing:NSBackingStoreBuffered
                                          defer:NO];
  w.acceptsMouseMovedEvents = YES;
  w.hasShadow = YES;
  w.releasedWhenClosed = NO;
  w.collectionBehavior |= NSWindowCollectionBehaviorFullScreenPrimary;
  if (!desktop) {
    w.opaque = NO;
    w.backgroundColor = NSColor.clearColor;
    w.movable = NO;
    w.movableByWindowBackground = NO;
  }
  return w;
}

// Use the received event, never the current global mouse location. The
// latter can already belong to a later gesture when the host replies.
static NSPoint eventPosition(NSEvent *event, NSWindow *window) {
  if (auto mouse = event.CGEvent)
    return CGEventGetUnflippedLocation(mouse);
  return [window convertPointToScreen:event.locationInWindow];
}

static constexpr CGFloat edgeWidth = 5;

enum class DeskKey : NSInteger {
  Default = 31,
  Raw,
  Mac,
  Windows,
  Start,
  Switch,
  Tasks
};
@protocol SurfaceFocus <NSObject>
- (void)surfacePressed:(NSWindow *)window;
- (void)surfaceBecameKey:(NSWindow *)window;
- (void)surfaceMinimized:(NSWindow *)window;
@end
@interface Surface : NSView <NSTextInputClient, NSWindowDelegate,
                             NSMenuItemValidation, RemoteAccessibilityOwner>
- (void)desktopKey:(NSMenuItem *)sender;
- (void)refreshControl;
- (BOOL)canUseDesktopKeys;
- (BOOL)rawInput;
@property(nonatomic, copy) NSDictionary<NSString *, RemoteElement *> *controls;
@property(nonatomic, copy) NSArray *controlRoots;
@property(nonatomic, readonly) BOOL axPending;
@property(nonatomic, readonly) NSUInteger axSerial;
@property(nonatomic, strong) NSTimer *axTimer;
- (void)invalidateAX;
- (void)refreshAX;
@property(nonatomic) CFTimeInterval caretAt;
- (void)discardNodes;
- (void)receiveAX:(NSDictionary *)j;
@property(nonatomic, copy) NSDictionary *meta;
@property(nonatomic, copy) NSDictionary *config;
@property(nonatomic, copy) NSString *marked;
@property(nonatomic) BOOL usedLocalIME;
@property(nonatomic, strong) CALayer *pixels;
@property(nonatomic, strong) CALayer *resizeCover;
@property(nonatomic, strong) CALayer *remoteMarker;
@property(nonatomic) NSPoint remotePoint;
@property(nonatomic) zeph::PointerShape pointerShape;
- (void)clearPointer;
- (void)receivePointer:(NSDictionary *)event;
@property(nonatomic, strong) NSTextField *waiting;
@property(nonatomic, strong) NSTimer *resizeTimer;
@property(nonatomic, copy) void (^afterPress)(void);
@property(nonatomic, weak) id<SurfaceFocus> focusOwner;
@property(nonatomic) BOOL ready, applying, localDrag, pendingFocus;
@property(nonatomic) NSPoint lastMouse, pan, caret;
@property(nonatomic) CGFloat zoom, scale, wheelX, wheelY, pinch;
@property(nonatomic) BOOL waitForScrollStart, waitForPinchStart;
@property(nonatomic) BOOL panning;
@property(nonatomic) NSUInteger pressedButtons, gesture;
@property(nonatomic) NSPoint dragPoint;
- (BOOL)pointerHeld;
- (void)receiveCaption:(NSDictionary *)reply;
@property(nonatomic) NSUInteger resizeToken;
@property(nonatomic) NSUInteger holdToken;
@property(nonatomic) CFTimeInterval lastHover;
@property(nonatomic, strong) NSPopUpButton *screenChoice;
@property(nonatomic, strong) NSTextField *controlState;
@property(nonatomic, strong) NSTitlebarAccessoryViewController *tools;
@property(nonatomic, strong) NSButton *fusionButton, *fitButton, *moreButton;
@property(nonatomic, strong) NSStackView *buttons;
@property(nonatomic, strong) NSVisualEffectView *floating;
@property(nonatomic, strong) NSTimer *dismiss;
@property(nonatomic) BOOL pinned, bottom, changingSpace;
@property(nonatomic, strong) NSTrackingArea *tracking;
@property(nonatomic) NSSize desired, issued;
@property(nonatomic) NSUInteger edges;
@property(nonatomic) NSInteger sentInterest;
- (void)reportInterest;
@property(nonatomic) NSRect dragStart;
@property(nonatomic) CFTimeInterval geometryAt, activationAt;
@property(nonatomic, strong) NSMutableSet<NSNumber *> *held;
- (void)update:(NSDictionary *)row;
- (BOOL)frameBytes:(const uint8_t *)bytes length:(size_t)length
             width:(int)w height:(int)h;
#ifdef ZP_AX_FIXTURE
- (BOOL)frameData:(NSData *)data width:(int)w height:(int)h;
#endif
- (void)action:(NSString *)name extras:(NSDictionary *)extras;
- (void)configure:(NSDictionary *)options;
- (void)fitWindow:(id)sender;
- (void)actualPixels:(id)sender;
- (void)resetZoom:(id)sender;
- (void)requestSize;
- (void)recoverSize;
- (void)receiveResize:(NSDictionary *)event;
- (void)endResize:(NSUInteger)token;
- (void)placeTools;
- (void)showTools;
@end
static NSMenu *desktopKeys(NSDictionary *options, id target) {
  auto menu = [[NSMenu alloc]
      initWithTitle:word(options, @"键盘", @"鍵盤", @"Keyboard")];
  auto add = [&](DeskKey tag, NSString *zh, NSString *tw, NSString *en) {
    auto item = [menu addItemWithTitle:word(options, zh, tw, en)
                                action:@selector(desktopKey:)
                         keyEquivalent:@""];
    item.tag = NSInteger(tag);
    item.target = target;
  };
  add(DeskKey::Default, @"释放按键并恢复默认设置", @"釋放按鍵並還原預設值",
      @"Release Keys and Restore Defaults");
  NSMenuItem *release = menu.itemArray.firstObject;
  release.keyEquivalent = @"\033";
  release.keyEquivalentModifierMask =
      NSEventModifierFlagControl | NSEventModifierFlagOption;
  add(DeskKey::Raw, @"临时直通普通按键", @"暫時直通一般按鍵",
      @"Temporarily Pass Through Keystrokes");
  add(DeskKey::Mac, @"临时使用 macOS 输入法", @"暫時使用 macOS 輸入法",
      @"Use macOS Input Temporarily");
  add(DeskKey::Windows, @"临时使用 Windows 输入法", @"暫時使用 Windows 輸入法",
      @"Use Windows Input Temporarily");
  [menu addItem:NSMenuItem.separatorItem];
  add(DeskKey::Start, @"打开开始菜单  (Ctrl + Esc)",
      @"開啟開始功能表  (Ctrl + Esc)", @"Open Start (Ctrl + Esc)");
  add(DeskKey::Switch, @"切换应用  (Alt + Tab)", @"切換應用程式  (Alt + Tab)",
      @"Switch App (Alt + Tab)");
  add(DeskKey::Tasks, @"任务视图  (Win + Tab)", @"工作檢視  (Win + Tab)",
      @"Task View (Win + Tab)");
  return menu;
}
@implementation Surface {
  zk::KeyMap bindings;
  // The OS can keep repeating a physical key after focus or control changes.
  // A repeat belongs only to the surface that received its current key down.
  NSMutableIndexSet *pressedCodes;
  zeph::CaptionGesture captionRequest;
  NSPoint lastDragInWindow;
  bool hadDrag, retaking;
  bool pendingPanel, restorePanelShadow;
  uint64_t otherGestures[5];
  zeph::PointerTrace nextLayer;
  DeskKey deskKey;
  zeph::AccessibilityRefresh ax;
}
- (instancetype)initWithFrame:(NSRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.wantsLayer = YES;
    deskKey = DeskKey::Default;
    _zoom = 1.;
    _scale = 1.;
    self.layer.backgroundColor = NSColor.blackColor.CGColor;
    _pixels = [CALayer layer];
    _pixels.contentsGravity = kCAGravityResizeAspect;
    _pixels.magnificationFilter = kCAFilterLinear;
    _pixels.minificationFilter = kCAFilterTrilinear;
    [self.layer addSublayer:_pixels];
    _waiting = [NSTextField labelWithString:@"等待远端画面"];
    _waiting.textColor = NSColor.whiteColor;
    [self addSubview:_waiting];
    _held = [NSMutableSet set];
    pressedCodes = [NSMutableIndexSet indexSet];
    [self registerForDraggedTypes:@[
      NSPasteboardTypeFileURL, NSPasteboardTypeString, NSPasteboardTypePNG,
      NSPasteboardTypeTIFF
    ]];
  }
  return self;
}
- (void)resetCursorRects {
  [super resetCursorRects];
  if (!self.ready || [self.config[@"paused"] boolValue] ||
      ![self.config[@"canControl"] boolValue] ||
      [self.meta[@"restricted"] boolValue])
    return;
  auto area = [self viewport];
  auto frame = NSIntersectionRect(
      self.visibleRect, NSMakeRect(area.x, area.y, area.width, area.height));
  if (![self isDesktop] && !self.changingSpace &&
      !(self.window.styleMask & NSWindowStyleMaskFullScreen)) {
    const auto w = NSWidth(self.bounds), h = NSHeight(self.bounds);
    if (w > edgeWidth * 2 && h > edgeWidth * 2) {
      const NSRect body = NSInsetRect(self.bounds, edgeWidth, edgeWidth);
      frame = NSIntersectionRect(frame, body);
      // Disjoint rectangles let a remote text or hand cursor coexist
      // with local edges without relying on AppKit registration order.
      for (const auto x : {0., w - edgeWidth}) {
        [self
            addCursorRect:NSMakeRect(x, edgeWidth, edgeWidth, NSHeight(body))
                   cursor:zeph::surfaceCursor(zeph::PointerShape::Horizontal)];
        for (const auto y : {0., h - edgeWidth}) {
          const auto corner = (x == 0) != (y == 0)
                                  ? zeph::PointerShape::NorthWest
                                  : zeph::PointerShape::NorthEast;
          [self addCursorRect:NSMakeRect(x, y, edgeWidth, edgeWidth)
                       cursor:zeph::surfaceCursor(corner)];
        }
      }
      for (const auto y : {0., h - edgeWidth})
        [self addCursorRect:NSMakeRect(edgeWidth, y, NSWidth(body), edgeWidth)
                     cursor:zeph::surfaceCursor(zeph::PointerShape::Vertical)];
    }
  }
  if (!NSIsEmptyRect(frame))
    [self addCursorRect:frame cursor:zeph::surfaceCursor(self.pointerShape)];
}
- (void)placeMarker {
  if (!self.remoteMarker || self.remoteMarker.hidden)
    return;
  auto area = [self viewport];
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  self.remoteMarker.position =
      CGPointMake(area.x + self.remotePoint.x * area.width,
                  area.y + (1 - self.remotePoint.y) * area.height);
  [CATransaction commit];
}
- (void)clearPointer {
  self.remoteMarker.hidden = YES;
  if (self.pointerShape != zeph::PointerShape::Arrow) {
    self.pointerShape = zeph::PointerShape::Arrow;
    [self.window invalidateCursorRectsForView:self];
  }
}
- (void)receivePointer:(NSDictionary *)event {
  if (!self.ready || ![event[@"epoch"] isEqual:self.meta[@"epoch"]] ||
      ![event[@"id"] isEqual:self.meta[@"id"]] ||
      ![event[@"track"] isEqual:self.meta[@"track"]] ||
      ![event[@"geometry"] isEqual:self.meta[@"geometry"]] ||
      ![event[@"inputVersion"] isEqual:self.config[@"inputVersion"]])
    return;
  const bool observing = [self.config[@"paused"] boolValue] ||
                         ![self.config[@"canControl"] boolValue] ||
                         [self.meta[@"restricted"] boolValue];
  const int role = [event[@"shape"] intValue];
  if (!zeph::validPointerShape(role) ||
      observing != bool([event[@"observing"] boolValue]))
    return;
  if (!observing) {
    self.remoteMarker.hidden = YES;
    if (self.pointerShape != zeph::PointerShape(role)) {
      self.pointerShape = zeph::PointerShape(role);
      [self.window invalidateCursorRectsForView:self];
    }
    return;
  }
  const double x = [event[@"x"] doubleValue], y = [event[@"y"] doubleValue];
  if (!event[@"x"] || !event[@"y"] || !zeph::validPointerPosition(x, y))
    return;
  // A colored location marker, not a second interactive mouse arrow.
  if (!self.remoteMarker) {
    self.remoteMarker = [CALayer layer];
    self.remoteMarker.bounds = CGRectMake(0, 0, 13, 13);
    self.remoteMarker.cornerRadius = 6.5;
    self.remoteMarker.borderWidth = 2;
    self.remoteMarker.borderColor = NSColor.whiteColor.CGColor;
    self.remoteMarker.backgroundColor = NSColor.systemBlueColor.CGColor;
    self.remoteMarker.shadowOpacity = .45;
    self.remoteMarker.shadowRadius = 2;
    self.remoteMarker.shadowOffset = CGSizeMake(0, -1);
    [self.layer addSublayer:self.remoteMarker];
  }
  self.remotePoint = NSMakePoint(x, y);
  self.remoteMarker.hidden = NO;
  [self placeMarker];
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
  if (!self.ready || !self.meta || [self.config[@"paused"] boolValue] ||
      !(sender.draggingSourceOperationMask & NSDragOperationCopy))
    return NSDragOperationNone;
  NSPasteboard *board = sender.draggingPasteboard;
  NSArray *sensitive = @[
    @"org.nspasteboard.ConcealedType", @"org.nspasteboard.TransientType",
    @"org.nspasteboard.AutoGeneratedType", @"org.zephpane.clipboard.received",
    @"com.agilebits.onepassword"
  ];
  if ([board availableTypeFromArray:sensitive] ||
      board.pasteboardItems.count > 32)
    return NSDragOperationNone;
  for (NSPasteboardItem *entry in board.pasteboardItems)
    if ([entry availableTypeFromArray:sensitive])
      return NSDragOperationNone;
  if ([board.types containsObject:NSPasteboardTypeFileURL])
    return [self.config[@"canReceiveFiles"] boolValue] ? NSDragOperationCopy
                                                       : NSDragOperationNone;
  if (board.pasteboardItems.count != 1)
    return NSDragOperationNone;
  if ([board availableTypeFromArray:@[
        NSPasteboardTypePNG, NSPasteboardTypeTIFF
      ]])
    return [self.config[@"dropImage"] boolValue] ? NSDragOperationCopy
                                                 : NSDragOperationNone;
  return [self.config[@"dropText"] boolValue] &&
                 [board.types containsObject:NSPasteboardTypeString]
             ? NSDragOperationCopy
             : NSDragOperationNone;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
  if ([self draggingEntered:sender] != NSDragOperationCopy)
    return NO;
  NSPasteboard *board = sender.draggingPasteboard;
  if (![board.types containsObject:NSPasteboardTypeFileURL]) {
    NSString *type = [board
        availableTypeFromArray:@[ NSPasteboardTypePNG, NSPasteboardTypeTIFF ]];
    NSString *value = nil;
    if (type) {
      auto bytes = [board dataForType:type];
      if (!bytes.length || bytes.length > 12 * 1024 * 1024)
        return NO;
      value = [bytes base64EncodedStringWithOptions:0];
    } else {
      value = [board stringForType:NSPasteboardTypeString];
      if (!value.length ||
          [value lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 1024 * 1024)
        return NO;
    }
    emitJSON(@{
      @"type" : @"dropContent",
      @"kind" : (type ? @"image" : @"text"),
      @"value" : value,
      @"id" : self.meta[@"id"],
      @"epoch" : self.meta[@"epoch"],
      @"geometry" : self.meta[@"geometry"],
      @"track" : self.meta[@"track"],
      @"viewerGeneration" : self.config[@"viewerGeneration"] ?: @0,
      @"inputVersion" : self.config[@"inputVersion"] ?: @0
    });
    return YES;
  }
  NSArray<NSURL *> *urls = [sender.draggingPasteboard
      readObjectsForClasses:@[ NSURL.class ]
                    options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
  if (!urls.count || urls.count > 32 ||
      urls.count != board.pasteboardItems.count)
    return NO;
  NSMutableArray *values = [NSMutableArray array];
  NSUInteger total = 0;
  for (NSURL *url in urls) {
    NSString *value = url.absoluteString;
    if (!url.fileURL || !value.length || value.length > 12288)
      return NO;
    total += value.length;
    if (total > 128 * 1024)
      return NO;
    [values addObject:value];
  }
  emitJSON(@{
    @"type" : @"dropFiles",
    @"urls" : values,
    @"id" : self.meta[@"id"],
    @"epoch" : self.meta[@"epoch"],
    @"geometry" : self.meta[@"geometry"],
    @"viewerGeneration" : self.config[@"viewerGeneration"] ?: @0,
    @"inputVersion" : self.config[@"inputVersion"] ?: @0,
    @"track" : self.meta[@"track"]
  });
  return YES;
}
- (BOOL)acceptsFirstResponder {
  return YES;
}
- (BOOL)acceptsFirstMouse:(NSEvent *)e {
  return YES;
}
- (NSView *)hitTest:(NSPoint)point {
  // Status text is informational. It must not eat a local window drag.
  NSView *hit = [super hitTest:point];
  return hit && hit == self.waiting ? self : hit;
}
- (zeph::Viewport)viewport {
  return zeph::contain([self.meta[@"width"] doubleValue],
                       [self.meta[@"height"] doubleValue], NSWidth(self.bounds),
                       NSHeight(self.bounds), [self isDesktop] ? self.zoom : 1.,
                       self.pan.x, self.pan.y);
}
- (BOOL)offersAX {
  return [self.config[@"axEnabled"] boolValue] &&
         [self.meta[@"inspectable"] boolValue] && ![self isDesktop] &&
         self.ready && self.window.visible && !self.window.miniaturized;
}
- (BOOL)axPending {
  return ax.pending();
}
- (NSUInteger)axSerial {
  return ax.serial();
}
- (void)retirePublished {
  for (RemoteElement *e in self.controls.allValues) {
    e.surface = nil;
    e.node = nil;
    e.accessibilityEnabled = NO;
    e.accessibilityIdentifier = nil;
    e.accessibilityLabel = nil;
    e.accessibilityChildren = @[];
  }
  self.controls = nil;
  self.controlRoots = nil;
}
- (void)discardNodes {
  // Replies already in the pipe must never repopulate a retired tree.
  ax.revoke();
  [self.axTimer invalidate];
  self.axTimer = nil;
  [self retirePublished];
}
- (NSRect)elementFrame:(NSDictionary *)node {
  if (!node || ![self offersAX] || self.controls[node[@"element"]].node != node)
    return NSZeroRect;
  auto viewport = [self viewport];
  double xScale = viewport.width / MAX(1., [self.meta[@"width"] doubleValue]);
  double yScale = viewport.height / MAX(1., [self.meta[@"height"] doubleValue]);
  NSRect area = NSMakeRect(
      viewport.x + xScale * [node[@"x"] doubleValue],
      viewport.y + viewport.height -
          yScale * ([node[@"y"] doubleValue] + [node[@"height"] doubleValue]),
      xScale * [node[@"width"] doubleValue],
      yScale * [node[@"height"] doubleValue]);
  return [self.window
      convertRectToScreen:[self
                              convertRect:NSIntersectionRect(self.bounds, area)
                                   toView:nil]];
}
static zeph::AccessibilityRefresh::Kind queryKind(NSString *action) {
  using Kind = zeph::AccessibilityRefresh::Kind;
  return [action isEqual:@"tree"]    ? Kind::Tree
         : [action isEqual:@"caret"] ? Kind::Caret
                                     : Kind::Action;
}
- (BOOL)sendAX:(NSDictionary *)request {
  if (![self offersAX])
    return NO;
  const auto kind = queryKind(request[@"action"]);
  auto token = ax.start(kind, CACurrentMediaTime());
  if (!token)
    return NO;
  if (!ax.published())
    [self retirePublished];
  emitJSON(@{
    @"type" : @"accessibility",
    @"query" : @(token),
    @"request" : request,
    @"id" : self.meta[@"id"],
    @"geometry" : self.meta[@"geometry"],
    @"track" : self.meta[@"track"],
    @"epoch" : self.meta[@"epoch"],
    @"viewerGeneration" : self.config[@"viewerGeneration"] ?: @0,
    @"inputVersion" : self.config[@"inputVersion"] ?: @0
  });
  return YES;
}
- (BOOL)allowsNode:(NSDictionary *)node {
  return node && [self offersAX] && [self.config[@"axInput"] boolValue] &&
         ![self.config[@"paused"] boolValue] && [node[@"enabled"] boolValue] &&
         self.controls[node[@"element"]].node == node &&
         ax.actionable(CACurrentMediaTime());
}
- (BOOL)performOnNode:(NSDictionary *)node
               action:(NSString *)action
                value:(NSString *)value {
  if (![self allowsNode:node] || ![node[@"actions"] containsObject:action] ||
      value.length > 4096)
    return NO;
  NSMutableDictionary *req =
      [@{@"element" : node[@"element"], @"action" : action} mutableCopy];
  if (value)
    req[@"text"] = value;
  ax.observe(CACurrentMediaTime());
  return [self sendAX:req];
}
- (void)scheduleAX:(CFTimeInterval)delay {
  [self.axTimer invalidate];
  __weak Surface *weak = self;
  self.axTimer =
      [NSTimer timerWithTimeInterval:delay
                             repeats:NO
                               block:^(NSTimer *timer) {
                                 Surface *surface = weak;
                                 if (!surface || surface.axTimer != timer)
                                   return;
                                 surface.axTimer = nil;
                                 if (surface->ax.observed(CACurrentMediaTime()))
                                   [surface refreshAX];
                               }];
  [NSRunLoop.mainRunLoop addTimer:self.axTimer forMode:NSRunLoopCommonModes];
}
- (void)invalidateAX {
  // Invalidate on local dispatch as well as on receipt. Never serve the
  // preceding value during a round trip. Video and hover are not inputs.
  const auto now = CACurrentMediaTime();
  if (!ax.observed(now) && !self.controlRoots && !self.axPending &&
      !self.axTimer)
    return;
  BOOL published = self.controlRoots != nil;
  [self.axTimer invalidate];
  self.axTimer = nil;
  [self retirePublished];
  if (ax.invalidate(now) && [self offersAX])
    [self scheduleAX:.08];
  if (published)
    NSAccessibilityPostNotification(self,
                                    NSAccessibilityLayoutChangedNotification);
}
- (void)refreshAX {
  if (![self offersAX] || self.axTimer)
    return;
  const auto now = CACurrentMediaTime();
  if (ax.expired(now)) {
    ax.invalidate(now);
    [self retirePublished];
  }
  if (!ax.shouldRead(now))
    return;
  [self sendAX:@{@"action" : @"tree", @"depth" : @10, @"limit" : @160}];
}
- (BOOL)isAccessibilityElement {
  return YES;
}
- (NSAccessibilityRole)accessibilityRole {
  return NSAccessibilityGroupRole;
}
- (NSString *)accessibilityLabel {
  return self.window.title;
}
- (NSArray *)accessibilityChildren {
  if ([self isDesktop] && self.floating && !self.floating.hidden)
    return NSAccessibilityUnignoredChildren(self.buttons.arrangedSubviews);
  if (![self offersAX])
    return @[];
  ax.observe(CACurrentMediaTime());
  [self refreshAX];
  return self.controlRoots ?: @[];
}
- (void)receiveAX:(NSDictionary *)j {
  if (![j[@"query"] isEqual:@(self.axSerial)] ||
      ![self.meta[@"track"] isEqual:j[@"track"]] ||
      ![self.meta[@"geometry"] isEqual:j[@"geometry"]] ||
      ![self.meta[@"epoch"] isEqual:j[@"epoch"]] ||
      !ax.accept(self.axSerial, queryKind(j[@"action"]), CACurrentMediaTime()))
    return;
  if (![self offersAX]) {
    [self discardNodes];
    return;
  }
  NSDictionary *result = j[@"result"];
  if ([j[@"action"] isEqual:@"caret"]) {
    NSDictionary *caret = result[@"caret"];
    if ([result[@"ok"] boolValue] && caret) {
      auto f = [self viewport];
      self.caret = NSMakePoint(
          f.x + [caret[@"x"] doubleValue] * f.width /
                    MAX(1., [self.meta[@"width"] doubleValue]),
          f.y + f.height -
              ([caret[@"y"] doubleValue] + [caret[@"height"] doubleValue]) *
                  f.height / MAX(1., [self.meta[@"height"] doubleValue]));
      [self.inputContext invalidateCharacterCoordinates];
    }
    return;
  }
  if (![j[@"action"] isEqual:@"tree"]) {
    [self invalidateAX];
    return;
  }
  if (![result[@"ok"] boolValue]) {
    [self retirePublished];
    const auto delay = ax.readFailure([result[@"error"] isEqual:@"busy"],
                                      CACurrentMediaTime());
    if (delay)
      [self scheduleAX:delay];
    return;
  }
  NSMutableDictionary *nodes = [NSMutableDictionary dictionary];
  NSMutableArray *roots = [NSMutableArray array];
  for (NSDictionary *row in result[@"nodes"]) {
    NSString *token = row[@"element"];
    if (![token isKindOfClass:NSString.class] || token.length != 64 ||
        nodes[token] || nodes.count >= 256)
      continue;
    NSString *name = row[@"name"];
    if (!name.length)
      name = row[@"automationId"];
    RemoteElement *parent = nodes[row[@"parent"] ?: @""];
    RemoteElement *element =
        [RemoteElement accessibilityElementWithRole:macRole(row[@"role"] ?: @"")
                                              frame:NSZeroRect
                                              label:name ?: @""
                                             parent:parent ?: self];
    element.node = row;
    element.surface = self;
    element.accessibilityEnabled = [row[@"enabled"] boolValue];
    element.accessibilityIdentifier = row[@"automationId"];
    if (parent)
      [parent accessibilityAddChildElement:element];
    else
      [roots addObject:element];
    nodes[token] = element;
  }
  [self retirePublished];
  self.controls = nodes;
  self.controlRoots = roots;
  ax.publish(CACurrentMediaTime());
  id hint = result[@"refreshActionsMs"];
  if ([hint isKindOfClass:NSNumber.class] && [hint integerValue] > 0 &&
      [hint integerValue] <= 30000 && [self.config[@"axInput"] boolValue] &&
      ![self.config[@"paused"] boolValue]) {
    const auto query = self.axSerial;
    const auto delay = MAX(250, [hint integerValue] + 30);
    __weak Surface *weak = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, delay * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                     Surface *s = weak;
                     if (![s offersAX] || ![s.config[@"axInput"] boolValue] ||
                         [s.config[@"paused"] boolValue])
                       return;
                     if (s->ax.refreshActions(query, CACurrentMediaTime()))
                       [s refreshAX];
                   });
  }
  NSAccessibilityPostNotification(self,
                                  NSAccessibilityLayoutChangedNotification);
}

- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (self.tracking)
    [self removeTrackingArea:self.tracking];
  self.tracking = [[NSTrackingArea alloc]
      initWithRect:NSZeroRect
           options:NSTrackingMouseMoved | NSTrackingActiveInKeyWindow |
                   NSTrackingInVisibleRect
             owner:self
          userInfo:nil];
  [self addTrackingArea:self.tracking];
}
- (void)removeResizeCover {
  if (!self.resizeCover)
    return;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  self.resizeCover.contents = nil;
  [self.resizeCover removeFromSuperlayer];
  self.resizeCover = nil;
  self.pixels.hidden = NO;
  [CATransaction commit];
}
- (void)layoutResizeCover {
  // A real window move, viewport zoom or full-screen transition never
  // requires a new Windows size. Do not cover any of those operations.
  const bool resizing = self.edges || self.inLiveResize || self.issued.width ||
                        self.desired.width || !self.ready;
  if (!resizing || !self.pixels.contents || [self isDesktop] ||
      self.changingSpace || self.window.styleMask & NSWindowStyleMaskFullScreen ||
      ![self.config[@"canControl"] boolValue] ||
      [self.config[@"paused"] boolValue] || [self.meta[@"restricted"] boolValue]) {
    [self removeResizeCover];
    return;
  }
  if (!self.resizeCover) {
    auto image = zeph::layerImage(self.pixels.contents);
    auto preview = zeph::makeResizePreview(image);
    CGImageRelease(image);
    if (!preview)
      return;
    self.resizeCover = [CALayer layer];
    self.resizeCover.contents = (__bridge id)preview;
    CGImageRelease(preview);
    self.resizeCover.contentsGravity = kCAGravityResizeAspectFill;
    self.resizeCover.masksToBounds = YES;
    self.resizeCover.cornerRadius = 8;
    self.resizeCover.cornerCurve = kCACornerCurveContinuous;
    [self.layer insertSublayer:self.resizeCover above:self.pixels];
    self.pixels.hidden = YES;
  }
  self.resizeCover.frame = self.bounds;
}
- (void)styleSurface {
  [self layoutResizeCover];
  self.pixels.mask = nil;
  if ([self isDesktop]) {
    self.layer.backgroundColor = NSColor.blackColor.CGColor;
    return;
  }
  if (pendingPanel && !self.ready) {
    // Briefly reserve an owned flyout's actual hit region. An empty or
    // ordered-out window could pass a click through to the editor beneath.
    self.layer.backgroundColor =
        [NSColor.windowBackgroundColor colorWithAlphaComponent:.12].CGColor;
    return;
  }
  if (self.resizeCover) {
    self.layer.backgroundColor = NSColor.clearColor.CGColor;
    return;
  }
  // No previous frame or a failed thumbnail allocation.
  if (!self.ready || self.edges || self.inLiveResize || self.desired.width ||
      self.issued.width) {
    self.layer.backgroundColor =
        self.pixels.contents ? NSColor.windowBackgroundColor.CGColor
                             : [NSColor colorWithWhite:.17 alpha:1].CGColor;
    return;
  }
  self.layer.backgroundColor = NSColor.clearColor.CGColor;
  NSString *encoded = self.meta[@"cornerInsets"];
  if (![encoded isKindOfClass:NSString.class] || !encoded.length ||
      encoded.length > 128)
    return;
  const int w = [self.meta[@"width"] intValue],
            h = [self.meta[@"height"] intValue];
  const auto corners =
      zeph::WindowCorners::decode(encoded.UTF8String ?: "", w, h);
  CGRect bounds = self.pixels.bounds;
  if (corners.empty() || CGRectIsEmpty(bounds))
    return;
  const CGFloat sx = CGRectGetWidth(bounds) / w,
                sy = CGRectGetHeight(bounds) / h;
  CGMutablePathRef path = CGPathCreateMutable();
  CGPathAddRect(path, nullptr, bounds);
  corners.visit(w, h, [&](int x, int y, int count) {
    CGPathAddRect(path, nullptr,
                  CGRectMake(x * sx, (h - y - 1) * sy, count * sx, sy));
  });
  CAShapeLayer *mask = [CAShapeLayer layer];
  mask.frame = bounds;
  mask.contentsScale = MAX(1., self.window.backingScaleFactor);
  mask.fillRule = kCAFillRuleEvenOdd;
  mask.path = path;
  CGPathRelease(path);
  self.pixels.mask = mask;
}
- (void)layout {
  [super layout];
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  auto visible = [self viewport];
  self.pixels.frame =
      NSMakeRect(visible.x, visible.y, visible.width, visible.height);
  self.layer.masksToBounds = YES;
  [self styleSurface];
  [self placeMarker];
  [self placeTools];
  [CATransaction commit];
  [self.waiting sizeToFit];
  self.waiting.frameSize = NSMakeSize(
      MIN(NSWidth(self.waiting.frame), MAX(1., NSWidth(self.bounds) - 24)),
      NSHeight(self.waiting.frame));
  [self.waiting setFrameOrigin:NSMakePoint(12, 12)];
}
- (zeph::PointerTrace)clickTrace:(BOOL)down {
  if (!zeph::PointerTrace::enabled())
    return {};
  return {[self.meta[@"epoch"] unsignedLongLongValue],
          [self.meta[@"id"] unsignedLongLongValue],
          [self.meta[@"track"] unsignedLongLongValue],
          [self.meta[@"geometry"] unsignedLongLongValue],
          [self.config[@"inputVersion"] unsignedLongLongValue],
          self.gesture,
          0,
          bool(down)};
}
- (void)action:(NSString *)name extras:(NSDictionary *)extras {
  const bool take = [name isEqual:@"retake"] && [self.config[@"canRetake"] boolValue];
  if (!self.ready || (([self.meta[@"restricted"] boolValue] ||
                       ([self.config[@"paused"] boolValue] && !take) ||
                       ![self.config[@"canControl"] boolValue]) &&
                      ![name isEqual:@"blur"]))
    return;
  NSMutableDictionary *j = [@{
    @"action" : name,
    @"id" : self.meta[@"id"],
    @"track" : self.meta[@"track"],
    @"geometry" : self.meta[@"geometry"],
    @"epoch" : self.meta[@"epoch"]
  } mutableCopy];
  j[@"inputVersion"] = self.config[@"inputVersion"] ?: @0;
  j[@"viewerGeneration"] = self.config[@"viewerGeneration"] ?: @0;
  [j addEntriesFromDictionary:extras];
  if (([name isEqual:@"down"] || [name isEqual:@"up"]) &&
      ![extras[@"button"] unsignedIntValue] &&
      [extras[@"gesture"] unsignedLongLongValue] &&
      zeph::PointerTrace::enabled()) {
    const auto trace = [self clickTrace:[name isEqual:@"down"]];
    trace.record("dispatch");
    if (!trace.down)
      nextLayer = trace;
  }
  emitJSON(j);
  if ([name isEqual:@"down"] || [name isEqual:@"up"] ||
      [name isEqual:@"text"] || [name isEqual:@"key"] ||
      [name isEqual:@"wheel"] || [name isEqual:@"zoom"])
    [self invalidateAX];
}
- (BOOL)isDesktop {
  return [self.meta[@"app"] length] == 0;
}
- (void)cancelComposition {
  // A pause or a mode change resets all surfaces. Do not instantiate a
  // text input context for every background window. A local key can still
  // be pending before the first marked string (for example, a dead key).
  const BOOL discard = self.usedLocalIME || self.marked != nil;
  self.usedLocalIME = NO;
  self.marked = nil;
  self.caretAt = 0;
  if (discard)
    [self.inputContext discardMarkedText];
}
- (void)discardGestures {
  self.pinch = self.wheelX = self.wheelY = 0;
  self.waitForScrollStart = self.waitForPinchStart = YES;
}
- (BOOL)awaitingInputTarget {
  return [self.config[@"clickToResume"] boolValue] ||
         [self.config[@"paused"] boolValue] ||
         ![self.config[@"canControl"] boolValue];
}
- (void)clearInteraction {
  self.afterPress = nil;
  deskKey = DeskKey::Default;
  retaking = false;
  [self refreshControl];
  [self.held removeAllObjects];
  [pressedCodes removeAllIndexes];
  self.pendingFocus = NO;
  self.pressedButtons = 0;
  captionRequest = {};
  nextLayer = {};
  ++_gesture;
  self.localDrag = NO;
  self.panning = NO;
  self.edges = 0;
  [self discardGestures];
  [self cancelComposition];
}
- (void)expireResizeHold {
  ++_holdToken;
  [self removeResizeCover];
  if (!self.ready && self.pixels.contents) {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    self.pixels.contents = nil;
    self.needsLayout = YES;
    self.waiting.hidden = NO;
    [CATransaction commit];
  }
}
- (void)endPanelWait {
  if (!pendingPanel)
    return;
  pendingPanel = false;
  if (restorePanelShadow)
    self.window.hasShadow = YES;
  self.waiting.hidden = self.ready;
  self.needsLayout = YES;
}
- (void)beginPanelWait {
  // One chance per new owned surface. A repeated metadata notification
  // cannot postpone the loading or capture-paused indication indefinitely.
  pendingPanel = true;
  restorePanelShadow = self.window.hasShadow;
  self.window.hasShadow = NO;
  self.waiting.hidden = YES;
  self.needsLayout = YES;
  [self layoutSubtreeIfNeeded];
  __weak Surface *weak = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 180 * NSEC_PER_MSEC),
                 dispatch_get_main_queue(), ^{
                   [weak endPanelWait];
                 });
}
- (void)refreshNoticeForKey:(BOOL)key {
  if (!self.ready)
    return;
  const BOOL restricted = [self.meta[@"restricted"] boolValue];
  const BOOL slow = [self.config[@"linkPaused"] boolValue];
  const BOOL canControl = [self.config[@"canControl"] boolValue];
  const BOOL paused = [self.config[@"paused"] boolValue];
  const BOOL viewOnly = ![self isDesktop] && !canControl;
  // The desktop has a control bar. In fusion only annotate the key window,
  // without covering every document when the Windows user takes over.
  const BOOL held = key && ![self isDesktop] && canControl && paused;
  const BOOL reselect = key && [self.config[@"clickToResume"] boolValue] &&
                        canControl && !paused;
  self.waiting.hidden = !restricted && !slow && !viewOnly && !reselect && !held;
  self.waiting.drawsBackground = !self.waiting.hidden;
  if (!self.waiting.hidden) {
    if (restricted)
      self.waiting.stringValue =
          word(self.config, @" 仅查看 · Windows 窗口权限较高 ",
               @" 僅檢視 · Windows 視窗權限較高 ",
               @" View only · Higher Windows privileges ");
    else if (slow && [self.config[@"desktopReturned"] boolValue])
      self.waiting.stringValue =
          word(self.config, @" 桌面已恢复 · 正在核对连接 ",
               @" 桌面已恢復 · 正在核對連線 ",
               @" Desktop restored · Checking connection ");
    else if (slow)
      self.waiting.stringValue =
          word(self.config, @" 网络延迟 · 输入已暂停 ",
               @" 網路延遲 · 輸入已暫停 ", @" Slow connection · Input paused ");
    else if (held && [self.config[@"manual"] boolValue])
      self.waiting.stringValue =
          word(self.config, @" Windows 已手动暂停控制 ",
               @" Windows 已手動暫停控制 ", @" Control paused on Windows ");
    else if (held && [self.config[@"canRetake"] boolValue])
      self.waiting.stringValue =
          word(self.config, @" Windows 本机优先 · 点击窗口接管 ",
               @" Windows 本機優先 · 點選視窗接管 ",
               @" Windows has control · Click to take over ");
    else if (held)
      self.waiting.stringValue =
          word(self.config, @" Windows 本机优先 · 远程输入已暂停 ",
               @" Windows 本機優先 · 遠端輸入已暫停 ",
               @" Local control on Windows · Remote input paused ");
    else if (reselect && [self.config[@"desktopRefusal"] isEqual:@"restricted"])
      self.waiting.stringValue =
          word(self.config, @" 管理员窗口仅可查看 · 请点选普通窗口 ",
               @" 系統管理員視窗僅能檢視 · 請點選一般視窗 ",
               @" Admin window is view only · Click a standard window ");
    else if (reselect && [self.config[@"desktopRefusal"] isEqual:@"return-target"])
      self.waiting.stringValue =
          word(self.config, @" 无法确认窗口权限 · 请点选普通窗口 ",
               @" 無法確認視窗權限 · 請點選一般視窗 ",
               @" Window permissions unknown · Click a standard window ");
    else if (reselect && [self.config[@"desktopReturned"] boolValue])
      self.waiting.stringValue =
          word(self.config, @" 桌面已恢复 · 点击目标后继续输入 ",
               @" 桌面已恢復 · 點選目標後繼續輸入 ",
               @" Desktop restored · Click your target to resume typing ");
    else if (reselect && [self.config[@"localHandoff"] boolValue])
      self.waiting.stringValue =
          word(self.config, @" 已交还控制 · 点击目标后继续输入 ",
               @" 已交還控制 · 點選目標後繼續輸入 ",
               @" Control returned · Click your target to resume typing ");
    else if (reselect)
      self.waiting.stringValue =
          word(self.config, @" 网络已恢复 · 点击目标后继续输入 ",
               @" 網路已恢復 · 點選目標後繼續輸入 ",
               @" Reconnected · Click your target to resume typing ");
    else
      self.waiting.stringValue = word(self.config, @" 仅查看 · 未允许远程输入 ",
                                      @" 僅檢視 · 未允許遠端輸入 ",
                                      @" View only · Remote input disabled ");
    self.waiting.backgroundColor = [NSColor colorWithWhite:0.12 alpha:0.9];
    self.waiting.lineBreakMode = NSLineBreakByTruncatingTail;
    self.needsLayout = YES;
  }
}
- (void)refreshNotice {
  [self refreshNoticeForKey:self.window.isKeyWindow];
}
- (void)configure:(NSDictionary *)options {
  const bool reset =
      self.config &&
      (![self.config[@"inputVersion"] isEqual:options[@"inputVersion"]] ||
       [self.config[@"viewerGeneration"] longLongValue] !=
           [options[@"viewerGeneration"] longLongValue] ||
       [self.config[@"paused"] boolValue] != [options[@"paused"] boolValue] ||
       [self.config[@"canControl"] boolValue] !=
           [options[@"canControl"] boolValue] ||
       (![self.config[@"clickToResume"] boolValue] &&
        [options[@"clickToResume"] boolValue]) ||
       ![self.config[@"desktopIme"] isEqual:options[@"desktopIme"]] ||
       ![self.config[@"rawKeys"] isEqual:options[@"rawKeys"]] ||
       ![self.config[@"keyProfile"] isEqual:options[@"keyProfile"]] ||
       ![self.config[@"keyBindings"] isEqual:options[@"keyBindings"]]);
  const bool scale =
      self.config &&
      (![self.config[@"scaleMode"] isEqual:options[@"scaleMode"]] ||
       ![self.config[@"zoom"] isEqual:options[@"zoom"]]);
  if (reset) {
    [self endPanelWait];
    if (self.desired.width || self.issued.width || self.edges)
      [self recoverSize];
    [self clearPointer];
    [self expireResizeHold];
    [self action:@"blur" extras:@{}];
    [self clearInteraction];
  }
  if (reset || ![options[@"axEnabled"] boolValue] ||
      ![self.config[@"axInput"] isEqual:options[@"axInput"]])
    [self discardNodes];
  self.config = options;
  if ([self awaitingInputTarget])
    [self discardGestures];
  bindings = {};
  NSDictionary *rules = options[@"keyBindings"];
  for (NSString *from in rules) {
    if (!bindings.bind(from.UTF8String, [rules[from] UTF8String])) {
      bindings = {};
      break;
    }
  }
  auto tr = [&](NSString *zh, NSString *tw, NSString *en) {
    return word(options, zh, tw, en);
  };
  self.waiting.stringValue =
      !self.meta || [self.meta[@"track"] longLongValue]
          ? tr(@"等待远端画面", @"等待遠端畫面", @"Waiting for video")
          : tr(@"采集暂停", @"擷取暫停", @"Capture paused");
  [self refreshNotice];
  [self refreshControl];
  self.fitButton.title = tr(@"适配", @"符合視窗", @"Fit");
  self.fusionButton.title = [options[@"preview"] boolValue]
                                ? tr(@"收起", @"收起", @"Hide")
                                : tr(@"融合", @"融合", @"Fusion");
  self.fusionButton.enabled = [options[@"canFusion"] boolValue];
  self.moreButton.toolTip = tr(@"会话操作", @"連線操作", @"Session actions");
  self.tools.hidden = self.floating || ![options[@"toolbar"] boolValue];
  if (![options[@"toolbar"] boolValue])
    self.floating.hidden = YES;
  [self.screenChoice removeAllItems];
  NSArray *screens = options[@"screens"];
  for (NSUInteger i = 0; i < screens.count; i++)
    [self.screenChoice
        addItemWithTitle:[NSString stringWithFormat:@"%@ %lu",
                                                    tr(@"显示器", @"顯示器",
                                                       @"Display"),
                                                    i + 1]];
  if (screens.count > 1)
    [self.screenChoice
        addItemWithTitle:tr(@"全部分屏", @"所有螢幕", @"All displays")];
  NSUInteger idx = [options[@"allScreens"] boolValue] && screens.count > 1
                       ? screens.count
                       : [screens indexOfObject:options[@"display"] ?: @""];
  if (idx != NSNotFound)
    [self.screenChoice selectItemAtIndex:idx];
  if (scale && self.meta)
    [self resetZoom:nil];
}
- (NSRect)available {
  NSScreen *screen = self.window.screen ?: NSScreen.mainScreen;
  NSRect usable = NSInsetRect(screen.visibleFrame, 18., 18.);
  CGFloat chrome = NSHeight(self.window.frame) - NSHeight(self.bounds);
  usable.size.height = MAX(90., usable.size.height - MAX(chrome, 0.));
  return usable;
}
- (void)applySize:(NSSize)size {
  if (size.width <= 0 || size.height <= 0 ||
      (self.window.styleMask & NSWindowStyleMaskFullScreen))
    return;
  self.applying = YES;
  NSRect safe = (self.window.screen ?: NSScreen.mainScreen).visibleFrame;
  NSRect old = self.window.frame;
  [self.window setContentSize:size];
  NSSize real = self.window.frame.size;
  NSPoint top = NSMakePoint(
      MAX(NSMinX(safe), MIN(NSMinX(old), NSMaxX(safe) - real.width)),
      MIN(NSMaxY(safe), MAX(NSMaxY(old), NSMinY(safe) + real.height)));
  [self.window setFrameTopLeftPoint:top];
  self.applying = NO;
  self.needsLayout = YES;
}
- (void)scaleToPixels:(BOOL)original zoom:(CGFloat)zoom {
  NSRect available = [self available];
  CGFloat w = [self.meta[@"width"] doubleValue],
          h = [self.meta[@"height"] doubleValue];
  self.scale = zeph::viewScale(
      w, h, [self.meta[@"dpi"] doubleValue], self.window.backingScaleFactor,
      NSWidth(available), NSHeight(available), original, zoom);
  [self applySize:NSMakeSize(round(w * self.scale), round(h * self.scale))];
}
- (void)actualPixels:(id)sender {
  self.pan = NSZeroPoint;
  self.zoom = 1.;
  [self scaleToPixels:YES zoom:1.];
}
- (void)resetZoom:(id)sender {
  self.zoom = 1.;
  self.pan = NSZeroPoint;
  [self scaleToPixels:[self.config[@"scaleMode"] isEqual:@"pixel"]
                 zoom:[self.config[@"zoom"] doubleValue] ?: 1.];
}
- (void)fitWindow:(id)sender {
  if ([self isDesktop]) {
    [self resetZoom:sender];
    return;
  }
  if (!self.ready || ![self.config[@"canControl"] boolValue] ||
      [self.config[@"paused"] boolValue])
    return;
  self.desired = [self available].size;
  self.scale = 96. / MAX(48., [self.meta[@"dpi"] doubleValue]);
  [self requestSize];
}
- (void)recoverSize {
  [self removeResizeCover];
  [self.resizeTimer invalidate];
  self.issued = NSZeroSize;
  self.desired = NSZeroSize;
  ++_resizeToken;
  [self resetZoom:nil];
}
- (void)receiveResize:(NSDictionary *)event {
  if (![event[@"ok"] boolValue])
    [self endResize:[event[@"resizeToken"] unsignedIntegerValue]];
}
- (void)endResize:(NSUInteger)token {
  const auto pixels = [&](CGFloat length) {
    return lround(length / MAX(.05, self.scale));
  };
  const bool changed =
      self.desired.width &&
      (pixels(self.issued.width) != pixels(self.desired.width) ||
       pixels(self.issued.height) != pixels(self.desired.height));
  switch (zeph::resizeEnd(self.issued.width ? self.resizeToken : 0, token,
                          self.edges || self.inLiveResize, changed)) {
  case zeph::ResizeEnd::Ignore:
    break;
  case zeph::ResizeEnd::Dragging:
    // Mouse-up will supply the final size. Do not jump during the drag.
    self.desired = self.issued = NSZeroSize;
    [self.resizeTimer invalidate];
    break;
  case zeph::ResizeEnd::NextSize:
    self.issued = NSZeroSize;
    [self requestSize];
    break;
  case zeph::ResizeEnd::Restore:
    [self recoverSize];
    break;
  }
}
- (void)update:(NSDictionary *)row {
  const bool fresh = !self.meta;
  auto version = [](NSDictionary *r) -> zeph::SurfaceVersion {
    return {[r[@"id"] longLongValue],    [r[@"epoch"] longLongValue],
            [r[@"track"] longLongValue], [r[@"geometry"] longLongValue],
            [r[@"width"] longLongValue], [r[@"height"] longLongValue],
            [r[@"dpi"] longLongValue]};
  };
  const bool sameContext = [self.meta[@"display"] isEqual:row[@"display"]] &&
                           [self.meta[@"owner"] isEqual:row[@"owner"]];
  const bool accessChanged =
      [self.meta[@"restricted"] boolValue] != [row[@"restricted"] boolValue];
  const bool allowed = !accessChanged && ![row[@"restricted"] boolValue] &&
                       [self.config[@"canControl"] boolValue] &&
                       ![self.config[@"paused"] boolValue];
  const auto preview = zeph::resizePreview(
      allowed, self.ready, self.issued.width > 0, self.pixels.contents != nil);
  const auto change =
      [row[@"app"] length] && [self.meta[@"app"] isEqual:row[@"app"]] &&
              sameContext
          ? zeph::surfaceChange(version(self.meta), version(row), preview)
          : zeph::FrameChange::Clear;
  BOOL changed = ![self.meta[@"track"] isEqual:row[@"track"]] ||
                 ![self.meta[@"geometry"] isEqual:row[@"geometry"]] ||
                 ![self.meta[@"epoch"] isEqual:row[@"epoch"]] ||
                 ![self.meta[@"id"] isEqual:row[@"id"]] ||
                 ![self.meta[@"app"] isEqual:row[@"app"]];
  if (changed || !allowed || !sameContext || [row[@"activeDialog"] boolValue])
    [self endPanelWait];
  if (changed || accessChanged || !sameContext ||
      ![row[@"inspectable"] boolValue])
    [self discardNodes];
  if ((accessChanged || !sameContext) &&
      (!changed || change == zeph::FrameChange::Reposition)) {
    // A view-only transition can keep the same pixels. Retire the old
    // pointer and press state even if the mouse has not moved.
    if (self.pointerHeld || self.held.count)
      [self action:@"blur" extras:@{}];
    if (self.desired.width || self.issued.width || self.edges)
      [self recoverSize];
    [self expireResizeHold];
    [self clearPointer];
    [self clearInteraction];
  }
  BOOL shapeChanged = ![(self.meta[@"cornerInsets"]
                             ?: @"") isEqual:(row[@"cornerInsets"] ?: @"")];
  self.meta = row;
  if (accessChanged)
    [self.window invalidateCursorRectsForView:self];
  if (shapeChanged) {
    self.needsLayout = YES;
    [self.window invalidateShadow];
  }
  self.window.title = row[@"title"] ?: @"Windows";
  if (!changed) {
    [self refreshNotice];
    return;
  }
  const bool resizing = change == zeph::FrameChange::AwaitResize ||
                        change == zeph::FrameChange::ContinueResize;
  [self clearPointer];
  auto continuingDrag =
      allowed && change != zeph::FrameChange::Clear ? self.edges : 0;
  [self clearInteraction];
  self.edges = continuingDrag;
  self.caret = NSZeroPoint;
  if (change == zeph::FrameChange::Reposition) {
    [self refreshNotice];
    self.sentInterest = -1;
    [self reportInterest];
    return;
  }
  self.needsLayout = YES;
  ++_resizeToken;
  self.geometryAt = CACurrentMediaTime();
  self.sentInterest = -1;
  if (!resizing)
    [self.resizeTimer invalidate];
  if (!resizing || NSEqualSizes(self.desired, self.issued))
    self.desired = NSZeroSize;
  self.issued = NSZeroSize;
  self.ready = NO;
  if (const auto delay =
          zeph::resizeHoldMs(change, [row[@"avc"] isEqual:@YES])) {
    const auto token = ++_holdToken;
    __weak Surface *weak = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, delay * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                     if (weak.holdToken == token)
                       [weak expireResizeHold];
                   });
  } else if (!resizing) {
    [self expireResizeHold];
    self.waiting.hidden = NO;
  }
  self.waiting.stringValue =
      [row[@"track"] longLongValue]
          ? word(self.config, @"等待远端画面", @"等待遠端畫面",
                 @"Waiting for video")
          : word(self.config, @"采集暂停", @"擷取暫停", @"Capture paused");
  if (fresh && allowed && [row[@"owner"] longLongValue] &&
      [row[@"track"] longLongValue] && ![self isDesktop] &&
      ![row[@"activeDialog"] boolValue])
    [self beginPanelWait];
  if (!self.inLiveResize && !self.edges && self.desired.width == 0) {
    if (resizing) {
      double w = [row[@"width"] doubleValue], h = [row[@"height"] doubleValue];
      NSRect safe = [self available];
      self.scale = MIN(self.scale, MIN(NSWidth(safe) / MAX(1., w),
                                       NSHeight(safe) / MAX(1., h)));
      [self applySize:NSMakeSize(round(w * self.scale), round(h * self.scale))];
    } else {
      [self resetZoom:nil];
    }
  }
}
#ifdef ZP_AX_FIXTURE
- (BOOL)frameData:(NSData *)data width:(int)w height:(int)h {
  return [self frameBytes:static_cast<const uint8_t *>(data.bytes)
                   length:data.length width:w height:h];
}
#endif
- (BOOL)frameBytes:(const uint8_t *)bytes length:(size_t)length
             width:(int)w height:(int)h {
  if (!zeph::sameAspect([self.meta[@"width"] doubleValue],
                        [self.meta[@"height"] doubleValue], w, h))
    return NO;
  if (!bytes || w < 1 || h < 1 || uint64_t(w) * h * 4 != length ||
      length > zeph::FrameMemory::capacity)
    return NO;
  id content = nil;
#ifdef ZP_AX_FIXTURE
  if (!getenv("ZP_TEST_BITMAP_FALLBACK"))
#endif
    content = CFBridgingRelease(zeph::makeLayerFrame(bytes, length, w, h));
  if (!content) {
    NSData *owned = [NSData dataWithBytes:bytes length:length];
    content = CFBridgingRelease(bitmap(owned, w, h));
  }
  if (!content)
    return NO;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  self.pixels.contents = content;
  if (!self.edges && !self.inLiveResize && !self.desired.width &&
      !self.issued.width)
    [self removeResizeCover];
  [CATransaction commit];
  if (nextLayer.gesture) {
    // The first subsequent layer update may contain an in-flight frame.
    nextLayer.record("layer");
    nextLayer = {};
  }
  if (!self.ready && self.geometryAt > 0) {
    fprintf(stderr, "metric=geometry_to_layer_ms id=%lld track=%lld ms=%.2f\n",
            [self.meta[@"id"] longLongValue],
            [self.meta[@"track"] longLongValue],
            1000 * (CACurrentMediaTime() - self.geometryAt));
  }
  if (self.activationAt > 0) {
    fprintf(stderr, "metric=activation_to_frame_ms id=%lld ms=%.2f\n",
            [self.meta[@"id"] longLongValue],
            1000 * (CACurrentMediaTime() - self.activationAt));
    self.activationAt = 0;
  }
  const BOOL firstFrame = !self.ready;
  self.ready = YES;
  ++_holdToken;
  if (firstFrame) {
    [self endPanelWait];
    self.needsLayout = YES;
    [self.window invalidateShadow];
    [self refreshNotice];
    [self.window invalidateCursorRectsForView:self];
  }
  [self reportInterest];
  if (self.pendingFocus) {
    self.pendingFocus = NO;
    if (![self.config[@"clickToResume"] boolValue])
      [self action:@"activate" extras:@{}];
  }
  if (self.desired.width > 0 && !self.inLiveResize)
    [self requestSize];
  return YES;
}
- (void)requestSize {
  if ([self isDesktop] || !self.ready || self.edges || self.desired.width == 0)
    return;
  if ([self.meta[@"restricted"] boolValue] ||
      ![self.config[@"canControl"] boolValue] ||
      [self.config[@"paused"] boolValue]) {
    [self recoverSize];
    return;
  }
  CGFloat scale = 1. / MAX(.05, self.scale);
  if (self.issued.width != 0)
    return;
  int w = lround(self.desired.width * scale),
      h = lround(self.desired.height * scale);
  self.issued = self.desired;
  if (abs(w - [self.meta[@"width"] intValue]) > 1 ||
      abs(h - [self.meta[@"height"] intValue]) > 1) {
    self.needsLayout = YES;
    const auto token = ++_resizeToken;
    [self
        action:@"resize"
        extras:@{@"width" : @(w), @"height" : @(h), @"resizeToken" : @(token)}];
    __weak Surface *weak = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC),
                   dispatch_get_main_queue(), ^{
                     [weak endResize:token];
                   });
  } else {
    self.issued = NSZeroSize;
    self.desired = NSZeroSize;
    [self removeResizeCover];
    self.needsLayout = YES;
  }
}
- (void)windowDidResize:(NSNotification *)n {
  if (self.applying || self.changingSpace || !self.meta || [self isDesktop] ||
      self.edges || (self.window.styleMask & NSWindowStyleMaskFullScreen))
    return;
  if (!self.issued.width && self.scale > 0 &&
      fabs(NSWidth(self.bounds) - [self.meta[@"width"] doubleValue] * self.scale) <= .5 &&
      fabs(NSHeight(self.bounds) - [self.meta[@"height"] doubleValue] * self.scale) <= .5) {
    self.desired = NSZeroSize;
    [self.resizeTimer invalidate];
    return;
  }
  self.desired = self.bounds.size;
  [self.resizeTimer invalidate];
  __weak Surface *weak = self;
  self.resizeTimer = [NSTimer scheduledTimerWithTimeInterval:.12
                                                     repeats:NO
                                                       block:^(NSTimer *t) {
                                                         [weak requestSize];
                                                       }];
}
- (void)windowDidEndLiveResize:(NSNotification *)n {
  if ([self isDesktop] || self.changingSpace ||
      self.window.styleMask & NSWindowStyleMaskFullScreen)
    return;
  self.desired = self.bounds.size;
  [self requestSize];
}
- (void)reportInterest {
  if (!self.meta || ![self.meta[@"track"] longLongValue] || !self.window ||
      !self.ready)
    return;
  NSInteger level =
      self.window.miniaturized || NSApp.hidden                        ? 0
      : !(self.window.occlusionState & NSWindowOcclusionStateVisible) ? 1
      : self.window.keyWindow                                         ? 3
                                                                      : 2;
  if (level == self.sentInterest)
    return;
  self.sentInterest = level;
  if (!level)
    [self clearPointer];
  emitJSON(@{
    @"type" : @"visibility",
    @"id" : self.meta[@"id"],
    @"epoch" : self.meta[@"epoch"],
    @"geometry" : self.meta[@"geometry"],
    @"track" : self.meta[@"track"],
    @"level" : @(level)
  });
}
- (void)windowDidChangeOcclusionState:(NSNotification *)n {
  [self reportInterest];
}
- (void)windowDidMiniaturize:(NSNotification *)n {
  [self.focusOwner surfaceMinimized:self.window];
  [self discardNodes];
  [self clearPointer];
  [self reportInterest];
}
- (void)windowDidDeminiaturize:(NSNotification *)n {
  [self reportInterest];
}
- (void)windowDidBecomeKey:(NSNotification *)n {
  [self.focusOwner surfaceBecameKey:self.window];
  if ([self.config[@"clickToResume"] boolValue] || [self.config[@"paused"] boolValue])
    [self refreshNoticeForKey:YES];
  [self reportInterest];
}
- (void)windowDidResignKey:(NSNotification *)n {
  if ([self.config[@"clickToResume"] boolValue] || [self.config[@"paused"] boolValue])
    [self refreshNoticeForKey:NO];
  if (self.edges && !self.issued.width && self.ready)
    [self recoverSize];
  [self reportInterest];
  self.pendingFocus = NO;
  [self action:@"blur" extras:@{}];
  [self clearInteraction];
}
- (BOOL)windowShouldClose:(NSWindow *)w {
  if ([self isDesktop]) {
    emitJSON(@{@"type" : @"view", @"kind" : @"close"});
    return NO;
  }
  [self action:@"close" extras:@{}];
  return NO;
}
- (BOOL)pointerHeld {
  return self.pressedButtons != 0;
}
- (void)pointer:(NSEvent *)e action:(NSString *)name right:(BOOL)right {
  // AppKit can keep routing a gesture to its original view across a pause.
  // A fresh press may drag before its acknowledgement makes the round trip.
  const bool wheel = [name isEqual:@"wheel"];
  if ((wheel || ([name isEqual:@"move"] && !self.pointerHeld)) &&
      [self awaitingInputTarget]) {
    [self discardGestures];
    return;
  }
  auto frame = [self viewport];
  const bool click = [name isEqual:@"down"], up = [name isEqual:@"up"];
  CGFloat rw = [self.meta[@"width"] doubleValue],
          rh = [self.meta[@"height"] doubleValue];
  if (!rw || !rh || !frame.width || !frame.height || self.issued.width > 0 ||
      self.desired.width > 0 || self.edges || !self.ready ||
      [self.meta[@"restricted"] boolValue]) {
    if (up && self.pointerHeld) {
      [self action:@"blur" extras:@{}];
      [self clearInteraction];
    }
    if (click || up)
      fprintf(stderr, "pointer=unavailable gesture=%lu ready=%d resize=%d\n",
              (unsigned long)self.gesture, self.ready,
              self.issued.width > 0 || self.desired.width > 0);
    return;
  }
  NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
  if (!frame.inside(p.x, p.y) && !self.pointerHeld)
    return;
  const auto [x, y] = frame.input(p.x, p.y, rw, rh);
  const bool drag = [name isEqual:@"move"] && self.pointerHeld;
  const NSInteger button =
      right ? 1 : (click || up || drag ? e.buttonNumber : 0);
  if (button < 0 || button > 4)
    return;
  const NSUInteger mask = 1U << button;
  if (click) {
    if ((self.pressedButtons & mask) || [self.config[@"paused"] boolValue] ||
        ![self.config[@"canControl"] boolValue])
      return;
    [self.focusOwner surfacePressed:self.window];
    self.pressedButtons |= mask;
    if (button)
      ++otherGestures[button];
    if (!button && self.pressedButtons == 1 && ![self isDesktop])
      captionRequest.begin(self.gesture);
    self.caret = p;
  }
  if (up) {
    if (!(self.pressedButtons & mask))
      return;
    self.pressedButtons &= ~mask;
  }
  if (wheel) {
    if (e.momentumPhase != NSEventPhaseNone) {
      if (self.waitForScrollStart || ![self.config[@"momentum"] boolValue])
        return;
    } else if (self.waitForScrollStart) {
      // A mouse wheel does not report a phase. Ignore empty end markers
      // so they cannot re-enable the inertia of an interrupted gesture.
      if (e.phase != NSEventPhaseBegan &&
          (e.phase != NSEventPhaseNone ||
           (e.scrollingDeltaX == 0 && e.scrollingDeltaY == 0)))
        return;
      self.waitForScrollStart = NO;
    }
    CGFloat mult = (e.hasPreciseScrollingDeltas ? 8. : 120.) *
                   ([self.config[@"invertWheel"] boolValue] ? -1. : 1.);
    self.wheelX -= e.scrollingDeltaX * mult;
    self.wheelY += e.scrollingDeltaY * mult;
    int step = [self.config[@"smooth"] boolValue] ? 1 : 120;
    for (int axis = 0; axis < 2; ++axis) {
      CGFloat remainder = axis ? self.wheelY : self.wheelX;
      int amount = int(remainder / step) * step;
      if (!amount)
        continue;
      if (axis)
        self.wheelY -= amount;
      else
        self.wheelX -= amount;
      [self action:name
            extras:@{
              @"x" : @(x),
              @"y" : @(y),
              @"horizontal" : @(axis == 0),
              @"delta" : @(amount)
            }];
    }
    return;
  }
  NSDictionary *payload = @{
    @"x" : @(x),
    @"y" : @(y),
    @"button" : @(button),
    @"count" : @(click ? e.clickCount : 0),
    @"shift" :
        @(click && !button && (e.modifierFlags & NSEventModifierFlagShift)),
    @"ctrl" : @(click && !button &&
                (e.modifierFlags &
                 (NSEventModifierFlagControl | NSEventModifierFlagCommand))),
    @"gesture" :
        @(click || up || drag || [name isEqual:@"retake"] ? (button ? otherGestures[button] : self.gesture)
                              : 0)
  };
  if (up && !button && !hadDrag && ![self isDesktop] &&
      NSEqualPoints(self.dragPoint, self.lastMouse) &&
      NSEqualRects(self.dragStart, self.window.frame)) {
    NSMutableDictionary *tap = [payload mutableCopy];
    tap[@"stationary"] = @YES;
    payload = tap;
  }
  [self action:name extras:payload];
}
- (void)mouseMoved:(NSEvent *)e {
  if (self.floating && [self.config[@"toolbar"] boolValue]) {
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    if (self.bottom ? p.y < 48 : p.y > NSHeight(self.bounds) - 60) {
      [self showTools];
      if (NSPointInRect(p, self.floating.frame))
        return;
    }
  }
  if (CACurrentMediaTime() - self.lastHover < .016 || self.pointerHeld ||
      self.localDrag)
    return;
  self.lastHover = CACurrentMediaTime();
  [self pointer:e action:@"move" right:NO];
}
- (void)otherMouseDown:(NSEvent *)e {
  captionRequest = {};
  [self pointer:e action:@"down" right:NO];
}
- (void)otherMouseUp:(NSEvent *)e {
  [self pointer:e action:@"up" right:NO];
}
- (void)otherMouseDragged:(NSEvent *)e {
  if (e.buttonNumber >= 2 && e.buttonNumber <= 4 &&
      (self.pressedButtons & (1U << e.buttonNumber)))
    [self pointer:e action:@"move" right:NO];
}
- (void)magnifyWithEvent:(NSEvent *)e {
  if (e.modifierFlags & NSEventModifierFlagOption) {
    self.pinch = 0;
    self.waitForPinchStart = YES;
    if ([self isDesktop]) {
      self.zoom = std::clamp(self.zoom * (1. + e.magnification), 1., 5.);
      self.needsLayout = YES;
    } else {
      CGFloat w = [self.meta[@"width"] doubleValue],
              h = [self.meta[@"height"] doubleValue];
      if (!w || !h)
        return;
      NSRect area = [self available];
      self.scale = MIN(MIN(NSWidth(area) / w, NSHeight(area) / h),
                       MAX(96. / w, self.scale * (1. + e.magnification)));
      [self applySize:NSMakeSize(round(w * self.scale), round(h * self.scale))];
    }
    return;
  }
  if ([self awaitingInputTarget] || !self.ready ||
      [self.meta[@"restricted"] boolValue]) {
    [self discardGestures];
    return;
  }
  if (self.waitForPinchStart) {
    if (e.phase != NSEventPhaseBegan &&
        (e.phase != NSEventPhaseNone || !e.magnification))
      return;
    self.waitForPinchStart = NO;
  }
  self.pinch += e.magnification;
  if (fabs(self.pinch) < .06)
    return;
  NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
  auto f = [self viewport];
  if (!f.inside(p.x, p.y))
    return;
  const auto [x, y] = f.input(p.x, p.y, [self.meta[@"width"] doubleValue],
                              [self.meta[@"height"] doubleValue]);
  [self action:@"zoom"
        extras:@{
          @"x" : @(x),
          @"y" : @(y),
          @"delta" : @(self.pinch > 0 ? 120 : -120)
        }];
  self.pinch = 0.;
}
- (void)mouseDown:(NSEvent *)e {
  if (self.pressedButtons & 1)
    return;
  self.afterPress = nil;
  ++_gesture;
  hadDrag = false;
  captionRequest = {};
  self.pendingFocus = NO;
  self.dragStart = self.window.frame;
  self.lastMouse = self.dragPoint = eventPosition(e, self.window);
  retaking = [self.config[@"canRetake"] boolValue] &&
             ![self.meta[@"restricted"] boolValue] &&
             !(e.modifierFlags & (NSEventModifierFlagControl | NSEventModifierFlagOption |
                                  NSEventModifierFlagCommand | NSEventModifierFlagShift));
  if (retaking)
    return;
  if (![self isDesktop] && ([self.meta[@"restricted"] boolValue] ||
                            [self.config[@"paused"] boolValue] ||
                            ![self.config[@"canControl"] boolValue])) {
    self.localDrag = YES;
    return;
  }
  if ((e.modifierFlags & NSEventModifierFlagOption) && [self isDesktop] &&
      self.zoom > 1.) {
    self.panning = YES;
    return;
  }
  if ((e.modifierFlags & NSEventModifierFlagOption) &&
      !(e.modifierFlags & NSEventModifierFlagControl)) {
    if ([self isDesktop])
      [self.window performWindowDragWithEvent:e];
    else
      self.localDrag = YES;
    return;
  }
  NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
  if (![self isDesktop] && !self.changingSpace &&
      !(self.window.styleMask & NSWindowStyleMaskFullScreen)) {
    self.edges = (p.x < edgeWidth ? 1 : 0) |
                 (p.x > NSWidth(self.bounds) - edgeWidth ? 2 : 0) |
                 (p.y < edgeWidth ? 4 : 0) |
                 (p.y > NSHeight(self.bounds) - edgeWidth ? 8 : 0);
    if (self.edges)
      return;
  }
  [self clickTrace:YES].record("event");
  [self pointer:e action:@"down" right:NO];
}
- (void)moveFromStart {
  NSPoint origin = self.dragStart.origin;
  [self.window
      setFrameOrigin:NSMakePoint(origin.x + self.dragPoint.x - self.lastMouse.x,
                                 origin.y + self.dragPoint.y -
                                     self.lastMouse.y)];
}
- (CGFloat)captionTravel {
  return hypot(self.dragPoint.x - self.lastMouse.x,
               self.dragPoint.y - self.lastMouse.y);
}
- (void)traceCaptionPosition {
  // Send the final Mac position only, not each drag sample. This private
  // message never requests a Windows move or sends a keyboard/mouse event.
  if (self.ready && self.window && ![self isDesktop] &&
      ![self.meta[@"owner"] longLongValue] && ![self.meta[@"menu"] boolValue] &&
      ![self.meta[@"restricted"] boolValue] && !self.window.miniaturized &&
      !(self.window.styleMask & NSWindowStyleMaskFullScreen) &&
      !NSEqualPoints(self.window.frame.origin, self.dragStart.origin)) {
    const NSRect frame = self.window.frame;
    emitJSON(@{@"type" : @"macPlacement", @"id" : self.meta[@"id"],
               @"epoch" : self.meta[@"epoch"], @"geometry" : self.meta[@"geometry"],
               @"track" : self.meta[@"track"], @"left" : @(NSMinX(frame)),
               @"top" : @(NSMaxY(frame)),
               @"viewerGeneration" : self.config[@"viewerGeneration"] ?: @0});
  }
  [self clickTrace:YES].record(
      NSEqualPoints(self.window.frame.origin, self.dragStart.origin)
          ? "local-still"
          : "local-moved");
}
- (void)applyCaption:(zeph::Caption)kind {
  if (kind == zeph::Caption::None || !self.ready || self.edges ||
      [self isDesktop] || self.localDrag ||
      [self.meta[@"restricted"] boolValue] ||
      [self.config[@"paused"] boolValue] ||
      ![self.config[@"canControl"] boolValue] || self.issued.width > 0 ||
      self.desired.width > 0 ||
      !NSEqualRects(self.window.frame, self.dragStart))
    return;
  if (kind == zeph::Caption::Move) {
    self.localDrag = self.pressedButtons == 1;
    [self moveFromStart];
    if (!self.localDrag)
      [self traceCaptionPosition];
  } else if (kind == zeph::Caption::Fit) {
    [self clickTrace:YES].record("local-fit");
    [self fitWindow:nil];
  } else if (kind == zeph::Caption::Minimize) {
    [self clickTrace:YES].record("local-minimize");
    [self.window miniaturize:nil];
  }
}
- (void)receiveCaption:(NSDictionary *)reply {
  if (![reply[@"id"] isEqual:self.meta[@"id"]] ||
      ![reply[@"gesture"] isEqual:@(self.gesture)] ||
      ![reply[@"inputVersion"] isEqual:self.config[@"inputVersion"]] ||
      ![reply[@"epoch"] isEqual:self.meta[@"epoch"]] ||
      ![reply[@"track"] isEqual:self.meta[@"track"]] ||
      ![reply[@"geometry"] isEqual:self.meta[@"geometry"]])
    return;
  const auto kind = [reply[@"kind"] isEqual:@"move"]  ? zeph::Caption::Move
                    : [reply[@"kind"] isEqual:@"fit"] ? zeph::Caption::Fit
                    : [reply[@"kind"] isEqual:@"minimize"]
                        ? zeph::Caption::Minimize
                        : zeph::Caption::None;
  [self applyCaption:captionRequest.receive(self.gesture, kind,
                                            CACurrentMediaTime(),
                                            self.captionTravel)];
}
- (void)mouseDragged:(NSEvent *)e {
  if (self.panning) {
    self.pan = NSMakePoint(self.pan.x + e.deltaX, self.pan.y - e.deltaY);
    auto f = [self viewport];
    self.pan = NSMakePoint(f.x - (NSWidth(self.bounds) - f.width) / 2,
                           f.y - (NSHeight(self.bounds) - f.height) / 2);
    self.needsLayout = YES;
    return;
  }
  // AppKit can also build a Quartz event from an already queued window-
  // relative location. A stationary release at the last drag coordinate
  // must not add our own left/bottom frame displacement a second time.
  // A new release coordinate still supplies the final coalesced movement.
  if (e.type == NSEventTypeLeftMouseUp && hadDrag &&
      NSEqualPoints(lastDragInWindow, e.locationInWindow) && e.deltaX == 0 &&
      e.deltaY == 0)
    return;
  lastDragInWindow = e.locationInWindow;
  // A coalesced final position is also handled here on mouse-up. Only
  // a genuine drag event invalidates an otherwise stationary title tap.
  if (e.type == NSEventTypeLeftMouseDragged)
    hadDrag = true;
  self.dragPoint = eventPosition(e, self.window);
  if (self.edges) {
    NSRect r = self.dragStart;
    NSPoint now = self.dragPoint;
    CGFloat dx = now.x - self.lastMouse.x, dy = now.y - self.lastMouse.y;
    if (self.edges & 1) {
      dx = MIN(dx, NSWidth(r) - 64);
      r.origin.x += dx;
      r.size.width -= dx;
    }
    if (self.edges & 2)
      r.size.width = MAX(64., r.size.width + dx);
    if (self.edges & 4) {
      dy = MIN(dy, NSHeight(r) - 48);
      r.origin.y += dy;
      r.size.height -= dy;
    }
    if (self.edges & 8)
      r.size.height = MAX(48., r.size.height + dy);
    [self.window setFrame:r display:YES];
    return;
  }
  if (self.localDrag) {
    [self moveFromStart];
    return;
  }
  if (self.pressedButtons & 1)
    [self pointer:e action:@"move" right:NO];
}
- (void)mouseUp:(NSEvent *)e {
  if (retaking) {
    retaking = false;
    const auto position = eventPosition(e, self.window);
    if (!hadDrag && [self.config[@"canRetake"] boolValue] &&
        std::hypot(position.x - self.lastMouse.x, position.y - self.lastMouse.y) <= 3)
      [self pointer:e action:@"retake" right:NO];
    return;
  }
  if (self.panning) {
    self.panning = NO;
    return;
  }
  // Coalesced events may carry the last point only in mouseUp.
  if (self.edges || self.localDrag)
    [self mouseDragged:e];
  else if (self.pressedButtons == 1)
    self.dragPoint = eventPosition(e, self.window);
  if (self.edges) {
    self.edges = 0;
    self.desired = self.bounds.size;
    [self requestSize];
    return;
  }
  if (self.localDrag && (self.pressedButtons & 1))
    [self traceCaptionPosition];
  const BOOL clicked = !self.localDrag && !hadDrag;
  self.localDrag = NO;
  // Option-drag never sent a remote button-down.
  if (self.pressedButtons & 1) {
    auto afterPress = self.afterPress;
    self.afterPress = nil;
    [self clickTrace:NO].record("event");
    [self pointer:e action:@"up" right:NO];
    [self
        applyCaption:captionRequest.release(self.gesture, CACurrentMediaTime(),
                                            self.captionTravel)];
    if (clicked && afterPress && self.window.keyWindow)
      afterPress();
  }
}
- (void)rightMouseDown:(NSEvent *)e {
  captionRequest = {};
  [self pointer:e action:@"down" right:YES];
}
- (void)rightMouseDragged:(NSEvent *)e {
  if (self.pressedButtons & 2)
    [self pointer:e action:@"move" right:YES];
}
- (void)rightMouseUp:(NSEvent *)e {
  [self pointer:e action:@"up" right:YES];
}
- (void)scrollWheel:(NSEvent *)e {
  [self pointer:e action:@"wheel" right:NO];
}
static int virtualKey(NSEvent *e) {
  switch (e.keyCode) {
  case 0:
    return 'A';
  case 1:
    return 'S';
  case 2:
    return 'D';
  case 3:
    return 'F';
  case 4:
    return 'H';
  case 5:
    return 'G';
  case 6:
    return 'Z';
  case 7:
    return 'X';
  case 8:
    return 'C';
  case 9:
    return 'V';
  case 11:
    return 'B';
  case 12:
    return 'Q';
  case 13:
    return 'W';
  case 14:
    return 'E';
  case 15:
    return 'R';
  case 16:
    return 'Y';
  case 17:
    return 'T';
  case 18:
    return '1';
  case 19:
    return '2';
  case 20:
    return '3';
  case 21:
    return '4';
  case 22:
    return '6';
  case 23:
    return '5';
  case 24:
    return 0xbb;
  case 25:
    return '9';
  case 26:
    return '7';
  case 27:
    return 0xbd;
  case 28:
    return '8';
  case 29:
    return '0';
  case 30:
    return 0xdd;
  case 31:
    return 'O';
  case 32:
    return 'U';
  case 33:
    return 0xdb;
  case 34:
    return 'I';
  case 35:
    return 'P';
  case 37:
    return 'L';
  case 38:
    return 'J';
  case 39:
    return 0xde;
  case 40:
    return 'K';
  case 41:
    return 0xba;
  case 42:
    return 0xdc;
  case 43:
    return 0xbc;
  case 44:
    return 0xbf;
  case 45:
    return 'N';
  case 46:
    return 'M';
  case 47:
    return 0xbe;
  case 49:
    return 0x20;
  case 50:
    return 0xc0;
  case 36:
  case 76:
    return 13;
  case 48:
    return 9;
  case 51:
    return 8;
  case 117:
    return 46;
  case 53:
    return 27;
  case 123:
    return 37;
  case 124:
    return 39;
  case 125:
    return 40;
  case 126:
    return 38;
  case 115:
    return 36;
  case 119:
    return 35;
  case 116:
    return 33;
  case 121:
    return 34;
  }
  NSString *s = e.charactersIgnoringModifiers.uppercaseString;
  if (s.length == 1) {
    unichar c = [s characterAtIndex:0];
    if (c >= 32 && c <= 90)
      return c;
    if (c >= NSF1FunctionKey && c <= NSF12FunctionKey)
      return 112 + c - NSF1FunctionKey;
  }
  return 0;
}
- (void)key:(int)vk down:(BOOL)down {
  if (!vk)
    return;
  if (down && vk == 'C' && [self.held containsObject:@17])
    [self action:@"key" extras:@{@"vk": @(vk), @"down": @YES, @"copyGesture": @YES}];
  else
    [self action:@"key" extras:@{@"vk" : @(vk), @"down" : @(down)}];
  if (down)
    [self.held addObject:@(vk)];
  else
    [self.held removeObject:@(vk)];
}
static zk::Chord chord(NSEvent *e) {
  unsigned mods = 0;
  auto flags = e.modifierFlags;
  if (flags & NSEventModifierFlagShift)
    mods |= zk::shift;
  if (flags & NSEventModifierFlagControl)
    mods |= zk::control;
  if (flags & NSEventModifierFlagOption)
    mods |= zk::option;
  if (flags & NSEventModifierFlagCommand)
    mods |= zk::command;
  return {virtualKey(e), mods};
}
- (BOOL)performKeyEquivalent:(NSEvent *)e {
  if (e.type == NSEventTypeKeyDown &&
      e.modifierFlags & NSEventModifierFlagCommand) {
    if (!zk::local(chord(e))) {
      [self keyDown:e];
      return YES;
    }
  }
  return [super performKeyEquivalent:e];
}
- (void)syncModifiers:(unsigned)mods {
  for (NSNumber *key in @[ @16, @17, @18 ]) {
    auto mask = key.intValue == 16   ? zk::shift
                : key.intValue == 17 ? zk::control
                                     : zk::option;
    BOOL down = (mods & mask) != 0;
    if (down != [self.held containsObject:key])
      [self key:key.intValue down:down];
  }
}
- (BOOL)rawInput {
  if ([self isDesktop]) {
    if (deskKey != DeskKey::Default)
      return deskKey != DeskKey::Mac;
    if ([self.config[@"desktopIme"] isEqual:@"windows"])
      return YES;
  }
  return [self.config[@"rawKeys"] boolValue];
}
- (void)refreshControl {
  auto tr = [&](NSString *zh, NSString *tw, NSString *en) {
    return word(self.config, zh, tw, en);
  };
  if ([self.config[@"linkPaused"] boolValue])
    self.controlState.stringValue = tr(@"网络延迟", @"網路延遲", @"Link slow");
  else if ([self.config[@"manual"] boolValue])
    self.controlState.stringValue = tr(@"已暂停", @"已暫停", @"Paused");
  else if ([self.config[@"paused"] boolValue])
    self.controlState.stringValue =
        tr(@"本机优先", @"本機優先", @"Local control");
  else if (![self.config[@"canControl"] boolValue])
    self.controlState.stringValue = tr(@"仅查看", @"僅檢視", @"View only");
  else if ([self.config[@"clickToResume"] boolValue])
    self.controlState.stringValue = tr(@"请点选", @"請點選", @"Click first");
  else if (deskKey == DeskKey::Default)
    self.controlState.stringValue = tr(@"可操作", @"可操作", @"Control");
  else if (deskKey == DeskKey::Raw)
    self.controlState.stringValue = tr(@"直通 ⌃⌥⎋", @"直通 ⌃⌥⎋", @"Raw ⌃⌥⎋");
  else
    self.controlState.stringValue =
        deskKey == DeskKey::Mac ? @"Mac ⌃⌥⎋" : @"Win ⌃⌥⎋";
  if (![self.config[@"canControl"] boolValue])
    self.controlState.toolTip =
        tr(@"仅查看。Windows 未允许使用键盘和鼠标。",
           @"僅檢視。Windows 未允許使用鍵盤和滑鼠。",
           @"View only. Windows has not granted keyboard and mouse access.");
  else if ([self.config[@"linkPaused"] boolValue])
    self.controlState.toolTip =
        tr(@"网络恢复后，请重新点击远端窗口。",
           @"網路恢復後，請重新點選遠端視窗。",
           @"Click the remote window again after the connection recovers.");
  else if ([self.config[@"manual"] boolValue])
    self.controlState.toolTip =
        tr(@"Windows 端已暂停控制。请等待对方恢复。",
           @"Windows 端已暫停控制。請等待對方恢復。",
           @"Control is paused on Windows. Wait for it to resume.");
  else if ([self.config[@"paused"] boolValue])
    self.controlState.toolTip =
        tr(@"Windows 本机正在操作。交还控制后请重新点击。",
           @"Windows 本機正在操作。交還控制後請重新點選。",
           @"Someone is using Windows. Click again when control returns.");
  else if ([self.config[@"desktopRefusal"] isEqual:@"restricted"])
    self.controlState.toolTip =
        tr(@"请在 Windows 本机操作管理员窗口，点击普通窗口后继续远程输入。",
           @"請在 Windows 本機操作系統管理員視窗，點選一般視窗後繼續遠端輸入。",
           @"Handle the admin window on Windows. Click a standard window to resume input.");
  else if ([self.config[@"clickToResume"] boolValue])
    self.controlState.toolTip =
        tr(@"先点击要操作的窗口，再使用键盘。",
           @"先點選要操作的視窗，再使用鍵盤。",
           @"Click the window you want to control before typing.");
  else
    self.controlState.toolTip =
        tr(@"按 ⌃⌥Esc 释放按键。再次点击远端后继续输入。",
           @"按 ⌃⌥Esc 釋放按鍵。再次點選遠端後繼續輸入。",
           @"Press ⌃⌥Esc to release keys. Click the "
           @"remote desktop to resume typing.");
}
- (BOOL)canType {
  return self.ready && ![self awaitingInputTarget] &&
         ![self.meta[@"restricted"] boolValue] && !self.issued.width && !self.desired.width;
}
- (BOOL)canUseDesktopKeys {
  return [self canType] && [self isDesktop] && self.window.isKeyWindow &&
         self.window.firstResponder == self && !self.pointerHeld &&
         !self.localDrag;
}
- (BOOL)validateMenuItem:(NSMenuItem *)item {
  if (item.action != @selector(desktopKey:))
    return YES;
  auto key = DeskKey(item.tag);
  item.state = (key != DeskKey::Default && key == deskKey)
                   ? NSControlStateValueOn
                   : NSControlStateValueOff;
  return key == DeskKey::Default ? [self isDesktop]
                                 : [self canUseDesktopKeys] && !self.held.count;
}
- (void)releaseDesktopKeys {
  if (![self isDesktop])
    return;
  [self action:@"blur" extras:@{}];
  [self clearInteraction];
}
- (void)desktopKey:(NSMenuItem *)sender {
  if (![self validateMenuItem:sender])
    return;
  auto key = DeskKey(sender.tag);
  int modifier = 0;
  int vk = 9;
  switch (key) {
  case DeskKey::Default:
    [self releaseDesktopKeys];
    return;
  case DeskKey::Raw:
  case DeskKey::Mac:
  case DeskKey::Windows:
    [self cancelComposition];
    deskKey = key == deskKey ? DeskKey::Default : key;
    [self refreshControl];
    [self showTools];
    return;
  case DeskKey::Start:
    modifier = 17;
    vk = 27;
    break;
  case DeskKey::Switch:
    modifier = 18;
    break;
  case DeskKey::Tasks:
    modifier = 91;
    break;
  default:
    return;
  }
  if (self.hasMarkedText)
    return;
  [self key:modifier down:YES];
  [self key:vk down:YES];
  [self key:vk down:NO];
  [self key:modifier down:NO];
}
- (void)keyDown:(NSEvent *)e {
  auto modifiers = e.modifierFlags &
                   (NSEventModifierFlagCommand | NSEventModifierFlagOption |
                    NSEventModifierFlagControl | NSEventModifierFlagShift);
  if ([self isDesktop] && e.keyCode == 53 &&
      modifiers == (NSEventModifierFlagControl | NSEventModifierFlagOption)) {
    if (!e.isARepeat)
      [self releaseDesktopKeys];
    return;
  }
  if (![self canType])
    return;
  if (e.isARepeat && ![pressedCodes containsIndex:e.keyCode])
    return;
  if ((e.modifierFlags &
       (NSEventModifierFlagCommand | NSEventModifierFlagControl |
        NSEventModifierFlagOption)) ||
      [self rawInput]) {
    auto input = chord(e);
    NSString *profile = self.config[@"keyProfile"] ?: @"office";
    auto key = bindings.resolve(profile.UTF8String, input);
    if (!key)
      return;
    if ((input.mods & zk::command) && [self.held containsObject:@(key->vk)])
      return;
    if (key->vk == 'V' && key->mods == zk::control &&
        [self.config[@"filePaste"] boolValue]) {
      auto board = NSPasteboard.generalPasteboard;
      if ([board.types containsObject:NSPasteboardTypeFileURL] &&
          ![board.types containsObject:@"org.zephpane.clipboard.received"]) {
        if (!e.isARepeat)
          [self action:@"pasteRequest" extras:@{@"board": @(board.changeCount + 1)}];
        return;
      }
    }
    [pressedCodes addIndex:e.keyCode];
    [self syncModifiers:key->mods];
    [self key:key->vk down:YES];
    // AppKit may consume keyUp for Command shortcuts.
    if (input.mods & zk::command) {
      [self key:key->vk down:NO];
      [self syncModifiers:0];
    }
    return;
  }
  [pressedCodes addIndex:e.keyCode];
  self.usedLocalIME = YES;
  [self interpretKeyEvents:@[ e ]];
}
- (void)keyUp:(NSEvent *)e {
  [pressedCodes removeIndex:e.keyCode];
  int k = virtualKey(e);
  if ([self.held containsObject:@(k)])
    [self key:k down:NO];
}
- (void)flagsChanged:(NSEvent *)e {
  if (!(e.modifierFlags & NSEventModifierFlagOption) &&
      [self.held containsObject:@18])
    [self key:18 down:NO];
  if (!(e.modifierFlags &
        (NSEventModifierFlagControl | NSEventModifierFlagCommand)) &&
      [self.held containsObject:@17])
    [self key:17 down:NO];
  if (!(e.modifierFlags & NSEventModifierFlagShift) &&
      [self.held containsObject:@16])
    [self key:16 down:NO];
}
- (void)doCommandBySelector:(SEL)selector {
  if (![self canType])
    return;
  int key = virtualKey(NSApp.currentEvent);
  [self key:key down:YES];
  [self key:key down:NO];
}
- (void)insertText:(id)s replacementRange:(NSRange)r {
  self.marked = nil;
  self.caretAt = 0;
  if (![self canType])
    return;
  NSString *text = [s isKindOfClass:NSAttributedString.class] ? [s string] : s;
  [self action:@"text" extras:@{@"text" : text}];
}
- (void)setMarkedText:(id)s
        selectedRange:(NSRange)sel
     replacementRange:(NSRange)r {
  if (![self canType])
    return;
  self.marked = [s isKindOfClass:NSAttributedString.class] ? [s string] : s;
}
- (void)unmarkText {
  self.marked = nil;
}
- (BOOL)hasMarkedText {
  return self.marked.length > 0;
}
- (NSRange)markedRange {
  return self.hasMarkedText ? NSMakeRange(0, self.marked.length)
                            : NSMakeRange(NSNotFound, 0);
}
- (NSRange)selectedRange {
  return NSMakeRange(0, 0);
}
- (NSArray *)validAttributesForMarkedText {
  return @[];
}
- (NSAttributedString *)attributedSubstringForProposedRange:(NSRange)r
                                                actualRange:(NSRangePointer)a {
  return nil;
}
- (NSUInteger)characterIndexForPoint:(NSPoint)p {
  return NSNotFound;
}
- (NSRect)firstRectForCharacterRange:(NSRange)r actualRange:(NSRangePointer)a {
  if (a)
    *a = r;
  if (CACurrentMediaTime() - self.caretAt > .24 &&
      [self sendAX:@{@"action" : @"caret"}])
    self.caretAt = CACurrentMediaTime();
  NSPoint pos = NSEqualPoints(self.caret, NSZeroPoint)
                    ? NSMakePoint(14, NSHeight(self.bounds) - 38)
                    : self.caret;
  return [self.window
      convertRectToScreen:[self convertRect:NSMakeRect(pos.x, pos.y, 1, 18)
                                     toView:nil]];
}
- (void)screenSelected:(NSPopUpButton *)sender {
  NSArray *screens = self.config[@"screens"];
  NSUInteger idx = sender.indexOfSelectedItem;
  emitJSON(@{
    @"type" : @"view",
    @"kind" : @"screen",
    @"display" : idx < screens.count ? screens[idx] : @"",
    @"all" : @(idx >= screens.count)
  });
}
- (void)toggleFusion:(id)sender {
  emitJSON(@{@"type" : @"view", @"kind" : @"fusion"});
}
- (void)toolsAction:(NSMenuItem *)sender {
  switch (sender.tag) {
  case 20:
    self.bottom = !self.bottom;
    [self placeTools];
    [self showTools];
    break;
  case 21:
    self.pinned = !self.pinned;
    [self showTools];
    break;
  case 22:
    [self.window toggleFullScreen:nil];
    break;
  case 23:
    [self windowShouldClose:self.window];
    break;
  default:
    workspace(sender.tag);
    break;
  }
}
- (void)openTools:(id)sender {
  NSMenu *menu = [NSMenu new];
  auto item = [&](NSInteger tag, NSString *zh, NSString *tw, NSString *en) {
    auto option = [menu addItemWithTitle:word(self.config, zh, tw, en)
                                  action:@selector(toolsAction:)
                           keyEquivalent:@""];
    option.tag = tag;
    option.target = self;
    option.state = (tag == 21 && self.pinned) || (tag == 20 && self.bottom)
                       ? NSControlStateValueOn
                       : NSControlStateValueOff;
  };
  item(0, @"网络与会话…", @"網路與連線…", @"Network & session…");
  item(3, @"显示与输入…", @"顯示與輸入…", @"Display & input…");
  if ([self isDesktop]) {
    auto keys = desktopKeys(self.config, self);
    auto entry = [menu addItemWithTitle:keys.title
                                 action:nil
                          keyEquivalent:@""];
    entry.submenu = keys;
  }
  item(4, @"文件…", @"檔案…", @"Files…");
  item(2, @"AI Agent…", @"AI Agent…", @"AI Agent…");
  [menu addItem:NSMenuItem.separatorItem];
  if (self.floating) {
    item(20, @"浮栏放到底部", @"浮動列置於底部", @"Show toolbar at bottom");
    item(21, @"固定浮栏", @"固定浮動列", @"Pin toolbar");
    item(22, @"退出全屏", @"離開全螢幕", @"Exit full screen");
  } else
    item(22, @"进入全屏", @"進入全螢幕", @"Enter full screen");
  if ([self.config[@"preview"] boolValue])
    item(23, @"收起临时桌面", @"收起臨時桌面", @"Hide preview");
  else
    item(23, @"断开连接", @"中斷連線", @"Disconnect");
  [menu
      popUpMenuPositioningItem:nil
                    atLocation:NSMakePoint(0, NSHeight(self.moreButton.bounds))
                        inView:self.moreButton];
}
- (void)placeTools {
  if (!self.floating)
    return;
  auto width = MIN(MAX(308., self.buttons.fittingSize.width + 16.),
                   NSWidth(self.bounds) - 24.);
  self.floating.frame =
      NSMakeRect(round((NSWidth(self.bounds) - width) / 2.),
                 self.bottom ? 12 : NSHeight(self.bounds) - 54., width, 42);
  self.buttons.frame = NSInsetRect(self.floating.bounds, 7., 4.);
}
- (void)showTools {
  if (!self.floating || ![self.config[@"toolbar"] boolValue])
    return;
  self.floating.hidden = NO;
  [self.dismiss invalidate];
  if (self.pinned)
    return;
  __weak Surface *weak = self;
  self.dismiss = [NSTimer
      scheduledTimerWithTimeInterval:2.5
                             repeats:NO
                               block:^(NSTimer *t) {
                                 Surface *s = weak;
                                 if (!s || !s.floating || s.pinned)
                                   return;
                                 NSPoint p = [s
                                     convertPoint:
                                         s.window
                                             .mouseLocationOutsideOfEventStream
                                         fromView:nil];
                                 if (NSPointInRect(p, s.floating.frame))
                                   [s showTools];
                                 else
                                   s.floating.hidden = YES;
                               }];
}
- (void)windowWillEnterFullScreen:(NSNotification *)n {
  self.changingSpace = YES;
  [self.resizeTimer invalidate];
}
- (void)windowDidEnterFullScreen:(NSNotification *)n {
  self.changingSpace = NO;
  if (!self.tools)
    return;
  self.tools.hidden = YES;
  self.floating = [[NSVisualEffectView alloc] initWithFrame:NSZeroRect];
  self.floating.material = NSVisualEffectMaterialHUDWindow;
  self.floating.state = NSVisualEffectStateActive;
  self.floating.wantsLayer = YES;
  self.floating.layer.cornerRadius = 12;
  self.floating.layer.masksToBounds = YES;
  self.floating.hidden = YES;
  [self addSubview:self.floating];
  [self.buttons removeFromSuperview];
  [self.floating addSubview:self.buttons];
  [self placeTools];
  [self showTools];
}
- (void)windowWillExitFullScreen:(NSNotification *)n {
  self.changingSpace = YES;
  [self.resizeTimer invalidate];
}
- (void)windowDidExitFullScreen:(NSNotification *)n {
  [self.dismiss invalidate];
  if (self.tools && self.floating) {
    [self.buttons removeFromSuperview];
    [self.floating removeFromSuperview];
    self.floating = nil;
    [self.tools.view addSubview:self.buttons];
    self.buttons.frame = self.tools.view.bounds;
    self.tools.hidden = ![self.config[@"toolbar"] boolValue];
  }
  [(RemoteWindow *)self.window finishFullscreenResize];
  self.changingSpace = NO;
}
- (void)windowDidFailToEnterFullScreen:(NSWindow *)window {
  [(RemoteWindow *)window finishFullscreenResize];
  self.changingSpace = NO;
}
- (void)windowDidFailToExitFullScreen:(NSWindow *)window {
  self.changingSpace = NO;
}
- (void)installDesktopToolbar {
  self.tools = [NSTitlebarAccessoryViewController new];
  self.tools.layoutAttribute = NSLayoutAttributeRight;
  self.screenChoice =
      [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 0, 104, 25)
                                 pullsDown:NO];
  self.screenChoice.target = self;
  self.screenChoice.action = @selector(screenSelected:);
  self.controlState = [NSTextField labelWithString:@""];
  self.fusionButton = [NSButton buttonWithTitle:@"Fusion"
                                         target:self
                                         action:@selector(toggleFusion:)];
  self.fitButton = [NSButton buttonWithTitle:@"Fit"
                                      target:self
                                      action:@selector(resetZoom:)];
  self.moreButton = [NSButton buttonWithTitle:@"•••"
                                       target:self
                                       action:@selector(openTools:)];
  self.buttons = [NSStackView stackViewWithViews:@[
    self.controlState, self.screenChoice, self.fitButton, self.fusionButton,
    self.moreButton
  ]];
  self.buttons.spacing = 6;
  self.buttons.edgeInsets = NSEdgeInsetsMake(2, 4, 2, 9);
  self.tools.view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 419, 30)];
  self.buttons.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  self.buttons.frame = self.tools.view.bounds;
  [self.tools.view addSubview:self.buttons];
  [self.window addTitlebarAccessoryViewController:self.tools];
  [self configure:self.config];
}
@end
#ifdef ZP_AX_FIXTURE
#include "../../../tests/e2e/ClickFixture.h"
#endif
static zeph::ActivationIntent::Target activationTarget(NSDictionary *row) {
  return {[row[@"id"] longLongValue], [row[@"epoch"] longLongValue],
          [row[@"track"] longLongValue]};
}
// Use the original top-left only when that display is still present.
// Keep the whole window inside the visible frame after a Dock/size change.
static bool restoreMacOrigin(NSWindow *w, NSArray *origin) {
  if (![origin isKindOfClass:NSArray.class] || origin.count != 2 ||
      ![origin[0] isKindOfClass:NSNumber.class] ||
      ![origin[1] isKindOfClass:NSNumber.class])
    return false;
  const NSPoint top = NSMakePoint([origin[0] doubleValue], [origin[1] doubleValue]);
  if (!std::isfinite(top.x) || !std::isfinite(top.y))
    return false;
  for (NSScreen *screen in NSScreen.screens) {
    const NSRect safe = screen.visibleFrame;
    if (!NSPointInRect(NSMakePoint(top.x, top.y - 1), screen.frame) ||
        NSWidth(w.frame) > NSWidth(safe) || NSHeight(w.frame) > NSHeight(safe))
      continue;
    const CGFloat x = MIN(MAX(top.x, NSMinX(safe)), NSMaxX(safe) - NSWidth(w.frame));
    const CGFloat y = MAX(MIN(top.y, NSMaxY(safe)), NSMinY(safe) + NSHeight(w.frame));
    [w setFrameTopLeftPoint:NSMakePoint(x, y)];
    return true;
  }
  return false;
}

@interface Agent : NSObject <NSApplicationDelegate, SurfaceFocus> {
  zeph::ActivationIntent wake;
}
@property(nonatomic, copy) NSDictionary *options;
@property(nonatomic, strong) NSImage *remoteIcon;
@property(nonatomic, weak) RemoteWindow *recent;
@property(nonatomic, strong) NSMutableArray<RemoteWindow *> *closing;
@property(nonatomic) CFTimeInterval closeUntil;
- (void)installMenu;
@property(nonatomic, strong)
    NSMutableDictionary<NSNumber *, RemoteWindow *> *windows;
@end
@implementation Agent
// Both sides must agree on the direct owner. Never use the last child as
// evidence of modality: Office toolbars and menus also have owners.
- (BOOL)canFollow:(RemoteWindow *)child owner:(RemoteWindow *)owner {
  if (!owner || owner == child || child.parentWindow != owner ||
      ![self.options[@"canControl"] boolValue] ||
      [self.options[@"clickToResume"] boolValue] ||
      [self.options[@"paused"] boolValue] || wake.waiting())
    return NO;
  auto parent = (Surface *)owner.contentView;
  auto view = (Surface *)child.contentView;
  if ([parent isDesktop] || ![parent.meta[@"app"] isEqual:view.meta[@"app"]] ||
      ![parent.meta[@"epoch"] isEqual:view.meta[@"epoch"]] ||
      ![parent.meta[@"id"] isEqual:view.meta[@"owner"]])
    return NO;
  for (RemoteWindow *window in @[ owner, child ]) {
    auto s = (Surface *)window.contentView;
    if (!s.ready || !s.meta[@"id"] || self.windows[s.meta[@"id"]] != window ||
        [s.meta[@"restricted"] boolValue] || s.pointerHeld || s.localDrag ||
        s.edges || s.inLiveResize || s.changingSpace || s.issued.width ||
        s.desired.width || s.held.count || window.miniaturized)
      return NO;
  }
  return YES;
}
- (BOOL)followWindow:(RemoteWindow *)window {
  if (!NSApp.active || NSApp.hidden || !window.visible ||
      !window.onActiveSpace || window.miniaturized)
    return NO;
  [window makeKeyWindow];
  if (!window.keyWindow)
    return NO;
  self.recent = window;
  auto s = (Surface *)window.contentView;
  s.pendingFocus = NO;
  [s action:@"followFocus" extras:@{}];
  return YES;
}
- (BOOL)followChild:(RemoteWindow *)child owner:(RemoteWindow *)owner {
  if (!child || !owner.keyWindow || NSApp.keyWindow != owner ||
      !owner.visible || !owner.onActiveSpace ||
      ![((Surface *)child.contentView).meta[@"activeDialog"] boolValue] ||
      ![self canFollow:child owner:owner] || ![self followWindow:child])
    return NO;
  child.dialogOwner = owner;
  return YES;
}
- (BOOL)followDialog {
  RemoteWindow *owner = (RemoteWindow *)NSApp.keyWindow;
  if (![owner isKindOfClass:RemoteWindow.class] || !owner.visible ||
      !owner.onActiveSpace || !NSApp.active || NSApp.hidden)
    return NO;
  for (RemoteWindow *child in owner.childWindows) {
    if (![child isKindOfClass:RemoteWindow.class])
      continue;
    if ([self followChild:child owner:owner])
      return YES;
    Surface *parent = (Surface *)owner.contentView;
    Surface *popup = (Surface *)child.contentView;
    if (parent.pressedButtons == 1 && !parent.localDrag && popup.ready &&
        [popup.meta[@"activeDialog"] boolValue]) {
      // Some menus display their first (and only) frame while the button
      // is still held. Finish the press on its owner first. Do not keep a
      // delayed focus change across a drag, blur, access or source change.
      __weak Agent *agent = self;
      __weak RemoteWindow *expected = child;
      __weak RemoteWindow *original = owner;
      NSDictionary *row = popup.meta;
      parent.afterPress = ^{
        RemoteWindow *target = expected;
        if (target && ((Surface *)target.contentView).meta == row)
          [agent followChild:target owner:original];
      };
    }
  }
  return NO;
}
// NSApp.keyWindow can be a local panel. A removed surface can also stay
// alive while its Dock menu is tracking. Only act on a live proxy.
- (RemoteWindow *)registeredWindow:(NSWindow *)candidate {
  if (![candidate isKindOfClass:RemoteWindow.class] ||
      ![candidate.contentView isKindOfClass:Surface.class])
    return nil;
  NSNumber *key = ((Surface *)candidate.contentView).meta[@"id"];
  return key && self.windows[key] == candidate ? (RemoteWindow *)candidate : nil;
}
- (void)surfacePressed:(NSWindow *)window {
  auto s = (Surface *)[self registeredWindow:window].contentView;
  if (s)
    wake.select(activationTarget(s.meta), NSApp.active);
}
- (void)surfaceMinimized:(NSWindow *)window {
  auto s = (Surface *)[self registeredWindow:window].contentView;
  if (wake.concerns([s.meta[@"id"] longLongValue]))
    wake.cancel();
}
- (void)surfaceBecameKey:(NSWindow *)window {
  RemoteWindow *w = [self registeredWindow:window];
  if (!w || NSApp.hidden || w.miniaturized)
    return;
  const auto target = activationTarget(((Surface *)w.contentView).meta);
  const auto op = wake.observe(target, w.keyWindow && NSApp.keyWindow == w,
                               NSApp.active);
  if (op)
    fprintf(stderr, "confirmed_activation op=%lld id=%lld key=1 active=1\n",
            op, target.id);
}
- (void)focus:(RemoteWindow *)w {
  Surface *s = (Surface *)[self registeredWindow:w].contentView;
  if (!s || [s isDesktop] || s.pointerHeld || s.localDrag ||
      [s.meta[@"restricted"] boolValue])
    return;
  self.recent = w;
  wake.select(activationTarget(s.meta), NSApp.active);
  s.activationAt = CACurrentMediaTime();
  if (s.ready)
    [s action:@"activate" extras:@{}];
  else
    s.pendingFocus = YES;
}
- (void)applicationDidHide:(NSNotification *)n {
  wake.cancel();
  for (NSWindow *window in self.windows.allValues)
    [(Surface *)window.contentView reportInterest];
}
- (void)applicationDidUnhide:(NSNotification *)n {
  for (NSWindow *window in self.windows.allValues)
    [(Surface *)window.contentView reportInterest];
}
- (void)applicationDidBecomeActive:(NSNotification *)n {
  if (wake.consumeActivation()) {
    [self surfaceBecameKey:NSApp.keyWindow];
    return;
  }
  // Bringing the application back to the front can happen without a click,
  // for example when a temporary pause window closes.
  if (!NSApp.hidden && ![self.options[@"paused"] boolValue] &&
      ![self.options[@"clickToResume"] boolValue] && ![self followDialog])
    [self focus:(RemoteWindow *)NSApp.keyWindow];
}
- (void)applicationDidResignActive:(NSNotification *)n {
  wake.cancel();
}
- (void)closeRemote:(id)sender {
  RemoteWindow *w = [self registeredWindow:NSApp.keyWindow];
  [(Surface *)w.contentView windowShouldClose:w];
}
- (RemoteWindow *)modalFor:(RemoteWindow *)w {
  for (NSUInteger depth = 0; depth < self.windows.count; ++depth) {
    RemoteWindow *child = (RemoteWindow *)w.childWindows.lastObject;
    if (!child || ![child isKindOfClass:RemoteWindow.class])
      break;
    w = child;
  }
  return w;
}
- (void)closeNext {
  RemoteWindow *w = self.closing.firstObject;
  Surface *s = (Surface *)w.contentView;
  if (!w || self.windows[s.meta[@"id"]] != w || w.childWindows.count ||
      !s.ready || [s isDesktop] || [self.options[@"paused"] boolValue] ||
      ![self.options[@"canControl"] boolValue]) {
    self.closing = nil;
    return;
  }
  self.closeUntil = CACurrentMediaTime() + 3.;
  [s action:@"close" extras:@{}];
}
- (void)quitWindows:(id)sender {
  if (self.closing.count && self.closeUntil >= CACurrentMediaTime())
    return;
  NSMutableArray *targets = [NSMutableArray array];
  for (RemoteWindow *w in self.windows.allValues) {
    if (w.parentWindow) {
      [w makeKeyAndOrderFront:nil];
      emitJSON(@{@"type" : @"modalNotice"});
      return;
    }
    if (w == NSApp.keyWindow)
      [targets insertObject:w atIndex:0];
    else
      [targets addObject:w];
  }
  self.closing = targets;
  [self closeNext];
}
- (void)minimizeRemote:(id)sender {
  [[self registeredWindow:NSApp.keyWindow] miniaturize:nil];
}
- (BOOL)applicationShouldHandleReopen:(NSApplication *)a
                    hasVisibleWindows:(BOOL)b {
  RemoteWindow *current = [self registeredWindow:NSApp.keyWindow] ?:
                          [self registeredWindow:self.recent] ?:
                          self.windows.allValues.firstObject;
  RemoteWindow *w = [self modalFor:current];
  [w deminiaturize:nil];
  [w makeKeyAndOrderFront:nil];
  [self focus:(RemoteWindow *)w];
  return NO;
}
- (void)quitLocal:(id)sender {
  for (RemoteWindow *window in self.windows.allValues) {
    if (window.parentWindow) {
      [window makeKeyAndOrderFront:nil];
      emitJSON(@{@"type" : @"modalNotice"});
      NSBeep();
      return;
    }
  }
  if ([((Surface *)self.windows.allValues.firstObject.contentView) isDesktop]) {
    emitJSON(@{@"type" : @"view", @"kind" : @"close"});
    return;
  }
  emitJSON(@{@"type" : @"quitLocal"});
  [NSApp terminate:nil];
}
- (void)pickWindow:(NSMenuItem *)item {
  // A selector may run after a source has closed and its numeric id has
  // been reused. The represented window and session must still match.
  NSDictionary *choice = item.representedObject;
  RemoteWindow *candidate = [self registeredWindow:choice[@"window"]];
  if (!candidate ||
      ![choice[@"epoch"] isEqual:((Surface *)candidate.contentView).meta[@"epoch"] ?: @0])
    return;
  RemoteWindow *window = [self modalFor:candidate];
  if (window) {
    [window deminiaturize:nil];
    [window makeKeyAndOrderFront:nil];
    [self focus:window];
  }
}
- (NSMenu *)applicationDockMenu:(NSApplication *)sender {
  NSMenu *menu = [NSMenu new];
  NSMenuItem *caption =
      [menu addItemWithTitle:self.options[@"label"] ?: @"Windows"
                      action:NULL
               keyEquivalent:@""];
  caption.enabled = NO;
  [menu addItem:NSMenuItem.separatorItem];
  NSArray *keys = [self.windows.allKeys sortedArrayUsingSelector:@selector(compare:)];
  NSCountedSet *titles = [NSCountedSet set];
  NSCountedSet *seen = [NSCountedSet set];
  for (NSNumber *key in keys) {
    auto w = self.windows[key];
    [titles addObject:w.title.length ? w.title : @"Windows"];
  }
  for (NSNumber *k in keys) {
    auto w = self.windows[k];
    NSString *title = w.title.length ? w.title : @"Windows";
    NSUInteger count = [titles countForObject:title];
    if (count > 1) {
      [seen addObject:title];
      title = [NSString stringWithFormat:@"%lu/%lu · %@",
               (unsigned long)[seen countForObject:title], (unsigned long)count, title];
    }
    NSMenuItem *item =
        [menu addItemWithTitle:title action:@selector(pickWindow:) keyEquivalent:@""];
    item.representedObject = @{
      @"window" : w, @"epoch" : ((Surface *)w.contentView).meta[@"epoch"] ?: @0
    };
    item.target = self;
    if (w == NSApp.keyWindow)
      item.state = NSControlStateValueOn;
  }
  if (![self.options[@"isDesktop"] boolValue] &&
      [self.options[@"canControl"] boolValue] &&
      ![self.options[@"paused"] boolValue]) {
    [menu addItem:NSMenuItem.separatorItem];
    [menu addItemWithTitle:word(self.options, @"请求退出 Windows 应用",
                                @"要求結束 Windows 應用程式",
                                @"Request quit on Windows")
                    action:@selector(quitWindows:)
             keyEquivalent:@""]
        .target = self;
  }
  return menu;
}
- (void)cycle:(id)sender {
  auto keys =
      [self.windows.allKeys sortedArrayUsingSelector:@selector(compare:)];
  if (!keys.count)
    return;
  auto current = [self registeredWindow:NSApp.keyWindow];
  NSNumber *key = ((Surface *)current.contentView).meta[@"id"];
  auto index = key ? [keys indexOfObject:key] : NSNotFound;
  auto next = index == NSNotFound ? 0 : (index + 1) % keys.count;
  auto target = [self modalFor:self.windows[keys[next]]];
  [target deminiaturize:nil];
  [target makeKeyAndOrderFront:nil];
  [self focus:target];
}
- (void)showCommands:(id)sender {
  workspace(10);
}
- (void)maximizeRemote:(id)sender {
  RemoteWindow *w = [self registeredWindow:NSApp.keyWindow];
  [(Surface *)w.contentView action:@"maximize" extras:@{}];
}
- (void)packet:(NSData *)data {
  if (!data.length)
    return;
  const uint8_t *bytes = (const uint8_t *)data.bytes;
  if (bytes[0] == 'F' || bytes[0] == 'M') {
    const auto frame = sharedPixels.picture(bytes, data.length);
    if (!frame.track || !frame.serial)
      return;
    NSNumber *track = @(frame.track);
    BOOL shown = NO;
    for (NSWindow *w in self.windows.allValues) {
      Surface *s = (Surface *)w.contentView;
      if ([s.meta[@"track"] isEqual:track]) {
        if (frame.pixels) {
          BOOL first = !s.ready;
          shown = [s frameBytes:frame.pixels length:frame.length
                          width:frame.width height:frame.height];
          if (shown && first)
            [self followDialog];
        }
        break;
      }
    }
    emitJSON(@{
      @"frameRead" : track,
      @"serial" : @(frame.serial),
      @"shown" : @(shown),
      @"windows" : @(self.windows.count)
    });
    return;
  }
  NSDictionary *j = [NSJSONSerialization JSONObjectWithData:data
                                                    options:0
                                                      error:nil];
  if (!j)
    return;
  NSNumber *key = j[@"id"];
  RemoteWindow *w = key ? self.windows[key] : nil;
  NSString *t = j[@"type"];
#ifdef ZP_AX_FIXTURE
  if ([t isEqual:@"fixtureDock"]) {
    auto row = ((Surface *)w.contentView).meta;
    const NSInteger index = [j[@"index"] integerValue];
    if ((index == 2 || index == 3) && self.windows.count == 2 &&
        [w.title hasPrefix:@"Zephpane QA "] && [w.title isEqual:j[@"title"]] &&
        [[row[@"app"] lowercaseString] hasSuffix:@"\\desktop_probe.exe"] &&
        [row[@"epoch"] isEqual:j[@"epoch"]] && [row[@"track"] isEqual:j[@"track"]]) {
      auto menu = [self applicationDockMenu:NSApp];
      auto entry = [menu itemAtIndex:index];
      if (entry.action == @selector(pickWindow:) &&
          [entry.representedObject objectForKey:@"window"] == w &&
          [entry.title hasPrefix:index == 2 ? @"1/2 · " : @"2/2 · "])
        [menu performActionForItemAtIndex:index];
    }
    return;
  }
  if ([t isEqual:@"fixturePointer"]) {
    exerciseClickFixture(w, j);
    return;
  }
  // Only the test agent exercises the selector against its signed-in fixture.
  if ([t isEqual:@"fixtureAX"] &&
      [w.title isEqual:@"Zephpane UIA synthetic clear"]) {
    Surface *s = (Surface *)w.contentView;
    if (j[@"checkTurn"]) {
      exerciseCheckFixture(w, j);
    } else if ([j[@"read"] boolValue]) {
      (void)[s accessibilityChildren];
    } else {
      for (RemoteElement *e in s.controls.allValues)
        if ([e.accessibilityLabel isEqual:@"Synthetic Invoke"] &&
            [e.accessibilityRole isEqual:NSAccessibilityButtonRole] &&
            [e isAccessibilitySelectorAllowed:@selector(
                                                  accessibilityPerformPress)]) {
          [e accessibilityPerformPress];
          break;
        }
    }
    return;
  }
#endif
  if ([t isEqual:@"pointer"]) {
    [(Surface *)w.contentView receivePointer:j];
    return;
  }
  if ([t isEqual:@"accessibility"]) {
    [(Surface *)w.contentView receiveAX:j];
    return;
  }
  if ([t isEqual:@"dropAccessibility"]) {
    for (RemoteWindow *current in self.windows.allValues)
      [(Surface *)current.contentView discardNodes];
    return;
  }
  if ([t isEqual:@"config"]) {
    BOOL updateMenu = ![self.options[@"language"] isEqual:j[@"language"]] ||
                      ![self.options[@"quitRemote"] isEqual:j[@"quitRemote"]] ||
                      ![self.options[@"isDesktop"] isEqual:j[@"isDesktop"]];
    if (![self.options[@"inputVersion"] isEqual:j[@"inputVersion"]] ||
        [j[@"paused"] boolValue])
      self.closing = nil;
    if ([self.options[@"inputVersion"] longLongValue] != [j[@"inputVersion"] longLongValue] ||
        [self.options[@"viewerGeneration"] longLongValue] != [j[@"viewerGeneration"] longLongValue] ||
        [self.options[@"canControl"] boolValue] != [j[@"canControl"] boolValue] ||
        [j[@"paused"] boolValue] || [j[@"clickToResume"] boolValue])
      wake.cancel();
    self.options = j;
    if (updateMenu)
      [self installMenu];
    NSString *badge = [j[@"badgeStyle"] isEqual:@"platform"]   ? @"Win"
                      : [j[@"badgeStyle"] isEqual:@"zephpane"] ? @"Z"
                                                               : @"↗";
    NSApp.dockTile.badgeLabel = [j[@"badge"] boolValue] ? badge : nil;
    for (RemoteWindow *current in self.windows.allValues)
      [(Surface *)current.contentView configure:j];
    return;
  }
  if ([t isEqual:@"ack"] && [j[@"action"] isEqual:@"resize"]) {
    [(Surface *)w.contentView receiveResize:j];
    return;
  }
  if ([t isEqual:@"identity"]) {
    NSData *pixels = [[NSData alloc]
        initWithBase64EncodedString:([j[@"icon"] isKindOfClass:NSString.class]
                                         ? j[@"icon"]
                                         : @"")
                            options:0];
    CGImageRef img = bitmap(pixels, 32, 32);
    if (img) {
      NSApp.applicationIconImage =
          [[NSImage alloc] initWithCGImage:img size:NSMakeSize(32, 32)];
      CGImageRelease(img);
    }
    return;
  }
  if ([t isEqual:@"remove"]) {
    if (wake.concerns(key.longLongValue))
      wake.cancel();
    const BOOL next = w && w == self.closing.firstObject &&
                      self.closeUntil >= CACurrentMediaTime();
    RemoteWindow *owner = w.dialogOwner;
    const BOOL restore = owner && w.keyWindow && NSApp.active &&
                         !NSApp.hidden && [self canFollow:w owner:owner];
    if (w.parentWindow)
      [w.parentWindow removeChildWindow:w];
    [w orderOut:nil];
    Surface *closed = (Surface *)w.contentView;
    [closed.resizeTimer invalidate];
    closed.ready = NO;
    [closed expireResizeHold];
    w.delegate = nil;
    [w close];
    [self.windows removeObjectForKey:key];
    if (restore && (!NSApp.keyWindow || NSApp.keyWindow == owner))
      [self followWindow:owner];
    if (next) {
      [self.closing removeObjectAtIndex:0];
      [self closeNext];
    } else
      self.closing = nil;
    return;
  }
  if ([t isEqual:@"activate"] && w) {
    // An explicit wake has its own reveal before the first frame. A hide
    // or minimize since then wins over a reply already in the pipe.
    if (NSApp.hidden || w.miniaturized)
      return;
    self.recent = w;
    Surface *s = (Surface *)w.contentView;
    s.pendingFocus = NO;
    s.activationAt = CACurrentMediaTime();
    const long long op = [j[@"op"] longLongValue];
    wake.begin(activationTarget(s.meta), op, NSApp.active);
    [NSApp activate];
    [w makeKeyAndOrderFront:nil];
    [self surfaceBecameKey:w];
    // Sample the original deadline for diagnostics only. A slow AppKit
    // handoff must not grant a fresh request to change Windows focus.
    dispatch_after(
        dispatch_time(DISPATCH_TIME_NOW, 160 * NSEC_PER_MSEC),
        dispatch_get_main_queue(), ^{
          if (self->wake.pending(op) && self.windows[key] == w) {
            [self surfaceBecameKey:w];
            if (!self->wake.pending(op))
              return;
            fprintf(stderr,
                    "activation_pending op=%lld id=%lld key=%d active=%d\n",
                    op, [key longLongValue], w.keyWindow, NSApp.active);
          }
        });
    return;
  }
  if ([t isEqual:@"caption"]) {
    [(Surface *)w.contentView receiveCaption:j];
    return;
  }
  if ([t isEqual:@"local"]) {
    if ([j[@"kind"] isEqual:@"clearPointer"])
      [(Surface *)w.contentView clearPointer];
    if ([j[@"kind"] isEqual:@"invalidateAX"])
      [(Surface *)w.contentView invalidateAX];
    if ([j[@"kind"] isEqual:@"fit"])
      [(Surface *)w.contentView fitWindow:nil];
    if ([j[@"kind"] isEqual:@"pixel"])
      [(Surface *)w.contentView actualPixels:nil];
    if ([j[@"kind"] isEqual:@"reset"])
      [(Surface *)w.contentView resetZoom:nil];
    if ([j[@"kind"] isEqual:@"minimize"])
      [w miniaturize:nil];
    if ([j[@"kind"] isEqual:@"reveal"] && w) {
      if (NSApp.hidden)
        [NSApp unhideWithoutActivation];
      if (w.miniaturized)
        [w deminiaturize:nil];
      [(Surface *)w.contentView reportInterest];
    }
    return;
  }
  if (![t isEqual:@"source"])
    return;
  wake.invalidate(activationTarget(j));
  if (wake.concerns(key.longLongValue) &&
      [((Surface *)w.contentView).meta[@"restricted"] boolValue] !=
          [j[@"restricted"] boolValue])
    wake.cancel();
  BOOL activated =
      [j[@"activeDialog"] boolValue] &&
      ![((Surface *)w.contentView).meta[@"activeDialog"] boolValue];
  BOOL fresh = !w;
  if (fresh) {
    self.closing = nil;
    BOOL desktop = [j[@"app"] length] == 0;
    w = makeRemoteWindow(desktop, NSMakeRect(80, 80, 450, 280));
    Surface *s = [[Surface alloc] initWithFrame:w.contentView.bounds];
    s.focusOwner = self;
    w.contentView = s;
    w.delegate = s;
    [s configure:self.options ?: @{}];
    if (desktop)
      [s installDesktopToolbar];
    [w makeFirstResponder:s];
    self.windows[key] = w;
  }
  [(Surface *)w.contentView update:j];
  if (fresh) {
    if (!restoreMacOrigin(w, j[@"macOrigin"])) {
      [w center];
      NSRect available = (w.screen ?: NSScreen.mainScreen).visibleFrame;
      auto offset = 14 * ((self.windows.count - 1) % 7);
      [w setFrameOrigin:NSMakePoint(MIN(NSMaxX(available) - NSWidth(w.frame),
                                        NSMinX(w.frame) + offset),
                                    MIN(NSMaxY(available) - NSHeight(w.frame),
                                        NSMinY(w.frame) + offset))];
    }
    [w orderFront:nil];
  }
  for (RemoteWindow *child in self.windows.allValues) {
    Surface *view = (Surface *)child.contentView;
    RemoteWindow *parent = self.windows[view.meta[@"owner"] ?: @0];
    if (child.parentWindow && child.parentWindow != parent)
      [child.parentWindow removeChildWindow:child];
    if (!parent || parent == child)
      continue;
    if (!child.parentWindow)
      [parent addChildWindow:child ordered:NSWindowAbove];
    NSDictionary *root = ((Surface *)parent.contentView).meta;
    CGFloat factor = parent.contentView.bounds.size.width /
                     MAX(1., [root[@"width"] doubleValue]);
    NSPoint top = NSMakePoint(
        NSMinX(parent.frame) +
            ([view.meta[@"x"] doubleValue] - [root[@"x"] doubleValue]) * factor,
        NSMaxY(parent.frame) -
            ([view.meta[@"y"] doubleValue] - [root[@"y"] doubleValue]) *
                factor);
    [child setFrameTopLeftPoint:top];
  }
  if (activated)
    [self followDialog];
}
- (void)installMenu {
  NSMenu *bar = [NSMenu new];
  NSMenuItem *item = [NSMenuItem new];
  [bar addItem:item];
  NSMenu *menu = [NSMenu new];
  item.submenu = menu;
  auto tr = [&](NSString *zh, NSString *tw, NSString *en) {
    return word(self.options, zh, tw, en);
  };
  [menu addItemWithTitle:tr(@"命令面板", @"命令面板", @"Command Palette")
                  action:@selector(showCommands:)
           keyEquivalent:@"k"];
  [menu addItemWithTitle:tr(@"最小化", @"最小化", @"Minimize")
                  action:@selector(minimizeRemote:)
           keyEquivalent:@"m"];
  const bool desktop = [self.options[@"isDesktop"] boolValue];
  [menu
      addItemWithTitle:desktop ? tr(@"关闭桌面", @"關閉桌面", @"Close Desktop")
                               : tr(@"关闭远端窗口", @"關閉遠端視窗",
                                    @"Close Remote Window")
                action:@selector(closeRemote:)
         keyEquivalent:@"w"];
  [menu addItemWithTitle:tr(@"隐藏本地应用", @"隱藏本機應用程式",
                            @"Hide Local App")
                  action:@selector(hide:)
           keyEquivalent:@"h"];
  [menu addItem:NSMenuItem.separatorItem];
  const bool quits = [self.options[@"quitRemote"] boolValue] && !desktop;
  if (!desktop)
    [menu addItemWithTitle:tr(@"请求退出 Windows 应用",
                              @"要求結束 Windows 應用程式",
                              @"Request Quit on Windows")
                    action:@selector(quitWindows:)
             keyEquivalent:quits ? @"q" : @""];
  [menu addItemWithTitle:desktop ? tr(@"结束桌面查看", @"結束桌面檢視",
                                      @"End Desktop View")
                                 : tr(@"退出本地代理", @"結束本機代理",
                                      @"Quit Local Proxy")
                  action:@selector(quitLocal:)
           keyEquivalent:quits ? @"" : @"q"];
  NSMenuItem *viewItem = [NSMenuItem new];
  [bar addItem:viewItem];
  NSMenu *view = [[NSMenu alloc] initWithTitle:tr(@"窗口", @"視窗", @"Window")];
  viewItem.submenu = view;
  [view addItemWithTitle:tr(@"下一个窗口", @"下一個視窗", @"Next Window")
                  action:@selector(cycle:)
           keyEquivalent:@"`"];
  [view addItemWithTitle:tr(@"适应当前屏幕", @"符合目前螢幕", @"Fit to Screen")
                  action:@selector(fitWindow:)
           keyEquivalent:@""];
  [view addItemWithTitle:tr(@"原始像素", @"原始像素", @"Actual Pixels")
                  action:@selector(actualPixels:)
           keyEquivalent:@""];
  [view addItemWithTitle:tr(@"重置缩放", @"重設縮放", @"Reset Zoom")
                  action:@selector(resetZoom:)
           keyEquivalent:@""];
  if (!desktop)
    [view addItemWithTitle:tr(@"在远端最大化或还原", @"在遠端最大化或還原",
                              @"Maximize or Restore on Windows")
                    action:@selector(maximizeRemote:)
             keyEquivalent:@""];
  auto full = [view addItemWithTitle:tr(@"进入或退出全屏", @"進入或離開全螢幕",
                                        @"Toggle Full Screen")
                              action:@selector(toggleFullScreen:)
                       keyEquivalent:@"f"];
  full.keyEquivalentModifierMask =
      NSEventModifierFlagCommand | NSEventModifierFlagControl;
  if (desktop) {
    auto entry = [NSMenuItem new];
    [bar addItem:entry];
    entry.submenu = desktopKeys(self.options, nil);
  }
  NSApp.mainMenu = bar;
  NSApp.windowsMenu = view;
}
- (void)applicationDidFinishLaunching:(NSNotification *)n {
  self.windows = [NSMutableDictionary dictionary];
  [self installMenu];
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    for (;;) {
      @autoreleasepool {
        uint32_t size;
        if (fread(&size, 4, 1, stdin) != 1)
          break;
        size = ntohl(size);
        if (!size || size > 80 * 1024 * 1024)
          break;
        NSMutableData *d = [NSMutableData dataWithLength:size];
        if (fread(d.mutableBytes, 1, size, stdin) != size)
          break;
        dispatch_sync(dispatch_get_main_queue(), ^{
          [self packet:d];
        });
      }
    }
    dispatch_async(dispatch_get_main_queue(), ^{
      [NSApp terminate:nil];
    });
  });
}
@end
#ifdef ZP_AX_FIXTURE
#include "../../../tests/e2e/KeyEventFixture.h"
#include "../../../tests/e2e/SurfaceFixture.h"
#include "../../../tests/e2e/DockFixture.h"
#endif
int main(int argc, char **argv) {
  @autoreleasepool {
    if (argc == 3 && !strcmp(argv[1], "--frame-fd") &&
        !sharedPixels.receive(atoi(argv[2])))
      return 2;
    [NSApplication sharedApplication];
#ifdef ZP_AX_FIXTURE
    if (argc == 2 && !strcmp(argv[1], "--dock-probe"))
      return dockProbe();
    if (argc == 2 && !strcmp(argv[1], "--key-probe"))
      return keyProbe();
    if (argc == 2 && !strcmp(argv[1], "--surface-probe"))
      return surfaceProbe();
    if (argc == 2 && !strcmp(argv[1], "--fullscreen-probe"))
      return fullscreenProbe();
    if (argc == 2 && !strcmp(argv[1], "--dialog-probe"))
      return dialogProbe();
#endif
    Agent *agent = [Agent new];
    NSApp.delegate = agent;
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    [NSApp run];
  }
  return 0;
}
