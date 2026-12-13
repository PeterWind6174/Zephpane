// Compiled only into ZephpaneFixtureAgent. Pass synthetic local events to
// the test surface, not to the system. Targets are fixed and opt-in.
static void exerciseClickFixture(RemoteWindow *window, NSDictionary *command) {
  const auto env = NSProcessInfo.processInfo.environment;
  NSString *token = env[@"ZP_TEST_TOKEN"];
  if (![env[@"ZP_TEST_CASE"] isEqual:@"clicks"] ||
      ![env[@"ZP_AX_TEST"] isEqual:@"1"] || token.length < 6 ||
      token.length > 24 ||
      [token rangeOfCharacterFromSet:
                 [NSCharacterSet
                     characterSetWithCharactersInString:@"0123456789abcdef"]
                     .invertedSet]
              .location != NSNotFound ||
      !window.visible || window.miniaturized)
    return;
  auto *s = (Surface *)window.contentView;
  if (![s isKindOfClass:Surface.class] || !s.ready || s.pointerHeld ||
      ![s.config[@"canControl"] boolValue] || [s.config[@"paused"] boolValue] ||
      ![[s.meta[@"app"] lowercaseString] hasSuffix:@"\\click_probe.exe"] ||
      ![command[@"inputVersion"] isEqual:s.config[@"inputVersion"]])
    return;
  for (NSString *key in @[ @"id", @"track", @"geometry", @"epoch", @"title" ])
    if (![command[key] isEqual:s.meta[key]])
      return;
  NSString *base = [@"Zephpane QA " stringByAppendingString:token];
  NSString *name = command[@"target"];
  const bool drag = [name isEqual:@"caption"];
  CGFloat x = 0, y = 0;
  if (drag || [name isEqual:@"tab"]) {
    if (![window.title isEqual:[base stringByAppendingString:@" typed"]] &&
        ![window.title isEqual:[base stringByAppendingString:@" click 1"]] &&
        ![window.title isEqual:[base stringByAppendingString:@" click 2"]])
      return;
    x = drag ? .68 : .25;
    y = .35;
  } else if ([window.title isEqual:[base stringByAppendingString:@" prompt"]]) {
    if ([name isEqual:@"cancel"])
      x = .2;
    else if ([name isEqual:@"save"])
      x = .5;
    else if ([name isEqual:@"discard"])
      x = .8;
    else
      return;
    y = .65;
  } else
    return;
  const auto viewport = [s viewport];
  if (viewport.width < 180 || viewport.height < 96)
    return;
  NSPoint point =
      [s convertPoint:NSMakePoint(viewport.x + viewport.width * x,
                                  viewport.y + viewport.height * (1. - y))
               toView:nil];
  const auto event = ^NSEvent *(NSEventType type, NSPoint where) {
    return [NSEvent mouseEventWithType:type
                              location:where
                         modifierFlags:0
                             timestamp:NSProcessInfo.processInfo.systemUptime
                          windowNumber:window.windowNumber
                               context:nil
                           eventNumber:1
                            clickCount:1
                              pressure:1];
  };
  [s mouseDown:event(NSEventTypeLeftMouseDown, point)];
  if (drag) {
    point.x += 24;
    point.y -= 12;
    [s mouseDragged:event(NSEventTypeLeftMouseDragged, point)];
  }
  [s mouseUp:event(NSEventTypeLeftMouseUp, point)];
}

