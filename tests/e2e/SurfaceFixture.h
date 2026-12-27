// Compiled only into ZephpaneFixtureAgent. No capture, global events, external
// UI access or network connection. Exercise the same AppKit surface as a proxy.
#include <thread>

@interface SurfaceProbe : Surface
@property(nonatomic) BOOL inScope;
@property(nonatomic) NSUInteger captionFits;
@property(nonatomic, strong) NSMutableArray<NSDictionary *> *sent;
@end
@implementation SurfaceProbe
- (void)fitWindow:(id)sender {
  self.captionFits++;
}
- (void)applyScreenFit {
  [super fitWindow:nil];
}
- (BOOL)offersAX {
  return self.inScope;
}
- (void)action:(NSString *)name extras:(NSDictionary *)extras {
  [self.sent addObject:@{@"action" : name, @"args" : extras}];
}
@end

// Use a private pasteboard so the real AppKit reader sees both a file
// and folder. Stop where the live pipe takes ownership of the URLs.
@interface FinderBoard : NSObject
@property(nonatomic, strong) NSPasteboard *draggingPasteboard;
@property(nonatomic) NSDragOperation draggingSourceOperationMask;
@property(nonatomic) NSPoint draggingLocation;
@end
@implementation FinderBoard
@end
@interface FileSurface : SurfaceProbe
@property(nonatomic, strong) NSArray<NSURL *> *paths;
@property(nonatomic, strong) NSDictionary *location;
@property(nonatomic) NSUInteger promised;
@end
@implementation FileSurface
- (NSDraggingSession *)beginDraggingSessionWithItems:(NSArray<NSDraggingItem *> *)items
                                               event:(NSEvent *)event source:(id<NSDraggingSource>)source {
  for (NSDraggingItem *item in items)
    if ([item.item isKindOfClass:NSFilePromiseProvider.class])
      ++self.promised;
  return nil; // Stop at the AppKit handoff. Never start a system drag here.
}
- (void)reportMissedDrag:(NSString *)reason {}
- (BOOL)submitFiles:(NSArray<NSURL *> *)urls at:(NSDictionary *)point {
  self.paths = urls;
  self.location = point;
  return YES;
}
@end

static int fileDragProbe() {
  NSWindow *w = makeRemoteWindow(NO, NSMakeRect(0, 0, 640, 400));
  auto s = [[FileSurface alloc] initWithFrame:w.contentView.bounds];
  w.contentView = s;
  s.ready = YES;
  s.sent = [NSMutableArray array];
  s.meta = @{@"app":@"explorer", @"width":@640, @"height":@400, @"id":@7,
             @"track":@4, @"geometry":@5, @"epoch":@2, @"dropPreview":@YES};
  s.config = @{@"canControl":@YES, @"windowDrop":@YES, @"canReceiveFiles":@YES,
               @"inputVersion":@6, @"viewerGeneration":@3};
  auto data = [FinderBoard new];
  auto board = data.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
  data.draggingSourceOperationMask = NSDragOperationCopy | NSDragOperationMove;
  data.draggingLocation = NSMakePoint(160, 100);
  auto info = (id<NSDraggingInfo>)data;
  auto file = [NSURL fileURLWithPath:@"/private/tmp/笔记 说明.txt" isDirectory:NO];
  auto dir = [NSURL fileURLWithPath:@"/private/tmp/示例目录" isDirectory:YES];
  @try {
    if (![board writeObjects:@[file, dir]] || [s draggingEntered:info] != NSDragOperationCopy ||
        !s.fileDropHighlight || !s.dropInstruction ||
        [s.dropInstruction hitTest:NSZeroPoint] || s.paths)
      return 224;
    NSMutableDictionary *hint = [s.meta mutableCopy];
    [hint addEntriesFromDictionary:s.config];
    hint[@"serial"] = @(s.dropSerial);
    hint[@"op"] = @42;
    hint[@"dropInto"] = @"pickFolder";
    [s applyDropHint:hint];
    if (!s.hoverDenied || s.hoverOperation || [s draggingUpdated:info] != NSDragOperationNone ||
        s.paths || s.dropRow)
      return 267;
    data.draggingLocation = NSMakePoint(168, 100);
    if ([s draggingUpdated:info] != NSDragOperationCopy || s.hoverDenied)
      return 268;
    [s applyDropHint:hint]; // No longer at the rejected location.
    if (s.hoverDenied) return 269;
    hint[@"serial"] = @(s.dropSerial);
    hint[@"dropInto"] = @"child";
    [s applyDropHint:hint];
    if (![s.hoverOperation isEqual:@42] || s.paths)
      return 241;
    data.draggingLocation = NSMakePoint(480, 200);
    [s draggingUpdated:info];
    [s applyDropHint:hint];
    if (s.hoverOperation || !s.dropTimer)
      return 242;
    hint[@"serial"] = @(s.dropSerial);
    hint[@"row"] = @[@120, @170, @600, @220];
    [s applyDropHint:hint];
    if (!s.dropRow || !CGRectContainsPoint(s.dropRow.frame, data.draggingLocation))
      return 254;
    data.draggingLocation = NSMakePoint(481, 200);
    [s draggingUpdated:info];
    if (![s.hoverOperation isEqual:@42] || !s.dropRow)
      return 255;
    if (![s prepareForDragOperation:info] || ![s performDragOperation:info] ||
        s.dropTimer || s.dropRow || s.hoverLocation || ![s.location[@"previewOp"] isEqual:@42] ||
        s.fileDropHighlight || s.dropInstruction || s.paths.count != 2 ||
        ![s.paths[0].path isEqual:file.path] || ![s.paths[1].path isEqual:dir.path] ||
        fabs([s.location[@"x"] doubleValue] - .75) > .005 ||
        fabs([s.location[@"y"] doubleValue] - .5) > .005)
      return 225;
    s.paths = nil;
    if ([s draggingEntered:info] != NSDragOperationCopy)
      return 226;
    s.config = @{@"paused":@YES};
    if ([s prepareForDragOperation:info] || s.fileDropHighlight || s.dropInstruction ||
        [s performDragOperation:info] ||
        s.paths)
      return 227;
    data.draggingSourceOperationMask = NSDragOperationMove;
    s.config = @{@"canControl":@YES, @"windowDrop":@YES, @"canReceiveFiles":@YES};
    if ([s draggingEntered:info] != NSDragOperationNone || [s prepareForDragOperation:info])
      return 228;

    // The normal path must offer the file on the first outward drag, with
    // no extra click. A response after release can only present a new handle.
    s.meta = @{@"app":@"explorer", @"width":@640, @"height":@400, @"id":@7,
               @"track":@4, @"geometry":@5, @"epoch":@2, @"finderDrag":@YES};
    s.config = @{@"canControl":@YES, @"inputVersion":@6, @"viewerGeneration":@3};
    NSMutableDictionary *reply = [s.meta mutableCopy];
    [reply addEntriesFromDictionary:s.config];
    reply[@"items"] = @[@{@"name":@"Test.txt", @"token":@"test-selection", @"folder":@NO}];
    auto outside = ^NSEvent *(NSEventType type) {
      return [NSEvent mouseEventWithType:type location:NSMakePoint(665, 160)
                            modifierFlags:0 timestamp:1 windowNumber:w.windowNumber context:nil
                              eventNumber:3 clickCount:1 pressure:1];
    };
    s.pressedButtons = 1;
    s.gesture = 12;
    reply[@"gesture"] = @12;
    [s offerFinderFiles:reply];
    [s mouseDragged:outside(NSEventTypeLeftMouseDragged)];
    if (s.promised != 1 || s.pressedButtons ||
        ![s.sent.lastObject[@"action"] isEqual:@"blur"] ||
        ![s.sent.lastObject[@"args"][@"finderDrag"] boolValue])
      return 242;
    s.pressedButtons = 1;
    s.gesture = 14;
    [s mouseDragged:outside(NSEventTypeLeftMouseDragged)];
    [s mouseUp:outside(NSEventTypeLeftMouseUp)];
    const auto before = s.subviews.count;
    [s offerFinderFiles:reply];
    if (s.subviews.count != before || s.pressedButtons || s.promised != 1)
      return 243;
    reply[@"gesture"] = @14;
    [s offerFinderFiles:reply];
    if (s.subviews.count != before + 1 || s.promised != 1 ||
        ![s.subviews.lastObject isKindOfClass:ZPReadyDrag.class])
      return 244;
    auto *handle = (ZPReadyDrag *)s.subviews.lastObject;
    if (!handle.choose || !handle.take || ![handle.accessibilityRole isEqual:NSAccessibilityButtonRole])
      return 256;
    [s clearInteraction];
    if (s.subviews.count != before)
      return 245;
    // Fast release with no intermediate leftMouseDragged outside Explorer.
    [s.sent removeAllObjects];
    s.gesture = 16;
    s.pressedButtons = 1;
    s.lastMouse = NSMakePoint(120, 100);
    [s mouseUp:outside(NSEventTypeLeftMouseUp)];
    if (s.sent.count != 2 || ![s.sent.firstObject[@"args"][@"finderOutside"] boolValue] ||
        ![s.sent.lastObject[@"action"] isEqual:@"blur"] ||
        ![s.sent.lastObject[@"args"][@"gesture"] isEqual:@16] || s.pressedButtons)
      return 257;
    reply[@"gesture"] = @16;
    [s offerFinderFiles:reply];
    if (s.promised != 1 || ![s.subviews.lastObject isKindOfClass:ZPReadyDrag.class])
      return 258;
    [s clearInteraction];
  } @finally {
    [board releaseGlobally];
    [w orderOut:nil];
  }
  return 0;
}

// Local values consumed directly by the surface. No global event posting,
// system pointer movement or access to any other application's input.
@interface FixtureGesture : NSObject
@property(nonatomic) NSPoint locationInWindow;
@property(nonatomic) NSEventModifierFlags modifierFlags;
@property(nonatomic) NSEventPhase phase, momentumPhase;
@property(nonatomic) CGFloat scrollingDeltaX, scrollingDeltaY, magnification;
@property(nonatomic) BOOL hasPreciseScrollingDeltas;
@end
@implementation FixtureGesture
@end

