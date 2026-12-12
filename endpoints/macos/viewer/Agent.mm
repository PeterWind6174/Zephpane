// Each process owns the NSWindows of exactly one remote app. The parent
// alone owns the WebRTC session. Pipes close when either process exits.
#include "FrameMemory.h"
#include "RemoteAccessibility.h"
#include "Viewport.h"
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#include <arpa/inet.h>
#include <unistd.h>

static zeph::FrameMemory sharedPixels;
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
@interface RemoteWindow : NSWindow
@end
@implementation RemoteWindow
- (BOOL)canBecomeKeyWindow {
  return YES;
}
- (BOOL)canBecomeMainWindow {
  return YES;
}
@end

@interface Surface
    : NSView <NSTextInputClient, NSWindowDelegate, RemoteAccessibilityOwner>
@property(nonatomic, copy) NSDictionary<NSString *, RemoteElement *> *controls;
@property(nonatomic, copy) NSArray *controlRoots;
@property(nonatomic) BOOL axPending;
@property(nonatomic) CFTimeInterval nextAX, axTime, caretAt;
- (void)discardNodes;
- (void)receiveAX:(NSDictionary *)j;
@property(nonatomic, copy) NSDictionary *meta;
@property(nonatomic, copy) NSDictionary *config;
@property(nonatomic, copy) NSString *marked;
@property(nonatomic, strong) CALayer *pixels;
@property(nonatomic, strong) NSTextField *waiting;
@property(nonatomic, strong) NSTimer *resizeTimer;
@property(nonatomic) BOOL ready, applying, localDrag, pendingFocus;
@property(nonatomic) NSPoint lastMouse, pan, caret;
@property(nonatomic) CGFloat zoom, scale, wheelX, wheelY, pinch;
@property(nonatomic) BOOL pointerHeld, panning;
@property(nonatomic) NSUInteger resizeToken;
@property(nonatomic) CFTimeInterval lastHover;
@property(nonatomic, strong) NSPopUpButton *screenChoice;
@property(nonatomic, strong) NSTextField *controlState;
@property(nonatomic, strong) NSTrackingArea *tracking;
@property(nonatomic) NSSize desired, issued;
@property(nonatomic) NSUInteger edges;
@property(nonatomic) NSRect dragStart;
@property(nonatomic) CFTimeInterval geometryAt, activationAt;
@property(nonatomic, strong) NSMutableSet<NSNumber *> *held;
- (void)update:(NSDictionary *)row;
- (void)frameData:(NSData *)data width:(int)w height:(int)h;
- (void)action:(NSString *)name extras:(NSDictionary *)extras;
- (void)configure:(NSDictionary *)options;
- (void)fitWindow:(id)sender;
- (void)actualPixels:(id)sender;
- (void)resetZoom:(id)sender;
- (void)requestSize;
- (void)recoverSize;
@end
@implementation Surface
- (instancetype)initWithFrame:(NSRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.wantsLayer = YES;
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
  }
  return self;
}
- (BOOL)acceptsFirstResponder {
  return YES;
}
- (BOOL)acceptsFirstMouse:(NSEvent *)e {
  return YES;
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
- (void)discardNodes {
  for (RemoteElement *e in self.controls.allValues) {
    e.surface = nil;
    e.node = nil;
    e.accessibilityLabel = nil;
    e.accessibilityChildren = @[];
  }
  self.controls = nil;
  self.controlRoots = nil;
  self.nextAX = 0;
  self.axPending = NO;
  self.axTime = 0;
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
- (BOOL)sendAX:(NSDictionary *)request {
  if (![self offersAX] || self.axPending)
    return NO;
  self.axPending = YES;
  self.nextAX = CACurrentMediaTime() + 1.5;
  emitJSON(@{
    @"type" : @"accessibility",
    @"request" : request,
    @"id" : self.meta[@"id"],
    @"geometry" : self.meta[@"geometry"],
    @"track" : self.meta[@"track"],
    @"epoch" : self.meta[@"epoch"],
    @"inputVersion" : self.config[@"inputVersion"] ?: @0
  });
  return YES;
}
- (BOOL)allowsNode:(NSDictionary *)node {
  return node && [self offersAX] && [self.config[@"axInput"] boolValue] &&
         ![self.config[@"paused"] boolValue] && [node[@"enabled"] boolValue] &&
         self.controls[node[@"element"]].node == node &&
         CACurrentMediaTime() - self.axTime < 45.;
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
  return [self sendAX:req];
}
- (void)refreshAX {
  if (![self offersAX] || self.axPending || self.nextAX > CACurrentMediaTime())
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
  if (![self offersAX])
    return @[];
  [self refreshAX];
  return self.controlRoots ?: @[];
}
- (void)receiveAX:(NSDictionary *)j {
  if (![self.meta[@"track"] isEqual:j[@"track"]] ||
      ![self.meta[@"geometry"] isEqual:j[@"geometry"]] ||
      ![self.meta[@"epoch"] isEqual:j[@"epoch"]])
    return;
  self.axPending = NO;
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
    self.nextAX = 0;
    [self refreshAX];
    return;
  }
  if (![result[@"ok"] boolValue]) {
    if (![result[@"error"] isEqual:@"busy"] ||
        CACurrentMediaTime() - self.axTime > 5.)
      [self discardNodes];
    self.nextAX = CACurrentMediaTime() + .35;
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
  [self discardNodes];
  self.controls = nodes;
  self.controlRoots = roots;
  self.axTime = CACurrentMediaTime();
  // Keep the presented elements stable between enumerating controls and a
  // user pressing one. An action or a catalog change refreshes immediately.
  self.nextAX = self.axTime + 12.;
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
- (void)layout {
  [super layout];
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  auto visible = [self viewport];
  self.pixels.frame =
      NSMakeRect(visible.x, visible.y, visible.width, visible.height);
  self.layer.masksToBounds = YES;
  if (![self isDesktop]) {
    self.layer.cornerCurve = kCACornerCurveContinuous;
    CGFloat radius = 11.;
    if (@available(macOS 26.0, *))
      radius = 16.;
    self.layer.cornerRadius =
        (self.window.styleMask & NSWindowStyleMaskFullScreen)
            ? 0.
            : MIN(radius,
                  MIN(NSWidth(self.bounds), NSHeight(self.bounds)) / 5.);
  }
  [CATransaction commit];
  [self.waiting sizeToFit];
  [self.waiting setFrameOrigin:NSMakePoint(12, 12)];
}
- (void)action:(NSString *)name extras:(NSDictionary *)extras {
  if (!self.ready || (([self.config[@"paused"] boolValue] ||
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
  [j addEntriesFromDictionary:extras];
  emitJSON(j);
}
- (BOOL)isDesktop {
  return [self.meta[@"app"] length] == 0;
}
- (void)clearInteraction {
  [self.held removeAllObjects];
  self.marked = nil;
  self.pendingFocus = NO;
  self.pointerHeld = NO;
  self.localDrag = NO;
  self.panning = NO;
  self.edges = 0;
  self.pinch = self.wheelX = self.wheelY = 0;
  [self.inputContext discardMarkedText];
}
- (void)configure:(NSDictionary *)options {
  const bool reset =
      self.config &&
      (![self.config[@"inputVersion"] isEqual:options[@"inputVersion"]] ||
       ![self.config[@"desktopIme"] isEqual:options[@"desktopIme"]] ||
       ![self.config[@"rawKeys"] isEqual:options[@"rawKeys"]]);
  const bool scale =
      self.config &&
      (![self.config[@"scaleMode"] isEqual:options[@"scaleMode"]] ||
       ![self.config[@"zoom"] isEqual:options[@"zoom"]]);
  if (reset) {
    [self action:@"blur" extras:@{}];
    [self clearInteraction];
  }
  if (reset || ![options[@"axEnabled"] boolValue] ||
      ![self.config[@"axInput"] isEqual:options[@"axInput"]])
    [self discardNodes];
  self.config = options;
  self.controlState.stringValue =
      [options[@"paused"] boolValue]
          ? @"本机优先"
          : ([options[@"canControl"] boolValue] ? @"可操作" : @"仅查看");
  [self.screenChoice removeAllItems];
  NSArray *screens = options[@"screens"];
  for (NSUInteger i = 0; i < screens.count; i++)
    [self.screenChoice
        addItemWithTitle:[NSString stringWithFormat:@"显示器 %lu", i + 1]];
  if (screens.count > 1)
    [self.screenChoice addItemWithTitle:@"全部分屏"];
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
  self.issued = NSZeroSize;
  self.desired = NSZeroSize;
  ++_resizeToken;
  [self resetZoom:nil];
}
- (void)update:(NSDictionary *)row {
  BOOL changed = ![self.meta[@"track"] isEqual:row[@"track"]] ||
                 ![self.meta[@"geometry"] isEqual:row[@"geometry"]];
  if (changed || ![row[@"inspectable"] boolValue])
    [self discardNodes];
  self.meta = row;
  self.window.title = row[@"title"] ?: @"Windows";
  if (!changed)
    return;
  BOOL resizing = self.issued.width > 0;
  auto continuingDrag = self.edges;
  [self clearInteraction];
  self.edges = continuingDrag;
  self.caret = NSZeroPoint;
  self.needsLayout = YES;
  ++_resizeToken;
  self.geometryAt = CACurrentMediaTime();
  if (NSEqualSizes(self.desired, self.issued))
    self.desired = NSZeroSize;
  self.issued = NSZeroSize;
  self.ready = NO;
  self.pixels.contents = nil;
  self.waiting.hidden = NO;
  self.waiting.stringValue =
      [row[@"track"] longLongValue] ? @"等待远端画面" : @"采集暂停";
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
- (void)frameData:(NSData *)data width:(int)w height:(int)h {
  if (!zeph::sameAspect([self.meta[@"width"] doubleValue],
                        [self.meta[@"height"] doubleValue], w, h))
    return;
  CGImageRef img = bitmap(data, w, h);
  if (!img)
    return;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  self.pixels.contents = (__bridge id)img;
  [CATransaction commit];
  CGImageRelease(img);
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
  self.ready = YES;
  self.waiting.hidden = YES;
  if (self.pendingFocus) {
    self.pendingFocus = NO;
    [self action:@"activate" extras:@{}];
  }
  if (self.desired.width > 0 && !self.inLiveResize)
    [self requestSize];
}
- (void)requestSize {
  if ([self isDesktop] || !self.ready || self.desired.width == 0)
    return;
  if (![self.config[@"canControl"] boolValue] ||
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
    [self action:@"resize" extras:@{@"width" : @(w), @"height" : @(h)}];
    const auto token = ++_resizeToken;
    __weak Surface *weak = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC),
                   dispatch_get_main_queue(), ^{
                     if (weak.resizeToken == token && weak.issued.width > 0)
                       [weak recoverSize];
                   });
  } else {
    self.issued = NSZeroSize;
    self.desired = NSZeroSize;
  }
}
- (void)windowDidResize:(NSNotification *)n {
  if (self.applying || !self.meta || [self isDesktop] || self.edges ||
      (self.window.styleMask & NSWindowStyleMaskFullScreen))
    return;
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
  if ([self isDesktop])
    return;
  self.desired = self.bounds.size;
  [self requestSize];
}
- (void)windowDidResignKey:(NSNotification *)n {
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
- (void)pointer:(NSEvent *)e action:(NSString *)name right:(BOOL)right {
  auto frame = [self viewport];
  CGFloat rw = [self.meta[@"width"] doubleValue],
          rh = [self.meta[@"height"] doubleValue];
  if (!rw || !rh || !frame.width || !frame.height || self.issued.width > 0 ||
      self.desired.width > 0 || self.edges || !self.ready)
    return;
  NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
  if (!frame.inside(p.x, p.y) && !self.pointerHeld)
    return;
  CGFloat x = (p.x - frame.x) / frame.width;
  CGFloat y = 1. - (p.y - frame.y) / frame.height;
  if ([name isEqual:@"down"]) {
    self.pointerHeld = YES;
    self.caret = p;
  }
  if ([name isEqual:@"up"])
    self.pointerHeld = NO;
  if ([name isEqual:@"wheel"]) {
    if (e.momentumPhase != NSEventPhaseNone &&
        ![self.config[@"momentum"] boolValue])
      return;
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
  const bool click = [name isEqual:@"down"];
  const NSInteger button =
      right ? 1 : (click || [name isEqual:@"up"] ? e.buttonNumber : 0);
  [self action:name
        extras:@{
          @"x" : @(x),
          @"y" : @(y),
          @"button" : @(button),
          @"count" : @(click ? e.clickCount : 0)
        }];
}
- (void)mouseMoved:(NSEvent *)e {
  if (CACurrentMediaTime() - self.lastHover < .016 || self.pointerHeld ||
      self.localDrag)
    return;
  self.lastHover = CACurrentMediaTime();
  [self pointer:e action:@"move" right:NO];
}
- (void)otherMouseDown:(NSEvent *)e {
  [self pointer:e action:@"down" right:NO];
}
- (void)otherMouseUp:(NSEvent *)e {
  [self pointer:e action:@"up" right:NO];
}
- (void)otherMouseDragged:(NSEvent *)e {
  [self pointer:e action:@"move" right:NO];
}
- (void)rightMouseDragged:(NSEvent *)e {
  [self pointer:e action:@"move" right:YES];
}
- (void)magnifyWithEvent:(NSEvent *)e {
  if (e.modifierFlags & NSEventModifierFlagOption) {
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
  self.pinch += e.magnification;
  if (fabs(self.pinch) < .06)
    return;
  NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
  auto f = [self viewport];
  if (!f.inside(p.x, p.y))
    return;
  [self action:@"zoom"
        extras:@{
          @"x" : @((p.x - f.x) / f.width),
          @"y" : @(1. - (p.y - f.y) / f.height),
          @"delta" : @(self.pinch > 0 ? 120 : -120)
        }];
  self.pinch = 0.;
}
- (void)mouseDown:(NSEvent *)e {
  self.lastMouse = NSEvent.mouseLocation;
  if ((e.modifierFlags & NSEventModifierFlagOption) && [self isDesktop] &&
      self.zoom > 1.) {
    self.panning = YES;
    return;
  }
  if ((e.modifierFlags & NSEventModifierFlagOption) &&
      !(e.modifierFlags & NSEventModifierFlagControl)) {
    [self.window performWindowDragWithEvent:e];
    return;
  }
  NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
  if (![self isDesktop]) {
    self.edges = (p.x < 5 ? 1 : 0) | (p.x > NSWidth(self.bounds) - 5 ? 2 : 0) |
                 (p.y < 5 ? 4 : 0) | (p.y > NSHeight(self.bounds) - 5 ? 8 : 0);
    if (self.edges) {
      self.dragStart = self.window.frame;
      return;
    }
  }
  [self pointer:e action:@"down" right:NO];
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
  if (self.edges) {
    NSRect r = self.dragStart;
    NSPoint now = NSEvent.mouseLocation;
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
    NSPoint now = NSEvent.mouseLocation, origin = self.window.frame.origin;
    [self.window
        setFrameOrigin:NSMakePoint(origin.x + now.x - self.lastMouse.x,
                                   origin.y + now.y - self.lastMouse.y)];
    self.lastMouse = now;
    return;
  }
  [self pointer:e action:@"move" right:NO];
}
- (void)mouseUp:(NSEvent *)e {
  if (self.panning) {
    self.panning = NO;
    return;
  }
  if (self.edges) {
    self.edges = 0;
    self.desired = self.bounds.size;
    [self requestSize];
    return;
  }
  if (self.localDrag) {
    self.localDrag = NO;
    [self pointer:e action:@"up" right:NO];
    self.pointerHeld = NO;
    return;
  }
  [self pointer:e action:@"up" right:NO];
}
- (void)rightMouseDown:(NSEvent *)e {
  [self pointer:e action:@"down" right:YES];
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
  [self action:@"key" extras:@{@"vk" : @(vk), @"down" : @(down)}];
  if (down)
    [self.held addObject:@(vk)];
  else
    [self.held removeObject:@(vk)];
}
- (BOOL)performKeyEquivalent:(NSEvent *)e {
  if (e.type == NSEventTypeKeyDown &&
      e.modifierFlags & NSEventModifierFlagCommand) {
    int k = virtualKey(e);
    if (k && k != 'Q' && k != 'W' && k != 'M' && k != 'H' && k != 0xc0 &&
        k != 9 && k != 32 && !(e.modifierFlags & NSEventModifierFlagControl)) {
      [self keyDown:e];
      return YES;
    }
  }
  return [super performKeyEquivalent:e];
}
- (void)syncModifiers:(NSEventModifierFlags)mods {
  for (NSNumber *key in @[ @16, @17, @18 ]) {
    auto mask =
        key.intValue == 16
            ? NSEventModifierFlagShift
            : (key.intValue == 17
                   ? (NSEventModifierFlagControl | NSEventModifierFlagCommand)
                   : NSEventModifierFlagOption);
    BOOL down = (mods & mask) != 0;
    if (down != [self.held containsObject:key])
      [self key:key.intValue down:down];
  }
}
- (void)keyDown:(NSEvent *)e {
  if (!self.ready || [self.config[@"paused"] boolValue] ||
      ![self.config[@"canControl"] boolValue] || self.issued.width > 0 ||
      self.desired.width > 0)
    return;
  if ((e.modifierFlags &
       (NSEventModifierFlagCommand | NSEventModifierFlagControl |
        NSEventModifierFlagOption)) ||
      [self.config[@"rawKeys"] boolValue] ||
      ([self isDesktop] && [self.config[@"desktopIme"] isEqual:@"windows"])) {
    int k = virtualKey(e);
    if (!k)
      return;
    [self syncModifiers:e.modifierFlags];
    [self key:k down:YES];
    // AppKit may consume keyUp for Command shortcuts.
    if (e.modifierFlags & NSEventModifierFlagCommand) {
      [self key:k down:NO];
      [self syncModifiers:0];
    }
    return;
  }
  [self interpretKeyEvents:@[ e ]];
}
- (void)keyUp:(NSEvent *)e {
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
  int key = virtualKey(NSApp.currentEvent);
  [self key:key down:YES];
  [self key:key down:NO];
}
- (void)insertText:(id)s replacementRange:(NSRange)r {
  NSString *text = [s isKindOfClass:NSAttributedString.class] ? [s string] : s;
  self.marked = nil;
  self.caretAt = 0;
  [self action:@"text" extras:@{@"text" : text}];
}
- (void)setMarkedText:(id)s
        selectedRange:(NSRange)sel
     replacementRange:(NSRange)r {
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
- (void)installDesktopToolbar {
  NSTitlebarAccessoryViewController *accessory =
      [NSTitlebarAccessoryViewController new];
  accessory.layoutAttribute = NSLayoutAttributeRight;
  self.screenChoice =
      [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 0, 100, 25)
                                 pullsDown:NO];
  self.screenChoice.target = self;
  self.screenChoice.action = @selector(screenSelected:);
  self.controlState = [NSTextField labelWithString:@"可操作"];
  NSButton *back = [NSButton buttonWithTitle:@"融合"
                                      target:self
                                      action:@selector(toggleFusion:)];
  back.enabled = [self.config[@"canFusion"] boolValue];
  NSButton *fit = [NSButton buttonWithTitle:@"适配"
                                     target:self
                                     action:@selector(resetZoom:)];
  NSStackView *row = [NSStackView
      stackViewWithViews:@[ self.controlState, self.screenChoice, fit, back ]];
  row.spacing = 6;
  row.edgeInsets = NSEdgeInsetsMake(2, 0, 2, 12);
  row.frame = NSMakeRect(0, 0, 340, 30);
  row.autoresizingMask = NSViewWidthSizable;
  accessory.view = row;
  [self.window addTitlebarAccessoryViewController:accessory];
  [self configure:self.config];
}
@end
@interface Agent : NSObject <NSApplicationDelegate>
@property(nonatomic) BOOL confirmingActivation;
@property(nonatomic) long long activationOp;
@property(nonatomic, copy) NSDictionary *options;
@property(nonatomic, strong) NSImage *remoteIcon;
@property(nonatomic, weak) RemoteWindow *recent;
@property(nonatomic, strong)
    NSMutableDictionary<NSNumber *, RemoteWindow *> *windows;
@end
@implementation Agent
- (void)focus:(RemoteWindow *)w {
  Surface *s = (Surface *)w.contentView;
  if (!s || [s isDesktop])
    return;
  self.recent = w;
  s.activationAt = CACurrentMediaTime();
  if (s.ready)
    [s action:@"activate" extras:@{}];
  else
    s.pendingFocus = YES;
}
- (void)applicationDidBecomeActive:(NSNotification *)n {
  if (self.confirmingActivation) {
    self.confirmingActivation = NO;
    return;
  }
  [self focus:(RemoteWindow *)NSApp.keyWindow];
}
- (void)applicationDidResignActive:(NSNotification *)n {
  self.confirmingActivation = NO;
}
- (void)closeRemote:(id)sender {
  [(Surface *)NSApp.keyWindow.contentView windowShouldClose:NSApp.keyWindow];
}
- (void)minimizeRemote:(id)sender {
  [NSApp.keyWindow miniaturize:nil];
}
- (BOOL)applicationShouldHandleReopen:(NSApplication *)a
                    hasVisibleWindows:(BOOL)b {
  NSWindow *w = NSApp.keyWindow ?: self.recent ?: self.windows.allValues.firstObject;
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
  RemoteWindow *window = self.windows[item.representedObject];
  if (window) {
    [window deminiaturize:nil];
    [window makeKeyAndOrderFront:nil];
    [self focus:window];
  }
}
- (NSMenu *)applicationDockMenu:(NSApplication *)sender {
  NSMenu *menu = [NSMenu new];
  for (NSNumber *k in
       [self.windows.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
    auto w = self.windows[k];
    NSMenuItem *item =
        [menu addItemWithTitle:w.title.length ? w.title : @"Windows"
                        action:@selector(pickWindow:)
                 keyEquivalent:@""];
    item.representedObject = k;
    item.target = self;
    if (w == NSApp.keyWindow)
      item.state = NSControlStateValueOn;
  }
  return menu;
}
- (void)maximizeRemote:(id)sender {
  [(Surface *)NSApp.keyWindow.contentView action:@"maximize" extras:@{}];
}
- (void)packet:(NSData *)data {
  const uint8_t *bytes = (const uint8_t *)data.bytes;
  if (bytes[0] == 'F' || bytes[0] == 'M') {
    if (data.length < 13)
      return;
    uint32_t h[3];
    memcpy(h, bytes + 1, 12);
    NSNumber *track = @(ntohl(h[0]));
    BOOL shown = NO;
    for (NSWindow *w in self.windows.allValues) {
      Surface *s = (Surface *)w.contentView;
      if ([s.meta[@"track"] isEqual:track]) {
        const auto width = ntohl(h[1]), height = ntohl(h[2]);
        if (width && height &&
            uint64_t(width) * height <= zeph::FrameMemory::capacity / 4) {
          NSData *buffer = nil;
          if (bytes[0] == 'M' && sharedPixels.data() && data.length == 13)
            buffer = [NSData dataWithBytes:sharedPixels.data()
                                    length:size_t(width) * height * 4];
          else if (bytes[0] == 'F')
            buffer = [data subdataWithRange:NSMakeRange(13, data.length - 13)];
          if (buffer) {
            [s frameData:buffer width:width height:height];
            shown = s.ready;
          }
        }
        break;
      }
    }
    emitJSON(@{
      @"frameRead" : track,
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
  // Only the test agent exercises the selector against its signed-in fixture.
  if ([t isEqual:@"fixtureAX"] &&
      [w.title isEqual:@"Zephpane UIA synthetic clear"]) {
    Surface *s = (Surface *)w.contentView;
    if ([j[@"read"] boolValue]) {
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
    self.options = j;
    NSApp.dockTile.badgeLabel = [j[@"badge"] boolValue] ? @"↗" : nil;
    for (RemoteWindow *current in self.windows.allValues)
      [(Surface *)current.contentView configure:j];
    return;
  }
  if ([t isEqual:@"ack"] && [j[@"action"] isEqual:@"resize"]) {
    if (![j[@"ok"] boolValue])
      [(Surface *)w.contentView recoverSize];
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
    [w orderOut:nil];
    w.delegate = nil;
    [w close];
    [self.windows removeObjectForKey:key];
    return;
  }
  if ([t isEqual:@"activate"] && w) {
    self.recent = w;
    Surface *s = (Surface *)w.contentView;
    s.pendingFocus = NO;
    s.activationAt = CACurrentMediaTime();
    self.confirmingActivation = !NSApp.active;
    self.activationOp = [j[@"op"] longLongValue];
    [NSApp activate];
    [w deminiaturize:nil];
    [w makeKeyAndOrderFront:nil];
    long long op = self.activationOp;
    dispatch_after(
        dispatch_time(DISPATCH_TIME_NOW, 160 * NSEC_PER_MSEC),
        dispatch_get_main_queue(), ^{
          if (self.activationOp == op && self.windows[key] == w) {
            self.confirmingActivation = NO;
            fprintf(stderr,
                    "confirmed_activation op=%lld id=%lld key=%d active=%d\n",
                    op, [key longLongValue], w.keyWindow, NSApp.active);
          }
        });
    return;
  }
  if ([t isEqual:@"local"]) {
    if ([j[@"kind"] isEqual:@"fit"])
      [(Surface *)w.contentView fitWindow:nil];
    if ([j[@"kind"] isEqual:@"pixel"])
      [(Surface *)w.contentView actualPixels:nil];
    if ([j[@"kind"] isEqual:@"reset"])
      [(Surface *)w.contentView resetZoom:nil];
    if ([j[@"kind"] isEqual:@"move"] && (NSEvent.pressedMouseButtons & 1))
      ((Surface *)w.contentView).localDrag = YES;
    if ([j[@"kind"] isEqual:@"minimize"])
      [w miniaturize:nil];
    return;
  }
  if (![t isEqual:@"source"])
    return;
  BOOL fresh = !w;
  if (fresh) {
    BOOL desktop = [j[@"app"] length] == 0;
    NSWindowStyleMask mask =
        NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable;
    if (desktop)
      mask |= NSWindowStyleMaskTitled | NSWindowStyleMaskClosable;
    w = [[RemoteWindow alloc] initWithContentRect:NSMakeRect(80, 80, 450, 280)
                                        styleMask:mask
                                          backing:NSBackingStoreBuffered
                                            defer:NO];
    Surface *s = [[Surface alloc] initWithFrame:w.contentView.bounds];
    w.contentView = s;
    w.delegate = s;
    w.acceptsMouseMovedEvents = YES;
    w.hasShadow = YES;
    w.collectionBehavior |= NSWindowCollectionBehaviorFullScreenPrimary;
    if (!desktop) {
      w.opaque = NO;
      w.backgroundColor = NSColor.clearColor;
    }
    [s configure:self.options ?: @{}];
    if (desktop)
      [s installDesktopToolbar];
    w.releasedWhenClosed = NO;
    [w makeFirstResponder:s];
    self.windows[key] = w;
  }
  [(Surface *)w.contentView update:j];
  if (fresh) {
    [w center];
    NSRect available = (w.screen ?: NSScreen.mainScreen).visibleFrame;
    auto offset = 14 * ((self.windows.count - 1) % 7);
    [w setFrameOrigin:NSMakePoint(MIN(NSMaxX(available) - NSWidth(w.frame),
                                      NSMinX(w.frame) + offset),
                                  MIN(NSMaxY(available) - NSHeight(w.frame),
                                      NSMinY(w.frame) + offset))];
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
}
- (void)applicationDidFinishLaunching:(NSNotification *)n {
  self.windows = [NSMutableDictionary dictionary];
  NSMenu *bar = [NSMenu new];
  NSMenuItem *item = [NSMenuItem new];
  [bar addItem:item];
  NSMenu *menu = [NSMenu new];
  item.submenu = menu;
  [menu addItemWithTitle:@"最小化"
                  action:@selector(minimizeRemote:)
           keyEquivalent:@"m"];
  [menu addItemWithTitle:@"关闭远端窗口"
                  action:@selector(closeRemote:)
           keyEquivalent:@"w"];
  [menu addItemWithTitle:@"隐藏本地应用"
                  action:@selector(hide:)
           keyEquivalent:@"h"];
  [menu addItemWithTitle:@"退出本地代理"
                  action:@selector(quitLocal:)
           keyEquivalent:@"q"];
  NSMenuItem *viewItem = [NSMenuItem new];
  [bar addItem:viewItem];
  NSMenu *view = [[NSMenu alloc] initWithTitle:@"窗口"];
  viewItem.submenu = view;
  [view addItemWithTitle:@"适应当前屏幕"
                  action:@selector(fitWindow:)
           keyEquivalent:@""];
  [view addItemWithTitle:@"原始像素"
                  action:@selector(actualPixels:)
           keyEquivalent:@""];
  [view addItemWithTitle:@"重置缩放"
                  action:@selector(resetZoom:)
           keyEquivalent:@""];
  [view addItemWithTitle:@"在远端最大化或还原"
                  action:@selector(maximizeRemote:)
           keyEquivalent:@""];
  [view addItemWithTitle:@"进入或退出全屏"
                  action:@selector(toggleFullScreen:)
           keyEquivalent:@""];
  NSApp.windowsMenu = view;
  NSApp.mainMenu = bar;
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
int main(int argc, char **argv) {
  @autoreleasepool {
    if (argc == 3 && !strcmp(argv[1], "--frame-fd") &&
        !sharedPixels.receive(atoi(argv[2])))
      return 2;
    [NSApplication sharedApplication];
    Agent *agent = [Agent new];
    NSApp.delegate = agent;
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    [NSApp run];
  }
  return 0;
}