// The test client reads the old AX object immediately after input and the
// first nonempty tree afterwards. Never wait for a particular value: that
// would let an incorrect initial snapshot pass as soon as it was replaced.
static RemoteElement *syntheticCheck(Surface *s) {
  for (RemoteElement *e in s.controls.allValues)
    if ([e.accessibilityLabel isEqual:@"Synthetic Check"] &&
        [e.accessibilityRole isEqual:NSAccessibilityCheckBoxRole])
      return e;
  return nil;
}
// Inspect the published object only. Calling accessibilityChildren here
// would itself initiate a passive read and hide a missing timer.
static void observePressReturn(Surface *s, NSMutableDictionary *first,
                               CFTimeInterval start) {
  const auto elapsed = CACurrentMediaTime() - start;
  auto box = syntheticCheck(s);
  if (![box isAccessibilitySelectorAllowed:@selector(
                                               accessibilityPerformPress)] &&
      elapsed < 6. && s.window.visible) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 40 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                     observePressReturn(s, first, start);
                   });
    return;
  }
  first[@"availableMs"] = @(elapsed * 1000.);
  first[@"after"] = box.accessibilityValue ?: @(-1);
  emitJSON(first);
}
static void readBackCheck(Surface *s, NSDictionary *command,
                          CFTimeInterval start, BOOL retired) {
  const auto elapsed = CACurrentMediaTime() - start;
  auto children = [s accessibilityChildren];
  if (!children.count && elapsed < 4 && s.window.visible) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                     readBackCheck(s, command, start, retired);
                   });
    return;
  }
  auto box = syntheticCheck(s);
  auto record = @{
    @"type" : @"fixtureCheckReadback",
    @"viewerGeneration" : command[@"viewerGeneration"],
    @"turn" : command[@"checkTurn"],
    @"retired" : @(retired),
    @"value" : box.accessibilityValue ?: @(-1),
    @"pressable" : @([box
        isAccessibilitySelectorAllowed:@selector(accessibilityPerformPress)]),
    @"ms" : @(elapsed * 1000.)
  };
  if ([command[@"checkResume"] boolValue])
    observePressReturn(s, record.mutableCopy, start);
  else
    emitJSON(record);
}
static void exerciseCheckFixture(RemoteWindow *window, NSDictionary *command) {
  auto env = NSProcessInfo.processInfo.environment;
  Surface *s = (Surface *)window.contentView;
  if (![env[@"ZP_TEST_CASE"] isEqual:@"agent"] ||
      ![env[@"ZP_AX_TEST"] isEqual:@"1"] || !window.visible ||
      window.miniaturized || ![s isKindOfClass:Surface.class] || !s.ready ||
      s.pointerHeld || ![s.config[@"canControl"] boolValue] ||
      ![[s.meta[@"app"] lowercaseString] hasSuffix:@"\\uia_test.exe"] ||
      ![command[@"viewerGeneration"] isEqual:s.config[@"viewerGeneration"]] ||
      ![command[@"inputVersion"] isEqual:s.config[@"inputVersion"]])
    return;
  for (NSString *key in @[ @"id", @"track", @"geometry", @"epoch" ])
    if (![command[key] isEqual:s.meta[key]])
      return;
  auto reject = ^(NSString *reason) {
    emitJSON(@{
      @"type" : @"fixtureCheckReadback",
      @"viewerGeneration" : command[@"viewerGeneration"],
      @"turn" : command[@"checkTurn"],
      @"error" : reason,
      @"pending" : @(s.axPending)
    });
  };
  RemoteElement *box = syntheticCheck(s);
  if (!box)
    return reject(@"check-not-published");
  if (![s allowsNode:box.node])
    return reject(@"not-actionable");
  if (![box.accessibilityValue isEqual:command[@"before"]])
    return reject(@"wrong-before");
  const auto start = CACurrentMediaTime();
  if ([command[@"press"] boolValue]) {
    if (![box accessibilityPerformPress])
      return reject(@"press-failed");
  } else {
    NSRect area = [window convertRectFromScreen:box.accessibilityFrame];
    if (NSWidth(area) < 40 || NSHeight(area) < 8)
      return reject(@"unusable-frame");
    auto point = NSMakePoint(NSMinX(area) + NSWidth(area) * .03, NSMidY(area));
    const auto event = ^NSEvent *(NSEventType type) {
      return [NSEvent mouseEventWithType:type
                                location:point
                           modifierFlags:0
                               timestamp:NSProcessInfo.processInfo.systemUptime
                            windowNumber:window.windowNumber
                                 context:nil
                             eventNumber:1
                              clickCount:1
                                pressure:1];
    };
    [s mouseDown:event(NSEventTypeLeftMouseDown)];
    [s mouseUp:event(NSEventTypeLeftMouseUp)];
  }
  const BOOL retired = !box.node && !box.accessibilityValue &&
                       !box.accessibilityLabel && !s.controlRoots;
  readBackCheck(s, command, start, retired);
}
