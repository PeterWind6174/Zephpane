// Included only in ZephpaneFixtureAgent. No OS injection, session or real
// keyboard.
@interface KeyWindow : NSWindow
@property(nonatomic) BOOL front;
@end
@implementation KeyWindow
- (BOOL)isKeyWindow {
  return self.front;
}
@end
@interface KeyProbe : Surface
@property(nonatomic, strong) NSMutableArray<NSNumber *> *events;
@end
@implementation KeyProbe
- (void)action:(NSString *)name extras:(NSDictionary *)extras {
  if ([name isEqual:@"blur"]) {
    [self.events addObject:@0];
    return;
  }
  if (![name isEqual:@"key"]) {
    [self.events addObject:@9999];
    return;
  }
  int vk = [extras[@"vk"] intValue];
  [self.events addObject:@([extras[@"down"] boolValue] ? vk : -vk)];
}
@end
static int keyProbe() {
  KeyProbe *surface =
      [[KeyProbe alloc] initWithFrame:NSMakeRect(0, 0, 600, 400)];
  surface.events = [NSMutableArray array];
  surface.ready = YES;
  surface.meta = @{@"app" : @"synthetic"};
  auto config = [&](NSString *preset, NSDictionary *rules, BOOL pause = NO) {
    [surface configure:@{
      @"keyProfile" : preset,
      @"keyBindings" : rules,
      @"desktopIme" : @"windows",
      @"inputVersion" : @2,
      @"rawKeys" : @NO,
      @"canControl" : @YES,
      @"paused" : @(pause),
      @"scaleMode" : @"auto",
      @"zoom" : @1
    }];
    [surface.events removeAllObjects];
  };
  auto event = [](unsigned short code, NSEventModifierFlags flags,
                  NSEventType type = NSEventTypeKeyDown) {
    return [NSEvent keyEventWithType:type
                            location:NSZeroPoint
                       modifierFlags:flags
                           timestamp:1
                        windowNumber:0
                             context:nil
                          characters:@"x"
         charactersIgnoringModifiers:@"x"
                           isARepeat:NO
                             keyCode:code];
  };
  auto expect = [&](NSArray *events) {
    bool match = [events isEqual:surface.events] && !surface.held.count;
    [surface.events removeAllObjects];
    return match;
  };
  auto cmd = NSEventModifierFlagCommand, ctrl = NSEventModifierFlagControl;
  auto opt = NSEventModifierFlagOption, shift = NSEventModifierFlagShift;
  config(@"office", @{});
  if (![surface performKeyEquivalent:event(8, cmd)] ||
      !expect(@[ @17, @67, @-67, @-17 ]))
    return 10;
  for (int key : {12, 13, 46, 4, 40, 48, 49, 50}) { // Q W M H K Tab Space grave
    [surface keyDown:event(key, cmd)];
    if (!expect(@[]))
      return 11;
  }
  for (int key : {20, 21, 23, 22}) {
    [surface keyDown:event(key, cmd | shift)];
    if (!expect(@[]))
      return 12;
  }
  [surface keyDown:event(3, cmd | ctrl)];
  if (!expect(@[]))
    return 13;
  config(@"terminal", @{});
  [surface keyDown:event(8, cmd)];
  if (!expect(@[ @16, @17, @67, @-67, @-16, @-17 ]))
    return 14;
  [surface keyDown:event(9, cmd)];
  if (!expect(@[ @16, @17, @86, @-86, @-16, @-17 ]))
    return 15;
  [surface keyDown:event(8, ctrl)];
  [surface keyUp:event(8, ctrl, NSEventTypeKeyUp)];
  [surface flagsChanged:event(59, 0, NSEventTypeFlagsChanged)];
  if (!expect(@[ @17, @67, @-67, @-17 ]))
    return 16;
  config(@"developer", @{});
  [surface keyDown:event(5, cmd | shift)];
  if (!expect(@[ @16, @114, @-114, @-16 ]))
    return 17;
  [surface keyDown:event(124, cmd | opt)];
  if (!expect(@[ @17, @34, @-34, @-17 ]))
    return 18;
  config(@"terminal", @{@"CMD+C" : @"ALT+F3"});
  [surface keyDown:event(8, cmd)];
  [surface keyUp:event(8, cmd, NSEventTypeKeyUp)];
  if (!expect(@[ @18, @114, @-114, @-18 ]))
    return 19;
  config(@"office", @{}, YES);
  [surface keyDown:event(8, cmd)];
  if (!expect(@[]))
    return 20;
  config(@"office", @{});
  [surface keyDown:event(48, opt)];
  if (!surface.held.count)
    return 21;
  NSMutableDictionary *changed = [surface.config mutableCopy];
  changed[@"keyProfile"] = @"developer";
  [surface configure:changed];
  if (!expect(@[ @18, @9, @0 ]))
    return 22;
  surface.ready = NO;
  [surface keyDown:event(8, cmd)];
  if (!expect(@[]))
    return 23;
  zk::KeyMap rules;
  for (auto key : {"X", "CMD+Q", "CMD+SPACE", "CMD+CMD+A", "CMD+F0", "CMD+F13",
                   "CMD+TAB", "CMD+SHIFT+4", "CMD+ALT+A", "CMD+CTRL+X"})
    if (rules.bind(key, "F3"))
      return 24;
  for (auto key :
       {"", "CMD+X", "CTRL+CTRL+S", "CTRL+ALT+DELETE", "ALT+F4+S", "CTRL+F13"})
    if (rules.bind("CMD+S", key))
      return 25;
  if (!rules.bind("CMD+SHIFT+S", "CTRL+S") || rules.bind("SHIFT+CMD+S", "F4"))
    return 26;
  // Keep this window off screen. Exercise the real menu, responder,
  // control state, temporary choices and release chord.
  auto window = [[KeyWindow alloc] initWithContentRect:surface.bounds
                                             styleMask:NSWindowStyleMaskTitled
                                               backing:NSBackingStoreBuffered
                                                 defer:YES];
  window.contentView = surface;
  window.front = YES;
  surface.ready = YES;
  if (![window makeFirstResponder:surface])
    return 27;
  auto menu = desktopKeys(surface.config, surface);
  auto invoke = [&](DeskKey key) {
    auto item = [menu itemWithTag:NSInteger(key)];
    if (!item || ![surface validateMenuItem:item])
      return false;
    [surface desktopKey:item];
    return true;
  };
  if (invoke(DeskKey::Raw) || invoke(DeskKey::Switch))
    return 28;
  surface.meta = @{@"app" : @""};
  config(@"office", @{});
  window.front = NO;
  if (invoke(DeskKey::Mac) || invoke(DeskKey::Start))
    return 29;
  window.front = YES;
  if (![surface rawInput] || !invoke(DeskKey::Mac) || [surface rawInput])
    return 30;
  [surface setMarkedText:@"组合"
           selectedRange:NSMakeRange(0, 0)
        replacementRange:NSMakeRange(NSNotFound, 0)];
  if (!invoke(DeskKey::Windows) || ![surface rawInput] ||
      surface.hasMarkedText || !expect(@[]))
    return 31;
  if (!invoke(DeskKey::Start) || !expect(@[ @17, @27, @-27, @-17 ]))
    return 32;
  if (!invoke(DeskKey::Switch) || !expect(@[ @18, @9, @-9, @-18 ]))
    return 33;
  if (!invoke(DeskKey::Tasks) || !expect(@[ @91, @9, @-9, @-91 ]))
    return 34;
  if (!invoke(DeskKey::Raw))
    return 35;
  [surface keyDown:event(8, 0)];
  if (invoke(DeskKey::Switch))
    return 36;
  [surface keyDown:event(53, ctrl | opt)];
  if (!expect(@[ @67, @0 ]))
    return 37;
  auto raw = [menu itemWithTag:NSInteger(DeskKey::Raw)];
  if (![surface validateMenuItem:raw] || raw.state != NSControlStateValueOff)
    return 38;
  if (!invoke(DeskKey::Mac))
    return 39;
  [surface
      windowDidResignKey:
          [NSNotification notificationWithName:NSWindowDidResignKeyNotification
                                        object:window]];
  if (![surface rawInput] || !expect(@[ @0 ]))
    return 40;
  if (!invoke(DeskKey::Mac))
    return 41;
  config(@"office", @{}, YES);
  if (![surface rawInput] || invoke(DeskKey::Raw) || invoke(DeskKey::Start))
    return 42;
  surface.controlState = [NSTextField labelWithString:@""];
  for (NSString *lang in @[ @"en", @"zh-Hans", @"zh-Hant" ]) {
    for (NSString *state in
         @[ @"view", @"linkPaused", @"manual", @"local", @"control" ]) {
      bool control = [state isEqual:@"control"];
      bool view = [state isEqual:@"view"];
      [surface configure:@{
        @"language" : lang,
        @"canControl" : @(!view),
        @"linkPaused" : @([state isEqual:@"linkPaused"]),
        @"manual" : @([state isEqual:@"manual"]),
        @"paused" : @(!view && !control)
      }];
      if (!surface.controlState.toolTip.length ||
          [surface.controlState.toolTip containsString:@"⌃⌥Esc"] != control ||
          (!control && invoke(DeskKey::Start)))
        return 43;
      if (view && ![surface.controlState.toolTip containsString:@"Windows"])
        return 44;
    }
  }
  puts("PASS keyboard menu, limited capture, temporary IME, reset, focus and "
       "takeover");
  puts("PASS office, terminal, developer, custom, local keys, pause and "
       "release");
  return 0;
}
