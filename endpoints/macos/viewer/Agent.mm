// Each process owns the NSWindows of exactly one remote app. The parent
// alone owns the WebRTC session. Pipes close when either process exits.
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#include <arpa/inet.h>
#include <unistd.h>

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

@interface Surface : NSView <NSTextInputClient, NSWindowDelegate>
@property(nonatomic, copy) NSDictionary *meta;
@property(nonatomic, copy) NSString *marked;
@property(nonatomic, strong) CALayer *pixels;
@property(nonatomic, strong) NSTextField *waiting;
@property(nonatomic, strong) NSTimer *resizeTimer;
@property(nonatomic) BOOL ready, applying, localDrag, pendingFocus;
@property(nonatomic) NSPoint lastMouse;
@property(nonatomic) NSSize desired, issued;
@property(nonatomic) NSUInteger edges;
@property(nonatomic) NSRect dragStart;
@property(nonatomic) CFTimeInterval geometryAt, activationAt;
@property(nonatomic, strong) NSMutableSet<NSNumber *> *held;
- (void)update:(NSDictionary *)row;
- (void)frameData:(NSData *)data width:(int)w height:(int)h;
- (void)action:(NSString *)name extras:(NSDictionary *)extras;
@end
@implementation Surface
- (instancetype)initWithFrame:(NSRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.wantsLayer = YES;
    self.layer.backgroundColor = NSColor.blackColor.CGColor;
    _pixels = [CALayer layer];
    _pixels.contentsGravity = kCAGravityResizeAspect;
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
- (void)layout {
  [super layout];
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  self.pixels.frame = self.bounds;
  [CATransaction commit];
  [self.waiting sizeToFit];
  [self.waiting setFrameOrigin:NSMakePoint(12, 12)];
}
- (void)action:(NSString *)name extras:(NSDictionary *)extras {
  if (!self.ready)
    return;
  NSMutableDictionary *j = [@{
    @"action" : name,
    @"id" : self.meta[@"id"],
    @"track" : self.meta[@"track"],
    @"geometry" : self.meta[@"geometry"],
    @"epoch" : self.meta[@"epoch"]
  } mutableCopy];
  [j addEntriesFromDictionary:extras];
  emitJSON(j);
}
- (BOOL)isDesktop {
  return [self.meta[@"app"] length] == 0;
}
- (void)update:(NSDictionary *)row {
  BOOL changed = ![self.meta[@"track"] isEqual:row[@"track"]] ||
                 ![self.meta[@"geometry"] isEqual:row[@"geometry"]];
  self.meta = row;
  self.window.title = row[@"title"] ?: @"Windows";
  if (!changed)
    return;
  self.geometryAt = CACurrentMediaTime();
  if (NSEqualSizes(self.desired, self.issued))
    self.desired = NSZeroSize;
  self.issued = NSZeroSize;
  self.ready = NO;
  self.pixels.contents = nil;
  self.waiting.hidden = NO;
  self.waiting.stringValue =
      [row[@"track"] longLongValue] ? @"等待远端画面" : @"采集暂停";
  CGFloat scale = 96. / MAX(48., [row[@"dpi"] doubleValue]);
  NSSize size = NSMakeSize([row[@"width"] doubleValue] * scale,
                           [row[@"height"] doubleValue] * scale);
  if ([self isDesktop]) {
    NSRect screen = self.window.screen.visibleFrame;
    CGFloat f = MIN(1., MIN(screen.size.width * .85 / size.width,
                            screen.size.height * .80 / size.height));
    size.width *= f;
    size.height *= f;
  }
  if (!self.inLiveResize && !self.edges && self.desired.width == 0) {
    self.applying = YES;
    [self.window setContentSize:size];
    self.applying = NO;
  }
}
- (void)frameData:(NSData *)data width:(int)w height:(int)h {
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
  CGFloat scale = [self.meta[@"dpi"] doubleValue] / 96.;
  if (self.issued.width != 0)
    return;
  int w = lround(self.desired.width * scale),
      h = lround(self.desired.height * scale);
  self.issued = self.desired;
  if (abs(w - [self.meta[@"width"] intValue]) > 1 ||
      abs(h - [self.meta[@"height"] intValue]) > 1)
    [self action:@"resize" extras:@{@"width" : @(w), @"height" : @(h)}];
  else {
    self.issued = NSZeroSize;
    self.desired = NSZeroSize;
  }
}
- (void)windowDidResize:(NSNotification *)n {
  if (self.applying || !self.meta || [self isDesktop])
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
  self.desired = self.bounds.size;
  [self requestSize];
}
- (void)windowDidResignKey:(NSNotification *)n {
  self.pendingFocus = NO;
  [self action:@"blur" extras:@{}];
  [self.held removeAllObjects];
  self.marked = nil;
  [self.inputContext discardMarkedText];
}
- (BOOL)windowShouldClose:(NSWindow *)w {
  [self action:@"close" extras:@{}];
  return NO;
}
- (void)pointer:(NSEvent *)e action:(NSString *)name right:(BOOL)right {
  NSSize size = self.bounds.size;
  CGFloat rw = [self.meta[@"width"] doubleValue],
          rh = [self.meta[@"height"] doubleValue];
  if (!rw || !rh)
    return;
  CGFloat f = MIN(size.width / rw, size.height / rh), w = f * rw, h = f * rh;
  NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
  [self action:name
        extras:@{
          @"x" : @((p.x - (size.width - w) / 2) / w),
          @"y" : @(1 - (p.y - (size.height - h) / 2) / h),
          @"right" : @(right),
          @"delta" : @([name isEqual:@"wheel"]
                           ? (int)round(e.scrollingDeltaY *
                                        (e.hasPreciseScrollingDeltas ? 8 : 120))
                           : 0)
        }];
}
- (void)mouseDown:(NSEvent *)e {
  self.lastMouse = NSEvent.mouseLocation;
  if (e.modifierFlags & NSEventModifierFlagOption) {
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
  if (self.edges) {
    self.edges = 0;
    self.desired = self.bounds.size;
    [self requestSize];
    return;
  }
  if (self.localDrag) {
    self.localDrag = NO;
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
- (void)keyDown:(NSEvent *)e {
  if (e.modifierFlags &
      (NSEventModifierFlagCommand | NSEventModifierFlagControl)) {
    int k = virtualKey(e);
    if (!k)
      return;
    [self key:17 down:YES];
    if (e.modifierFlags & NSEventModifierFlagShift)
      [self key:16 down:YES];
    [self key:k down:YES];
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
  return
      [self.window convertRectToScreen:NSMakeRect(NSMidX(self.bounds),
                                                  NSMidY(self.bounds), 1, 18)];
}
@end
@interface Agent : NSObject <NSApplicationDelegate>
@property(nonatomic) BOOL confirmingActivation;
@property(nonatomic) long long activationOp;
@property(nonatomic, strong)
    NSMutableDictionary<NSNumber *, RemoteWindow *> *windows;
@end
@implementation Agent
- (void)focus:(RemoteWindow *)w {
  Surface *s = (Surface *)w.contentView;
  if (!s || [s isDesktop])
    return;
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
  [(Surface *)NSApp.keyWindow.contentView action:@"close" extras:@{}];
}
- (void)minimizeRemote:(id)sender {
  [NSApp.keyWindow miniaturize:nil];
}
- (BOOL)applicationShouldHandleReopen:(NSApplication *)a
                    hasVisibleWindows:(BOOL)b {
  NSWindow *w = NSApp.keyWindow ?: self.windows.allValues.firstObject;
  [w deminiaturize:nil];
  [w makeKeyAndOrderFront:nil];
  [self focus:(RemoteWindow *)w];
  return NO;
}
- (void)packet:(NSData *)data {
  const uint8_t *bytes = (const uint8_t *)data.bytes;
  if (bytes[0] == 'F') {
    if (data.length < 13)
      return;
    uint32_t h[3];
    memcpy(h, bytes + 1, 12);
    NSNumber *track = @(ntohl(h[0]));
    BOOL shown = NO;
    for (NSWindow *w in self.windows.allValues) {
      Surface *s = (Surface *)w.contentView;
      if ([s.meta[@"track"] isEqual:track]) {
        [s frameData:[data subdataWithRange:NSMakeRange(13, data.length - 13)]
               width:ntohl(h[1])
              height:ntohl(h[2])];
        shown = s.ready;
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
    w = [[RemoteWindow alloc]
        initWithContentRect:NSMakeRect(80, 80, 450, 280)
                  styleMask:NSWindowStyleMaskBorderless |
                            NSWindowStyleMaskResizable |
                            NSWindowStyleMaskMiniaturizable
                    backing:NSBackingStoreBuffered
                      defer:NO];
    Surface *s = [[Surface alloc] initWithFrame:w.contentView.bounds];
    w.contentView = s;
    w.delegate = s;
    w.releasedWhenClosed = NO;
    [w makeFirstResponder:s];
    self.windows[key] = w;
  }
  [(Surface *)w.contentView update:j];
  if (fresh) {
    [w center];
    [w setFrameOrigin:NSMakePoint(
                          w.frame.origin.x + 14 * (self.windows.count % 7),
                          w.frame.origin.y + 14 * (self.windows.count % 7))];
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
  [menu addItemWithTitle:@"退出本地代理"
                  action:@selector(terminate:)
           keyEquivalent:@"q"];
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
int main() {
  @autoreleasepool {
    [NSApplication sharedApplication];
    Agent *agent = [Agent new];
    NSApp.delegate = agent;
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    [NSApp run];
  }
  return 0;
}
