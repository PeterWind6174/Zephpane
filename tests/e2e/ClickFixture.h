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
