#pragma once
// This fixture builds the actual panel, but sends every action to an
// in-memory sink. No network, real account or external desktop is needed.
static int testStartMenu() {
#define CHECK(...) do { if (!(__VA_ARGS__)) { \
  fprintf(stderr, "start menu check failed, line %d: %s\n", __LINE__, #__VA_ARGS__); \
  return 1; } } while (0)
  [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
  [NSApp finishLaunching];
  StartMenu *menu = [StartMenu new];
  [menu build];
  NSMutableArray *sent = [NSMutableArray new];
  menu.output = ^(NSDictionary *action) { [sent addObject:action]; };
  NSArray<NSString *> *titles = @[@"记事本", @"Visual Studio Code", @"文件资源管理器",
      @"Calculator", @"Microsoft Excel", @"Windows Terminal", @"Photos",
      @"PowerPoint", @"Word", @"Microsoft Edge", @"Outlook", @"Paint",
      @"Windows Media Player", @"Windows Terminal Preview"];
  NSMutableArray *apps = [NSMutableArray new];
  for (int i = 0; i < (int)titles.count; ++i)
    [apps addObject:@{@"title":titles[i], @"key":@(i).stringValue,
        @"words": i == 0 ? @"记事本 jishiben jsb" :
                  i == 2 ? @"文件资源管理器 wenjianziyuanguanliqi wjzyglq" : @"",
        @"open":@(i == 0 || i == 4), @"pin":@(i < 7 ? i : -1),
        @"frequent":@(i == 7 ? 2 : i == 11 ? 1 : 0),
        @"recent":@(i > 6 ? i - 7 : -1)}];
  NSMutableData *pixels = [NSMutableData dataWithLength:4096];
  auto p = (unsigned char *)pixels.mutableBytes;
  for (int i = 0; i < 4096; i += 4) {
    p[i] = 249; p[i+1] = 131; p[i+2] = 24; p[i+3] = 255;
  }
  NSDictionary *packet = @{@"apps":apps, @"language":@"zh-Hans",
      @"desktop":@YES, @"theme":@"light",
      @"icons":@{@"0":[pixels base64EncodedStringWithOptions:0]}};
  [menu receive:packet];
  [menu receive:@{@"show":@YES}]; // No launch grant.
  CHECK(!menu.panel.visible && menu.fixedApps.count == 7 &&
        menu.recentApps.count == 7 && menu.frequentApps.count == 2 &&
        menu.apps.count == titles.count);
  CHECK(menu.fixedApps.firstObject.icon);
  [menu applicationShouldHandleReopen:NSApp hasVisibleWindows:NO];
  CHECK(menu.panel.visible && menu.search.currentEditor &&
        menu.panel.firstResponder == menu.search.currentEditor);
  CHECK(menu.fixedTiles.subviews.count == 6 && menu.recentTiles.subviews.count == 6);
  CHECK(menu.scroll.frame.size.height >= 120 && menu.table.tableColumns[0].width > 250);
  auto capture = ^(NSString *name) {
    NSString *root = NSProcessInfo.processInfo.environment[@"ZP_START_FIXTURE_DIRECTORY"];
    if (!root.length)
      return;
    NSView *view = menu.panel.contentView;
    [view layoutSubtreeIfNeeded];
    auto bitmap = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
    [view cacheDisplayInRect:view.bounds toBitmapImageRep:bitmap];
    [[bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
        writeToFile:[root stringByAppendingPathComponent:name] atomically:YES];
  };
  capture(@"menu.png");
  auto query = ^NSString *(NSString *input) {
    menu.search.stringValue = input;
    [menu controlTextDidChange:[NSNotification notificationWithName:NSControlTextDidChangeNotification object:menu.search]];
    return menu.results.firstObject.title;
  };
  CHECK([query(@"记事") isEqual:@"记事本"]);
  CHECK([query(@"jsb") isEqual:@"记事本"]);
  CHECK([query(@"JÍ SHI BEN") isEqual:@"记事本"]);
  CHECK([query(@"wjglq") isEqual:@"文件资源管理器"]);
  CHECK([query(@"vsco") isEqual:@"Visual Studio Code"]);
  CHECK(!query(@"absent-app-123"));
  auto command = ^BOOL(SEL sel) {
    return [menu control:menu.search textView:(NSTextView *)menu.search.currentEditor
        doCommandBySelector:sel];
  };
  CHECK(command(@selector(insertNewline:)) && !sent.count);
  CHECK([query(@"terminal") isEqual:@"Windows Terminal"]);
  NSDictionary *late = @{@"title":@"Terminal", @"key":@"late", @"pin":@(-1)};
  [menu apply:@{@"apps":[apps arrayByAddingObject:late]}];
  CHECK([menu.results[menu.table.selectedRow].key isEqual:@"late"]);
  [menu apply:packet];
  CHECK(command(@selector(moveDown:)) && menu.table.selectedRow == 1);
  [menu apply:@{@"apps":[apps arrayByAddingObject:late]}];
  CHECK([menu.results[menu.table.selectedRow].key isEqual:@"13"]);
  [menu apply:@{@"apps":[apps subarrayWithRange:NSMakeRange(0, 13)]}];
  CHECK(menu.table.selectedRow == -1 && command(@selector(insertNewline:)) && !sent.count);
  NSMutableDictionary *dark = [packet mutableCopy];
  dark[@"language"] = @"en";
  dark[@"theme"] = @"dark";
  dark[@"icons"] = @{};
  [menu apply:dark];
  CHECK(menu.table.selectedRow == 1 && menu.fixedApps.firstObject.icon);
  CHECK(![menu menuForEntry:menu.results.firstObject]);
  capture(@"search.png");
  CHECK(command(@selector(insertNewline:)));
  CHECK([sent.lastObject[@"key"] isEqual:@"13"] && !menu.panel.visible);
  dark[@"launch"] = @YES;
  dark[@"canPin"] = @YES;
  [menu receive:dark];
  NSMenuItem *pin = [[menu menuForEntry:menu.results.firstObject] itemAtIndex:0];
  CHECK([pin.representedObject[@"action"] isEqual:@"pin"]);
  [menu receive:@{@"show":@YES}];
  CHECK(menu.panel.visible && menu.search.currentEditor &&
        !menu.search.stringValue.length && sent.count == 1);
  StartButton *tile = (StartButton *)menu.fixedTiles.subviews.firstObject;
  CHECK(tile && !tile.menu && [tile accessibilityPerformShowMenu]);
  auto popup = [ZPCommandPopup inside:menu.panel.contentView];
  CHECK(popup && popup.rows.count >= 3 && popup.anchor == tile);
  capture(@"app-commands.png");
  [popup dismiss];
  CHECK(menu.search.currentEditor && menu.panel.firstResponder == menu.search.currentEditor);
  [menu chooseGroup:menu.fixedHeading];
  CHECK(menu.results.count == 7 && command(@selector(cancelOperation:)));
  CHECK(menu.results.count == titles.count && menu.backButton.hidden);
  NSArray<NSButton *> *groups = @[menu.fixedHeading, menu.recentHeading, menu.frequentHeading];
  NSArray *languages = @[@"zh-Hans", @"zh-Hant", @"en"];
  NSArray *backTitles = @[@"‹ 全部应用", @"‹ 所有應用程式", @"‹ All apps"];
  NSArray *backLabels = @[@"返回全部应用", @"返回所有應用程式", @"Back to all apps"];
  for (NSUInteger i = 0; i < groups.count; ++i) {
    dark[@"language"] = languages[i];
    [menu apply:dark];
    CHECK(!groups[i].hidden);
    [groups[i] performClick:nil];
    NSButton *back = menu.backButton;
    CHECK(menu.group == (NSInteger)i + 1 && !back.hidden && back.enabled);
    CHECK([back.title isEqual:backTitles[i]]);
    CHECK([back.accessibilityLabel isEqual:backLabels[i]]);
    CHECK([back.accessibilityRole isEqual:NSAccessibilityButtonRole]);
    CHECK([back.accessibilityHelp containsString:@"Esc"]);
    CHECK(NSMaxX(back.frame) < NSMinX(menu.allTitle.frame) &&
          NSMaxX(menu.allTitle.frame) < NSMinX(menu.caption.frame) &&
          NSMinY(back.frame) > NSMaxY(menu.scroll.frame) && NSMaxY(back.frame) < NSMinY(menu.search.frame));
    if (i == 2)
      capture(@"group.png");
    CHECK(!query(i ? @"jsb" : @"paint") && !back.hidden);
    if (i == 1) {
      menu.search.stringValue = @"";
      [menu searchAction:menu.search];
      CHECK(menu.results.count == 7 && !back.hidden);
    }
    [menu.panel makeFirstResponder:nil];
    [back performClick:nil];
    CHECK(menu.panel.visible && !menu.group && back.hidden && !menu.search.stringValue.length &&
          menu.results.count == titles.count && menu.table.selectedRow == 0 && sent.count == 1);
    CHECK(menu.search.currentEditor && menu.panel.firstResponder == menu.search.currentEditor);
  }
  [menu chooseTile:(NSButton *)menu.fixedTiles.subviews.firstObject];
  CHECK([sent.lastObject[@"key"] isEqual:@"0"]);
  for (NSButton *button in @[menu.desktop, menu.files, menu.home, menu.disconnect]) {
    [menu show];
    [button performClick:nil];
    CHECK(!menu.panel.visible);
  }
  CHECK([[sent valueForKey:@"action"] isEqual:@[@"open",@"open",@"desktop",
                                                @"files",@"home",@"disconnect"]]);
  [menu receive:@{@"apps":apps, @"launch":@YES, @"paused":@YES}];
  [menu receive:@{@"show":@YES}];
  CHECK(!menu.panel.visible);
  [menu show];
  CHECK(!menu.desktop.enabled && [query(@"jsb") isEqual:@"记事本"]);
  CHECK(command(@selector(insertNewline:)) && sent.count == 6);
  CHECK(command(@selector(cancelOperation:)));
  CHECK(!menu.frequentHeading.hidden && !menu.recentHeading.hidden);
  CHECK(NSMinX(menu.frequentHeading.frame) > NSMaxX(menu.recentHeading.frame));
  [menu chooseGroup:menu.frequentHeading];
  CHECK(menu.results.count == 2 && [menu.results.firstObject.title isEqual:@"Paint"]);
  CHECK([query(@"ppt") isEqual:@"PowerPoint"]);
  CHECK(command(@selector(cancelOperation:)) && menu.results.count == titles.count);
  [menu apply:@{@"apps":@[@{@"key":@"11", @"title":@"Paint", @"recent":@0}]}];
  CHECK(!menu.frequentApps.count && menu.frequentHeading.hidden);
  [menu apply:@{@"apps": @[]}];
  CHECK(!menu.results.count && menu.scroll.hidden && !menu.empty.hidden);
  [menu dispatch:@"open" key:@"0"];
  CHECK(sent.count == 6);
  NSMutableDictionary *active = [apps.firstObject mutableCopy];
  active[@"active"] = @YES;
  active[@"canClose"] = @YES;
  [menu apply:@{@"apps":@[active], @"language":@"en"}];
  NSMenu *live = [menu menuForEntry:menu.byKey[@"0"]];
  CHECK([live itemWithTitle:@"Hide other remote apps"] && [live itemWithTitle:@"Quit local proxy"]);
  NSMenuItem *close = [live itemWithTitle:@"Request quit on Windows"];
  CHECK(close);
  active[@"canClose"] = @NO;
  active[@"solo"] = @YES;
  [menu apply:@{@"apps":@[active], @"language":@"en"}];
  NSMenu *view = [menu menuForEntry:menu.byKey[@"0"]];
  CHECK([view itemWithTitle:@"Show all remote apps"] && ![view itemWithTitle:@"Request quit on Windows"]);
  [menu applicationAction:close];
  CHECK(sent.count == 6);
  [menu applicationAction:[view itemWithTitle:@"Show all remote apps"]];
  CHECK([sent.lastObject[@"action"] isEqual:@"showAll"] && [sent.lastObject[@"key"] isEqual:@"0"]);
  active[@"adminLaunch"] = @YES;
  [menu apply:@{@"apps":@[active], @"language":@"en", @"launch":@YES}];
  NSMenuItem *admin = [[menu menuForEntry:menu.byKey[@"0"]] itemWithTitle:@"Run as administrator"];
  CHECK(admin && !admin.hidden && admin.action == @selector(runAsAdministrator:));
  [menu runAsAdministrator:admin];
  CHECK([sent.lastObject[@"action"] isEqual:@"launchAdmin"] && [sent.lastObject[@"key"] isEqual:@"0"]);
  active[@"adminLaunch"] = @NO;
  [menu apply:@{@"apps":@[active], @"language":@"en", @"launch":@YES}];
  const auto priorAdmin = sent.count;
  [menu runAsAdministrator:admin];
  CHECK(sent.count == priorAdmin);
  for (int i = 0; i < 1000; ++i)
    [apps addObject:@{@"title":[NSString stringWithFormat:@"App %04d", i],
                      @"key":@(i + 50).stringValue}];
  [menu apply:packet];
  auto then = NSProcessInfo.processInfo.systemUptime;
  for (int i = 0; i < 12; ++i) {
    [menu show];
    CHECK([query(@"app 0612") isEqual:@"App 0612"]);
    [menu.panel orderOut:nil];
  }
  double elapsed = NSProcessInfo.processInfo.systemUptime - then;
  printf("start apps=%lu open_search_close_avg_ms=%.3f offline=1 commands=%lu\n",
         (unsigned long)apps.count, elapsed * 1000 / 12, (unsigned long)sent.count);
  return 0;
#undef CHECK
}
