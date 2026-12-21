#pragma once
#import <AppKit/AppKit.h>

// Both Mac menus change the same saved setting as Picture & performance.
// Build on demand so a language or profile change is reflected at next open.
namespace zeph {
inline void addPictureMenu(NSMenu *parent, NSString *language, NSString *selected,
                           id target, SEL action) {
  const auto label = [&](NSString *zh, NSString *tw, NSString *en) {
    return [language isEqual:@"en"] ? en : [language isEqual:@"zh-Hant"] ? tw : zh;
  };
  NSString *title = label(@"画质", @"畫質", @"Picture quality");
  NSMenu *menu = [[NSMenu alloc] initWithTitle:title];
  NSMenuItem *entry = [parent addItemWithTitle:title action:nil keyEquivalent:@""];
  entry.submenu = menu;
  entry.toolTip = label(@"与设置同步，后续连接沿用", @"與設定同步，後續連線沿用",
                        @"Also used for future connections");
  const auto profile = [&](NSString *key, NSString *zh, NSString *tw, NSString *en) {
    auto name = label(zh, tw, en);
    auto choice = [menu addItemWithTitle:name action:action keyEquivalent:@""];
    choice.target = target;
    choice.representedObject = key;
    if ([key isEqual:selected]) {
      choice.state = NSControlStateValueOn;
      entry.title = [NSString stringWithFormat:@"%@  ·  %@", title, name];
    }
  };
  profile(@"auto", @"自动", @"自動", @"Auto");
  profile(@"office", @"高清办公", @"高畫質辦公", @"Office");
  profile(@"balanced", @"均衡", @"均衡", @"Balanced");
  profile(@"smooth", @"流畅", @"流暢", @"Smooth");
  profile(@"economy", @"节能省流", @"節能省流", @"Economy");
  profile(@"original", @"原画", @"原畫", @"Original");
  profile(@"custom", @"自定义", @"自訂", @"Custom");
}
} // namespace zeph
