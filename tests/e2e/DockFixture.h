#pragma once
// Built into ZephpaneFixtureAgent only. Exercises the actual AppKit menu
// and sender objects without sending any input to another application.
static int dockProbe() {
  [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
  [NSApp finishLaunching];
  auto agent = [Agent new];
  agent.windows = [NSMutableDictionary dictionary];
  agent.options = @{@"canControl" : @YES, @"label" : @"Zephpane QA"};
  auto make = ^RemoteWindow *(int key, int owner, NSString *title) {
    RemoteWindow *w =
        makeRemoteWindow(NO, NSMakeRect(125 + key * 15, 145, 420, 260));
    auto s = [[SurfaceProbe alloc] initWithFrame:w.contentView.bounds];
    s.meta = @{@"id" : @(key), @"title" : title, @"owner" : @(owner),
               @"track" : @(key), @"epoch" : @4, @"geometry" : @1,
               @"width" : @420, @"height" : @260, @"app" : @"probe"};
    s.ready = YES;
    s.sent = [NSMutableArray array];
    s.config = agent.options;
    w.contentView = s;
    w.delegate = s;
    w.title = title;
    agent.windows[@(key)] = w;
    return w;
  };
  auto first = make(1, 0, @"Untitled");
  auto second = make(2, 0, @"Untitled");
  auto other = make(3, 0, @"独立文档");
  [NSApp activate];
  [first makeKeyAndOrderFront:nil];
  const auto deadline = CACurrentMediaTime() + 3;
  while ((!NSApp.active || !first.keyWindow) && CACurrentMediaTime() < deadline) {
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
  auto menu = [agent applicationDockMenu:NSApp];
  if (menu.numberOfItems != 7 ||
      ![[menu itemAtIndex:0].title isEqual:@"Zephpane QA"] ||
      ![[menu itemAtIndex:2].title isEqual:@"1/2 · Untitled"] ||
      ![[menu itemAtIndex:3].title isEqual:@"2/2 · Untitled"] ||
      ![[menu itemAtIndex:4].title isEqual:@"独立文档"] ||
      [menu itemAtIndex:2].state != NSControlStateValueOn ||
      [menu itemAtIndex:3].state != NSControlStateValueOff)
    return 141;
  auto chosen = [menu itemAtIndex:3];
  [menu performActionForItemAtIndex:3];
  if (!second.keyWindow || agent.recent != second)
    return 142;
  [agent cycle:nil];
  if (!other.keyWindow || agent.recent != other)
    return 143;
  [agent cycle:nil];
  if (!first.keyWindow || agent.recent != first)
    return 144;

  // An open menu cannot refer to a replacement or to a different session.
  auto replacement = make(2, 0, @"Replaced");
  [agent pickWindow:chosen];
  if (agent.recent != first || replacement.keyWindow ||
      [agent registeredWindow:second])
    return 145;
  auto current = (Surface *)replacement.contentView;
  auto updated = [agent applicationDockMenu:NSApp];
  NSMutableDictionary *meta = [current.meta mutableCopy];
  meta[@"epoch"] = @5;
  current.meta = meta;
  [agent pickWindow:[updated itemAtIndex:3]];
  if (agent.recent != first || replacement.keyWindow)
    return 146;
  auto panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(20, 20, 90, 90)
                                         styleMask:NSWindowStyleMaskTitled
                                           backing:NSBackingStoreBuffered
                                             defer:YES];
  if ([agent registeredWindow:panel])
    return 147;

  auto child = make(4, 1, @"保存");
  [first addChildWindow:child ordered:NSWindowAbove];
  [agent pickWindow:[menu itemAtIndex:2]];
  if (!child.keyWindow || agent.recent != child)
    return 148;
  agent.options = @{@"canControl" : @NO};
  auto watch = [agent applicationDockMenu:NSApp];
  if (watch.numberOfItems != 6 ||
      [watch indexOfItemWithTarget:agent andAction:@selector(quitWindows:)] >= 0)
    return 149;
  [first removeChildWindow:child];
  for (RemoteWindow *w in @[first, second, replacement, other, child]) {
    w.delegate = nil;
    [w close];
  }
  fprintf(stderr, "dock duplicate=2 selected=1 cycle=2 stale=2 local=1 modal=1 watch=1\n");
  return 0;
}