static int handoffGestureProbe(SurfaceProbe *s) {
  NSDictionary *ordinary = s.config;
  auto gesture = [FixtureGesture new];
  gesture.locationInWindow = NSMakePoint(250, 190);
  gesture.scrollingDeltaY = 1;
  gesture.magnification = .09;
  NSEvent *event = (NSEvent *)(id)gesture;
  auto pending = @{@"canControl" : @YES, @"momentum" : @YES, @"clickToResume" : @YES};
  auto active = @{@"canControl" : @YES, @"momentum" : @YES};
  s.config = active;
  [s.sent removeAllObjects];
  [s scrollWheel:event];
  [s magnifyWithEvent:event];
  if (s.sent.count != 2 || ![s.sent[0][@"action"] isEqual:@"wheel"] ||
      ![s.sent[1][@"action"] isEqual:@"zoom"])
    return 182;
  [s.sent removeAllObjects];
  s.config = pending;
  gesture.momentumPhase = NSEventPhaseChanged;
  [s scrollWheel:event];
  gesture.momentumPhase = NSEventPhaseNone;
  gesture.scrollingDeltaX = 1;
  [s scrollWheel:event];
  [s magnifyWithEvent:event];
  [s pointer:event action:@"move" right:NO];
  if (s.sent.count)
    return 178;
  // Even a sub-step gesture must not leave enough fractional motion for
  // a later event on the newly selected target to cross the threshold.
  gesture.scrollingDeltaX = 0;
  gesture.hasPreciseScrollingDeltas = YES;
  gesture.magnification = .04;
  [s scrollWheel:event];
  [s magnifyWithEvent:event];
  if (s.wheelX || s.wheelY || s.pinch || s.sent.count)
    return 179;
  s.config = active;
  gesture.momentumPhase = NSEventPhaseChanged;
  [s scrollWheel:event];
  if (s.sent.count || s.wheelY)
    return 180;
  gesture.momentumPhase = NSEventPhaseNone;
  gesture.scrollingDeltaY = 0;
  gesture.magnification = .09;
  [s scrollWheel:event];
  gesture.scrollingDeltaY = 15;
  for (auto phase : {NSEventPhaseChanged, NSEventPhaseEnded, NSEventPhaseCancelled}) {
    gesture.phase = phase;
    [s scrollWheel:event];
    [s magnifyWithEvent:event];
  }
  if (s.sent.count || s.wheelY || s.pinch)
    return 183;
  gesture.phase = NSEventPhaseBegan;
  gesture.scrollingDeltaY = 15;
  [s scrollWheel:event];
  gesture.phase = NSEventPhaseNone;
  gesture.momentumPhase = NSEventPhaseChanged;
  [s scrollWheel:event];
  if (s.sent.count != 2 || [s.sent[0][@"args"][@"delta"] intValue] != 120 ||
      [s.sent[1][@"args"][@"delta"] intValue] != 120)
    return 181;
  [s.sent removeAllObjects];
  gesture.momentumPhase = NSEventPhaseNone;
  gesture.phase = NSEventPhaseBegan;
  [s magnifyWithEvent:event];
  if (s.sent.count != 1 || ![s.sent[0][@"action"] isEqual:@"zoom"])
    return 184;
  [s.sent removeAllObjects];
  for (NSDictionary *config in @[
         @{@"canControl" : @NO}, @{@"canControl" : @YES, @"paused" : @YES}
       ]) {
    s.config = config;
    [s scrollWheel:event];
    [s magnifyWithEvent:event];
    [s pointer:event action:@"move" right:NO];
    if (s.sent.count || s.wheelY || s.pinch)
      return 185;
  }
  // Only a complete stationary primary click can retake local priority.
  // Hover, a drag or a pause that changes during the press must not.
  auto click = ^NSEvent *(NSEventType type, int x) {
    return [NSEvent mouseEventWithType:type location:NSMakePoint(x, 190)
                         modifierFlags:0 timestamp:1 windowNumber:0 context:nil
                           eventNumber:1 clickCount:1 pressure:1];
  };
  auto claim = @{@"canControl": @YES, @"paused": @YES, @"canRetake": @YES};
  s.config = claim;
  [s mouseDown:click(NSEventTypeLeftMouseDown, 250)];
  if (s.sent.count || s.pointerHeld)
    return 190;
  [s mouseUp:click(NSEventTypeLeftMouseUp, 250)];
  if (s.sent.count != 1 || ![s.sent[0][@"action"] isEqual:@"retake"] ||
      ![s.sent[0][@"args"][@"gesture"] unsignedLongLongValue])
    return 191;
  [s.sent removeAllObjects];
  [s mouseDown:click(NSEventTypeLeftMouseDown, 250)];
  [s mouseDragged:click(NSEventTypeLeftMouseDragged, 285)];
  [s mouseUp:click(NSEventTypeLeftMouseUp, 250)];
  [s mouseDown:click(NSEventTypeLeftMouseDown, 250)];
  s.config = @{@"canControl": @YES, @"paused": @YES, @"manual": @YES};
  [s mouseUp:click(NSEventTypeLeftMouseUp, 250)];
  if (s.sent.count || s.pointerHeld)
    return 192;
  // A discrete mouse wheel has no phase. Its first new notch must work.
  s.config = active;
  gesture.phase = NSEventPhaseNone;
  gesture.hasPreciseScrollingDeltas = NO;
  gesture.scrollingDeltaX = -1;
  gesture.scrollingDeltaY = 0;
  [s scrollWheel:event];
  if (s.sent.count != 1 || ![s.sent[0][@"args"][@"horizontal"] boolValue] ||
      [s.sent[0][@"args"][@"delta"] intValue] != 120)
    return 186;
  [s.sent removeAllObjects];
  // Releasing Option during a desktop pinch must not interrupt the zoom
  // or reinterpret the remaining motion as remote application input.
  auto meta = s.meta;
  const CGFloat zoom = s.zoom;
  const auto pan = s.pan;
  s.meta = @{@"width": @640, @"height": @400};
  s.zoom = 1;
  gesture.phase = NSEventPhaseBegan;
  gesture.modifierFlags = NSEventModifierFlagOption;
  gesture.magnification = .1;
  [s magnifyWithEvent:event];
  gesture.modifierFlags = 0;
  gesture.phase = NSEventPhaseChanged;
  [s magnifyWithEvent:event];
  gesture.phase = NSEventPhaseEnded;
  gesture.magnification = 0;
  [s magnifyWithEvent:event];
  if (s.sent.count || fabs(s.zoom - 1.21) > .001 || s.localPinch)
    return 234;
  auto step = [NSMenuItem new];
  step.tag = 1;
  [s localZoomStep:step];
  if (fabs(s.zoom - 1.452) > .001 || s.sent.count)
    return 236;
  step.tag = -1;
  [s localZoomStep:step];
  if (fabs(s.zoom - 1.21) > .001 || s.sent.count)
    return 237;
  s.meta = meta;
  s.zoom = zoom;
  s.pan = pan;
  for (int i = 0; i < 2; ++i) {
    gesture.phase = NSEventPhaseBegan;
    gesture.magnification = .04;
    [s magnifyWithEvent:event];
    gesture.phase = NSEventPhaseEnded;
    gesture.magnification = 0;
    [s magnifyWithEvent:event];
  }
  if (s.sent.count || s.pinch)
    return 235;
  s.config = ordinary;
  return 0;
}

// Resetting every window on pause should not ask the input service about
// inactive surfaces. Block external IME calls even on the failure path.
@interface CompositionProbe : SurfaceProbe
@property(nonatomic) NSUInteger contextReads, localKeys;
@end
@implementation CompositionProbe
- (NSTextInputContext *)inputContext {
  ++_contextReads;
  return nil;
}
- (void)interpretKeyEvents:(NSArray<NSEvent *> *)events {
  _localKeys += events.count;
}
@end

static int compositionProbe() {
  auto s = [[CompositionProbe alloc] initWithFrame:NSMakeRect(0, 0, 640, 400)];
  s.meta = @{@"app" : @"synthetic"};
  s.ready = YES;
  s.config = @{@"canControl" : @YES};
  s.contextReads = 0;
  for (int i = 0; i < 16; ++i)
    [s clearInteraction];
  if (s.contextReads)
    return 117;
  [s setMarkedText:@"pin"
         selectedRange:NSMakeRange(3, 0)
      replacementRange:NSMakeRange(NSNotFound, 0)];
  NSRange actual;
  auto partial = [s attributedSubstringForProposedRange:NSMakeRange(1, 9)
                                             actualRange:&actual];
  if (!NSEqualRanges(s.selectedRange, NSMakeRange(3, 0)) ||
      !NSEqualRanges(actual, NSMakeRange(1, 2)) || ![partial.string isEqual:@"in"])
    return 117;
  [s doCommandBySelector:@selector(deleteBackward:)];
  if (s.sent.count)
    return 118;
  [s clearInteraction];
  [s clearInteraction];
  if (s.hasMarkedText || s.contextReads != 1)
    return 118;
  // Dead keys and composition start can precede the first marked range.
  auto key = [NSEvent keyEventWithType:NSEventTypeKeyDown
                              location:NSZeroPoint
                         modifierFlags:0
                             timestamp:1
                          windowNumber:0
                               context:nil
                            characters:@"a"
           charactersIgnoringModifiers:@"a"
                             isARepeat:NO
                               keyCode:0];
  [s keyDown:key];
  [s clearInteraction];
  [s clearInteraction];
  if (s.localKeys != 1 || s.contextReads != 2)
    return 119;
  // A dead key and autorepeat can arrive after the interruption. An old
  // repeat must not start a composition on the newly selected surface.
  auto repeated = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                   location:NSZeroPoint
                              modifierFlags:0
                                  timestamp:2
                               windowNumber:0
                                    context:nil
                                 characters:@"a"
                charactersIgnoringModifiers:@"a"
                                  isARepeat:YES
                                    keyCode:0];
  s.sent = [NSMutableArray array];
  s.config = @{@"canControl" : @YES, @"clickToResume" : @YES};
  [s keyDown:key];
  [s setMarkedText:@"pin" selectedRange:NSMakeRange(3, 0)
      replacementRange:NSMakeRange(NSNotFound, 0)];
  [s doCommandBySelector:@selector(insertNewline:)];
  [s insertText:@"QA" replacementRange:NSMakeRange(NSNotFound, 0)];
  if (s.sent.count || s.hasMarkedText || s.usedLocalIME || s.localKeys != 1)
    return 187;
  s.config = @{@"canControl" : @YES};
  [s keyDown:repeated];
  if (s.usedLocalIME || s.localKeys != 1)
    return 188;
  [s keyDown:key];
  [s keyDown:repeated];
  [s clearInteraction];
  if (s.localKeys != 3 || s.contextReads != 3)
    return 189;
  s.config = @{@"canControl" : @YES, @"rawKeys" : @YES};
  [s keyDown:key];
  [s clearInteraction];
  return s.localKeys == 3 && s.contextReads == 3 ? 0 : 120;
}

