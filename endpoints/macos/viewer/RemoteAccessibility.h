#pragma once
#import <AppKit/AppKit.h>

// The owner revalidates the window, geometry, active generation and the
// system-issued UIA token when converting an accessibility action into a call.
@protocol RemoteAccessibilityOwner <NSObject>
- (NSRect)elementFrame:(NSDictionary *)node;
- (BOOL)allowsNode:(NSDictionary *)node;
- (BOOL)performOnNode:(NSDictionary *)node
               action:(NSString *)action
                value:(NSString *)value;
@end

@interface RemoteElement : NSAccessibilityElement
@property(nonatomic, weak) id<RemoteAccessibilityOwner> surface;
@property(nonatomic, copy) NSDictionary *node;
@end
static NSAccessibilityRole macRole(NSString *key) {
  static NSDictionary *roles;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    roles = @{
      @"Button" : NSAccessibilityButtonRole,
      @"SplitButton" : NSAccessibilityButtonRole,
      @"CheckBox" : NSAccessibilityCheckBoxRole,
      @"RadioButton" : NSAccessibilityRadioButtonRole,
      @"ComboBox" : NSAccessibilityComboBoxRole,
      @"Edit" : NSAccessibilityTextFieldRole,
      @"Text" : NSAccessibilityStaticTextRole,
      @"Image" : NSAccessibilityImageRole,
      @"List" : NSAccessibilityListRole,
      @"ListItem" : NSAccessibilityRowRole,
      @"Hyperlink" : NSAccessibilityLinkRole,
      @"MenuItem" : NSAccessibilityMenuItemRole,
      @"Menu" : NSAccessibilityMenuRole,
      @"MenuBar" : NSAccessibilityMenuBarRole,
      @"Table" : NSAccessibilityTableRole,
      @"DataGrid" : NSAccessibilityTableRole,
      @"DataItem" : NSAccessibilityRowRole,
      @"Slider" : NSAccessibilitySliderRole,
      @"ToolBar" : NSAccessibilityToolbarRole,
      @"Tab" : NSAccessibilityTabGroupRole,
      @"TabItem" : NSAccessibilityRadioButtonRole,
      @"ProgressBar" : NSAccessibilityProgressIndicatorRole,
      @"Tree" : NSAccessibilityOutlineRole,
      @"TreeItem" : NSAccessibilityRowRole,
      @"Document" : NSAccessibilityTextAreaRole
    };
  });
  return roles[key] ?: NSAccessibilityGroupRole;
}
@implementation RemoteElement
- (NSRect)accessibilityFrame {
  return [self.surface elementFrame:self.node];
}
- (BOOL)available:(NSString *)action {
  return [self.node[@"actions"] containsObject:action] &&
         [self.surface allowsNode:self.node];
}
- (NSString *)primary {
  for (NSString *action in
       @[ @"toggle", @"invoke", @"select", @"expand", @"collapse", @"focus" ])
    if ([self available:action])
      return action;
  return nil;
}
- (BOOL)accessibilityPerformPress {
  NSString *action = self.primary;
  return action && [self.surface performOnNode:self.node
                                        action:action
                                         value:nil];
}
- (BOOL)isAccessibilitySelectorAllowed:(SEL)selector {
  if (selector == @selector(accessibilityPerformPress))
    return self.primary != nil;
  if (selector == @selector(setAccessibilityValue:))
    return [self available:@"setValue"];
  if (selector == @selector(setAccessibilityFocused:))
    return [self available:@"focus"];
  if (selector == @selector(setAccessibilityExpanded:))
    return [self available:@"expand"] || [self available:@"collapse"];
  if (selector == @selector(setAccessibilitySelected:))
    return [self available:@"select"];
  return [super isAccessibilitySelectorAllowed:selector];
}
- (BOOL)isAccessibilityFocused {
  return [self.node[@"focused"] boolValue];
}
- (BOOL)isAccessibilitySelected {
  return [self.node[@"selected"] boolValue];
}
- (BOOL)isAccessibilityExpanded {
  return [self.node[@"expandState"] intValue] == 1;
}
- (void)setAccessibilitySelected:(BOOL)value {
  if (value && [self available:@"select"])
    [self.surface performOnNode:self.node action:@"select" value:nil];
}
- (void)setAccessibilityFocused:(BOOL)value {
  if (value && ![self isAccessibilityFocused] && [self available:@"focus"])
    [self.surface performOnNode:self.node action:@"focus" value:nil];
}
- (void)setAccessibilityExpanded:(BOOL)value {
  NSString *action = value ? @"expand" : @"collapse";
  if ([self available:action])
    [self.surface performOnNode:self.node action:action value:nil];
}
- (id)accessibilityValue {
  if ([self.node[@"role"] isEqual:@"Text"])
    return self.node[@"name"];
  return self.node[@"toggleState"] ?: self.node[@"value"];
}
- (void)setAccessibilityValue:(id)value {
  if ([value isKindOfClass:NSString.class] && [self available:@"setValue"])
    [self.surface performOnNode:self.node action:@"setValue" value:value];
}
@end
