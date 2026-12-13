// Compiled only into ZephpaneFixtureAgent. No capture, global events, external
// UI access or network connection. Exercise the same AppKit surface as a proxy.
@interface SurfaceProbe : Surface
@property(nonatomic) BOOL inScope;
@property(nonatomic, strong) NSMutableArray<NSDictionary *> *sent;
@end
@implementation SurfaceProbe
- (BOOL)offersAX {
  return self.inScope;
}
- (void)action:(NSString *)name extras:(NSDictionary *)extras {
  [self.sent addObject:@{@"action" : name, @"args" : extras}];
}
@end

static int surfaceProbe() {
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
  return 0;
}