// Explicitly interactive. Toggle only this fixture's own window, with an
// independent timeout so a failed transition cannot hold a test desktop.
static int fullscreenProbe() {
  [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
  [NSApp finishLaunching];
  auto window = makeRemoteWindow(NO, NSMakeRect(70, 90, 640, 400));
  auto surface = [[SurfaceProbe alloc] initWithFrame:window.contentView.bounds];
  surface.meta = @{
    @"width" : @640,
    @"height" : @400,
    @"app" : @"synthetic",
    @"track" : @7,
    @"id" : @5,
    @"epoch" : @10,
    @"geometry" : @1
  };
  surface.config = @{@"inputVersion" : @2, @"canControl" : @YES};
  surface.scale = 1;
  surface.ready = YES;
  surface.sent = [NSMutableArray array];
  surface.layer.backgroundColor = NSColor.systemBlueColor.CGColor;
  window.contentView = surface;
  window.delegate = surface;
  window.title = @"Zephpane fullscreen test";
  [window center];
  [window makeKeyAndOrderFront:nil];
  const auto original = window.frame;
  const auto screen = window.screen.frame;
  if (NSWidth(screen) < 740 || NSHeight(screen) < 500)
    return 61;
  __block int result = 62;
  __block int stage = 0;
  auto center = NSNotificationCenter.defaultCenter;
  auto enter = [center
      addObserverForName:NSWindowDidEnterFullScreenNotification
                  object:window
                   queue:nil
              usingBlock:^(NSNotification *) {
                dispatch_async(dispatch_get_main_queue(), ^{
                  [surface layoutSubtreeIfNeeded];
                  const auto bounds = surface.bounds;
                  const auto viewport = [surface viewport];
                  const bool full = NSWidth(bounds) >= NSWidth(screen) - 2 &&
                                    NSHeight(bounds) >= NSHeight(screen) - 100;
                  const bool fits =
                      std::abs(viewport.width * 400 - viewport.height * 640) <
                          1 &&
                      (std::abs(viewport.width - NSWidth(bounds)) <= 1 ||
                       std::abs(viewport.height - NSHeight(bounds)) <= 1);
                  fprintf(stderr,
                          "fullscreen screen=%.0fx%.0f content=%.0fx%.0f "
                          "video=%.1fx%.1f full=%d fits=%d\n",
                          NSWidth(screen), NSHeight(screen), NSWidth(bounds),
                          NSHeight(bounds), viewport.width, viewport.height,
                          full, fits);
                  stage = 1;
                  result = full && fits ? 0 : 63;
                  [window toggleFullScreen:nil];
                });
              }];
  auto leave = [center
      addObserverForName:NSWindowDidExitFullScreenNotification
                  object:window
                   queue:nil
              usingBlock:^(NSNotification *) {
                // Wait beyond the 120 ms remote resize debounce as well.
                dispatch_after(
                    dispatch_time(DISPATCH_TIME_NOW, 220 * NSEC_PER_MSEC),
                    dispatch_get_main_queue(), ^{
                      bool restored =
                          NSEqualRects(original, window.frame) &&
                          !surface.changingSpace &&
                          !(window.styleMask & (NSWindowStyleMaskFullScreen |
                                                NSWindowStyleMaskResizable |
                                                NSWindowStyleMaskTitled));
                      for (NSDictionary *packet in surface.sent)
                        if ([packet[@"action"] isEqual:@"resize"])
                          restored = false;
                      fprintf(stderr, "fullscreen restored=%d\n", restored);
                      if (!restored || stage != 1)
                        result = 64;
                      stage = 2;
                    });
              }];
  dispatch_async(dispatch_get_main_queue(), ^{
    [window toggleFullScreen:nil];
  });
  const double deadline = CACurrentMediaTime() + 12;
  while (stage != 2 && CACurrentMediaTime() < deadline) {
    @autoreleasepool {
      if (NSEvent *event = [NSApp
              nextEventMatchingMask:NSEventMaskAny
                          untilDate:[NSDate dateWithTimeIntervalSinceNow:.025]
                             inMode:NSDefaultRunLoopMode
                            dequeue:YES])
        [NSApp sendEvent:event];
      [NSApp updateWindows];
    }
  }
  [center removeObserver:enter];
  [center removeObserver:leave];
  window.delegate = nil;
  [window close];
  return stage == 2 ? result : 65;
}

// Explicitly interactive. Test AppKit key-window routing and dismissal on
// the fixture's own surfaces. No event posting or global cursor access.
static int dialogProbe() {
  [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
  [NSApp finishLaunching];
  Agent *agent = [Agent new];
  agent.windows = [NSMutableDictionary dictionary];
  agent.options = @{@"canControl" : @YES, @"inputVersion" : @9};
  const auto make = ^RemoteWindow *(int number, int owner) {
    auto w = makeRemoteWindow(
        NO, NSMakeRect(100 + number * 25, 100 + number * 25, 420, 260));
    SurfaceProbe *s = [[SurfaceProbe alloc] initWithFrame:w.contentView.bounds];
    s.meta = @{
      @"id" : @(number),
      @"owner" : @(owner),
      @"epoch" : @5,
      @"app" : @"probe",
      @"title" : @"Zephpane dialog test",
      @"width" : @420,
      @"height" : @260,
      @"track" : @(number * 2),
      @"geometry" : @1,
      @"display" : @"fixture"
    };
    s.config = agent.options;
    s.ready = YES;
    s.sent = [NSMutableArray array];
    s.layer.backgroundColor =
        (owner ? NSColor.systemBlueColor : NSColor.windowBackgroundColor)
            .CGColor;
    w.contentView = s;
    w.delegate = s;
    w.title = s.meta[@"title"];
    agent.windows[@(number)] = w;
    [w orderFront:nil];
    return w;
  };
  auto owner = make(1, 0);
  auto other = make(2, 0);
  auto child = make(3, 1);
  [owner addChildWindow:child ordered:NSWindowAbove];
  [NSApp activate];
  [owner makeKeyAndOrderFront:nil];
  const double end = CACurrentMediaTime() + 3;
  while ((!NSApp.active || !owner.keyWindow) && CACurrentMediaTime() < end) {
    @autoreleasepool {
      if (auto e = [NSApp
              nextEventMatchingMask:NSEventMaskAny
                          untilDate:[NSDate dateWithTimeIntervalSinceNow:.02]
                             inMode:NSDefaultRunLoopMode
                            dequeue:YES])
        [NSApp sendEvent:e];
      [NSApp updateWindows];
    }
  }
  auto p = (SurfaceProbe *)owner.contentView;
  auto s = (SurfaceProbe *)child.contentView;
  if (!NSApp.active || !owner.keyWindow || [agent followDialog])
    return 101;
  NSMutableDictionary *hint = [s.meta mutableCopy];
  hint[@"activeDialog"] = @YES;
  s.meta = hint;
  for (NSDictionary *change in @[
         @{@"app" : @"other"},
         @{@"epoch" : @6},
         @{@"owner" : @2},
         @{@"restricted" : @YES},
         @{@"id" : @33}
       ]) {
    NSMutableDictionary *invalid = [hint mutableCopy];
    [invalid addEntriesFromDictionary:change];
    s.meta = invalid;
    if ([agent followDialog])
      return 102;
  }
  s.meta = hint;
  s.ready = NO;
  if ([agent followDialog])
    return 103;
  s.ready = YES;
  p.pressedButtons = 1;
  if ([agent followDialog])
    return 104;
  p.pressedButtons = 0;
  p.localDrag = YES;
  if ([agent followDialog])
    return 105;
  p.localDrag = NO;
  for (NSDictionary *config in @[
         @{@"canControl" : @NO},
         @{@"canControl" : @YES,
           @"paused" : @YES}
       ]) {
    agent.options = config;
    if ([agent followDialog])
      return 106;
  }
  // A local handoff can bring the Mac app back to the front even though
  // the user has not chosen either the parent or the dialog yet.
  agent.options = @{@"canControl" : @YES, @"localHandoff" : @YES,
                    @"clickToResume" : @YES, @"inputVersion" : @11};
  const auto parentCount = p.sent.count, childCount = s.sent.count;
  [agent applicationDidBecomeActive:
             [NSNotification notificationWithName:NSApplicationDidBecomeActiveNotification
                                           object:NSApp]];
  if ([agent followDialog] || !owner.keyWindow || p.pendingFocus ||
      p.sent.count != parentCount || s.sent.count != childCount)
    return 177;
  agent.options = s.config;
  [other makeKeyAndOrderFront:nil];
  if (!other.keyWindow || [agent followDialog])
    return 107;
  [owner makeKeyAndOrderFront:nil];
  [p.held addObjectsFromArray:@[@17, @68]];
  if ([agent followDialog] || !p.afterChord || !owner.keyWindow)
    return 117;
  [p.held removeObject:@68];
  [p finishChord];
  if (!owner.keyWindow || !p.afterChord)
    return 118;
  [p.held removeObject:@17];
  [p finishChord];
  if (p.afterChord || !child.keyWindow || child.dialogOwner != owner ||
      ![s.sent.lastObject[@"action"] isEqual:@"followFocus"] ||
      [agent followDialog])
    return 108;
  [agent packet:[NSJSONSerialization dataWithJSONObject:@{
           @"id" : @3,
           @"type" : @"remove"
         }
                                                options:0
                                                  error:nil]];
  if (!owner.keyWindow ||
      ![p.sent.lastObject[@"action"] isEqual:@"followFocus"] ||
      agent.windows[@3] || owner.childWindows.count)
    return 109;
  child = make(4, 1);
  [owner addChildWindow:child ordered:NSWindowAbove];
  NSMutableDictionary *hint2 =
      [((Surface *)child.contentView).meta mutableCopy];
  hint2[@"type"] = @"source";
  hint2[@"activeDialog"] = @YES;
  [agent packet:[NSJSONSerialization dataWithJSONObject:hint2
                                                options:0
                                                  error:nil]];
  if (!child.keyWindow || child.dialogOwner != owner)
    return 110;
  [other makeKeyAndOrderFront:nil];
  [agent packet:[NSJSONSerialization dataWithJSONObject:@{
           @"id" : @4,
           @"type" : @"remove"
         }
                                                options:0
                                                  error:nil]];
  if (!other.keyWindow || agent.windows[@4])
    return 111;
  // A menu's only frame can arrive before the opening mouse-up. An
  // unchanged owner may finish its press first, but the deferred action
  // must not outlive a drag, a replacement frame, a blur or a pause.
  const auto mouse = ^NSEvent *(NSEventType type, int x) {
    return [NSEvent mouseEventWithType:type
                              location:NSMakePoint(x, 110)
                         modifierFlags:0
                             timestamp:1
                          windowNumber:owner.windowNumber
                               context:nil
                           eventNumber:1
                            clickCount:1
                              pressure:1];
  };
  child = make(5, 1);
  [owner addChildWindow:child ordered:NSWindowAbove];
  s = (SurfaceProbe *)child.contentView;
  for (int i = 0; i < 5; ++i) {
    [owner makeKeyAndOrderFront:nil];
    agent.options = p.config;
    [p mouseDown:mouse(NSEventTypeLeftMouseDown, 70)];
    NSMutableDictionary *row = [s.meta mutableCopy];
    row[@"activeDialog"] = @YES;
    s.meta = row;
    if ([agent followDialog] || !owner.keyWindow || !p.afterPress)
      return 126;
    if (i == 0)
      [p mouseDragged:mouse(NSEventTypeLeftMouseDragged, 85)];
    if (i == 1) {
      row[@"track"] = @90;
      s.meta = row;
    }
    if (i == 2)
      [other makeKeyAndOrderFront:nil];
    if (i == 3)
      agent.options = @{@"canControl" : @YES, @"paused" : @YES};
    [p mouseUp:mouse(NSEventTypeLeftMouseUp, i == 0 ? 85 : 70)];
    if (p.afterPress || p.pointerHeld || child.keyWindow != (i == 4) ||
        (i == 2 && !other.keyWindow))
      return 127;
  }
  if (child.dialogOwner != owner || s.sent.count != 1 ||
      ![s.sent.lastObject[@"action"] isEqual:@"followFocus"])
    return 128;
  [agent packet:[NSJSONSerialization dataWithJSONObject:@{
           @"id" : @5,
           @"type" : @"remove"
         }
                                                options:0
                                                  error:nil]];
  if (!owner.keyWindow || agent.windows[@5])
    return 129;
  [owner close];
  [other close];
  fprintf(stderr,
          "dialog open=1 restore=1 switched=1 guards=1 early-frame=1\n");
  return 0;
}

static int panelProbe() {
  NSDictionary *panel = @{
    @"id" : @2,
    @"owner" : @1,
    @"epoch" : @4,
    @"track" : @3,
    @"geometry" : @1,
    @"app" : @"fixture",
    @"width" : @288,
    @"height" : @72,
    @"dpi" : @96,
    @"display" : @"fixture"
  };
  for (int i = 0; i < 9; ++i) {
    RemoteWindow *w = makeRemoteWindow(NO, NSMakeRect(0, 0, 288, 72));
    auto s = [[SurfaceProbe alloc] initWithFrame:w.contentView.bounds];
    w.contentView = s;
    s.sent = [NSMutableArray array];
    s.config = @{@"inputVersion" : @4, @"canControl" : @(i != 8)};
    NSMutableDictionary *row = [panel mutableCopy];
    if (i == 4)
      row[@"owner"] = @0;
    if (i == 5)
      row[@"track"] = @0;
    if (i == 6)
      row[@"activeDialog"] = @YES;
    if (i == 7)
      row[@"restricted"] = @YES;
    [s update:[row copy]];
    [s layoutSubtreeIfNeeded];
    if (i >= 4) {
      if (s.waiting.hidden || !w.hasShadow)
        return 112;
    } else {
      [s update:[row copy]];
      const CGFloat opacity = CGColorGetAlpha(s.layer.backgroundColor);
      NSPoint center = NSMakePoint(NSMidX(s.bounds), NSMidY(s.bounds));
      if (!s.waiting.hidden || w.hasShadow || s.ready || s.pixels.contents ||
          !(opacity > 0 && opacity < .25) || w.ignoresMouseEvents ||
          [s hitTest:[s convertPoint:center toView:s.superview]] != s)
        return 113;
      if (i == 0) {
        if ([s frameData:NSData.data width:288 height:72] ||
            !s.waiting.hidden || w.hasShadow ||
            ![s frameData:[NSMutableData dataWithLength:288 * 72 * 4]
                    width:288
                   height:72] ||
            !s.ready || !s.waiting.hidden || !w.hasShadow)
          return 114;
        [s endPanelWait];
        if (!s.waiting.hidden || !s.pixels.contents)
          return 115;
      } else {
        if (i == 1) {
          const auto deadline = CACurrentMediaTime() + 1;
          while (s.waiting.hidden && CACurrentMediaTime() < deadline)
            [NSRunLoop.currentRunLoop
                runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.015]];
        } else {
          row[i == 2 ? @"activeDialog" : @"restricted"] = @YES;
          [s update:[row copy]];
        }
        [s layoutSubtreeIfNeeded];
        if (s.waiting.hidden || s.ready || s.pixels.contents || !w.hasShadow ||
            CGColorGetAlpha(s.layer.backgroundColor) < .99)
          return 116;
      }
    }
    [w close];
  }
  return 0;
}

// An opaque split image makes both the soft transition and black fill
// observable without taking a screenshot of the user's desktop.
static int resizeCoverProbe() {
  auto w = makeRemoteWindow(NO, NSMakeRect(50, 70, 640, 400));
  auto s = [[SurfaceProbe alloc] initWithFrame:w.contentView.bounds];
  w.contentView = s;
  s.sent = [NSMutableArray array];
  s.config = @{@"canControl" : @YES, @"inputVersion" : @9};
  s.meta = @{
    @"width" : @640, @"height" : @400, @"dpi" : @96, @"geometry" : @7,
    @"track" : @5, @"id" : @6, @"epoch" : @2, @"owner" : @0,
    @"display" : @"fixture", @"app" : @"synthetic"
  };
  auto frame = [NSMutableData dataWithLength:640 * 400 * 4];
  auto p = static_cast<uint32_t *>(frame.mutableBytes);
  for (int i = 0; i < 640 * 400; ++i)
    p[i] = (i % 640 < 320) ? 0xff404040 : 0xffeeeeee;
  if (![s frameData:frame width:640 height:400])
    return 140;
  [s layout];
  if (s.resizeCover || s.pixels.hidden)
    return 141;
  const double begin = CACurrentMediaTime();
  s.edges = 2;
  [w setContentSize:NSMakeSize(890, 400)];
  [s layout];
  const double ready = CACurrentMediaTime();
  auto cover = s.resizeCover;
  if (!cover.contents || !s.pixels.hidden ||
      ![cover.contentsGravity isEqual:kCAGravityResizeAspectFill] ||
      !NSEqualRects(cover.frame, s.bounds) || !cover.masksToBounds)
    return 142;
  CGImageRef thumb = (__bridge CGImageRef)cover.contents;
  const auto width = CGImageGetWidth(thumb), height = CGImageGetHeight(thumb);
  if (width != 448 || height != 280)
    return 143;
  CFDataRef bytes = CGDataProviderCopyData(CGImageGetDataProvider(thumb));
  const auto mid = CFDataGetBytePtr(bytes) + height / 2 * CGImageGetBytesPerRow(thumb);
  const int left = mid[0], right = mid[(width - 1) * 4];
  const int center = mid[width / 2 * 4];
  CFRelease(bytes);
  if (left < 56 || left > 72 || right < 230 || right > 245 ||
      center < 110 || center > 195)
    return 144;
  for (int i = 0; i < 50; ++i) {
    [w setContentSize:NSMakeSize(890 - i * 10, 400)];
    [s layout];
    if (s.resizeCover != cover || s.resizeCover.contents != (__bridge id)thumb ||
        !NSEqualRects(cover.frame, s.bounds))
      return 145;
  }
  fprintf(stderr, "cover=%zux%zu first_ms=%.2f cached=50 ramp=%d,%d,%d\n",
          width, height, (ready - begin) * 1000, left, center, right);
  s.edges = 0;
  s.desired = s.bounds.size;
  [s requestSize];
  if (![s frameData:frame width:640 height:400] || s.resizeCover != cover)
    return 146; // delayed frame at the old geometry
  NSMutableDictionary *resized = [s.meta mutableCopy];
  resized[@"geometry"] = @8;
  resized[@"track"] = @6;
  resized[@"width"] = @400;
  [s update:[resized copy]];
  [s layout];
  if (s.ready || s.resizeCover != cover ||
      [s frameData:frame width:640 height:400] || !cover.contents)
    return 147;
  auto square = [NSMutableData dataWithLength:400 * 400 * 4];
  if (![s frameData:square width:400 height:400] || !s.ready ||
      s.resizeCover || s.pixels.hidden || cover.contents || cover.superlayer)
    return 148;
  // Use actual resize requests on a non-visible window. A fitted surface
  // must return to its original zoom, position and remote pixel size.
  [s applySize:NSMakeSize(300, 300)];
  s.scale = .75;
  const auto prior = w.frame;
  [s applyScreenFit];
  if (!s.issued.width || ![s.sent.lastObject[@"action"] isEqual:@"resize"])
    return 238;
  NSMutableDictionary *fit = [resized mutableCopy];
  fit[@"geometry"] = @9;
  fit[@"track"] = @7;
  fit[@"width"] = s.sent.lastObject[@"args"][@"width"];
  fit[@"height"] = s.sent.lastObject[@"args"][@"height"];
  [s update:fit];
  auto fw = [fit[@"width"] intValue], fh = [fit[@"height"] intValue];
  if (fw <= 0 || fh <= 0 || int64_t(fw) * fh > 18000000 ||
      ![s frameData:[NSMutableData dataWithLength:fw * fh * 4] width:fw height:fh])
    return 239;
  [s applyScreenFit];
  if ([s.sent.lastObject[@"args"][@"width"] intValue] != 400 ||
      [s.sent.lastObject[@"args"][@"height"] intValue] != 400)
    return 240;
  resized[@"geometry"] = @10;
  resized[@"track"] = @8;
  [s update:[resized copy]];
  if (![s frameData:square width:400 height:400] || !NSEqualRects(prior, w.frame))
    return 241;
  s.issued = s.desired = NSMakeSize(560, 400);
  [s layout];
  if (!s.resizeCover)
    return 149;
  [s recoverSize];
  if (s.resizeCover || s.pixels.hidden || !s.ready)
    return 150;
  s.issued = s.desired = NSMakeSize(560, 400);
  [s layout];
  [s configure:@{@"paused" : @YES, @"inputVersion" : @10}];
  if (s.resizeCover || s.pixels.hidden)
    return 151;
  s.config = @{@"canControl" : @YES, @"inputVersion" : @11};
  s.issued = s.desired = NSMakeSize(530, 400);
  [s layout];
  resized[@"track"] = @9;
  resized[@"epoch"] = @3;
  resized[@"geometry"] = @11;
  resized[@"width"] = @530;
  [s update:resized];
  if (s.ready || s.pixels.contents || s.resizeCover)
    return 152;
  [w close];
  return 0;
}

// Odd widths exercise the compositor's padded stride. Overwrite the fake
// shared slot before reading back the layer and check every visible byte.
static int layerFrameProbe() {
  const int w = 657, h = 413;
  std::vector<uint32_t> source(w * h);
  for (size_t i = 0; i < source.size(); ++i)
    source[i] = 0xff000000u | ((i * 73u) & 0xffffffu);
  const auto length = source.size() * 4;
  if (zeph::makeLayerFrame(source.data(), length - 1, w, h) ||
      zeph::makeLayerFrame(nullptr, length, w, h) ||
      zeph::layerImage(nil))
    return 161;
  id content = nil;
  std::thread reader([&] {
    @autoreleasepool {
      content = prepareLayerFrame(reinterpret_cast<const uint8_t *>(source.data()),
                                  length, w, h);
    }
  });
  reader.join();
  if (!content)
    return 162;
  const auto type = CFGetTypeID((__bridge CFTypeRef)content);
  if (getenv("ZP_TEST_BITMAP_FALLBACK") ? type != CGImageGetTypeID()
      : type != IOSurfaceGetTypeID() ||
        IOSurfaceGetPixelFormat((__bridge IOSurfaceRef)content) != uint32_t('BGRA'))
    return 162;
  std::fill(source.begin(), source.end(), 0u);
  auto image = zeph::layerImage(content);
  content = nil;
  if (!image || CGImageGetWidth(image) != w || CGImageGetHeight(image) != h)
    return 163;
  auto stride = CGImageGetBytesPerRow(image);
  auto copy = CGDataProviderCopyData(CGImageGetDataProvider(image));
  CGImageRelease(image);
  if (!copy || stride < w * 4 || size_t(CFDataGetLength(copy)) < stride * h)
    return 164;
  for (int y = 0; y < h; ++y) {
    auto bytes = CFDataGetBytePtr(copy) + y * stride;
    for (int x = 0; x < w; ++x) {
      uint32_t pixel{};
      memcpy(&pixel, bytes + x * 4, 4);
      if (pixel != (0xff000000u | (((y * w + x) * 73u) & 0xffffffu)))
        return 165;
    }
  }
  CFRelease(copy);
  return 0;
}

static int surfaceProbe() {
  @autoreleasepool {
    // AppKit must track the menu while its owner remains key. Deliver a
    // move directly to a hidden view, without clicking or moving the mouse.
    RemoteWindow *menu = makeRemoteWindow(NO, NSMakeRect(80, 80, 200, 120));
    menu.keepsOwnerKey = YES;
    SurfaceProbe *s = [[SurfaceProbe alloc] initWithFrame:menu.contentView.bounds];
    menu.contentView = s;
    s.config = @{@"inputVersion":@1, @"canControl":@YES};
    s.sent = [NSMutableArray array];
    [s update:@{@"epoch":@1, @"id":@2, @"track":@3, @"geometry":@4, @"width":@400,
                @"height":@240, @"dpi":@96, @"app":@"notes", @"title":@"File",
                @"owner":@1, @"menu":@YES}];
    s.ready = YES;
    [s layoutSubtreeIfNeeded];
    if (!(s.tracking.options & NSTrackingActiveInActiveApp) ||
        !(s.tracking.options & NSTrackingMouseEnteredAndExited) || menu.canBecomeKeyWindow)
      return 220;
    NSEvent *event = [NSEvent mouseEventWithType:NSEventTypeMouseMoved
        location:NSMakePoint(NSMidX(s.bounds), NSMidY(s.bounds))
        modifierFlags:0 timestamp:1 windowNumber:menu.windowNumber context:nil
        eventNumber:1 clickCount:0 pressure:0];
    [s.sent removeAllObjects];
    [s mouseMoved:event];
    NSDictionary *position = s.sent.firstObject[@"args"];
    if (s.sent.count != 1 || ![s.sent.firstObject[@"action"] isEqual:@"move"] ||
        [position[@"gesture"] intValue] || [position[@"count"] intValue] ||
        fabs([position[@"x"] doubleValue] - .5) > .01 ||
        fabs([position[@"y"] doubleValue] - .5) > .01 || menu.visible || menu.keyWindow)
      return 221;
  }
  @autoreleasepool {
    NSScreen *screen = NSScreen.mainScreen;
    for (NSScreen *candidate in NSScreen.screens)
      if (NSPointInRect(NSEvent.mouseLocation, candidate.frame))
        screen = candidate;
    const NSRect area = screen.visibleFrame;
    RemoteWindow *dialog = makeRemoteWindow(NO, NSMakeRect(0, 0, NSWidth(area) * 2, NSHeight(area)));
    Surface *view = [[Surface alloc] initWithFrame:dialog.contentView.bounds];
    dialog.contentView = view;
    view.scale = 1;
    placeDialog(dialog);
    if (dialog.visible || view.applying || view.scale >= 1 || view.scale <= 0 ||
        !NSContainsRect(area, dialog.frame) || !dialog.excludedFromWindowsMenu ||
        fabs(NSMidX(area) - NSMidX(dialog.frame)) > 1 ||
        fabs(NSMidY(area) - NSMidY(dialog.frame)) > 1)
      return 218;
    const NSRect once = dialog.frame;
    placeDialog(dialog);
    if (!NSEqualRects(once, dialog.frame))
      return 219;
  }
  @autoreleasepool {
    NSWindow *window = makeRemoteWindow(NO, NSMakeRect(0, 0, 270, 150));
    const NSRect screen = NSScreen.mainScreen.visibleFrame;
    const CGFloat x = NSMinX(screen) + 20, top = NSMaxY(screen) - 20;
    if (!restoreMacOrigin(window, @[@(x), @(top)]) ||
        fabs(NSMinX(window.frame) - x) > 1 || fabs(NSMaxY(window.frame) - top) > 1 ||
        restoreMacOrigin(window, @[@(-999999), @(-999999)]) ||
        restoreMacOrigin(window, @[@"no", @17]) ||
        !restoreMacOrigin(window, @[@(NSMaxX(screen) - 3), @(NSMinY(screen) + 3)]) ||
        !NSContainsRect(NSInsetRect(screen, -1, -1), window.frame))
      return 214;
    [window orderOut:nil];
  }
  @autoreleasepool {
    // No presentation or activation. The child must be anchored while
    // hidden, and a dismissal before first paint must invalidate the reveal.
    Agent *agent = [Agent new];
    agent.windows = [NSMutableDictionary dictionary];
    agent.options = @{@"canControl": @YES, @"inputVersion": @1};
    RemoteWindow *owner = makeRemoteWindow(NO, NSMakeRect(180, 180, 500, 320));
    Surface *view = [[Surface alloc] initWithFrame:owner.contentView.bounds];
    view.meta = @{@"id":@71, @"epoch":@2, @"width":@1000, @"height":@640,
                  @"x":@20, @"y":@30, @"track":@119, @"app":@"notes"};
    owner.contentView = view;
    agent.windows[@71] = owner;
    auto packet = ^(NSDictionary *row) {
      [agent packet:[NSJSONSerialization dataWithJSONObject:row options:0 error:nil]];
    };
    packet(@{@"type":@"source", @"id":@72, @"epoch":@2, @"track":@120, @"geometry":@1,
             @"app":@"notes", @"menu":@YES, @"owner":@71, @"width":@206, @"height":@142,
             @"dpi":@96, @"x":@100, @"y":@130, @"title":@"File"});
    RemoteWindow *menu = agent.windows[@72];
    if (menu.canBecomeKeyWindow || menu.canBecomeMainWindow ||
        ![agent.switchableKeys isEqual:@[ @71 ]])
      return 242;
    NSMutableDictionary *bar = [((Surface *)menu.contentView).meta mutableCopy];
    bar[@"menu"] = @NO;
    bar[@"popupSurface"] = @YES;
    bar[@"passivePopup"] = @YES;
    packet(bar);
    if (menu.canBecomeKeyWindow || ![agent.switchableKeys isEqual:@[ @71 ]])
      return 243;
    bar[@"menu"] = @YES;
    [bar removeObjectForKey:@"passivePopup"];
    [bar removeObjectForKey:@"popupSurface"];
    packet(bar);
    if (!menu.awaitingFirstFrame || menu.visible || menu.parentWindow ||
        fabs(NSMinX(menu.frame) - NSMinX(owner.frame) - 40) > 1 ||
        fabs(NSMaxY(owner.frame) - NSMaxY(menu.frame) - 50) > 1)
      return 236;
    if (NSWidth(menu.frame) != 103 || NSHeight(menu.frame) != 71)
      return 251;
    // Preserve a half-size viewport with 30 points of letterboxing on top.
    [owner setContentSize:NSMakeSize(500, 380)];
    [agent positionOwnedWindows];
    const auto placed = menu.frame;
    if (fabs(NSMaxY(owner.frame) - NSMaxY(placed) - 80) > 1)
      return 252;
    [agent positionOwnedWindows];
    if (!NSEqualRects(placed, menu.frame))
      return 253;
    [agent revealNewWindow:menu];
    if (menu.visible || !menu.awaitingFirstFrame)
      return 237;
    Surface *flyout = (Surface *)menu.contentView;
    NSMutableDictionary *awaiting = [flyout.meta mutableCopy];
    awaiting[@"outlinePending"] = @YES;
    flyout.meta = awaiting;
    flyout.ready = YES;
    [agent revealNewWindow:menu];
    if (menu.visible || !menu.awaitingFirstFrame || !menu.outlineDeadline)
      return 239;
    packet(@{@"type":@"remove", @"id":@72});
    // Two sibling Win11 XAML flyouts (Command Bar directly above a tall Menu
    // List near the bottom of the screen) must shift together as one unit so
    // the lower menu never slides up over and hides the upper command bar.
    const NSRect safe = (owner.screen ?: NSScreen.mainScreen).visibleFrame;
    [owner setFrame:NSMakeRect(NSMinX(safe) + 40, NSMinY(safe) + 20, 500, 320) display:NO];
    packet(@{@"type":@"source", @"id":@73, @"epoch":@2, @"track":@121, @"geometry":@1,
             @"app":@"notes", @"owner":@71, @"width":@280, @"height":@60,
             @"dpi":@96, @"x":@100, @"y":@400, @"title":@""});
    packet(@{@"type":@"source", @"id":@74, @"epoch":@2, @"track":@122, @"geometry":@1,
             @"app":@"notes", @"owner":@71, @"width":@280, @"height":@520,
             @"dpi":@96, @"x":@100, @"y":@460, @"title":@""});
    RemoteWindow *cmdBar = agent.windows[@73];
    RemoteWindow *menuList = agent.windows[@74];
    if (!cmdBar || !menuList ||
        fabs(NSMinY(cmdBar.frame) - NSMaxY(menuList.frame)) > 1 ||
        NSMinY(menuList.frame) < NSMinY(safe) - 1)
      return 254;
    // When Windows XAML resizes an already-displayed context menu (e.g. async
    // shell extensions finishing), keep its previous crisp pixels visible with
    // no dark "Waiting for video" flash until the replacement frame lands.
    Surface *menuView = (Surface *)menuList.contentView;
    NSMutableData *firstPixels = [NSMutableData dataWithLength:280 * 520 * 4];
    memset(firstPixels.mutableBytes, 0xFF, firstPixels.length);
    if (![menuView frameData:firstPixels width:280 height:520])
      return 255;
    [agent revealNewWindow:menuList];
    const NSSize beforeResize = menuList.frame.size;
    packet(@{@"type":@"source", @"id":@74, @"epoch":@2, @"track":@123, @"geometry":@2,
             @"app":@"notes", @"owner":@71, @"width":@280, @"height":@560,
             @"dpi":@96, @"x":@100, @"y":@460, @"title":@""});
    [menuView layoutSubtreeIfNeeded];
    if (!menuView.pixels.contents || !menuView.waiting.hidden || menuView.resizeCover ||
        CGColorGetAlpha(menuView.layer.backgroundColor) > 0.01 ||
        fabs(menuList.frame.size.height - beforeResize.height) > 1)
      return 256;
    NSMutableData *grownPixels = [NSMutableData dataWithLength:280 * 560 * 4];
    memset(grownPixels.mutableBytes, 0xFF, grownPixels.length);
    if (![menuView frameData:grownPixels width:280 height:560] ||
        !menuView.ready || !menuView.waiting.hidden ||
        menuList.frame.size.height <= beforeResize.height)
      return 257;
    packet(@{@"type":@"remove", @"id":@73});
    packet(@{@"type":@"remove", @"id":@74});
    [agent revealNewWindow:menu];
    if (menu.visible || owner.visible || agent.windows[@72])
      return 238;
  }
  if (int error = fileDragProbe())
    return error;
  @autoreleasepool {
    using namespace zeph::nativefile;
    auto base = [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:
        NSUUID.UUID.UUIDString] isDirectory:YES];
    auto from = [base URLByAppendingPathComponent:@"staging" isDirectory:YES];
    auto *fm = NSFileManager.defaultManager;
    if (![fm createDirectoryAtURL:from withIntermediateDirectories:YES attributes:nil error:nil])
      return 257;
    @try {
      int reports = 0;
      bool saved = false, copied = false;
      Staging root{from.path, {}, [&](bool ok, bool copy) {
        ++reports;
        saved = ok;
        copied = copy;
      }};
      auto grant = std::make_shared<std::atomic_bool>(false);
      auto name = @"Note.txt";
      NSData *first = [@"original" dataUsingEncoding:NSUTF8StringEncoding];
      NSData *second = [@"copy" dataUsingEncoding:NSUTF8StringEncoding];
      auto original = [base URLByAppendingPathComponent:name];
      if (![first writeToURL:original atomically:YES] ||
          ![second writeToURL:[from URLByAppendingPathComponent:name] atomically:YES] ||
          !publishToFolder(root, grant, name, base) || reports != 1 || saved || copied)
        return 258;
      *grant = true;
      if (publishToFolder(root, grant, name, base) || reports != 2 || !saved || !copied ||
          ![first isEqual:[NSData dataWithContentsOfURL:original]] ||
          ![second isEqual:[NSData dataWithContentsOfURL:[base URLByAppendingPathComponent:@"Note 2.txt"]]])
        return 259;
      auto unicodeName = @"Caf\u00e9.txt";
      if (![first writeToURL:[from URLByAppendingPathComponent:unicodeName] atomically:YES] ||
          publish(root, grant, grant, unicodeName, [base URLByAppendingPathComponent:@"Cafe\u0301.txt"]) ||
          reports != 3 || !saved || copied)
        return 259;
    } @finally {
      [fm removeItemAtURL:base error:nil];
    }
  }
  if (int error = layerFrameProbe())
    return error;
  if (int error = resizeCoverProbe())
    return error;
  if (int error = compositionProbe())
    return error;
  if (int error = panelProbe())
    return error;
  SurfaceProbe *s =
      [[SurfaceProbe alloc] initWithFrame:NSMakeRect(0, 0, 640, 400)];
  s.meta = @{
    @"id" : @6,
    @"track" : @29,
    @"epoch" : @31,
    @"geometry" : @2,
    @"width" : @640,
    @"height" : @400,
    @"app" : @"synthetic",
    @"display" : @"fixture",
    @"owner" : @0,
    @"dpi" : @96,
    @"inspectable" : @YES
  };
  s.config = @{@"inputVersion" : @4, @"canControl" : @YES, @"axInput" : @YES};
  s.ready = YES;
  s.sent = [NSMutableArray array];
  s.inScope = YES;
  auto reply = ^NSDictionary *(NSUInteger query, NSString *label) {
    NSMutableDictionary *r = [s.meta mutableCopy];
    r[@"query"] = @(query);
    r[@"action"] = @"tree";
    r[@"result"] = @{
      @"ok" : @YES,
      @"nodes" : @[ @{
        @"role" : @"Button",
        @"name" : label,
        @"enabled" : @YES,
        @"element" : [@"f" stringByPaddingToLength:64
                                        withString:@"f"
                                   startingAtIndex:0],
        @"actions" : @[ @"invoke" ]
      } ]
    };
    return r;
  };
  [s invalidateAX];
  if (s.axTimer || s.axPending)
    return 2;
  (void)[s accessibilityChildren];
  if (!s.axPending)
    return 3;
  NSDictionary *first = reply(s.axSerial, @"initial");
  [s receiveAX:first];
  RemoteElement *old = s.controlRoots.firstObject;
  if (![old.accessibilityLabel isEqual:@"initial"] || ![s allowsNode:old.node])
    return 4;
  // An ordinary pointer click can change the UI without invoking AXPress.
  [s invalidateAX];
  [s invalidateAX];
  if (old.node || old.surface || s.controlRoots || !s.axTimer)
    return 5;
  [s.axTimer fire];
  if (!s.axPending)
    return 6;
  auto retired = reply(s.axSerial, @"old");
  [s invalidateAX];
  [s.axTimer fire];
  if (!s.axPending)
    return 7;
  [s receiveAX:retired];
  if (s.controlRoots || !s.axPending)
    return 8;
  [s receiveAX:reply(s.axSerial, @"current")];
  if (![[s.controlRoots.firstObject accessibilityLabel] isEqual:@"current"])
    return 9;
  // Retire the pre-action value before an application can query it again.
  RemoteElement *invoked = s.controlRoots.firstObject;
  if (![invoked accessibilityPerformPress] || !s.axPending || s.controlRoots ||
      invoked.node || invoked.surface || invoked.accessibilityLabel ||
      [invoked accessibilityPerformPress])
    return 51;
  NSMutableDictionary *acted = [reply(s.axSerial, @"stale") mutableCopy];
  [s receiveAX:acted]; // a tree does not complete a pending press
  if (!s.axPending || s.controlRoots)
    return 52;
  acted[@"action"] = @"invoke";
  acted[@"result"] = @{@"ok" : @YES};
  [s receiveAX:acted];
  if (!s.axTimer || s.axPending || s.controlRoots)
    return 53;
  [s.axTimer fire];
  for (int i = 0; i < 2; ++i) {
    NSMutableDictionary *busy = [reply(s.axSerial, @"busy") mutableCopy];
    busy[@"result"] = @{@"ok" : @NO, @"error" : @"busy"};
    [s receiveAX:busy];
    if (!s.axTimer || s.axPending || s.controlRoots)
      return 54;
    [s.axTimer fire];
  }
  [s receiveAX:reply(s.axSerial, @"after")];
  if (![[s.controlRoots.firstObject accessibilityLabel] isEqual:@"after"])
    return 55;
  [s invalidateAX];
  [s.axTimer fire];
  NSDictionary *revoked = reply(s.axSerial, @"revoked");
  s.inScope = NO;
  [s discardNodes];
  s.inScope = YES;
  (void)[s accessibilityChildren];
  [s receiveAX:revoked];
  if (s.controlRoots || !s.axPending)
    return 10;
  [s discardNodes];
  [s invalidateAX];
  if (s.axTimer || s.axPending)
    return 11;

  // Keep the window off screen. Test events carry their own locations and
  // must not depend on the global cursor position or pressed button state.
  NSWindow *w = makeRemoteWindow(NO, NSMakeRect(220, 160, 640, 400));
  if ((w.styleMask & (NSWindowStyleMaskTitled | NSWindowStyleMaskResizable)) ||
      w.opaque || w.movable || !w.canBecomeKeyWindow || !w.canBecomeMainWindow)
    return 41;
  w.contentView = s;
  auto original = s.meta;
  NSMutableDictionary *rounded = [s.meta mutableCopy];
  rounded[@"cornerInsets"] = @"43212100";
  [s update:rounded];
  [s layoutSubtreeIfNeeded];
  auto path = ((CAShapeLayer *)s.pixels.mask).path;
  if (!path ||
      CGPathContainsPoint(path, nullptr, CGPointMake(3.5, 399.5), true) ||
      !CGPathContainsPoint(path, nullptr, CGPointMake(4.5, 399.5), true) ||
      !CGPathContainsPoint(path, nullptr, CGPointMake(3.5, .5), true) ||
      CGPathContainsPoint(path, nullptr, CGPointMake(639.5, .5), true))
    return 42;
  if (![s frameData:[NSMutableData dataWithLength:640 * 400 * 4] width:640 height:400])
    return 141;
  NSMutableDictionary *shadow = [original mutableCopy];
  shadow[@"frameInsets"] = @"!05030507";
  [s update:shadow];
  [s layoutSubtreeIfNeeded];
  auto insetMask = (CAShapeLayer *)s.pixels.mask;
  if (!insetMask.path ||
      CGPathContainsPoint(insetMask.path, nullptr, CGPointMake(5.5, 396.5), true) ||
      !CGPathContainsPoint(insetMask.path, nullptr, CGPointMake(5.5, 175), true) ||
      CGPathContainsPoint(insetMask.path, nullptr, CGPointMake(4.5, 175), true))
    return 142;
  [s setNeedsLayout:YES];
  [s layoutSubtreeIfNeeded];
  if (s.pixels.mask != insetMask)
    return 143;
  NSMutableDictionary *flyout = [shadow mutableCopy];
  flyout[@"menu"] = @YES;
  [s update:flyout];
  [s layoutSubtreeIfNeeded];
  auto menuMask = (CAShapeLayer *)s.pixels.mask;
  if (!menuMask.path ||
      !CGPathContainsPoint(menuMask.path, nullptr, CGPointMake(5.5, 396.5), true))
    return 144;
  [s update:original];
  [s layoutSubtreeIfNeeded];
  if (s.pixels.mask || !s.ready || s.pixels.cornerRadius <= 0)
    return 43;
  s.pixels.contents = nil;
  if (int error = handoffGestureProbe(s))
    return error;
  auto desktop = makeRemoteWindow(YES, NSMakeRect(20, 50, 630, 450));
  if (!(desktop.styleMask & NSWindowStyleMaskTitled) ||
      !(desktop.styleMask & NSWindowStyleMaskResizable) ||
      !(desktop.styleMask & NSWindowStyleMaskClosable))
    return 44;
  {
    auto view = [[SurfaceProbe alloc] initWithFrame:desktop.contentView.bounds];
    desktop.contentView = view;
    view.meta = @{@"id": @1, @"track": @2, @"epoch": @1, @"width": @1920, @"height": @1080};
    NSMutableDictionary *options = [@{
      @"inputVersion": @1, @"viewerGeneration": @3, @"desktopIme": @"windows",
      @"rawKeys": @NO, @"keyProfile": @"office", @"keyBindings": @{},
      @"scaleMode": @"auto", @"zoom": @1, @"desktopStatus": @YES, @"toolbar": @YES,
      @"screens": @[@"first", @"second"], @"display": @"first", @"virtualDisplays": @[@"second"],
      @"pictureMenu": @YES, @"quality": @"auto", @"hdr": @"auto", @"frameRate": @60,
      @"codec": @"avc", @"chroma": @"420", @"theme": @"light",
      @"privacyAvailable": @YES, @"privacyReason": @"Ctrl+Alt+P unavailable",
      @"metrics": @{@"route": @"host/udp", @"local": @YES, @"delay": @12, @"mbps": @4.3}
    } mutableCopy];
    view.config = [options copy];
    [view installDesktopToolbar];
    [view layoutSubtreeIfNeeded];
    if (![view.desktopBanner.stringValue containsString:@"12 ms"] ||
        ![view.desktopBanner.stringValue containsString:@"4.30 Mbps"] ||
        !view.privacyButton.enabled || ![view.privacyButton.toolTip containsString:@"Ctrl+Alt+P"] ||
        [view canvasHeight] != NSHeight(view.bounds) - 26 ||
        !view.floating || view.floating.hidden ||
        [view.subviews indexOfObject:view.floating] <= [view.subviews indexOfObject:view.videoView])
      return 211;
    for (NSButton *iconBtn in @[view.backButton, view.screenMenuButton, view.startMenuButton,
                                view.keyboardButton, view.soundButton, view.qualityButton,
                                view.filesButton, view.diagButton, view.moreButton,
                                view.endButton, view.foldButton]) {
      if (iconBtn.title.length || iconBtn.attributedTitle.length)
        return 216;
    }
    auto captureChrome = [&](NSString *name) {
      NSString *dir = NSProcessInfo.processInfo.environment[@"ZP_CHROME_CAPTURE_DIRECTORY"];
      if (!dir.length) return;
      [view layoutSubtreeIfNeeded];
      auto image = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
      [view cacheDisplayInRect:view.bounds toBitmapImageRep:image];
      [[image representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
          writeToFile:[dir stringByAppendingPathComponent:name] atomically:YES];
    };
    for (CGFloat width : {326., 390., 710., 850., 1191.}) {
      [desktop setContentSize:NSMakeSize(width, 632)];
      [view placeTools];
      NSRect bar = view.floating.frame;
      if (NSWidth(bar) > width || NSHeight(bar) != 47 || view.floating.layer.cornerRadius != 14)
        return 217;
      CGFloat prior = 0;
      for (NSView *v in view.toolItems.subviews) {
        if (v.hidden) continue;
        if (NSMinX(v.frame) < prior || NSMaxX(v.frame) > NSWidth(view.toolItems.bounds)) return 218;
        if ([v isKindOfClass:NSButton.class] &&
            (NSHeight(v.frame) != 33 || NSWidth(v.frame) < 33 || v.layer.cornerRadius != 9))
          return 219;
        prior = NSMaxX(v.frame) + 2;
      }
      if (view.moreButton.hidden || view.endButton.hidden ||
          NSMaxX(view.foldButton.frame) > NSWidth(bar)) return 220;
      if (width == 390) captureChrome(@"bar-narrow.png");
    }
    options[@"systemSound"] = @YES;
    options[@"listening"] = @YES;
    options[@"canControl"] = @YES;
    options[@"screenDetails"] = @{@"first":@{@"width":@1920, @"height":@1080, @"hz":@60}};
    [view configure:[options copy]];
    [(ZPChromeButton *)view.filesButton hover:YES];
    captureChrome(@"bar-light.png");
    [(ZPChromeButton *)view.filesButton hover:NO];
    auto frame = view.floating.frame;
    options[@"privacyOn"] = @YES;
    options[@"theme"] = @"dark";
    options[@"desktopShortcut"] = @YES;
    [view configure:[options copy]];
    if (!NSEqualRects(frame, view.floating.frame) || !zpDarkAppearance(view.floating)) return 221;
    // Start button and More -> Windows Start menu must work even if another
    // view held firstResponder before clicking the chrome.
    view.ready = YES;
    [desktop makeFirstResponder:desktop];
    view.sent = [NSMutableArray array];
    [NSApp sendAction:view.startMenuButton.action to:view.startMenuButton.target from:view.startMenuButton];
    if (view.sent.count != 1 ||
        ![view.sent.lastObject[@"action"] isEqual:@"desktopShortcut"] ||
        ![view.sent.lastObject[@"args"][@"shortcut"] isEqual:@"start"] ||
        desktop.firstResponder != view)
      return 251;
    [view.sent removeAllObjects];
    [desktop makeFirstResponder:desktop];
    [NSApp sendAction:view.moreButton.action to:view.moreButton.target from:view.moreButton];
    auto morePop = view.commandPopup;
    if (!morePop) return 252;
    ZPCommandRow *startRow = nil;
    for (ZPCommandRow *r in morePop.rows) {
      if (r.item.action == @selector(desktopKey:) && r.item.tag == NSInteger(DeskKey::Start)) {
        startRow = r;
        break;
      }
    }
    if (!startRow || !startRow.enabled) return 253;
    [morePop invoke:startRow];
    if (view.commandPopup || view.sent.count != 1 ||
        ![view.sent.lastObject[@"action"] isEqual:@"desktopShortcut"] ||
        ![view.sent.lastObject[@"args"][@"shortcut"] isEqual:@"start"])
      return 254;
    [desktop makeFirstResponder:view];
    view.sent = [NSMutableArray array];
    for (NSButton *b in @[view.screenMenuButton, view.modeButton, view.keyboardButton,
                           view.qualityButton, view.moreButton]) {
      [NSApp sendAction:b.action to:b.target from:b];
      auto pop = view.commandPopup;
      if (!pop || pop.anchor != b || pop.rows.count < 2 || pop.window != desktop ||
          !NSContainsRect(pop.bounds, pop.panel.frame) || !((ZPChromeButton *)b).menuOpen) return 222;
      if (!pop.drawer && NSIntersectsRect([pop convertRect:view.floating.bounds fromView:view.floating],
                                          NSInsetRect(pop.panel.frame, 0, -6))) return 228;
      if (b == view.screenMenuButton) captureChrome(@"bar-displays.png");
      if (b == view.moreButton) captureChrome(@"bar-more.png");
      if (b == view.qualityButton) {
        captureChrome(@"bar-picture.png");
        if (!pop.drawer || pop.panel.frame.size.width != 440) return 223;
        [pop invoke:pop.rows.firstObject];
        if (!pop.commands.supermenu || !pop.rows.firstObject.back) return 224;
        [pop invoke:pop.rows.firstObject];
        if (pop.commands != pop.rootMenu) return 225;
      }
      auto outside = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:NSMakePoint(11, 11)
          modifierFlags:0 timestamp:0 windowNumber:desktop.windowNumber context:nil eventNumber:1
          clickCount:1 pressure:1];
      [pop mouseDown:outside];
      if (view.sent.count) return 227;
      if (view.commandPopup || ((ZPChromeButton *)b).menuOpen || desktop.firstResponder != view) return 226;
    }
    [view toggleTools:nil];
    captureChrome(@"bar-folded.png");
    if (!view.collapsed || !view.toolItems.hidden || view.foldButton.hidden || view.floating.hidden ||
        !NSEqualSizes(view.foldButton.frame.size, NSMakeSize(59, 24)))
      return 212;
    options[@"desktopStatus"] = @NO;
    options[@"toolbar"] = @NO;
    [view configure:[options copy]];
    if (!view.tools.hidden || !view.bannerStrip.hidden || view.floating.hidden || !view.collapsed ||
        [view canvasHeight] != NSHeight(view.bounds))
      return 213;
    view.floating = [[NSVisualEffectView alloc] initWithFrame:NSZeroRect];
    view.floating.hidden = YES;
    options[@"toolbar"] = @YES;
    [view configure:[options copy]];
    if (view.floating.hidden || !view.collapsed)
      return 214;
    [view toggleTools:nil];
    if (view.collapsed || view.toolItems.hidden)
      return 215;
  }
  [desktop close];
  const NSRect before = w.frame;
  auto event =
      ^NSEvent *(NSEventType type, int x, int y, NSEventModifierFlags flags) {
        return [NSEvent mouseEventWithType:type
                                  location:NSMakePoint(x, y)
                             modifierFlags:flags
                                 timestamp:1
                              windowNumber:w.windowNumber
                                   context:nil
                               eventNumber:1
                                clickCount:1
                                  pressure:1];
      };
  constexpr auto down = NSEventTypeLeftMouseDown,
                 drag = NSEventTypeLeftMouseDragged,
                 up = NSEventTypeLeftMouseUp;
  // Queue a complete gesture while the frame is still at its start.
  // The ending screen position stays fixed when the view moves underneath
  // it. No modifier or Windows button should be sent for a local resize.
  for (int inset : {1, 2, 3, 4}) {
    for (int edge : {1, 2, 4, 8, 5, 6, 9, 10}) {
      const int x = edge & 1 ? inset : edge & 2 ? 640 - inset : 140;
      const int y = edge & 4 ? inset : edge & 8 ? 400 - inset : 170;
      const int dx = edge & 1 ? 33 : edge & 2 ? -33 : 0;
      const int dy = edge & 4 ? 27 : edge & 8 ? -27 : 0;
      auto press = event(down, x, y, 0);
      auto motion = event(drag, x + dx, y + dy, 0);
      auto end = event(up, x + dx, y + dy, 0);
      const auto queued = eventPosition(end, w);
      [s mouseDown:press];
      if (s.edges != edge || s.pointerHeld)
        return 95;
      [s mouseDragged:motion];
      [s mouseUp:end];
      const NSRect expected =
          NSMakeRect(NSMinX(before) + MAX(0, dx), NSMinY(before) + MAX(0, dy),
                     NSWidth(before) - abs(dx), NSHeight(before) - abs(dy));
      if (s.edges || s.pointerHeld || !NSEqualRects(w.frame, expected) ||
          s.sent.count != 1 ||
          ![s.sent.firstObject[@"action"] isEqual:@"resize"] ||
          [s.sent.firstObject[@"args"][@"width"] intValue] !=
              NSWidth(expected) ||
          [s.sent.firstObject[@"args"][@"height"] intValue] !=
              NSHeight(expected)) {
        fprintf(stderr,
                "fixture edge=%d inset=%d got=%.1f,%.1f %.1fx%.1f "
                "wanted=%.1f,%.1f %.1fx%.1f queued=%.1f,%.1f "
                "used=%.1f,%.1f cg=%d requests=%lu\n",
                edge, inset, NSMinX(w.frame), NSMinY(w.frame), NSWidth(w.frame),
                NSHeight(w.frame), NSMinX(expected), NSMinY(expected),
                NSWidth(expected), NSHeight(expected), queued.x, queued.y,
                s.dragPoint.x, s.dragPoint.y, end.CGEvent != nullptr,
                (unsigned long)s.sent.count);
        return 96;
      }
      s.desired = s.issued = NSZeroSize;
      [s.sent removeAllObjects];
      [w setFrame:before display:NO];
    }
  }
  const NSEventModifierFlags flags[] = {0, NSEventModifierFlagControl,
                                        NSEventModifierFlagShift,
                                        NSEventModifierFlagCommand};
  for (auto flag : flags) {
    [s mouseDown:event(down, 320, 160, flag)];
    [s mouseUp:event(up, 320, 160, flag)];
    NSDictionary *args = s.sent.firstObject[@"args"];
    if (s.sent.count != 2 ||
        [args[@"shift"] boolValue] != (flag == NSEventModifierFlagShift) ||
        [args[@"ctrl"] boolValue] != (flag == NSEventModifierFlagControl ||
                                      flag == NSEventModifierFlagCommand))
      return 97;
    [s.sent removeAllObjects];
  }
  [s mouseDown:event(down, 638, 170, 0)];
  [s mouseDragged:event(drag, 662, 170, 0)];
  [s mouseDragged:event(drag, 574, 170, 0)];
  [s mouseUp:event(up, 510, 170, 0)];
  if (NSWidth(w.frame) != 512 || NSHeight(w.frame) != 400 ||
      ![s.sent.lastObject[@"action"] isEqual:@"resize"] || s.sent.count != 1 ||
      [s.sent.lastObject[@"args"][@"width"] intValue] != 512)
    return 12;
  const auto firstResize = s.resizeToken;
  if (!firstResize || [s.sent.lastObject[@"args"][@"resizeToken"]
                          unsignedIntegerValue] != firstResize)
    return 71;
  [s.sent removeAllObjects];
  s.desired = s.issued = NSZeroSize;
  [w setFrame:before display:NO];
  [s mouseDown:event(down, 638, 170, 0)];
  [s mouseUp:event(up, 678, 170, 0)];
  if (NSWidth(w.frame) != 680 || s.sent.count != 1 ||
      [s.sent.lastObject[@"args"][@"width"] intValue] != 680)
    return 13;
  const auto secondResize = s.resizeToken;
  [s receiveResize:@{@"ok" : @NO, @"resizeToken" : @(firstResize)}];
  [s receiveResize:@{@"ok" : @YES, @"resizeToken" : @(secondResize)}];
  if (secondResize == firstResize || s.issued.width != 680 ||
      NSWidth(w.frame) != 680 || s.sent.count != 1)
    return 72;
  [s mouseDown:event(down, 678, 170, 0)];
  [s mouseUp:event(up, 698, 170, 0)];
  if (s.desired.width != 700 || s.issued.width != 680 || s.sent.count != 1)
    return 73;
  [s endResize:secondResize];
  if (s.sent.count != 2 || s.issued.width != 700 || NSWidth(w.frame) != 700 ||
      [s.sent.lastObject[@"args"][@"width"] intValue] != 700)
    return 74;
  [s endResize:secondResize];
  if (s.sent.count != 2 || s.issued.width != 700)
    return 75;
  [s mouseDown:event(down, 698, 170, 0)];
  [s endResize:s.resizeToken];
  if (!s.edges || s.issued.width || s.desired.width || NSWidth(w.frame) != 700)
    return 76;
  [s mouseUp:event(up, 671, 170, 0)];
  if (s.sent.count != 3 || s.issued.width != 673 || s.edges)
    return 77;
  [s.sent removeAllObjects];
  s.desired = s.issued = NSZeroSize;
  [w setFrame:before display:NO];
  [s mouseDown:event(down, 60, 370, NSEventModifierFlagOption)];
  [s mouseUp:event(up, 93, 354, NSEventModifierFlagOption)];
  if (s.sent.count || s.pointerHeld ||
      !NSEqualRects(w.frame, NSOffsetRect(before, 33, -16)))
    return 14;
  [w setFrame:before display:NO];
  [s mouseDown:event(down, 60, 370, 0)];
  NSMutableDictionary *caption = [s.meta mutableCopy];
  caption[@"kind"] = @"move";
  caption[@"gesture"] = @(s.gesture);
  caption[@"inputVersion"] = @4;
  [s mouseUp:event(up, 60, 370, 0)];
  if (![s.sent.lastObject[@"args"][@"stationary"] boolValue])
    return 132;
  [s mouseDown:event(down, 60, 370, 0)];
  caption[@"gesture"] = @(s.gesture);
  [s receiveCaption:caption];
  [s mouseUp:event(up, 60, 370, 0)];
  if (![s.sent.lastObject[@"args"][@"stationary"] boolValue])
    return 133;
  [s mouseDown:event(down, 60, 370, 0)];
  [s mouseDragged:event(drag, 96, 370, 0)];
  [s mouseDragged:event(drag, 60, 370, 0)];
  [s mouseUp:event(up, 60, 370, 0)];
  if ([s.sent.lastObject[@"args"][@"stationary"] boolValue])
    return 134;
  [s mouseDown:event(down, 60, 370, 0)];
  [s receiveCaption:caption];
  if (s.localDrag || !s.pointerHeld)
    return 15;
  caption[@"gesture"] = @(s.gesture);
  caption[@"inputVersion"] = @3;
  [s receiveCaption:caption];
  if (s.localDrag)
    return 16;
  caption[@"inputVersion"] = @4;
  [s mouseDragged:event(drag, 104, 356, 0)];
  [s receiveCaption:caption];
  if (!s.localDrag || !NSEqualRects(w.frame, NSOffsetRect(before, 44, -14)))
    return 17;
  [s mouseUp:event(up, 64, 371, 0)];
  if (s.localDrag || s.pointerHeld ||
      ![s.sent.lastObject[@"action"] isEqual:@"up"] ||
      [s.sent.lastObject[@"args"][@"stationary"] boolValue] ||
      !NSEqualRects(w.frame, NSOffsetRect(before, 48, -13)))
    return 18;
  [s receiveCaption:caption];
  if (s.localDrag)
    return 19;
  [w setFrame:before display:NO];
  [s.sent removeAllObjects];
  [s mouseDown:event(down, 60, 370, 0)];
  caption[@"gesture"] = @(s.gesture);
  [s mouseUp:event(up, 91, 354, 0)];
  if (s.sent.count != 2 || s.pointerHeld ||
      [s.sent.lastObject[@"args"][@"stationary"] boolValue] ||
      ![s.sent[0][@"args"][@"gesture"] isEqual:s.sent[1][@"args"][@"gesture"]])
    return 27;
  [s receiveCaption:caption];
  if (s.localDrag || !NSEqualRects(w.frame, NSOffsetRect(before, 31, -16)))
    return 28;
  [w setFrame:before display:NO];
  [s receiveCaption:caption];
  if (s.localDrag || !NSEqualRects(w.frame, before))
    return 29;
  [s mouseDown:event(down, 60, 370, 0)];
  caption[@"gesture"] = @(s.gesture);
  [s mouseUp:event(up, 77, 347, 0)];
  [s clearInteraction];
  [s receiveCaption:caption];
  if (s.localDrag || !NSEqualRects(w.frame, before))
    return 30;
  // A caption button can respond on either side of mouseUp. Neither a
  // duplicate response nor a different action can consume the press twice.
  caption[@"kind"] = @"fit";
  [s mouseDown:event(down, 450, 375, 0)];
  caption[@"gesture"] = @(s.gesture);
  [s receiveCaption:caption];
  if (s.captionFits || !s.pointerHeld)
    return 56;
  [s mouseUp:event(up, 450, 375, 0)];
  [s receiveCaption:caption];
  if (s.captionFits != 1 || s.pointerHeld ||
      ![s.sent.lastObject[@"action"] isEqual:@"up"])
    return 57;
  [s mouseDown:event(down, 450, 375, 0)];
  [s mouseUp:event(up, 450, 375, 0)];
  [s receiveCaption:caption];
  caption[@"gesture"] = @(s.gesture);
  caption[@"id"] = @7;
  [s receiveCaption:caption];
  if (s.captionFits != 1)
    return 58;
  caption[@"id"] = s.meta[@"id"];
  [s receiveCaption:caption];
  if (s.captionFits != 2)
    return 59;
  [s mouseDown:event(down, 450, 375, 0)];
  caption[@"gesture"] = @(s.gesture);
  [s receiveCaption:caption];
  [s mouseUp:event(up, 390, 300, 0)];
  [s mouseDown:event(down, 450, 375, 0)];
  caption[@"gesture"] = @(s.gesture);
  [s mouseUp:event(up, 450, 375, 0)];
  [w setFrameOrigin:NSMakePoint(before.origin.x + 6, before.origin.y)];
  [s receiveCaption:caption];
  [w setFrame:before display:NO];
  [s receiveCaption:caption];
  if (s.captionFits != 2)
    return 60;
  [s.sent removeAllObjects];
  [s mouseDown:event(down, 44, 100, 0)];
  [s rightMouseDown:event(NSEventTypeRightMouseDown, 44, 100, 0)];
  [s rightMouseDragged:event(NSEventTypeRightMouseDragged, 66, 88, 0)];
  [s rightMouseUp:event(NSEventTypeRightMouseUp, 66, 88, 0)];
  if (!s.pointerHeld || s.pressedButtons != 1 || s.sent.count != 4)
    return 20;
  [s clearInteraction];
  [s mouseUp:event(up, 60, 105, 0)];
  if (s.pointerHeld || s.sent.count != 4)
    return 21;
  [s.sent removeAllObjects];
  for (int i = 0; i < 20; ++i) {
    [s mouseDown:event(down, 80, i % 2 ? 375 : 105, 0)];
    [s mouseUp:event(up, 80, i % 2 ? 375 : 105, 0)];
    if (s.pointerHeld || s.sent.count != 2 ||
        ![s.sent[0][@"action"] isEqual:@"down"] ||
        ![s.sent[1][@"action"] isEqual:@"up"] ||
        ![s.sent[0][@"args"][@"gesture"]
            isEqual:s.sent[1][@"args"][@"gesture"]])
      return 31;
    [s.sent removeAllObjects];
  }
  [s mouseDown:event(down, 80, 120, 0)];
  s.desired = NSMakeSize(820, 400);
  [s mouseUp:event(up, 80, 120, 0)];
  if (s.pointerHeld || ![s.sent.lastObject[@"action"] isEqual:@"blur"])
    return 32;
  s.desired = NSZeroSize;
  NSMutableDictionary *restricted = [s.meta mutableCopy];
  restricted[@"restricted"] = @YES;
  NSDictionary *prior = s.meta;
  [s update:restricted];
  [s.sent removeAllObjects];
  [s mouseDown:event(down, 130, 340, 0)];
  [s mouseUp:event(up, 135, 339, 0)];
  if (s.sent.count || s.pointerHeld ||
      !NSEqualRects(w.frame, NSOffsetRect(before, 5, -1)) || s.waiting.hidden)
    return 33;
  [w setFrame:before display:NO];
  [s update:prior];
  if (!s.waiting.hidden)
    return 61;
  NSDictionary *regular = s.config;
  // A local hold is visible only on the active fusion surface. It must
  // distinguish manual pause, remain click-through and disappear on resume.
  for (NSString *language in @[ @"zh-Hans", @"zh-Hant", @"en" ]) {
    for (NSNumber *manual in @[ @NO, @YES ]) {
      s.config = @{@"canControl" : @YES, @"paused" : @YES,
                   @"manual" : manual, @"language" : language};
      [s refreshNoticeForKey:NO];
      if (!s.waiting.hidden)
        return 171;
      [s refreshNoticeForKey:YES];
      [s layoutSubtreeIfNeeded];
      NSString *expected = manual.boolValue
          ? word(s.config, @"手动", @"手動", @"Control paused")
          : word(s.config, @"本机优先", @"本機優先", @"Local control");
      auto center = NSMakePoint(NSMidX(s.waiting.frame), NSMidY(s.waiting.frame));
      if (s.waiting.hidden || ![s.waiting.stringValue containsString:expected] ||
          [s hitTest:[s convertPoint:center toView:s.superview]] != s)
        return 172;
      s.config = @{@"canControl" : @YES, @"paused" : @NO,
                   @"clickToResume" : @YES, @"localHandoff" : @YES,
                   @"language" : language};
      [s refreshNoticeForKey:NO];
      if (!s.waiting.hidden)
        return 174;
      [s refreshNoticeForKey:YES];
      [s layoutSubtreeIfNeeded];
      NSString *returned = word(s.config, @"已交还控制", @"已交還控制",
                                @"Control returned");
      center = NSMakePoint(NSMidX(s.waiting.frame), NSMidY(s.waiting.frame));
      if (s.waiting.hidden || ![s.waiting.stringValue containsString:returned] ||
          [s hitTest:[s convertPoint:center toView:s.superview]] != s)
        return 175;
      for (NSString *cause in @[@"restricted", @"return-target"]) {
        s.config = @{@"canControl" : @YES, @"clickToResume" : @YES,
                     @"desktopRefusal" : cause, @"language" : language};
        [s refreshNoticeForKey:YES];
        auto expected = [cause isEqual:@"restricted"]
            ? word(s.config, @"管理员窗口", @"系統管理員視窗", @"Admin window")
            : word(s.config, @"无法确认", @"無法確認", @"permissions unknown");
        if (s.waiting.hidden || ![s.waiting.stringValue containsString:expected] ||
            [s canType])
          return 209;
      }
      [s.sent removeAllObjects];
      [s mouseDown:event(down, 120, 190, 0)];
      [s mouseUp:event(up, 120, 190, 0)];
      if (s.sent.count != 2 || ![s.sent[0][@"action"] isEqual:@"down"] ||
          ![s.sent[1][@"action"] isEqual:@"up"] || s.pointerHeld)
        return 176;
      [s.sent removeAllObjects];
      s.config = @{@"canControl" : @YES, @"paused" : @NO};
      [s refreshNoticeForKey:YES];
      if (!s.waiting.hidden)
        return 173;
    }
  }
  s.config = @{
    @"inputVersion" : @4,
    @"paused" : @YES,
    @"linkPaused" : @YES,
    @"language" : @"en"
  };
  [s refreshNotice];
  [s layoutSubtreeIfNeeded];
  NSPoint notice =
      NSMakePoint(NSMidX(s.waiting.frame), NSMidY(s.waiting.frame));
  if (s.waiting.hidden ||
      ![s.waiting.stringValue containsString:@"Input paused"] ||
      [s hitTest:[s convertPoint:notice toView:s.superview]] != s)
    return 62;
  [s update:restricted];
  if (s.waiting.hidden || ![s.waiting.stringValue containsString:@"View only"])
    return 63;
  s.config = regular;
  [s update:prior];
  if (!s.waiting.hidden)
    return 64;
  s.config = @{@"inputVersion" : @4, @"canControl" : @YES,
               @"clickToResume" : @YES, @"language" : @"en"};
  [s refreshNoticeForKey:NO];
  if (!s.waiting.hidden)
    return 121;
  [s refreshNoticeForKey:YES];
  [s layoutSubtreeIfNeeded];
  notice = NSMakePoint(NSMidX(s.waiting.frame), NSMidY(s.waiting.frame));
  if (s.waiting.hidden || ![s.waiting.stringValue containsString:@"resume typing"] ||
      [s hitTest:[s convertPoint:notice toView:s.superview]] != s)
    return 122;
  [s update:restricted];
  [s refreshNoticeForKey:YES];
  if (s.waiting.hidden || ![s.waiting.stringValue containsString:@"View only"])
    return 123;
  [s update:prior];
  s.config = @{@"inputVersion" : @4, @"canControl" : @NO, @"language" : @"en"};
  [s refreshNotice];
  if (s.waiting.hidden ||
      ![s.waiting.stringValue containsString:@"Remote input disabled"])
    return 85;
  // A session without input is movable even from a resize edge. It
  // must not change its actual size or request any operation on Windows.
  for (int x : {2, 140}) {
    [s.sent removeAllObjects];
    [s mouseDown:event(down, x, 132, 0)];
    [s mouseDragged:event(drag, x + 27, 145, 0)];
    // The mouse is stationary in screen coordinates after the window moves.
    [s mouseUp:event(up, x, 132, 0)];
    if (s.sent.count || s.pointerHeld || s.localDrag || s.edges ||
        !NSEqualRects(w.frame, NSOffsetRect(before, 27, 13)))
      return 98;
    [w setFrame:before display:NO];
  }
  s.config = regular;
  [s refreshNotice];
  if (!s.waiting.hidden)
    return 86;
  NSMutableDictionary *pointer = [s.meta mutableCopy];
  pointer[@"inputVersion"] = @4;
  pointer[@"shape"] = @(int(zeph::PointerShape::Text));
  pointer[@"observing"] = @NO;
  [s receivePointer:pointer];
  if (s.pointerShape != zeph::PointerShape::Text || s.remoteMarker)
    return 34;
  pointer[@"track"] = @1;
  pointer[@"shape"] = @(int(zeph::PointerShape::Link));
  [s receivePointer:pointer];
  if (s.pointerShape != zeph::PointerShape::Text)
    return 35;
  [s clearPointer];
  s.config = @{@"inputVersion" : @5, @"canControl" : @YES, @"paused" : @YES};
  pointer[@"track"] = s.meta[@"track"];
  pointer[@"inputVersion"] = @5;
  pointer[@"observing"] = @YES;
  pointer[@"x"] = @0.5;
  pointer[@"y"] = @0.1;
  [s receivePointer:pointer];
  if (!s.remoteMarker || s.remoteMarker.hidden ||
      fabs(s.remoteMarker.position.x - 320) > .01 ||
      fabs(s.remoteMarker.position.y - 360) > .01)
    return 36;
  [s clearPointer];
  if (!s.remoteMarker.hidden || s.pointerShape != zeph::PointerShape::Arrow)
    return 37;
  s.config = @{@"inputVersion" : @6, @"canControl" : @YES};
  [s.sent removeAllObjects];
  [s mouseDown:event(down, 90, 85, 0)];
  if (!s.pointerHeld || s.sent.count != 1)
    return 81;
  [s update:restricted];
  [s mouseUp:event(up, 90, 85, 0)];
  if (s.pointerHeld || s.sent.count != 2 ||
      ![s.sent.lastObject[@"action"] isEqual:@"blur"] || !s.ready)
    return 82;
  pointer[@"inputVersion"] = @6;
  [s receivePointer:pointer];
  if (s.remoteMarker.hidden)
    return 83;
  [s update:prior];
  if (!s.remoteMarker.hidden || !s.ready)
    return 84;
  [s.sent removeAllObjects];
  NSMutableData *frame = [NSMutableData dataWithLength:640 * 400 * 4];
  if (![s frameData:frame width:640 height:400])
    return 87;
  id previous = s.pixels.contents;
  // The previous layer remains ready, but an invalid new frame is not a
  // successful presentation and must not acknowledge a waiting activation.
  if ([s frameData:frame width:400 height:640] ||
      [s frameData:[NSData data] width:640 height:400] ||
      s.pixels.contents != previous || !s.ready)
    return 88;
  NSMutableDictionary *moved = [s.meta mutableCopy];
  moved[@"geometry"] = @3;
  moved[@"x"] = @(-481);
  [s update:[moved copy]];
  if (!previous || s.pixels.contents != previous || !s.ready ||
      !s.waiting.hidden || s.controls)
    return 22;
  s.issued = s.desired = NSMakeSize(520, 400);
  moved[@"geometry"] = @4;
  moved[@"width"] = @520;
  moved[@"track"] = @30;
  moved[@"avc"] = @YES;
  [s update:[moved copy]];
  [s mouseDown:event(down, 40, 40, 0)];
  [s mouseUp:event(up, 40, 40, 0)];
  [s layout];
  if (s.ready || s.pixels.contents != previous || s.sent.count ||
      !s.resizeCover.contents)
    return 23;
  const auto deadline = s.holdToken;
  for (int i = 1; i <= 3; ++i) {
    moved[@"geometry"] = @(4 + i);
    // A second size, a pure move, then the final size.
    moved[@"width"] = i < 3 ? @510 : @520;
    moved[@"track"] = i < 3 ? @31 : @32;
    moved[@"avc"] = @(i == 3);
    [s update:[moved copy]];
    [s mouseDown:event(down, 40, 40, 0)];
    [s mouseUp:event(up, 40, 40, 0)];
    if (s.ready || s.pixels.contents != previous || s.sent.count ||
        !s.waiting.hidden || s.holdToken != deadline)
      return 89;
  }
  [s expireResizeHold];
  if (s.pixels.contents || s.waiting.hidden || s.ready || s.resizeCover)
    return 24;
  [s frameData:[NSMutableData dataWithLength:520 * 400 * 4]
         width:520
        height:400];
  if (!s.ready || !s.pixels.contents || !s.waiting.hidden)
    return 25;
  s.issued = NSMakeSize(530, 400);
  s.desired = NSMakeSize(540, 400);
  s.edges = 2;
  moved[@"geometry"] = @8;
  moved[@"avc"] = @NO;
  moved[@"width"] = @530;
  moved[@"track"] = @33;
  [s update:[moved copy]];
  if (s.ready || !s.pixels.contents || s.edges != 2 || s.desired.width != 540)
    return 90;
  [s layout];
  if (!s.resizeCover)
    return 153;
  moved[@"restricted"] = @YES;
  [s update:[moved copy]];
  if (s.resizeCover)
    return 154;
  if (s.ready || s.pixels.contents || s.edges || s.desired.width ||
      s.issued.width || s.waiting.hidden)
    return 91;
  [moved removeObjectForKey:@"restricted"];
  [s update:[moved copy]];
  if (![s frameData:[NSMutableData dataWithLength:530 * 400 * 4]
              width:530
             height:400])
    return 92;
  s.issued = s.desired = NSMakeSize(540, 400);
  s.edges = 2;
  moved[@"restricted"] = @YES;
  moved[@"width"] = @540;
  moved[@"geometry"] = @9;
  moved[@"track"] = @34;
  [s update:[moved copy]];
  if (s.ready || s.pixels.contents || s.edges || s.desired.width ||
      s.issued.width || s.waiting.hidden)
    return 93;
  if (![s frameData:[NSMutableData dataWithLength:540 * 400 * 4]
              width:540
             height:400])
    return 94;
  // Moving an unchanged window between encoders must never install the
  // resize blur or momentarily hide either its sharp content or mask.
  moved[@"track"] = @35;
  moved[@"restricted"] = @NO;
  [s update:[moved copy]];
  auto still = [NSMutableData dataWithLength:540 * 400 * 4];
  if (![s frameData:still width:540 height:400])
    return 246;
  id sharp = s.pixels.contents;
  moved[@"track"] = @36;
  [s update:[moved copy]];
  [s layout];
  if (!sharp || s.pixels.contents != sharp || s.pixels.hidden || s.ready ||
      s.resizeCover || !s.waiting.hidden)
    return 247;
  auto limit = s.holdToken;
  moved[@"geometry"] = @([moved[@"geometry"] longLongValue] + 1);
  moved[@"track"] = @37;
  [s update:[moved copy]];
  [s layout];
  if (s.holdToken != limit || s.pixels.hidden || s.resizeCover || !s.waiting.hidden)
    return 248;
  if (metalDevice() && !getenv("ZP_TEST_BITMAP_FALLBACK")) {
    auto data = static_cast<const uint8_t *>(still.bytes);
    auto video = [ZPVideoPlanes copyFrom:data length:540 * 400 * 3 / 2
                                     width:540 height:400 pq:NO bgra:NO];
    auto detail = [ZPVideoPlanes copyFrom:data length:still.length
                                      width:540 height:400 pq:NO bgra:YES];
    if (![s installFrame:video width:540 height:400] || !s.videoLayer || !s.ready ||
        !s.videoLayer.presentsWithTransaction || s.resizeCover || s.pixels.hidden)
      return 249;
    auto chain = s.videoLayer;
    if (![s installFrame:detail width:540 height:400] || chain != s.videoLayer ||
        chain.presentsWithTransaction || s.pixels.contents ||
        ![s installFrame:video width:540 height:400] || s.videoLayer != chain)
      return 250;
  }
  // Outward drag from a Fusion Explorer window with problem == "selection"
  // must never leak ordinary remote move/up events onto background Windows apps.
  {
    NSMutableDictionary *explorerMeta = [s.meta mutableCopy];
    explorerMeta[@"finderDrag"] = @YES;
    [s update:explorerMeta];
    [s frameData:[NSMutableData dataWithLength:540 * 400 * 4] width:540 height:400];
    s.config = @{@"canControl": @YES, @"paused": @NO, @"inputVersion": @4,
                 @"viewerGeneration": @1};
    [s.sent removeAllObjects];
    [s mouseDown:event(down, 120, 200, 0)];
    [s offerFinderFiles:@{@"id": explorerMeta[@"id"], @"gesture": @(s.gesture),
                          @"problem": @"selection", @"epoch": explorerMeta[@"epoch"],
                          @"track": explorerMeta[@"track"], @"geometry": explorerMeta[@"geometry"],
                          @"inputVersion": @4, @"viewerGeneration": @1}];
    [s.sent removeAllObjects];
    [s mouseDragged:event(drag, -40, 200, 0)];
    [s mouseDragged:event(drag, -80, 200, 0)];
    // Only the single clamped finderOutside notice may be sent, never a plain outside move.
    for (NSDictionary *pkt in s.sent) {
      if ([pkt[@"action"] isEqual:@"move"] && ![pkt[@"args"][@"finderOutside"] boolValue])
        return 255;
    }
    [s.sent removeAllObjects];
    [s mouseUp:event(up, -80, 200, 0)];
    BOOL sawBlur = NO, sawUp = NO;
    for (NSDictionary *pkt in s.sent) {
      if ([pkt[@"action"] isEqual:@"blur"] && [pkt[@"args"][@"finderDrag"] boolValue])
        sawBlur = YES;
      if ([pkt[@"action"] isEqual:@"up"])
        sawUp = YES;
    }
    if (!sawBlur || sawUp || s.pointerHeld)
      return 256;
  }
  moved[@"track"] = @0;
  [s update:[moved copy]];
  if (s.pixels.contents || s.ready || s.waiting.hidden)
    return 26;
  [w close];
  return 0;
}
