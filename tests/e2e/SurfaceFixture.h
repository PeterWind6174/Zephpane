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
- (BOOL)offersAX {
  return self.inScope;
}
- (void)action:(NSString *)name extras:(NSDictionary *)extras {
  [self.sent addObject:@{@"action" : name, @"args" : extras}];
}
@end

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
  if (![agent followDialog] || !child.keyWindow || child.dialogOwner != owner ||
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
  resized[@"track"] = @7;
  resized[@"epoch"] = @3;
  resized[@"geometry"] = @9;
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
  [s update:original];
  [s layoutSubtreeIfNeeded];
  if (s.pixels.mask || !s.ready)
    return 43;
  if (int error = handoffGestureProbe(s))
    return error;
  auto desktop = makeRemoteWindow(YES, NSMakeRect(20, 50, 630, 450));
  if (!(desktop.styleMask & NSWindowStyleMaskTitled) ||
      !(desktop.styleMask & NSWindowStyleMaskResizable) ||
      !(desktop.styleMask & NSWindowStyleMaskClosable))
    return 44;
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
  moved[@"track"] = @0;
  [s update:[moved copy]];
  if (s.pixels.contents || s.ready || s.waiting.hidden)
    return 26;
  [w close];
  return 0;
}
