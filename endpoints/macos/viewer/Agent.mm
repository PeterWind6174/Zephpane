// Each process owns the NSWindows of exactly one remote app. The parent
// alone owns the WebRTC session. Pipes close when either process exits.
#include "AccessibilityRefresh.h"
#include "ActivationIntent.h"
#include "CaptionGesture.h"
#include "CatalogImage.h"
#include "CursorStyle.h"
#include "FrameMemory.h"
#include "KeyBindings.h"
#include "LayerFrame.h"
#include "PictureMenu.h"
#include "RemoteAccessibility.h"
#include "ResizePreview.h"
#include "Viewport.h"
#include "pointer-trace.h"
#include "window-corners.h"
#import <AppKit/AppKit.h>
#include "CommandPopup.h"
#import <QuartzCore/QuartzCore.h>
#include "MetalVideo.h"
#include "NativeFilePromise.h"
#include <map>
#include <arpa/inet.h>
#include <cmath>
#include <unistd.h>

static zeph::FrameMemory sharedPixels;
namespace zk = zeph::keys;
static void emitJSON(NSDictionary *j) {
  NSData *data = [NSJSONSerialization dataWithJSONObject:j options:0 error:nil];
  if (!data)
    return;
  fwrite(data.bytes, 1, data.length, stdout);
  fputc('\n', stdout);
  fflush(stdout);
}
// Own the pixels before the pipe slot is acknowledged. This path runs on
// the serial reader, so large screen copies do not block AppKit input.
static id prepareLayerFrame(const uint8_t *bytes, size_t length, int w, int h) {
  if (!bytes || w < 1 || h < 1 || uint64_t(w) * h * 4 != length ||
      length > zeph::FrameMemory::capacity)
    return nil;
#ifdef ZP_AX_FIXTURE
  if (!getenv("ZP_TEST_BITMAP_FALLBACK"))
#endif
    if (auto surface = zeph::makeLayerFrame(bytes, length, w, h))
      return CFBridgingRelease(surface);
  NSData *owned = [NSData dataWithBytes:bytes length:length];
  auto provider = CGDataProviderCreateWithCFData((__bridge CFDataRef)owned);
  if (!provider)
    return nil;
  auto space = CGColorSpaceCreateDeviceRGB();
  auto image = space ? CGImageCreate(w, h, 8, 32, size_t(w) * 4, space,
                     uint32_t(kCGBitmapByteOrder32Little) |
                         uint32_t(kCGImageAlphaPremultipliedFirst),
                     provider, nullptr, false, kCGRenderingIntentDefault)
                     : nullptr;
  CGDataProviderRelease(provider);
  if (space)
    CGColorSpaceRelease(space);
  return CFBridgingRelease(image);
}
static NSString *word(NSDictionary *preferences, NSString *zh, NSString *tw,
                      NSString *en) {
  NSString *language = preferences[@"language"];
  return [language isEqual:@"en"]        ? en
         : [language isEqual:@"zh-Hant"] ? tw
                                         : zh;
}
static NSString *screenName(NSDictionary *options, NSString *key) {
  BOOL virt = [options[@"virtualDisplays"] containsObject:key];
  BOOL primary = [options[@"primaryDisplay"] isEqual:key];
  NSString *kind = virt && primary ? word(options, @"虚拟主屏", @"虛擬主螢幕", @"Virtual main display")
      : virt ? word(options, @"虚拟屏", @"虛擬螢幕", @"Virtual display")
      : primary ? word(options, @"主屏", @"主螢幕", @"Main display")
                : word(options, @"显示器", @"顯示器", @"Display");
  NSNumber *number = options[@"screenDetails"][key][@"number"];
  if (!number && options[@"screens"]) {
    NSUInteger position = [options[@"screens"] indexOfObject:key];
    if (position != NSNotFound)
      number = @(position + 1);
  }
  return number ? [kind stringByAppendingFormat:@" %@", number] : kind;
}
static NSString *desktopTitle(NSDictionary *options, NSDictionary *meta) {
  NSString *screen = meta[@"display"] ?: options[@"display"] ?: @"";
  NSString *name = options[@"label"] ?: @"Windows";
  NSArray *screens = options[@"screens"];
  return screens.count < 2 || ![screens containsObject:screen] ? name :
      [name stringByAppendingFormat:@"  ·  %@", screenName(options, screen)];
}
static void workspace(NSInteger section) {
  emitJSON(@{@"type" : @"workspace", @"section" : @(section)});
}
@interface RemoteWindow : NSWindow
@property(nonatomic) BOOL restoreFusionEdges, awaitingFirstFrame;
@property(nonatomic) BOOL keepsOwnerKey;
@property(nonatomic) CFTimeInterval outlineDeadline;
@property(nonatomic, weak) RemoteWindow *dialogOwner;
- (void)finishFullscreenResize;
@end
@implementation RemoteWindow
- (BOOL)canBecomeKeyWindow {
  return !self.keepsOwnerKey;
}
- (BOOL)canBecomeMainWindow {
  return !self.keepsOwnerKey;
}
- (void)toggleFullScreen:(id)sender {
  // AppKit decides the full-screen size before calling the transition
  // delegate. Let it resize a borderless window only while in that Space.
  if (!(self.styleMask &
        (NSWindowStyleMaskFullScreen | NSWindowStyleMaskResizable))) {
    self.restoreFusionEdges = YES;
    self.styleMask |= NSWindowStyleMaskResizable;
  }
  [super toggleFullScreen:sender];
}
- (void)finishFullscreenResize {
  if (self.restoreFusionEdges) {
    self.styleMask &= ~NSWindowStyleMaskResizable;
    self.restoreFusionEdges = NO;
  }
}
@end

static RemoteWindow *makeRemoteWindow(BOOL desktop, NSRect content) {
  // A second, invisible AppKit title bar can intercept Windows tab controls
  // and clip the source twice. Keep system chrome on whole desktops only.
  // Only the desktop uses native frame resizing. In a borderless fusion
  // window AppKit can claim the outermost few points before Surface sees
  // mouseDown. Give that entire strip to the same remote resize gesture.
  NSWindowStyleMask mask = NSWindowStyleMaskMiniaturizable;
  if (desktop)
    mask |= NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
            NSWindowStyleMaskResizable;
  RemoteWindow *w =
      [[RemoteWindow alloc] initWithContentRect:content
                                      styleMask:NSWindowStyleMask(mask)
                                        backing:NSBackingStoreBuffered
                                          defer:NO];
  w.acceptsMouseMovedEvents = YES;
  w.hasShadow = YES;
  w.releasedWhenClosed = NO;
  w.collectionBehavior |= NSWindowCollectionBehaviorFullScreenPrimary;
  if (!desktop) {
    w.opaque = NO;
    w.backgroundColor = NSColor.clearColor;
    w.movable = NO;
    w.movableByWindowBackground = NO;
  }
  return w;
}

// Use the received event, never the current global mouse location. The
// latter can already belong to a later gesture when the host replies.
static NSPoint eventPosition(NSEvent *event, NSWindow *window) {
  if (auto mouse = event.CGEvent)
    return CGEventGetUnflippedLocation(mouse);
  return [window convertPointToScreen:event.locationInWindow];
}

static constexpr CGFloat edgeWidth = 5;

enum class DeskKey : NSInteger {
  Default = 31,
  Raw,
  Mac,
  Windows,
  Start,
  Switch,
  Tasks
};
@protocol SurfaceFocus <NSObject>
- (void)surfacePressed:(NSWindow *)window;
- (void)surfaceBecameKey:(NSWindow *)window;
- (void)surfaceMinimized:(NSWindow *)window;
@optional
- (void)positionOwnedWindows;
@end
// Keep composition in this Mac view. The Windows application receives only
// committed text, and the overlay must never intercept a click on the document.
@interface PreeditLabel : NSTextField
@end
@implementation PreeditLabel
- (NSView *)hitTest:(NSPoint)point { return nil; }
@end
@interface VideoHostView : NSView
@end
@implementation VideoHostView
- (NSView *)hitTest:(NSPoint)point { return nil; }
@end

static bool arrangeDesktop(NSWindow *w, bool topologyChange = false);

@interface Surface : NSView <NSTextInputClient, NSWindowDelegate,
                             NSMenuItemValidation, RemoteAccessibilityOwner>
- (void)desktopKey:(NSMenuItem *)sender;
- (void)refreshControl;
- (BOOL)canUseDesktopKeys;
- (BOOL)rawInput;
@property(nonatomic, copy) NSDictionary<NSString *, RemoteElement *> *controls;
@property(nonatomic, copy) NSArray *controlRoots;
@property(nonatomic, readonly) BOOL axPending;
@property(nonatomic, readonly) NSUInteger axSerial;
@property(nonatomic, strong) NSTimer *axTimer;
- (void)invalidateAX;
- (void)refreshAX;
@property(nonatomic) CFTimeInterval caretAt;
- (void)discardNodes;
- (void)receiveAX:(NSDictionary *)j;
@property(nonatomic, copy) NSDictionary *meta;
@property(nonatomic, copy) NSDictionary *config;
@property(nonatomic, copy) NSString *marked;
@property(nonatomic) NSRange markedSelection;
@property(nonatomic, strong) PreeditLabel *preedit;
- (void)positionPreedit;
@property(nonatomic) BOOL usedLocalIME;
@property(nonatomic, strong) NSView *videoView;
@property(nonatomic, strong) CALayer *pixels;
@property(nonatomic, strong) CAMetalLayer *videoLayer;
@property(nonatomic, strong) ZPVideoPlanes *planes;
@property(nonatomic) BOOL edrShown;
- (BOOL)drawPlanes:(ZPVideoPlanes *)image;
- (BOOL)hasImage;
@property(nonatomic, strong) CALayer *resizeCover;
@property(nonatomic, strong) CALayer *remoteMarker;
@property(nonatomic, strong) CALayer *fileDropHighlight;
@property(nonatomic, strong) CALayer *dropRow;
@property(nonatomic) NSRect hoveredRow;
@property(nonatomic, strong) PreeditLabel *dropInstruction;
@property(nonatomic, strong) NSTextField *feedback;
@property(nonatomic) NSPoint lastDropPoint;
@property(nonatomic) CFTimeInterval lastDropTime;
@property(nonatomic) NSTimeInterval dropMoveAt;
@property(nonatomic) NSUInteger dropSerial;
@property(nonatomic, strong) NSDictionary *hoverLocation;
@property(nonatomic, strong) NSNumber *hoverOperation;
@property(nonatomic) BOOL hoverDenied;
@property(nonatomic, strong) NSTimer *dropTimer;
- (void)applyDropHint:(NSDictionary *)reply;
- (zeph::Viewport)viewport;
@property(nonatomic) NSPoint remotePoint;
@property(nonatomic) zeph::PointerShape pointerShape;
- (void)clearPointer;
- (void)receivePointer:(NSDictionary *)event;
- (void)offerFinderFiles:(NSDictionary *)j;
- (void)receiveFinderFile:(NSDictionary *)j;
@property(nonatomic, strong) NSTextField *waiting;
@property(nonatomic, strong) NSButton *retryVideoButton;
- (void)scheduleVideoRetry;
@property(nonatomic, strong) NSTimer *resizeTimer;
@property(nonatomic, copy) void (^afterPress)(void);
@property(nonatomic, copy) void (^afterChord)(void);
@property(nonatomic, weak) id<SurfaceFocus> focusOwner;
@property(nonatomic) BOOL ready, applying, localDrag, pendingFocus;
@property(nonatomic) NSPoint lastMouse, pan, caret;
@property(nonatomic) CGFloat zoom, scale, wheelX, wheelY, pinch;
@property(nonatomic) BOOL desktopPixels;
@property(nonatomic) BOOL waitForScrollStart, waitForPinchStart, localPinch;
@property(nonatomic) BOOL panning;
@property(nonatomic) NSUInteger pressedButtons, gesture;
@property(nonatomic) NSPoint dragPoint;
- (BOOL)pointerHeld;
- (void)receiveCaption:(NSDictionary *)reply;
@property(nonatomic) NSUInteger resizeToken;
@property(nonatomic) NSUInteger holdToken;
- (void)cancelHover;
@property(nonatomic, strong) NSPopUpButton *screenChoice;
@property(nonatomic, strong) NSSegmentedControl *quickScreens;
- (void)updateDisplayControls;
@property(nonatomic, strong) NSTextField *controlState;
@property(nonatomic, strong) NSTitlebarAccessoryViewController *tools;
@property(nonatomic, strong) NSButton *fusionButton, *fitButton, *moreButton;
@property(nonatomic, strong) NSButton *privacyButton, *aspectButton;
@property(nonatomic, strong) NSView *buttons, *toolItems;
@property(nonatomic, weak) ZPCommandPopup *commandPopup;
@property(nonatomic, strong) NSButton *foldButton, *soundButton, *endButton;
@property(nonatomic, strong) NSButton *backButton, *modeButton, *screenMenuButton;
@property(nonatomic, strong) NSButton *startMenuButton, *keyboardButton, *qualityButton;
@property(nonatomic, strong) NSButton *filesButton, *diagButton;
@property(nonatomic, strong) NSView *barDividerLeft, *barDividerRight, *floatingShadow;
@property(nonatomic, strong) NSTextField *desktopBanner;
@property(nonatomic, strong) NSView *bannerStrip;
@property(nonatomic, strong) NSDictionary *metrics;
@property(nonatomic) BOOL collapsed;
@property(nonatomic) BOOL manualFold;
- (void)toggleFusion:(id)sender;
- (void)togglePrivacy:(id)sender;
- (void)toggleAspect:(id)sender;
- (void)desktopKey:(NSMenuItem *)sender;
- (void)showFeedback:(NSString *)text;
- (CGFloat)canvasHeight;
@property(nonatomic, strong) NSVisualEffectView *floating;
@property(nonatomic, strong) NSTimer *dismiss;
@property(nonatomic) BOOL pinned, bottom, changingSpace;
@property(nonatomic) BOOL placementDeferred;
@property(nonatomic) BOOL refitDeferred;
@property(nonatomic, strong) NSTrackingArea *tracking;
@property(nonatomic) NSSize desired, issued;
@property(nonatomic) NSUInteger edges;
@property(nonatomic) NSInteger sentInterest;
- (void)reportInterest;
- (void)restoreInterest;
@property(nonatomic) NSRect dragStart;
@property(nonatomic) CFTimeInterval geometryAt, activationAt;
@property(nonatomic, strong) NSMutableSet<NSNumber *> *held;
- (void)update:(NSDictionary *)row;
- (void)rememberHomeSize;
- (BOOL)installFrame:(id)content width:(int)w height:(int)h;
#ifdef ZP_AX_FIXTURE
- (BOOL)frameData:(NSData *)data width:(int)w height:(int)h;
#endif
- (void)action:(NSString *)name extras:(NSDictionary *)extras;
- (void)configure:(NSDictionary *)options;
- (void)fitWindow:(id)sender;
- (void)actualPixels:(id)sender;
- (void)updateFitButton;
- (void)resetZoom:(id)sender;
- (void)requestSize;
- (BOOL)submitFiles:(NSArray<NSURL *> *)urls at:(NSDictionary *)location;
- (void)queueLiveResize;
- (void)recoverSize;
- (void)reportMacFrame;
- (NSArray *)macFrameOn:(NSScreen *)destination;
- (void)sendMacFrame:(NSString *)kind;
- (void)refitForDisplayChange;
- (void)receiveResize:(NSDictionary *)event;
- (void)endResize:(NSUInteger)token;
- (void)showTools;
- (void)desktopDestination:(NSMenuItem *)sender;
- (DeskKey)desktopKeyOverride;
- (void)pickPicture:(NSMenuItem *)sender;
- (void)toolsAction:(NSMenuItem *)sender;
@end
@interface Surface (DesktopChrome)
- (void)updateDesktopBanner;
- (void)refreshToolbar;
- (void)styleChromeAppearance;
- (void)buildDesktopControls;
- (void)toggleTools:(id)sender;
- (void)placeTools;
- (void)desktopShortcut:(NSButton *)sender;
@end
@interface Surface (DesktopCommands)
- (void)openTools:(id)sender;
- (NSMenu *)qualityCommands;
- (void)showCommands:(NSMenu *)menu anchor:(NSButton *)anchor width:(CGFloat)width drawer:(BOOL)drawer;
- (void)openModeMenu:(NSButton *)sender;
- (void)openScreenMenu:(NSButton *)sender;
- (void)openKeyboardMenu:(NSButton *)sender;
- (void)openQualityMenu:(NSButton *)sender;
@end
static NSMenu *desktopKeys(NSDictionary *options, id target) {
  auto menu = [[NSMenu alloc]
      initWithTitle:word(options, @"键盘", @"鍵盤", @"Keyboard")];
  auto add = [&](DeskKey tag, NSString *zh, NSString *tw, NSString *en) {
    auto item = [menu addItemWithTitle:word(options, zh, tw, en)
                                action:@selector(desktopKey:)
                         keyEquivalent:@""];
    item.tag = NSInteger(tag);
    item.target = target;
  };
  add(DeskKey::Default, @"释放按键并恢复默认设置", @"釋放按鍵並還原預設值",
      @"Release Keys and Restore Defaults");
  NSMenuItem *release = menu.itemArray.firstObject;
  release.keyEquivalent = @"\033";
  release.keyEquivalentModifierMask =
      NSEventModifierFlagControl | NSEventModifierFlagOption;
  add(DeskKey::Raw, @"临时直通普通按键", @"暫時直通一般按鍵",
      @"Temporarily Pass Through Keystrokes");
  add(DeskKey::Mac, @"临时使用 macOS 输入法", @"暫時使用 macOS 輸入法",
      @"Use macOS Input Temporarily");
  add(DeskKey::Windows, @"临时使用 Windows 输入法", @"暫時使用 Windows 輸入法",
      @"Use Windows Input Temporarily");
  [menu addItem:NSMenuItem.separatorItem];
  add(DeskKey::Start, @"打开开始菜单  (Ctrl + Esc)",
      @"開啟開始功能表  (Ctrl + Esc)", @"Open Start (Ctrl + Esc)");
  add(DeskKey::Switch, @"切换应用  (Alt + Tab)", @"切換應用程式  (Alt + Tab)",
      @"Switch App (Alt + Tab)");
  add(DeskKey::Tasks, @"任务视图  (Win + Tab)", @"工作檢視  (Win + Tab)",
      @"Task View (Win + Tab)");
  if (![options[@"secureDesktop"] boolValue]) {
    [menu addItem:NSMenuItem.separatorItem];
    auto settings = [menu addItemWithTitle:word(options, @"键鼠与快捷键…", @"鍵鼠與快速鍵…", @"Keyboard & shortcuts…")
                                    action:@selector(desktopDestination:) keyEquivalent:@""];
    settings.target = target;
    settings.representedObject = @"keyboard";
  }
  return menu;
}
// If the selection round trip outlasts a physical drag, present the same
// short-lived offer in the originating window. Never start a native drag
// on a past mouse-up or publish bytes without a destination's request.
@interface ZPReadyDrag : NSView
@property(nonatomic, copy) void (^take)(NSEvent *);
@property(nonatomic, copy) void (^choose)(void);
@property(nonatomic) NSPoint pressed;
@property(nonatomic) BOOL trackingClick;
@end
@implementation ZPReadyDrag
- (BOOL)acceptsFirstMouse:(NSEvent *)event { return YES; }
- (void)resetCursorRects { [self addCursorRect:self.bounds cursor:NSCursor.openHandCursor]; }
- (NSView *)hitTest:(NSPoint)point { return [super hitTest:point] ? self : nil; }
- (void)mouseDown:(NSEvent *)event {
  self.trackingClick = YES;
  self.pressed = event.locationInWindow;
}
- (void)mouseDragged:(NSEvent *)event {
  if (!self.trackingClick || hypot(event.locationInWindow.x - self.pressed.x,
                                  event.locationInWindow.y - self.pressed.y) < 3.)
    return;
  self.trackingClick = NO;
  if (self.take)
    self.take(event);
}
- (BOOL)accessibilityPerformPress {
  if (!self.superview || !self.choose)
    return NO;
  self.choose();
  return YES;
}
- (void)mouseUp:(NSEvent *)event {
  const BOOL clicked = self.trackingClick;
  self.trackingClick = NO;
  if (clicked && NSPointInRect([self convertPoint:event.locationInWindow fromView:nil], self.bounds))
    [self accessibilityPerformPress];
}
@end

@implementation Surface {
  zk::KeyMap bindings;
  NSEvent *pendingPaste;
  NSEvent *outsideDrag;
  NSDictionary *finderOffer;
  ZPReadyDrag *readyDrag;
  NSUInteger waitingForSelection;
  zeph::nativefile::Session finderSession;
  std::map<std::string, zeph::nativefile::Ready> finderRequests;
  NSUInteger pasteRevision, pasteEpoch;
  NSTimer *pasteTimer;
  CFTimeInterval pasteStarted;
  bool pasteProblem;
  // The OS can keep repeating a physical key after focus or control changes.
  // A repeat belongs only to the surface that received its current key down.
  NSMutableIndexSet *pressedCodes;
  zeph::CaptionGesture captionRequest;
  NSPoint lastDragInWindow;
  bool hadDrag, retaking, saveAfterResize;
  int framePixelWidth, framePixelHeight;
  zeph::WindowZoomAnchor zoomAnchor;
  zeph::FusionSize transitionSize;
  NSRect beforeFit;
  NSSize beforeFitPixels;
  CGFloat beforeFitScale;
  bool restoreFitPosition;
  zeph::HoverPacing hover;
  NSEvent *__strong deferredHover;
  NSPoint zoomScreenPoint;
  bool pendingPanel, restorePanelShadow;
  bool holdingTrack;
  uint64_t otherGestures[5];
  zeph::PointerTrace nextLayer;
  DeskKey deskKey;
  zeph::AccessibilityRefresh ax;
}
- (instancetype)initWithFrame:(NSRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.wantsLayer = YES;
    deskKey = DeskKey::Default;
    _zoom = 1.;
    _scale = 1.;
    self.layer.backgroundColor = NSColor.windowBackgroundColor.CGColor;
    _videoView = [[VideoHostView alloc] initWithFrame:self.bounds];
    _videoView.wantsLayer = YES;
    _videoView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [self addSubview:_videoView];
    _pixels = [CALayer layer];
    _pixels.contentsGravity = kCAGravityResizeAspect;
    _pixels.magnificationFilter = kCAFilterLinear;
    _pixels.minificationFilter = kCAFilterTrilinear;
    [_videoView.layer addSublayer:_pixels];
    _waiting = [NSTextField labelWithString:@"等待远端画面"];
    _waiting.textColor = NSColor.whiteColor;
    [self addSubview:_waiting];
    _held = [NSMutableSet set];
    pressedCodes = [NSMutableIndexSet indexSet];
    [self registerForDraggedTypes:@[
      NSPasteboardTypeFileURL, NSPasteboardTypeString, NSPasteboardTypePNG,
      NSPasteboardTypeTIFF
    ]];
  }
  return self;
}
// Session-wide menu bar hints are invisible in full screen. Give the
// clicked surface a short, non-interactive receipt without taking focus.
- (void)showFeedback:(NSString *)text {
  if (!text.length || !self.window || [self.config[@"secureDesktop"] boolValue])
    return;
  [self.feedback removeFromSuperview];
  auto label = [PreeditLabel labelWithString:[NSString stringWithFormat:@"  %@  ", text]];
  label.font = [NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
  label.textColor = NSColor.whiteColor;
  label.wantsLayer = YES;
  label.layer.backgroundColor = [NSColor colorWithWhite:.1 alpha:.9].CGColor;
  label.layer.cornerRadius = 7;
  label.layer.masksToBounds = YES;
  label.lineBreakMode = NSLineBreakByTruncatingTail;
  [label sizeToFit];
  const CGFloat width = MIN(NSWidth(label.frame) + 12, MAX(1., NSWidth(self.bounds) - 16));
  label.alignment = NSTextAlignmentCenter;
  // Finder may cover most of a background window. Anchor its receipt at
  // the actual drop point, leaving drag feedback distinct from toolbar hints.
  const bool nearDrop = self.lastDropTime && CACurrentMediaTime() - self.lastDropTime < 8;
  const CGFloat x = nearDrop ? self.lastDropPoint.x : NSMidX(self.bounds);
  const CGFloat y = nearDrop ? self.lastDropPoint.y - 35 : 54;
  label.frame = NSMakeRect(round(MAX(8., MIN(x - width / 2, NSWidth(self.bounds) - width - 8))),
                           MIN(MAX(4., y), MAX(0., NSHeight(self.bounds) - 26)), width, 23);
  label.autoresizingMask = NSViewMinXMargin | NSViewMaxXMargin | NSViewMaxYMargin;
  self.feedback = label;
  [self addSubview:label];
  __weak Surface *weak = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2800 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
    if (weak.feedback == label) {
      [label removeFromSuperview];
      weak.feedback = nil;
    }
  });
}
- (void)resetCursorRects {
  [super resetCursorRects];
  if (!self.ready || [self.config[@"paused"] boolValue] ||
      ![self.config[@"canControl"] boolValue] ||
      [self.meta[@"restricted"] boolValue])
    return;
  auto area = [self viewport];
  auto frame = NSIntersectionRect(
      self.visibleRect, NSMakeRect(area.x, area.y, area.width, area.height));
  if (![self isDesktop] && !self.changingSpace &&
      !(self.window.styleMask & NSWindowStyleMaskFullScreen)) {
    const auto w = NSWidth(self.bounds), h = NSHeight(self.bounds);
    if (w > edgeWidth * 2 && h > edgeWidth * 2) {
      const NSRect body = NSInsetRect(self.bounds, edgeWidth, edgeWidth);
      frame = NSIntersectionRect(frame, body);
      // Disjoint rectangles let a remote text or hand cursor coexist
      // with local edges without relying on AppKit registration order.
      for (const auto x : {0., w - edgeWidth}) {
        [self
            addCursorRect:NSMakeRect(x, edgeWidth, edgeWidth, NSHeight(body))
                   cursor:zeph::surfaceCursor(zeph::PointerShape::Horizontal)];
        for (const auto y : {0., h - edgeWidth}) {
          const auto corner = (x == 0) != (y == 0)
                                  ? zeph::PointerShape::NorthWest
                                  : zeph::PointerShape::NorthEast;
          [self addCursorRect:NSMakeRect(x, y, edgeWidth, edgeWidth)
                       cursor:zeph::surfaceCursor(corner)];
        }
      }
      for (const auto y : {0., h - edgeWidth})
        [self addCursorRect:NSMakeRect(edgeWidth, y, NSWidth(body), edgeWidth)
                     cursor:zeph::surfaceCursor(zeph::PointerShape::Vertical)];
    }
  }
  if (!NSIsEmptyRect(frame))
    [self addCursorRect:frame cursor:zeph::surfaceCursor(self.pointerShape)];
}
- (void)placeMarker {
  if (!self.remoteMarker || self.remoteMarker.hidden)
    return;
  auto area = [self viewport];
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  self.remoteMarker.position =
      CGPointMake(area.x + self.remotePoint.x * area.width,
                  area.y + (1 - self.remotePoint.y) * area.height);
  [CATransaction commit];
}
- (void)clearPointer {
  self.remoteMarker.hidden = YES;
  if (self.pointerShape != zeph::PointerShape::Arrow) {
    self.pointerShape = zeph::PointerShape::Arrow;
    [self.window invalidateCursorRectsForView:self];
  }
}
- (void)receivePointer:(NSDictionary *)event {
  if (!self.ready || ![event[@"epoch"] isEqual:self.meta[@"epoch"]] ||
      ![event[@"id"] isEqual:self.meta[@"id"]] ||
      ![event[@"track"] isEqual:self.meta[@"track"]] ||
      ![event[@"geometry"] isEqual:self.meta[@"geometry"]] ||
      ![event[@"inputVersion"] isEqual:self.config[@"inputVersion"]])
    return;
  const bool observing = [self.config[@"paused"] boolValue] ||
                         ![self.config[@"canControl"] boolValue] ||
                         [self.meta[@"restricted"] boolValue];
  const int role = [event[@"shape"] intValue];
  if (!zeph::validPointerShape(role) ||
      observing != bool([event[@"observing"] boolValue]))
    return;
  if (!observing) {
    self.remoteMarker.hidden = YES;
    if (self.pointerShape != zeph::PointerShape(role)) {
      self.pointerShape = zeph::PointerShape(role);
      [self.window invalidateCursorRectsForView:self];
    }
    return;
  }
  const double x = [event[@"x"] doubleValue], y = [event[@"y"] doubleValue];
  if (!event[@"x"] || !event[@"y"] || !zeph::validPointerPosition(x, y))
    return;
  // A colored location marker, not a second interactive mouse arrow.
  if (!self.remoteMarker) {
    self.remoteMarker = [CALayer layer];
    self.remoteMarker.bounds = CGRectMake(0, 0, 13, 13);
    self.remoteMarker.cornerRadius = 6.5;
    self.remoteMarker.borderWidth = 2;
    self.remoteMarker.borderColor = NSColor.whiteColor.CGColor;
    self.remoteMarker.backgroundColor = NSColor.systemBlueColor.CGColor;
    self.remoteMarker.shadowOpacity = .45;
    self.remoteMarker.shadowRadius = 2;
    self.remoteMarker.shadowOffset = CGSizeMake(0, -1);
    [self.layer addSublayer:self.remoteMarker];
  }
  self.remotePoint = NSMakePoint(x, y);
  self.remoteMarker.hidden = NO;
  [self placeMarker];
}
- (NSString *)folderPrompt:(NSString *)kind {
  if ([kind isEqual:@"pickFolder"])
    return word(self.config, @"落点不明，请先打开目标目录", @"放置位置不明，請先開啟目標資料夾", @"Open the destination folder first");
  if ([kind isEqual:@"child"])
    return word(self.config, @"松开以复制到子文件夹", @"放開以複製至子資料夾", @"Drop into subfolder");
  if ([kind isEqual:@"current"])
    return word(self.config, @"松开以复制到当前目录", @"放開以複製至目前資料夾", @"Drop into current folder");
  return word(self.config, @"松开以复制到文件夹", @"放開以複製至資料夾", @"Drop to copy into the folder");
}
- (void)clearDropRow {
  self.hoveredRow = NSZeroRect;
  [self.dropRow removeFromSuperlayer];
  self.dropRow = nil;
}
- (BOOL)overPreviewRow:(NSDictionary *)position {
  if (!self.hoverOperation || NSIsEmptyRect(self.hoveredRow) || !position)
    return NO;
  return NSPointInRect(NSMakePoint([position[@"x"] doubleValue], [position[@"y"] doubleValue]),
                       self.hoveredRow);
}
- (void)setFolderPrompt:(NSString *)kind {
  self.dropInstruction.stringValue = [self folderPrompt:kind];
  const BOOL denied = [kind isEqual:@"pickFolder"];
  if (denied == self.hoverDenied) return;
  self.hoverDenied = denied;
  NSColor *border = denied ? NSColor.systemOrangeColor : NSColor.controlAccentColor;
  NSColor *fill = denied ? [NSColor colorWithSRGBRed:.63 green:.29 blue:.04 alpha:.97]
                         : [NSColor colorWithSRGBRed:.025 green:.31 blue:.81 alpha:.96];
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  self.fileDropHighlight.borderColor = border.CGColor;
  self.fileDropHighlight.backgroundColor = [border colorWithAlphaComponent:.09].CGColor;
  self.dropInstruction.layer.backgroundColor = fill.CGColor;
  [CATransaction commit];
}
- (void)applyDropHint:(NSDictionary *)reply {
  if (!self.fileDropHighlight || !self.hoverLocation || ![self.meta[@"dropPreview"] boolValue] ||
      ![reply[@"serial"] isEqual:@(self.dropSerial)] || ![reply[@"op"] unsignedLongLongValue] ||
      ![self.meta[@"id"] isEqual:reply[@"id"]] || ![self.meta[@"epoch"] isEqual:reply[@"epoch"]] ||
      ![self.meta[@"geometry"] isEqual:reply[@"geometry"]] || ![self.meta[@"track"] isEqual:reply[@"track"]] ||
      ![self.config[@"inputVersion"] isEqual:reply[@"inputVersion"]] ||
      ![self.config[@"viewerGeneration"] isEqual:reply[@"viewerGeneration"]] ||
      [self.config[@"paused"] boolValue] || ![self.config[@"canControl"] boolValue] ||
      (![reply[@"dropInto"] isEqual:@"child"] && ![reply[@"dropInto"] isEqual:@"current"] &&
       ![reply[@"dropInto"] isEqual:@"pickFolder"]))
    return;
  [self setFolderPrompt:reply[@"dropInto"]];
  self.hoverOperation = self.hoverDenied ? nil : reply[@"op"];
  [self clearDropRow];
  NSArray *row = reply[@"row"];
  const auto w = [self.meta[@"width"] doubleValue], h = [self.meta[@"height"] doubleValue];
  if (![reply[@"dropInto"] isEqual:@"child"] || row.count != 4 || w <= 0 || h <= 0)
    return;
  // The Windows row is top-down in capture pixels. Paint into the same
  // letterboxed viewport used by dropLocation, leaving AppKit hit-testing alone.
  const auto x = [row[0] doubleValue] / w, y = [row[1] doubleValue] / h;
  const auto right = [row[2] doubleValue] / w, bottom = [row[3] doubleValue] / h;
  if (!(x >= 0 && y >= 0 && x < right && y < bottom && right <= 1 && bottom <= 1))
    return;
  self.hoveredRow = NSMakeRect(x, y, right - x, bottom - y);
  if (![self overPreviewRow:self.hoverLocation]) {
    [self clearDropRow];
    return;
  }
  const auto area = [self viewport];
  auto mark = [CALayer layer];
  mark.frame = CGRectMake(area.x + x * area.width, area.y + (1. - bottom) * area.height,
                          (right - x) * area.width, (bottom - y) * area.height);
  mark.cornerRadius = 5;
  mark.borderWidth = 1.5;
  mark.borderColor = NSColor.controlAccentColor.CGColor;
  mark.backgroundColor = [NSColor.controlAccentColor colorWithAlphaComponent:.14].CGColor;
  mark.zPosition = 101;
  self.dropRow = mark;
  [self.layer addSublayer:mark];
}
- (void)previewLocation:(NSDictionary *)position {
  if (![self.meta[@"dropPreview"] boolValue] || [self.hoverLocation isEqual:position] ||
      ![self.config[@"canControl"] boolValue])
    return;
  if ([self overPreviewRow:position]) {
    self.hoverLocation = position;
    return;
  }
  [self clearDropRow];
  [self.dropTimer invalidate];
  self.hoverLocation = position;
  if (self.hoverOperation || self.hoverDenied)
    [self setFolderPrompt:nil];
  self.hoverOperation = nil;
  const auto serial = self.dropSerial + 1;
  self.dropSerial = serial;
  __weak Surface *weak = self;
  // One lookup when the pointer settles. Never read filenames or retain
  // the pasteboard while the user is deciding where to release.
  self.dropTimer = [NSTimer timerWithTimeInterval:.18 repeats:NO block:^(NSTimer *timer) {
    Surface *s = weak;
    if (!s || s.dropSerial != serial || !s.ready || !s.fileDropHighlight ||
        ![s.meta[@"dropPreview"] boolValue] || [s.config[@"paused"] boolValue] ||
        ![s.config[@"canControl"] boolValue] || ![s.config[@"windowDrop"] boolValue])
      return;
    emitJSON(@{@"type": @"dropPreview", @"serial": @(serial), @"location": position,
               @"id": s.meta[@"id"], @"epoch": s.meta[@"epoch"], @"geometry": s.meta[@"geometry"],
               @"track": s.meta[@"track"], @"viewerGeneration": s.config[@"viewerGeneration"] ?: @0,
               @"inputVersion": s.config[@"inputVersion"] ?: @0});
  }];
  [NSRunLoop.mainRunLoop addTimer:self.dropTimer forMode:NSRunLoopCommonModes];
}
- (void)clearFileDrop {
  [self clearDropRow];
  [self.dropTimer invalidate];
  self.dropTimer = nil;
  self.hoverDenied = NO;
  self.hoverOperation = nil;
  self.hoverLocation = nil;
  [self.dropInstruction removeFromSuperview];
  self.dropInstruction = nil;
  [self.fileDropHighlight removeFromSuperlayer];
  self.fileDropHighlight = nil;
  self.dropMoveAt = 0;
}
- (NSDictionary *)dropLocation:(id<NSDraggingInfo>)sender {
  const auto p = [self convertPoint:sender.draggingLocation fromView:nil];
  const auto view = [self viewport];
  if (!view.inside(p.x, p.y))
    return nil;
  const auto [x, y] = view.input(p.x, p.y, [self.meta[@"width"] doubleValue],
                                 [self.meta[@"height"] doubleValue]);
  return @{@"x" : @(x), @"y" : @(y)};
}
- (NSDragOperation)fileHover:(id<NSDraggingInfo>)sender {
  if (![self.config[@"canReceiveFiles"] boolValue]) {
    [self clearFileDrop];
    return NSDragOperationNone;
  }
  if (![self.config[@"windowDrop"] boolValue] || [self isDesktop]) {
    [self clearFileDrop];
    return NSDragOperationCopy;
  }
  auto position = [self dropLocation:sender];
  if (!position || [self.meta[@"restricted"] boolValue] || !self.ready ||
      [self.config[@"paused"] boolValue]) {
    [self clearFileDrop];
    return NSDragOperationNone;
  }
  if (!self.fileDropHighlight) {
    auto hint = [CALayer layer];
    hint.frame = CGRectInset(self.bounds, 2, 2);
    hint.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
    hint.cornerRadius = 10;
    hint.borderWidth = 2;
    hint.borderColor = NSColor.controlAccentColor.CGColor;
    hint.backgroundColor = [NSColor.controlAccentColor colorWithAlphaComponent:.09].CGColor;
    hint.zPosition = 100;
    self.fileDropHighlight = hint;
    [self.layer addSublayer:hint];
    if (NSWidth(self.bounds) >= 225 && NSHeight(self.bounds) >= 90) {
      const bool explorer = [self.meta[@"finderDrag"] boolValue] || [self.meta[@"dropPreview"] boolValue];
      NSString *text = explorer
          ? [self folderPrompt:nil]
          : word(self.config, @"松开以发送到此窗口", @"放開以傳送至此視窗", @"Drop to send to this window");
      auto label = [PreeditLabel labelWithString:text];
      label.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
      label.textColor = NSColor.whiteColor;
      label.wantsLayer = YES;
      label.layer.backgroundColor = [NSColor colorWithSRGBRed:.025 green:.31 blue:.81 alpha:.96].CGColor;
      label.layer.cornerRadius = 10;
      label.layer.masksToBounds = YES;
      label.layer.zPosition = 102;
      label.lineBreakMode = NSLineBreakByTruncatingTail;
      label.alignment = NSTextAlignmentCenter;
      [label sizeToFit];
      CGFloat width = NSWidth(label.frame) + 26;
      if (explorer) {
        // Reserve the translated hint width once, so the badge stays
        // anchored when Explorer replies or the pointer changes rows.
        width = MAX(196., width);
        for (NSString *kind in @[@"current", @"child", @"pickFolder"]) {
          const auto size = [[self folderPrompt:kind] sizeWithAttributes:@{NSFontAttributeName: label.font}];
          width = MAX(width, ceil(size.width) + 28);
        }
      }
      label.frame = NSMakeRect(0, 0, MIN(width, NSWidth(self.bounds) - 16), 29);
      self.dropInstruction = label;
      [self addSubview:label];
    }
  }
  const auto now = CACurrentMediaTime();
  [self previewLocation:position];
  if (now - self.dropMoveAt > .05) {
    self.dropMoveAt = now;
    // Keep the instruction in the exposed area, clear of the item being
    // targeted. Finder can cover the rest of the destination window.
    if (self.dropInstruction) {
      const auto point = [self convertPoint:sender.draggingLocation fromView:nil];
      const CGFloat width = NSWidth(self.dropInstruction.frame);
      const auto x = MAX(8., MIN(point.x - width / 2, NSWidth(self.bounds) - width - 8));
      const auto y = point.y < 68 ? point.y + 24 : point.y - 54;
      [self.dropInstruction setFrameOrigin:NSMakePoint(round(x), round(MIN(y, NSHeight(self.bounds) - 37)))];
    }
    [self action:@"move" extras:position];
  }
  return self.hoverDenied ? NSDragOperationNone : NSDragOperationCopy;
}
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender {
  if (self.fileDropHighlight) {
    if (sender.draggingSourceOperationMask & NSDragOperationCopy)
      return [self fileHover:sender];
    [self clearFileDrop];
  }
  return [self draggingEntered:sender];
}
- (void)draggingExited:(id<NSDraggingInfo>)sender { [self clearFileDrop]; }
- (void)draggingEnded:(id<NSDraggingInfo>)sender { [self clearFileDrop]; }
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
  if (!self.ready || !self.meta || [self.config[@"paused"] boolValue] ||
      !(sender.draggingSourceOperationMask & NSDragOperationCopy))
    return NSDragOperationNone;
  NSPasteboard *board = sender.draggingPasteboard;
  NSArray *sensitive = @[
    @"org.nspasteboard.ConcealedType", @"org.nspasteboard.TransientType",
    @"org.nspasteboard.AutoGeneratedType", @"org.zephpane.clipboard.received",
    @"com.agilebits.onepassword"
  ];
  if ([board availableTypeFromArray:sensitive] ||
      board.pasteboardItems.count > 32)
    return NSDragOperationNone;
  for (NSPasteboardItem *entry in board.pasteboardItems)
    if ([entry availableTypeFromArray:sensitive])
      return NSDragOperationNone;
  if ([board.types containsObject:NSPasteboardTypeFileURL])
    return [self fileHover:sender];
  if (board.pasteboardItems.count != 1)
    return NSDragOperationNone;
  if ([board availableTypeFromArray:@[
        NSPasteboardTypePNG, NSPasteboardTypeTIFF
      ]])
    return [self.config[@"dropImage"] boolValue] ? NSDragOperationCopy
                                                 : NSDragOperationNone;
  return [self.config[@"dropText"] boolValue] &&
                 [board.types containsObject:NSPasteboardTypeString]
             ? NSDragOperationCopy
             : NSDragOperationNone;
}
- (BOOL)canSendFilesHere {
  return ![self isDesktop] && self.ready && !self.window.attachedSheet &&
         [self.config[@"canReceiveFiles"] boolValue] && [self.config[@"sendHere"] boolValue] &&
         ![self.config[@"paused"] boolValue] && ![self.meta[@"restricted"] boolValue] &&
         ![self.meta[@"menu"] boolValue] && ![self.meta[@"secureDialog"] boolValue] &&
         ![self.meta[@"activeDialog"] boolValue];
}
- (void)sendFilesHere:(id)sender {
  if (![self canSendFilesHere])
    return;
  NSOpenPanel *picker = [NSOpenPanel openPanel];
  picker.allowsMultipleSelection = YES;
  picker.canChooseFiles = YES;
  picker.canChooseDirectories = YES;
  picker.resolvesAliases = NO;
  picker.prompt = word(self.config, @"发送", @"傳送", @"Send");
  picker.message = [NSString stringWithFormat:word(self.config, @"发送到「%@」",
      @"傳送至「%@」", @"Send to “%@”"), self.window.title];
  NSDictionary *row = self.meta;
  NSNumber *version = self.config[@"inputVersion"];
  NSNumber *generation = self.config[@"viewerGeneration"];
  __weak Surface *weak = self;
  [picker beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse result) {
    if (result != NSModalResponseOK)
      return;
    Surface *view = weak;
    if (!view || !view.window)
      return;
    if (![version isEqual:view.config[@"inputVersion"]] ||
        ![generation isEqual:view.config[@"viewerGeneration"]] ||
        ![row[@"epoch"] isEqual:view.meta[@"epoch"]] || ![row[@"id"] isEqual:view.meta[@"id"]] ||
        ![row[@"track"] isEqual:view.meta[@"track"]] ||
        ![row[@"geometry"] isEqual:view.meta[@"geometry"]] ||
        ![row[@"title"] isEqual:view.meta[@"title"]] || !view.ready ||
        ![view.config[@"windowDrop"] boolValue] || [view.meta[@"restricted"] boolValue] ||
        [view.config[@"paused"] boolValue]) {
      [view showFeedback:word(view.config, @"目标窗口已变化，请重新选择文件",
          @"目標視窗已變更，請重新選擇檔案", @"The destination changed. Select the files again.")];
      return;
    }
    if (![view submitFiles:picker.URLs at:@{@"x": @0.5, @"y": @0.5, @"currentFolder": @YES}])
      [view showFeedback:word(view.config, @"请一次选择不超过 32 个本机文件或文件夹",
          @"一次最多選擇 32 個本機檔案或資料夾", @"Choose up to 32 local files or folders.")];
  }];
}
- (BOOL)prepareForDragOperation:(id<NSDraggingInfo>)sender {
  // AppKit asks again at mouse-up. Never trust a cached hover after a
  // change of target, permission or pasteboard contents.
  const bool highlighted = self.fileDropHighlight != nil;
  if ([self draggingEntered:sender] == NSDragOperationCopy)
    return YES;
  const bool denied = self.hoverDenied;
  [self clearFileDrop];
  if (denied)
    [self showFeedback:[self folderPrompt:@"pickFolder"]];
  else if (highlighted)
    [self showFeedback:word(self.config, @"窗口或权限已变化，请重新拖入",
        @"視窗或權限已變更，請重新拖入", @"The window or access changed. Drag again.")];
  return NO;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
  const auto action = [self draggingEntered:sender];
  NSMutableDictionary *releasedAt = action == NSDragOperationCopy && self.fileDropHighlight
      ? [[self dropLocation:sender] mutableCopy] : nil;
  if (self.hoverOperation && [releasedAt isEqual:self.hoverLocation])
    releasedAt[@"previewOp"] = self.hoverOperation;
  [self clearFileDrop];
  if (action != NSDragOperationCopy)
    return NO;
  NSPasteboard *board = sender.draggingPasteboard;
  if (![board.types containsObject:NSPasteboardTypeFileURL]) {
    NSString *type = [board
        availableTypeFromArray:@[ NSPasteboardTypePNG, NSPasteboardTypeTIFF ]];
    NSString *value = nil;
    if (type) {
      auto bytes = [board dataForType:type];
      if (!bytes.length || bytes.length > 12 * 1024 * 1024)
        return NO;
      value = [bytes base64EncodedStringWithOptions:0];
    } else {
      value = [board stringForType:NSPasteboardTypeString];
      if (!value.length ||
          [value lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 1024 * 1024)
        return NO;
    }
    emitJSON(@{
      @"type" : @"dropContent",
      @"kind" : (type ? @"image" : @"text"),
      @"value" : value,
      @"id" : self.meta[@"id"],
      @"epoch" : self.meta[@"epoch"],
      @"geometry" : self.meta[@"geometry"],
      @"track" : self.meta[@"track"],
      @"viewerGeneration" : self.config[@"viewerGeneration"] ?: @0,
      @"inputVersion" : self.config[@"inputVersion"] ?: @0
    });
    return YES;
  }
  NSArray<NSURL *> *urls = [sender.draggingPasteboard
      readObjectsForClasses:@[ NSURL.class ]
                    options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
  if (!urls.count || urls.count > 32 || urls.count != board.pasteboardItems.count) {
    [self showFeedback:word(self.config, @"无法读取拖入的文件，请先下载至本机",
        @"無法讀取拖入的檔案，請先下載至本機", @"Download the files to this Mac before dragging.")];
    return NO;
  }
  self.lastDropPoint = [self convertPoint:sender.draggingLocation fromView:nil];
  self.lastDropTime = CACurrentMediaTime();
  if ([self submitFiles:urls at:releasedAt])
    return YES;
  [self showFeedback:word(self.config, @"无法读取文件位置，请选择本机文件后重试",
      @"無法讀取檔案位置，請選擇本機檔案後重試", @"Choose local files and try again.")];
  return NO;
}
- (BOOL)submitFiles:(NSArray<NSURL *> *)urls at:(NSDictionary *)location {
  if (!urls.count || urls.count > 32)
    return NO;
  NSMutableArray *values = [NSMutableArray array];
  NSUInteger total = 0;
  for (NSURL *url in urls) {
    NSString *value = url.filePathURL.absoluteString;
    if (!url.fileURL || !value.length || value.length > 12288)
      return NO;
    total += value.length;
    if (total > 128 * 1024)
      return NO;
    [values addObject:value];
  }
  // The hover path is throttled. Deliver the final cursor point even if
  // mouse-up landed inside the last 50 ms, before asking Shell to drop.
  if (location && ![location[@"currentFolder"] boolValue] &&
      [self.config[@"windowDrop"] boolValue] && ![self isDesktop])
    [self action:@"move" extras:location];
  emitJSON(@{
    @"type" : @"dropFiles",
    @"urls" : values,
    @"location" : location ?: @{},
    @"id" : self.meta[@"id"],
    @"epoch" : self.meta[@"epoch"],
    @"geometry" : self.meta[@"geometry"],
    @"viewerGeneration" : self.config[@"viewerGeneration"] ?: @0,
    @"inputVersion" : self.config[@"inputVersion"] ?: @0,
    @"track" : self.meta[@"track"]
  });
  return YES;
}
- (BOOL)acceptsFirstResponder {
  return YES;
}
- (BOOL)acceptsFirstMouse:(NSEvent *)e {
  return YES;
}
- (NSView *)hitTest:(NSPoint)point {
  // Status text is informational. It must not eat a local window drag.
  NSView *hit = [super hitTest:point];
  return hit && hit == self.waiting ? self : hit;
}
- (CGFloat)canvasHeight {
  return MAX(1., NSHeight(self.bounds) - (self.desktopBanner && !self.desktopBanner.hidden ? 26 : 0));
}
- (CGFloat)desktopZoom {
  if (!self.desktopPixels)
    return self.zoom;
  return zeph::pixelZoom([self.meta[@"width"] doubleValue], [self.meta[@"height"] doubleValue],
                          NSWidth(self.bounds), [self canvasHeight],
                          MAX(1., self.window.backingScaleFactor));
}
- (zeph::Viewport)viewport {
  const bool desktop = [self isDesktop];
  const double w = [self.meta[@"width"] doubleValue], h = [self.meta[@"height"] doubleValue];
  const auto area = zeph::contain(w, h, NSWidth(self.bounds), [self canvasHeight],
                                  desktop ? [self desktopZoom] : 1., self.pan.x, self.pan.y);
  if (desktop && !self.desktopPixels)
    return area;
  const auto backing = MAX(1., self.window.backingScaleFactor);
  return zeph::alignedViewport(area, backing, w, h);
}
- (void)viewDidChangeEffectiveAppearance {
  [super viewDidChangeEffectiveAppearance];
  if (self.tools)
    [self styleChromeAppearance];
}
- (void)viewDidChangeBackingProperties {
  [super viewDidChangeBackingProperties];
  self.needsLayout = YES;
  if (self.planes.pq)
    [self drawPlanes:self.planes];
}
- (BOOL)hasImage {
  return self.pixels.contents != nil || self.planes != nil;
}
- (BOOL)drawPlanes:(ZPVideoPlanes *)image {
  const bool edr = image.pq && ![self.config[@"hdrMode"] isEqual:@"off"] &&
      self.window.screen.maximumPotentialExtendedDynamicRangeColorComponentValue > 1.0;
  const bool replace = !self.videoLayer || edr != self.edrShown;
  CAMetalLayer *layer = replace ? [CAMetalLayer layer] : self.videoLayer;
  if (replace) {
    layer.frame = self.pixels.bounds;
    layer.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
  }
  if (!zeph::metal::display(layer, image, edr, [self.meta[@"width"] intValue],
                            [self.meta[@"height"] intValue], !self.ready || self.resizeCover))
    return NO;
  if (replace) {
    [self.videoLayer removeFromSuperlayer];
    self.videoLayer = layer;
    [self.pixels addSublayer:layer];
  }
  self.edrShown = edr;
  self.planes = image;
  self.pixels.contents = nil;
  return YES;
}
- (BOOL)offersAX {
  return [self.config[@"axEnabled"] boolValue] &&
         [self.meta[@"inspectable"] boolValue] && ![self isDesktop] &&
         self.ready && self.window.visible && !self.window.miniaturized;
}
- (BOOL)axPending {
  return ax.pending();
}
- (NSUInteger)axSerial {
  return ax.serial();
}
- (void)retirePublished {
  for (RemoteElement *e in self.controls.allValues) {
    e.surface = nil;
    e.node = nil;
    e.accessibilityEnabled = NO;
    e.accessibilityIdentifier = nil;
    e.accessibilityLabel = nil;
    e.accessibilityChildren = @[];
  }
  self.controls = nil;
  self.controlRoots = nil;
}
- (void)discardNodes {
  // Replies already in the pipe must never repopulate a retired tree.
  ax.revoke();
  [self.axTimer invalidate];
  self.axTimer = nil;
  [self retirePublished];
}
- (NSRect)elementFrame:(NSDictionary *)node {
  if (!node || ![self offersAX] || self.controls[node[@"element"]].node != node)
    return NSZeroRect;
  auto viewport = [self viewport];
  double xScale = viewport.width / MAX(1., [self.meta[@"width"] doubleValue]);
  double yScale = viewport.height / MAX(1., [self.meta[@"height"] doubleValue]);
  NSRect area = NSMakeRect(
      viewport.x + xScale * [node[@"x"] doubleValue],
      viewport.y + viewport.height -
          yScale * ([node[@"y"] doubleValue] + [node[@"height"] doubleValue]),
      xScale * [node[@"width"] doubleValue],
      yScale * [node[@"height"] doubleValue]);
  return [self.window
      convertRectToScreen:[self
                              convertRect:NSIntersectionRect(self.bounds, area)
                                   toView:nil]];
}
static zeph::AccessibilityRefresh::Kind queryKind(NSString *action) {
  using Kind = zeph::AccessibilityRefresh::Kind;
  return [action isEqual:@"tree"]    ? Kind::Tree
         : [action isEqual:@"caret"] ? Kind::Caret
                                     : Kind::Action;
}
- (BOOL)sendAX:(NSDictionary *)request {
  if (![self offersAX])
    return NO;
  const auto kind = queryKind(request[@"action"]);
  auto token = ax.start(kind, CACurrentMediaTime());
  if (!token)
    return NO;
  if (!ax.published())
    [self retirePublished];
  emitJSON(@{
    @"type" : @"accessibility",
    @"query" : @(token),
    @"request" : request,
    @"id" : self.meta[@"id"],
    @"geometry" : self.meta[@"geometry"],
    @"track" : self.meta[@"track"],
    @"epoch" : self.meta[@"epoch"],
    @"viewerGeneration" : self.config[@"viewerGeneration"] ?: @0,
    @"inputVersion" : self.config[@"inputVersion"] ?: @0
  });
  return YES;
}
- (BOOL)allowsNode:(NSDictionary *)node {
  return node && [self offersAX] && [self.config[@"axInput"] boolValue] &&
         ![self.config[@"paused"] boolValue] && [node[@"enabled"] boolValue] &&
         self.controls[node[@"element"]].node == node &&
         ax.actionable(CACurrentMediaTime());
}
- (BOOL)performOnNode:(NSDictionary *)node
               action:(NSString *)action
                value:(NSString *)value {
  if (![self allowsNode:node] || ![node[@"actions"] containsObject:action] ||
      value.length > 4096)
    return NO;
  NSMutableDictionary *req =
      [@{@"element" : node[@"element"], @"action" : action} mutableCopy];
  if (value)
    req[@"text"] = value;
  ax.observe(CACurrentMediaTime());
  return [self sendAX:req];
}
- (void)scheduleAX:(CFTimeInterval)delay {
  [self.axTimer invalidate];
  __weak Surface *weak = self;
  self.axTimer =
      [NSTimer timerWithTimeInterval:delay
                             repeats:NO
                               block:^(NSTimer *timer) {
                                 Surface *surface = weak;
                                 if (!surface || surface.axTimer != timer)
                                   return;
                                 surface.axTimer = nil;
                                 if (surface->ax.observed(CACurrentMediaTime()))
                                   [surface refreshAX];
                               }];
  [NSRunLoop.mainRunLoop addTimer:self.axTimer forMode:NSRunLoopCommonModes];
}
- (void)invalidateAX {
  // Invalidate on local dispatch as well as on receipt. Never serve the
  // preceding value during a round trip. Video and hover are not inputs.
  const auto now = CACurrentMediaTime();
  if (!ax.observed(now) && !self.controlRoots && !self.axPending &&
      !self.axTimer)
    return;
  BOOL published = self.controlRoots != nil;
  [self.axTimer invalidate];
  self.axTimer = nil;
  [self retirePublished];
  if (ax.invalidate(now) && [self offersAX])
    [self scheduleAX:.08];
  if (published)
    NSAccessibilityPostNotification(self,
                                    NSAccessibilityLayoutChangedNotification);
}
- (void)refreshAX {
  if (![self offersAX] || self.axTimer)
    return;
  const auto now = CACurrentMediaTime();
  if (ax.expired(now)) {
    ax.invalidate(now);
    [self retirePublished];
  }
  if (!ax.shouldRead(now))
    return;
  [self sendAX:@{@"action" : @"tree", @"depth" : @10, @"limit" : @160}];
}
- (BOOL)isAccessibilityElement {
  return YES;
}
- (NSAccessibilityRole)accessibilityRole {
  return NSAccessibilityGroupRole;
}
- (NSString *)accessibilityLabel {
  return self.window.title;
}
- (NSArray *)accessibilityChildren {
  if ([self isDesktop]) {
    if (self.commandPopup)
      return NSAccessibilityUnignoredChildren(@[self.commandPopup]);
    NSMutableArray *visible = [NSMutableArray array];
    if (self.desktopBanner && !self.desktopBanner.hidden)
      [visible addObject:self.desktopBanner];
    if (self.floating && !self.floating.hidden)
      [visible addObjectsFromArray:NSAccessibilityUnignoredChildren(self.buttons.subviews)];
    return visible;
  }
  if (![self offersAX])
    return @[];
  ax.observe(CACurrentMediaTime());
  [self refreshAX];
  NSArray *children = self.controlRoots ?: @[];
  return readyDrag ? [children arrayByAddingObject:readyDrag] : children;
}
- (void)receiveAX:(NSDictionary *)j {
  if (![j[@"query"] isEqual:@(self.axSerial)] ||
      ![self.meta[@"track"] isEqual:j[@"track"]] ||
      ![self.meta[@"geometry"] isEqual:j[@"geometry"]] ||
      ![self.meta[@"epoch"] isEqual:j[@"epoch"]] ||
      !ax.accept(self.axSerial, queryKind(j[@"action"]), CACurrentMediaTime()))
    return;
  if (![self offersAX]) {
    [self discardNodes];
    return;
  }
  NSDictionary *result = j[@"result"];
  if ([j[@"action"] isEqual:@"caret"]) {
    NSDictionary *caret = result[@"caret"];
    if ([result[@"ok"] boolValue] && caret) {
      auto f = [self viewport];
      self.caret = NSMakePoint(
          f.x + [caret[@"x"] doubleValue] * f.width /
                    MAX(1., [self.meta[@"width"] doubleValue]),
          f.y + f.height -
              ([caret[@"y"] doubleValue] + [caret[@"height"] doubleValue]) *
                  f.height / MAX(1., [self.meta[@"height"] doubleValue]));
      [self positionPreedit];
      [self.inputContext invalidateCharacterCoordinates];
    }
    return;
  }
  if (![j[@"action"] isEqual:@"tree"]) {
    [self invalidateAX];
    return;
  }
  if (![result[@"ok"] boolValue]) {
    [self retirePublished];
    const auto delay = ax.readFailure([result[@"error"] isEqual:@"busy"],
                                      CACurrentMediaTime());
    if (delay)
      [self scheduleAX:delay];
    return;
  }
  NSMutableDictionary *nodes = [NSMutableDictionary dictionary];
  NSMutableArray *roots = [NSMutableArray array];
  for (NSDictionary *row in result[@"nodes"]) {
    NSString *token = row[@"element"];
    if (![token isKindOfClass:NSString.class] || token.length != 64 ||
        nodes[token] || nodes.count >= 256)
      continue;
    NSString *name = row[@"name"];
    if (!name.length)
      name = row[@"automationId"];
    RemoteElement *parent = nodes[row[@"parent"] ?: @""];
    RemoteElement *element =
        [RemoteElement accessibilityElementWithRole:macRole(row[@"role"] ?: @"")
                                              frame:NSZeroRect
                                              label:name ?: @""
                                             parent:parent ?: self];
    element.node = row;
    element.surface = self;
    element.accessibilityEnabled = [row[@"enabled"] boolValue];
    element.accessibilityIdentifier = row[@"automationId"];
    if (parent)
      [parent accessibilityAddChildElement:element];
    else
      [roots addObject:element];
    nodes[token] = element;
  }
  [self retirePublished];
  self.controls = nodes;
  self.controlRoots = roots;
  ax.publish(CACurrentMediaTime());
  id hint = result[@"refreshActionsMs"];
  if ([hint isKindOfClass:NSNumber.class] && [hint integerValue] > 0 &&
      [hint integerValue] <= 30000 && [self.config[@"axInput"] boolValue] &&
      ![self.config[@"paused"] boolValue]) {
    const auto query = self.axSerial;
    const auto delay = MAX(250, [hint integerValue] + 30);
    __weak Surface *weak = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, delay * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                     Surface *s = weak;
                     if (![s offersAX] || ![s.config[@"axInput"] boolValue] ||
                         [s.config[@"paused"] boolValue])
                       return;
                     if (s->ax.refreshActions(query, CACurrentMediaTime()))
                       [s refreshAX];
                   });
  }
  NSAccessibilityPostNotification(self,
                                  NSAccessibilityLayoutChangedNotification);
}

- (BOOL)isPopupSurface {
  return [self.meta[@"menu"] boolValue] ||
         [self.meta[@"owner"] longLongValue] != 0;
}
- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (self.tracking)
    [self removeTrackingArea:self.tracking];
  const BOOL isPopup = [self isPopupSurface];
  self.tracking = [[NSTrackingArea alloc]
      initWithRect:NSZeroRect
           options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
                   (isPopup ? NSTrackingActiveInActiveApp
                            : NSTrackingActiveInKeyWindow) |
                   NSTrackingInVisibleRect
             owner:self
          userInfo:nil];
  [self addTrackingArea:self.tracking];
}
- (void)removeResizeCover {
  if (!self.resizeCover)
    return;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  self.resizeCover.contents = nil;
  [self.resizeCover removeFromSuperlayer];
  self.resizeCover = nil;
  self.pixels.hidden = NO;
  [CATransaction commit];
}
- (BOOL)isOwnedFlyout {
  return [self.meta[@"menu"] boolValue] ||
         ([self.meta[@"owner"] longLongValue] != 0 &&
          ![self.meta[@"systemDialog"] boolValue] &&
          ![self.meta[@"activeDialog"] boolValue]);
}
- (void)layoutResizeCover {
  // A real window move, viewport zoom or full-screen transition never
  // requires a new Windows size. Do not cover any of those operations.
  // Owned flyouts keep their crisp alpha-masked previous frame during
  // Windows XAML layout resizes instead of showing an unmasked blurred cover.
  const bool resizing = self.edges || self.inLiveResize || self.issued.width ||
                        self.desired.width || (!self.ready && !holdingTrack);
  if (!resizing || ![self hasImage] || [self isDesktop] || [self isOwnedFlyout] ||
      self.changingSpace || self.window.styleMask & NSWindowStyleMaskFullScreen ||
      ![self.config[@"canControl"] boolValue] ||
      [self.config[@"paused"] boolValue] || [self.meta[@"restricted"] boolValue]) {
    [self removeResizeCover];
    return;
  }
  if (!self.resizeCover) {
    id source = self.pixels.contents;
    if (self.planes) {
      auto data = [self.planes sdr];
      source = prepareLayerFrame(static_cast<const uint8_t *>(data.bytes), data.length,
                                 self.planes.width, self.planes.height);
    }
    auto image = zeph::layerImage(source);
    auto preview = zeph::makeResizePreview(image);
    CGImageRelease(image);
    if (!preview)
      return;
    self.resizeCover = [CALayer layer];
    self.resizeCover.contents = (__bridge id)preview;
    CGImageRelease(preview);
    self.resizeCover.contentsGravity = kCAGravityResizeAspectFill;
    self.resizeCover.masksToBounds = YES;
    self.resizeCover.cornerRadius = 8;
    self.resizeCover.cornerCurve = kCACornerCurveContinuous;
    [self.videoView.layer insertSublayer:self.resizeCover above:self.pixels];
    self.pixels.hidden = YES;
  }
  self.resizeCover.frame = self.bounds;
}
- (void)styleSurface {
  [self layoutResizeCover];
  if ([self isDesktop] || ![self hasImage]) {
    self.pixels.mask = nil;
    self.pixels.cornerRadius = 0;
    self.pixels.masksToBounds = NO;
  }
  if (!self.ready && ![self hasImage] && !pendingPanel &&
      ![self.config[@"secureDesktop"] boolValue]) {
    self.layer.backgroundColor = NSColor.windowBackgroundColor.CGColor;
    self.waiting.textColor = NSColor.secondaryLabelColor;
    self.waiting.drawsBackground = NO;
    return;
  }
  self.waiting.textColor = NSColor.whiteColor;
  if ([self isDesktop]) {
    self.layer.backgroundColor = NSColor.blackColor.CGColor;
    return;
  }
  if (pendingPanel && !self.ready && ![self hasImage]) {
    // Briefly reserve an owned flyout's actual hit region. An empty or
    // ordered-out window could pass a click through to the editor beneath.
    self.layer.backgroundColor =
        [NSColor.windowBackgroundColor colorWithAlphaComponent:.12].CGColor;
    return;
  }
  if (self.resizeCover || (!self.ready && [self hasImage])) {
    self.layer.backgroundColor = NSColor.clearColor.CGColor;
    return;
  }
  // No previous frame or a failed thumbnail allocation.
  if (!self.ready || self.edges || self.inLiveResize || self.desired.width ||
      self.issued.width) {
    self.layer.backgroundColor =
        [self hasImage] ? NSColor.windowBackgroundColor.CGColor
                             : [NSColor colorWithWhite:.17 alpha:1].CGColor;
    return;
  }
  self.layer.backgroundColor = NSColor.clearColor.CGColor;
  NSString *encoded = self.meta[@"frameInsets"] ?: self.meta[@"cornerInsets"];
  const int w = [self.meta[@"width"] intValue],
            h = [self.meta[@"height"] intValue];
  CGRect bounds = self.pixels.bounds;
  if (CGRectIsEmpty(bounds))
    return;
  if (![encoded isKindOfClass:NSString.class] ||
      encoded.length > zeph::WindowCorners::maxLength)
    encoded = nil;
  const bool round = ![self.meta[@"menu"] boolValue] && ![self.meta[@"owner"] longLongValue] &&
      ![self.meta[@"secureDialog"] boolValue] && ![self.meta[@"systemDialog"] boolValue] &&
      !(self.window.styleMask & NSWindowStyleMaskFullScreen);
  // Reuse the precise alpha mask across layout / focus / cursor updates.
  const CGFloat backing = MAX(1., self.window.backingScaleFactor);
  NSString *key = encoded.length
      ? [NSString stringWithFormat:@"%dx%d/%d/%@", w, h, int(round), encoded] : nil;
  if (key && [self.pixels.mask.name isEqual:key] &&
      CGRectEqualToRect(self.pixels.mask.frame, bounds) &&
      self.pixels.mask.contentsScale == backing)
    return;
  const auto corners =
      zeph::WindowCorners::decode(encoded.UTF8String ?: "", w, h);
  if (corners.empty()) {
    // When Windows supplies a rectangular or HDR texture, keep the native
    // Mac window silhouette. Never apply it to menus or real full screen.
    self.pixels.mask = nil;
    self.pixels.cornerCurve = kCACornerCurveContinuous;
    self.pixels.cornerRadius = round ? MIN(9., MIN(bounds.size.width, bounds.size.height) / 6.) : 0;
    self.pixels.masksToBounds = round;
    return;
  }
  self.pixels.cornerRadius = 0;
  self.pixels.masksToBounds = NO;
  const CGFloat sx = CGRectGetWidth(bounds) / w,
                sy = CGRectGetHeight(bounds) / h;
  CGMutablePathRef path = CGPathCreateMutable();
  // Only mask the texture. Keeping the entire viewport preserves the
  // captured pixel origin for mouse events and child popup positions.
  const auto [left, top, right, bottom] = corners.insets();
  const auto inner = CGRectMake(left * sx, bottom * sy, (w - left - right) * sx,
                                (h - top - bottom) * sy);
  bool hasCuts = false;
  corners.visit(w, h, [&](int x, int y, int count) {
    hasCuts = true;
    CGPathAddRect(path, nullptr,
                  CGRectMake(x * sx, (h - y - 1) * sy, count * sx, sy));
  });
  // A rectangular window can still have a transparent shadow. Apply the
  // same local radius at the visible boundary. Actual alpha corners and
  // owned menus retain the measured shape without a second crop.
  if (round && !hasCuts) {
    const auto radius = MIN(9., MIN(inner.size.width, inner.size.height) / 6.);
    CGPathAddRoundedRect(path, nullptr, inner, radius, radius);
  } else {
    CGPathAddRect(path, nullptr, inner);
  }
  CAShapeLayer *mask = [CAShapeLayer layer];
  mask.frame = bounds;
  mask.name = key;
  mask.contentsScale = backing;
  mask.fillRule = kCAFillRuleEvenOdd;
  mask.path = path;
  CGPathRelease(path);
  self.pixels.mask = mask;
}
- (void)layout {
  [super layout];
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  auto visible = [self viewport];
  self.pixels.frame =
      NSMakeRect(visible.x, visible.y, visible.width, visible.height);
  if (![self isDesktop] || self.desktopPixels) {
    const auto backing = MAX(1., self.window.backingScaleFactor);
    // The mapped rectangle already maintains aspect. Applying a second
    // aspect fit to a codec-aligned frame can blur text along one edge.
    self.pixels.contentsGravity = kCAGravityResize;
    self.pixels.contentsScale = backing;
    self.pixels.magnificationFilter =
        zeph::crispPixels(visible, backing, framePixelWidth, framePixelHeight)
            ? kCAFilterNearest : kCAFilterLinear;
  } else {
    self.pixels.contentsGravity = kCAGravityResizeAspect;
    self.pixels.contentsScale = 1.;
    self.pixels.magnificationFilter = kCAFilterLinear;
  }
  self.layer.masksToBounds = YES;
  [self styleSurface];
  [self placeMarker];
  [self placeTools];
  [CATransaction commit];
  [self positionPreedit];
  [self.waiting sizeToFit];
  self.waiting.frameSize = NSMakeSize(
      MIN(NSWidth(self.waiting.frame), MAX(1., NSWidth(self.bounds) - 24)),
      NSHeight(self.waiting.frame));
  [self.waiting setFrameOrigin:NSMakePoint(12, 12)];
  if (self.retryVideoButton && !self.retryVideoButton.hidden) {
    [self.retryVideoButton sizeToFit];
    [self.retryVideoButton setFrameOrigin:NSMakePoint(10, NSMaxY(self.waiting.frame) + 5)];
  }
}
- (zeph::PointerTrace)clickTrace:(BOOL)down {
  if (!zeph::PointerTrace::enabled())
    return {};
  return {[self.meta[@"epoch"] unsignedLongLongValue],
          [self.meta[@"id"] unsignedLongLongValue],
          [self.meta[@"track"] unsignedLongLongValue],
          [self.meta[@"geometry"] unsignedLongLongValue],
          [self.config[@"inputVersion"] unsignedLongLongValue],
          self.gesture,
          0,
          bool(down)};
}
- (void)action:(NSString *)name extras:(NSDictionary *)extras {
  if (deferredHover && ![name isEqual:@"move"])
    [self cancelHover];
  if (pendingPaste && ![name isEqual:@"move"] && ![name isEqual:@"up"])
    [self cancelPendingPaste];
  const bool take = [name isEqual:@"retake"] && [self.config[@"canRetake"] boolValue];
  if (!self.ready || (([self.meta[@"restricted"] boolValue] ||
                       ([self.config[@"paused"] boolValue] && !take) ||
                       ![self.config[@"canControl"] boolValue]) &&
                      ![name isEqual:@"blur"]))
    return;
  NSMutableDictionary *j = [@{
    @"action" : name,
    @"id" : self.meta[@"id"],
    @"track" : self.meta[@"track"],
    @"geometry" : self.meta[@"geometry"],
    @"epoch" : self.meta[@"epoch"]
  } mutableCopy];
  j[@"inputVersion"] = self.config[@"inputVersion"] ?: @0;
  j[@"viewerGeneration"] = self.config[@"viewerGeneration"] ?: @0;
  [j addEntriesFromDictionary:extras];
  if (([name isEqual:@"down"] || [name isEqual:@"up"]) &&
      ![extras[@"button"] unsignedIntValue] &&
      [extras[@"gesture"] unsignedLongLongValue] &&
      zeph::PointerTrace::enabled()) {
    const auto trace = [self clickTrace:[name isEqual:@"down"]];
    trace.record("dispatch");
    if (!trace.down)
      nextLayer = trace;
  }
  emitJSON(j);
  if ([name isEqual:@"down"] || [name isEqual:@"up"] ||
      [name isEqual:@"text"] || [name isEqual:@"key"] ||
      [name isEqual:@"wheel"] || [name isEqual:@"zoom"])
    [self invalidateAX];
}
- (BOOL)isDesktop {
  return [self.meta[@"app"] length] == 0;
}
- (void)cancelComposition {
  // A pause or a mode change resets all surfaces. Do not instantiate a
  // text input context for every background window. A local key can still
  // be pending before the first marked string (for example, a dead key).
  const BOOL discard = self.usedLocalIME || self.marked != nil;
  self.usedLocalIME = NO;
  [self unmarkText];
  self.caretAt = 0;
  if (discard)
    [self.inputContext discardMarkedText];
}
- (void)discardGestures {
  [self cancelHover];
  zoomAnchor = {};
  self.localPinch = NO;
  self.pinch = self.wheelX = self.wheelY = 0;
  self.waitForScrollStart = self.waitForPinchStart = YES;
}
- (BOOL)awaitingInputTarget {
  return [self.config[@"clickToResume"] boolValue] ||
         [self.config[@"paused"] boolValue] ||
         ![self.config[@"canControl"] boolValue];
}
- (void)dismissReadyDrag {
  waitingForSelection = 0;
  [readyDrag removeFromSuperview];
  readyDrag = nil;
}
- (void)clearInteraction {
  [self.commandPopup dismiss];
  [self dismissReadyDrag];
  finderOffer = nil;
  outsideDrag = nil;
  [self cancelPendingPaste];
  self.afterPress = nil;
  self.afterChord = nil;
  deskKey = DeskKey::Default;
  retaking = false;
  [self refreshControl];
  if (self.tools) [self refreshToolbar];
  [self.held removeAllObjects];
  [pressedCodes removeAllIndexes];
  self.pendingFocus = NO;
  self.pressedButtons = 0;
  captionRequest = {};
  nextLayer = {};
  ++_gesture;
  self.localDrag = NO;
  self.panning = NO;
  self.edges = 0;
  [self discardGestures];
  [self cancelComposition];
}
- (void)expireResizeHold {
  holdingTrack = false;
  ++_holdToken;
  [self removeResizeCover];
  if (!self.ready && [self hasImage]) {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    self.pixels.contents = nil;
    [self.videoLayer removeFromSuperlayer];
    self.videoLayer = nil;
    self.planes = nil;
    self.edrShown = NO;
    self.needsLayout = YES;
    self.waiting.hidden = NO;
    [CATransaction commit];
  }
}
- (void)endPanelWait {
  if (!pendingPanel)
    return;
  pendingPanel = false;
  if (restorePanelShadow)
    self.window.hasShadow = YES;
  self.waiting.hidden = self.ready;
  self.needsLayout = YES;
}
- (void)beginPanelWait {
  // One chance per new owned surface. A repeated metadata notification
  // cannot postpone the loading or capture-paused indication indefinitely.
  pendingPanel = true;
  restorePanelShadow = self.window.hasShadow;
  self.window.hasShadow = NO;
  self.waiting.hidden = YES;
  self.needsLayout = YES;
  [self layoutSubtreeIfNeeded];
  __weak Surface *weak = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 180 * NSEC_PER_MSEC),
                 dispatch_get_main_queue(), ^{
                   [weak endPanelWait];
                 });
}
- (void)refreshNoticeForKey:(BOOL)key {
  if (!self.ready)
    return;
  const BOOL restricted = [self.meta[@"restricted"] boolValue];
  const BOOL slow = [self.config[@"linkPaused"] boolValue];
  const BOOL canControl = [self.config[@"canControl"] boolValue];
  const BOOL paused = [self.config[@"paused"] boolValue];
  const BOOL viewOnly = ![self isDesktop] && !canControl;
  // The desktop has a control bar. In fusion only annotate the key window,
  // without covering every document when the Windows user takes over.
  const BOOL held = key && ![self isDesktop] && canControl && paused;
  const BOOL reselect = key && [self.config[@"clickToResume"] boolValue] &&
                        canControl && !paused;
  const BOOL showPaste = key && (pasteProblem || (pendingPaste &&
                         CACurrentMediaTime() - pasteStarted > 0.18));
  self.waiting.hidden = !restricted && !slow && !viewOnly && !reselect && !held && !showPaste;
  self.waiting.drawsBackground = !self.waiting.hidden;
  if (!self.waiting.hidden) {
    if (restricted)
      self.waiting.stringValue =
          word(self.config, @" 仅查看 · Windows 窗口权限较高 ",
               @" 僅檢視 · Windows 視窗權限較高 ",
               @" View only · Higher Windows privileges ");
    else if (slow && [self.config[@"desktopReturned"] boolValue])
      self.waiting.stringValue =
          word(self.config, @" 桌面已恢复 · 正在核对连接 ",
               @" 桌面已恢復 · 正在核對連線 ",
               @" Desktop restored · Checking connection ");
    else if (slow)
      self.waiting.stringValue =
          word(self.config, @" 控制响应超时 · 输入已暂停 ",
               @" 控制回應逾時 · 輸入已暫停 ", @" Control timeout · Input paused ");
    else if (held && [self.config[@"manual"] boolValue])
      self.waiting.stringValue =
          word(self.config, @" Windows 已手动暂停控制 ",
               @" Windows 已手動暫停控制 ", @" Control paused on Windows ");
    else if (held && [self.config[@"inputHeld"] boolValue])
      self.waiting.stringValue =
          word(self.config, @" 已暂停操作 · 从菜单栏恢复 ",
               @" 已暫停操作 · 從選單列恢復 ", @" Input paused · Resume from the menu bar ");
    else if (held && [self.config[@"canRetake"] boolValue])
      self.waiting.stringValue =
          word(self.config, @" Windows 本机优先 · 点击窗口接管 ",
               @" Windows 本機優先 · 點選視窗接管 ",
               @" Windows has control · Click to take over ");
    else if (held)
      self.waiting.stringValue =
          word(self.config, @" Windows 本机优先 · 远程输入已暂停 ",
               @" Windows 本機優先 · 遠端輸入已暫停 ",
               @" Local control on Windows · Remote input paused ");
    else if (reselect && [self.config[@"desktopRefusal"] isEqual:@"restricted"])
      self.waiting.stringValue =
          word(self.config, @" 管理员窗口仅可查看 · 请点选普通窗口 ",
               @" 系統管理員視窗僅能檢視 · 請點選一般視窗 ",
               @" Admin window is view only · Click a standard window ");
    else if (reselect && [self.config[@"desktopRefusal"] isEqual:@"return-target"])
      self.waiting.stringValue =
          word(self.config, @" 无法确认窗口权限 · 请点选普通窗口 ",
               @" 無法確認視窗權限 · 請點選一般視窗 ",
               @" Window permissions unknown · Click a standard window ");
    else if (reselect && [self.config[@"desktopReturned"] boolValue])
      self.waiting.stringValue =
          word(self.config, @" 桌面已恢复 · 点击目标后继续输入 ",
               @" 桌面已恢復 · 點選目標後繼續輸入 ",
               @" Desktop restored · Click your target to resume typing ");
    else if (reselect && [self.config[@"refreshing"] boolValue])
      self.waiting.stringValue =
          word(self.config, @" 正在更新画面 ", @" 正在更新畫面 ", @" Updating picture ");
    else if (reselect && [self.config[@"localHandoff"] boolValue])
      self.waiting.stringValue =
          word(self.config, @" 已交还控制 · 点击目标后继续输入 ",
               @" 已交還控制 · 點選目標後繼續輸入 ",
               @" Control returned · Click your target to resume typing ");
    else if (reselect)
      self.waiting.stringValue =
          word(self.config, @" 网络已恢复 · 点击目标后继续输入 ",
               @" 網路已恢復 · 點選目標後繼續輸入 ",
               @" Reconnected · Click your target to resume typing ");
    else if (showPaste && pasteProblem)
      self.waiting.stringValue = word(self.config, @" 未粘贴，请重新复制后再试 ",
          @" 未貼上，請重新複製後再試 ", @" Nothing pasted. Copy and try again. ");
    else if (showPaste)
      self.waiting.stringValue = word(self.config, @" 正在同步剪贴板… ",
          @" 正在同步剪貼簿… ", @" Syncing clipboard… ");
    else
      self.waiting.stringValue = word(self.config, @" 仅查看 · 未允许远程输入 ",
                                      @" 僅檢視 · 未允許遠端輸入 ",
                                      @" View only · Remote input disabled ");
    self.waiting.backgroundColor = [NSColor colorWithWhite:0.12 alpha:0.9];
    self.waiting.lineBreakMode = NSLineBreakByTruncatingTail;
    self.needsLayout = YES;
  }
}
- (void)refreshNotice {
  [self refreshNoticeForKey:self.window.isKeyWindow];
}
- (void)configure:(NSDictionary *)options {
  const bool reset =
      self.config &&
      (![self.config[@"inputVersion"] isEqual:options[@"inputVersion"]] ||
       [self.config[@"viewerGeneration"] longLongValue] !=
           [options[@"viewerGeneration"] longLongValue] ||
       [self.config[@"paused"] boolValue] != [options[@"paused"] boolValue] ||
       [self.config[@"canControl"] boolValue] !=
           [options[@"canControl"] boolValue] ||
       (![self.config[@"clickToResume"] boolValue] &&
        [options[@"clickToResume"] boolValue]) ||
       ![self.config[@"desktopIme"] isEqual:options[@"desktopIme"]] ||
       ![self.config[@"rawKeys"] isEqual:options[@"rawKeys"]] ||
       ![self.config[@"keyProfile"] isEqual:options[@"keyProfile"]] ||
       ![self.config[@"keyBindings"] isEqual:options[@"keyBindings"]]);
  const bool scale =
      self.config &&
      (![self.config[@"scaleMode"] isEqual:options[@"scaleMode"]] ||
       ![self.config[@"zoom"] isEqual:options[@"zoom"]]);
  if (reset) {
    [self discardFilePromises];
    [self endPanelWait];
    if (self.desired.width || self.issued.width || self.edges)
      [self recoverSize];
    [self clearPointer];
    [self expireResizeHold];
    [self action:@"blur" extras:@{}];
    [self clearInteraction];
  }
  if (reset || ![options[@"axEnabled"] boolValue] ||
      ![self.config[@"axInput"] isEqual:options[@"axInput"]])
    [self discardNodes];
  const bool retryChanged = reset || [self.config[@"linkPaused"] boolValue] !=
                                       [options[@"linkPaused"] boolValue];
  const bool toolbarChanged =
      self.config &&
      [self.config[@"toolbar"] boolValue] != [options[@"toolbar"] boolValue];
  const bool revealToolbar =
      ![self.config[@"toolbar"] boolValue] && [options[@"toolbar"] boolValue];
  BOOL updatePicture = NO;
  if (self.commandPopup) {
    for (NSString *key in @[@"screens", @"language", @"theme", @"accent", @"useSystemAccent",
                            @"opaque", @"contrast", @"display", @"privacyAvailable", @"privacyOn",
                            @"desktopMatched", @"allScreens", @"pictureMenu", @"canFusion", @"canHdFusion"]) {
      if (self.config[key] != options[key] && ![self.config[key] isEqual:options[key]]) {
        [self.commandPopup dismiss];
        break;
      }
    }
    if (self.commandPopup.drawer)
      for (NSString *key in @[@"quality", @"codec", @"frameRate", @"chroma", @"hdr"])
        if (self.config[key] != options[key] && ![self.config[key] isEqual:options[key]])
          updatePicture = YES;
  }
  self.config = options;
  if (retryChanged && !self.ready)
    [self scheduleVideoRetry];
  if ([options[@"paused"] boolValue] || ![options[@"windowDrop"] boolValue] ||
      ![options[@"canReceiveFiles"] boolValue] || [options[@"secureDesktop"] boolValue])
    [self clearFileDrop];
  if ([self awaitingInputTarget])
    [self discardGestures];
  bindings = {};
  NSDictionary *rules = options[@"keyBindings"];
  for (NSString *from in rules) {
    if (!bindings.bind(from.UTF8String, [rules[from] UTF8String])) {
      bindings = {};
      break;
    }
  }
  auto tr = [&](NSString *zh, NSString *tw, NSString *en) {
    return word(options, zh, tw, en);
  };
  self.waiting.stringValue =
      !self.meta || [self.meta[@"track"] longLongValue]
          ? tr(@"等待远端画面", @"等待遠端畫面", @"Waiting for video")
          : tr(@"采集暂停", @"擷取暫停", @"Capture paused");
  if (pendingPaste)
    [self checkPendingPaste];
  [self refreshNotice];
  [self refreshControl];
  [self updateFitButton];
  const BOOL secure = [options[@"secureDesktop"] boolValue];
  self.fusionButton.title = secure
                                ? @"Ctrl+Alt+Del"
                                : [options[@"preview"] boolValue]
                                      ? tr(@"收起", @"收起", @"Hide")
                                      : tr(@"融合", @"融合", @"Fusion");
  self.fusionButton.enabled =
      secure ? [options[@"sas"] boolValue] : [options[@"canFusion"] boolValue];
  self.moreButton.toolTip = tr(@"会话操作", @"連線操作", @"Session actions");
  self.tools.hidden = YES;
  if (toolbarChanged) {
    if (![options[@"toolbar"] boolValue]) {
      self.collapsed = YES;
    } else if (!self.manualFold) {
      self.collapsed = NO;
    }
  }
  if (secure) {
    [self.commandPopup dismiss];
    self.floating.hidden = YES;
    self.floatingShadow.hidden = YES;
  }
  [self updateDisplayControls];
  if (self.desktopBanner) {
    self.metrics = options[@"metrics"];
    self.bannerStrip.hidden = self.desktopBanner.hidden = secure || ![options[@"desktopStatus"] boolValue];
    [self updateDesktopBanner];
    if ([self isDesktop] && self.meta && ![options[@"secureDesktop"] boolValue]) {
      NSString *title = desktopTitle(options, self.meta);
      if (![self.window.title isEqual:title])
        self.window.title = title;
    }
    [self refreshToolbar];
    if (updatePicture && self.commandPopup.drawer) {
      self.commandPopup.commands = self.commandPopup.rootMenu = [self qualityCommands];
      [self.commandPopup rebuild];
    }
    if (!secure && (revealToolbar || (self.floating && self.floating.hidden && (self.pinned || self.collapsed))))
      [self showTools];
    self.needsLayout = YES;
    [self.window invalidateCursorRectsForView:self];
  }
  if (scale && self.meta)
    [self resetZoom:nil];
}
- (NSRect)available {
  NSScreen *screen = self.window.screen ?: NSScreen.mainScreen;
  NSRect usable = NSInsetRect(screen.visibleFrame, 18., 18.);
  CGFloat chrome = NSHeight(self.window.frame) - NSHeight(self.bounds);
  usable.size.height = MAX(90., usable.size.height - MAX(chrome, 0.));
  return usable;
}
- (void)applySize:(NSSize)size {
  [self applySize:size keepPointer:NO];
}
- (void)applySize:(NSSize)size keepPointer:(BOOL)keepPointer {
  if (size.width <= 0 || size.height <= 0 ||
      (self.window.styleMask & NSWindowStyleMaskFullScreen))
    return;
  self.applying = YES;
  NSRect safe = (self.window.screen ?: NSScreen.mainScreen).visibleFrame;
  NSRect old = self.window.frame;
  [self.window setContentSize:size];
  NSSize real = self.window.frame.size;
  NSPoint top = NSMakePoint(NSMinX(old), NSMaxY(old));
  if (restoreFitPosition) {
    top = NSMakePoint(NSMinX(beforeFit), NSMaxY(beforeFit));
    restoreFitPosition = false;
    beforeFit = NSZeroRect;
  } else if (keepPointer && zoomAnchor.active()) {
    const auto [x, y] = zoomAnchor.point([self viewport]);
    const auto target = [self convertPoint:NSMakePoint(x, y) toView:nil];
    const auto now = [self.window convertPointToScreen:target];
    top.x = round(NSMinX(self.window.frame) + zoomScreenPoint.x - now.x);
    top.y = round(NSMaxY(self.window.frame) + zoomScreenPoint.y - now.y);
  }
  top.x = MAX(NSMinX(safe), MIN(top.x, NSMaxX(safe) - real.width));
  top.y = MIN(NSMaxY(safe), MAX(top.y, NSMinY(safe) + real.height));
  [self.window setFrameTopLeftPoint:top];
  self.applying = NO;
  self.needsLayout = YES;
}
- (void)refitForDisplayChange {
  NSWindow *w = self.window;
  self.refitDeferred = NO;
  if (!w || ![self.meta[@"app"] length] || [self isDesktop] || w.parentWindow ||
      [self.meta[@"owner"] longLongValue] || [self.meta[@"menu"] boolValue] ||
      [self.meta[@"activeDialog"] boolValue] || [self.meta[@"restricted"] boolValue])
    return;
  // A minimized or fullscreen window has no usable normal frame yet.
  // Retain only the need to check, never a removed screen or a stale size.
  if (!self.ready || w.miniaturized || self.changingSpace ||
      (w.styleMask & NSWindowStyleMaskFullScreen)) {
    self.refitDeferred = YES;
    return;
  }
  if (self.applying || self.inLiveResize || self.edges || self.localDrag || self.pointerHeld ||
      self.issued.width || saveAfterResize) return;
  const NSRect frame = w.frame;
  auto rect = [](NSRect r) -> zeph::Viewport {
    return {NSMinX(r), NSMinY(r), NSWidth(r), NSHeight(r)};
  };
  bool reachable = false;
  int displays = 0;
  for (NSScreen *screen in NSScreen.screens) {
    if (!NSIntersectsRect(frame, screen.visibleFrame))
      continue;
    ++displays;
    reachable |= zeph::reachableCaption(rect(frame), rect(screen.visibleFrame));
  }
  const auto safe = (w.screen ?: NSScreen.mainScreen).visibleFrame;
  const auto chrome = MAX(0., NSHeight(frame) - NSHeight(self.bounds));
  const auto usableHeight = NSHeight(safe) - chrome;
  // AppKit may have already shrunk the window to fit the laptop screen.
  // Suppress that pending synthetic resize, never save it as a user gesture.
  const bool adjusted = self.resizeTimer.valid && self.desired.width > 0;
  if (!adjusted && reachable && (displays > 1 ||
      (NSWidth(frame) <= NSWidth(safe) && NSHeight(frame) <= NSHeight(safe))))
    return;
  const auto width = [self.meta[@"width"] doubleValue];
  const auto height = [self.meta[@"height"] doubleValue];
  const auto scale = zeph::restoredScale(width, height, NSWidth(self.bounds),
                                         NSHeight(self.bounds), NSWidth(safe), usableHeight);
  if (scale <= 0)
    return;
  [self.resizeTimer invalidate];
  self.desired = NSZeroSize;
  self.scale = scale;
  [self applySize:NSMakeSize(round(width * scale), round(height * scale))];
}
- (void)scaleToPixels:(BOOL)original zoom:(CGFloat)zoom {
  NSRect available = [self available];
  CGFloat w = [self.meta[@"width"] doubleValue],
          h = [self.meta[@"height"] doubleValue];
  self.scale = zeph::viewScale(
      w, h, [self.meta[@"dpi"] doubleValue], self.window.backingScaleFactor,
      NSWidth(available), NSHeight(available), original, zoom);
  [self applySize:NSMakeSize(round(w * self.scale), round(h * self.scale))];
}
- (void)updateFitButton {
  if (!self.fitButton)
    return;
  const bool fit = self.desktopPixels || self.zoom != 1. || [self.config[@"secureDesktop"] boolValue];
  self.fitButton.title = fit ? word(self.config, @"适配", @"符合視窗", @"Fit") : @"1:1";
  self.fitButton.toolTip = fit
      ? word(self.config, @"显示完整桌面", @"顯示完整桌面", @"Fit the desktop in the window")
      : word(self.config, @"原始像素 · 按住 ⌥ 拖动画面", @"原始像素 · 按住 ⌥ 拖動畫面",
             @"Actual pixels · Option-drag to pan");
  self.fitButton.accessibilityLabel = self.fitButton.toolTip;
}
- (void)toggleDesktopScale:(id)sender {
  if (self.desktopPixels || self.zoom != 1. || [self.config[@"secureDesktop"] boolValue])
    [self resetZoom:sender];
  else
    [self actualPixels:sender];
}
- (void)actualPixels:(id)sender {
  self.pan = NSZeroPoint;
  if ([self isDesktop] && ![self.config[@"secureDesktop"] boolValue]) {
    self.desktopPixels = YES;
    [self updateFitButton];
    self.needsLayout = YES;
    return;
  }
  self.zoom = 1.;
  [self scaleToPixels:YES zoom:1.];
  if (sender)
    [self reportMacFrame];
}
- (void)resetZoom:(id)sender {
  transitionSize.cancel([self.meta[@"migrated"] boolValue]);
  self.desktopPixels = NO;
  self.zoom = 1.;
  self.pan = NSZeroPoint;
  if ([self isDesktop]) {
    [self updateFitButton];
    self.needsLayout = YES;
    if (sender)
      return;
  }
  [self scaleToPixels:[self.config[@"scaleMode"] isEqual:@"pixel"]
                 zoom:[self.config[@"zoom"] doubleValue] ?: 1.];
  if (sender)
    [self reportMacFrame];
}
- (void)fitWindow:(id)sender {
  if ([self isDesktop]) {
    [self resetZoom:sender];
    return;
  }
  if (!self.ready || ![self.config[@"canControl"] boolValue] ||
      [self.config[@"paused"] boolValue] || [self.meta[@"restricted"] boolValue] ||
      self.issued.width || self.desired.width || self.inLiveResize || self.edges ||
      (self.window.styleMask & NSWindowStyleMaskFullScreen))
    return;
  const NSSize area = [self available].size;
  // The Mac surface has no standard title bar. A second caption double-
  // click should undo our own fit, including the pre-fit zoom and origin.
  saveAfterResize = true;
  if (beforeFit.size.width && beforeFitScale > 0) {
    restoreFitPosition = true;
    self.scale = beforeFitScale;
    self.desired = NSMakeSize(beforeFitPixels.width * self.scale,
                              beforeFitPixels.height * self.scale);
  } else {
    beforeFit = self.window.frame;
    beforeFitScale = self.scale;
    beforeFitPixels = NSMakeSize([self.meta[@"width"] doubleValue],
                                  [self.meta[@"height"] doubleValue]);
    self.desired = area;
    self.scale = 96. / MAX(48., [self.meta[@"dpi"] doubleValue]);
  }
  [self requestSize];
}
- (void)recoverSize {
  beforeFit = NSZeroRect;
  restoreFitPosition = false;
  saveAfterResize = false;
  [self removeResizeCover];
  [self.resizeTimer invalidate];
  self.issued = NSZeroSize;
  self.desired = NSZeroSize;
  ++_resizeToken;
  [self resetZoom:nil];
}
- (void)receiveResize:(NSDictionary *)event {
  if (![event[@"ok"] boolValue])
    [self endResize:[event[@"resizeToken"] unsignedIntegerValue]];
}
- (void)endResize:(NSUInteger)token {
  const auto pixels = [&](CGFloat length) {
    return lround(length / MAX(.05, self.scale));
  };
  const bool changed =
      self.desired.width &&
      (pixels(self.issued.width) != pixels(self.desired.width) ||
       pixels(self.issued.height) != pixels(self.desired.height));
  switch (zeph::resizeEnd(self.issued.width ? self.resizeToken : 0, token,
                          self.edges || self.inLiveResize, changed)) {
  case zeph::ResizeEnd::Ignore:
    break;
  case zeph::ResizeEnd::Dragging:
    // Mouse-up will supply the final size. Do not jump during the drag.
    self.desired = self.issued = NSZeroSize;
    [self.resizeTimer invalidate];
    break;
  case zeph::ResizeEnd::NextSize:
    self.issued = NSZeroSize;
    [self requestSize];
    break;
  case zeph::ResizeEnd::Restore:
    [self recoverSize];
    break;
  }
}
- (BOOL)canRetryVideo {
  return !self.ready && ![self hasImage] && self.window && ![self isDesktop] &&
      [self.meta[@"track"] longLongValue] > 0 && ![self.meta[@"owner"] longLongValue] &&
      ![self.meta[@"menu"] boolValue] && ![self.meta[@"restricted"] boolValue] &&
      ![self.meta[@"secureDialog"] boolValue] && ![self.meta[@"systemDialog"] boolValue] &&
      ![self.config[@"secureDesktop"] boolValue] && ![self.config[@"linkPaused"] boolValue] &&
      ![self.config[@"paused"] boolValue];
}
- (void)scheduleVideoRetry {
  self.retryVideoButton.hidden = YES;
  if (self.ready || [self isDesktop] || [self.meta[@"owner"] longLongValue] ||
      [self.meta[@"menu"] boolValue] || ![self.meta[@"track"] longLongValue])
    return;
  const auto start = self.geometryAt;
  __weak Surface *weak = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2500 * NSEC_PER_MSEC),
                 dispatch_get_main_queue(), ^{
    Surface *s = weak;
    if (!s || s.geometryAt != start || ![s canRetryVideo])
      return;
    if (!s.retryVideoButton) {
      s.retryVideoButton = [NSButton buttonWithTitle:@"" target:s action:@selector(retryVideo:)];
      s.retryVideoButton.image = [NSImage imageWithSystemSymbolName:@"arrow.clockwise"
                                         accessibilityDescription:nil];
      s.retryVideoButton.imagePosition = NSImageLeading;
      [s addSubview:s.retryVideoButton];
    }
    s.retryVideoButton.title = word(s.config, @"重新请求画面", @"重新要求畫面", @"Retry video");
    s.retryVideoButton.hidden = NO;
    s.needsLayout = YES;
  });
}
- (void)retryVideo:(id)sender {
  if (![self canRetryVideo] || self.retryVideoButton.hidden || !self.window.visible ||
      self.window.miniaturized || NSApp.hidden)
    return;
  emitJSON(@{@"type": @"retryVideo", @"viewerGeneration": self.config[@"viewerGeneration"] ?: @0,
             @"epoch": self.meta[@"epoch"], @"id": self.meta[@"id"],
             @"track": self.meta[@"track"], @"geometry": self.meta[@"geometry"]});
  self.geometryAt = CACurrentMediaTime();
  [self scheduleVideoRetry];
}
- (void)rememberHomeSize {
  if (self.window && !self.window.miniaturized && ![self.meta[@"migrated"] boolValue] &&
      !(self.window.styleMask & NSWindowStyleMaskFullScreen) && !self.edges && !self.inLiveResize &&
      !self.desired.width && !self.issued.width)
    transitionSize.begin(NSWidth(self.bounds), NSHeight(self.bounds));
}
- (void)update:(NSDictionary *)row {
  const bool fresh = !self.meta;
  auto version = [](NSDictionary *r) -> zeph::SurfaceVersion {
    return {[r[@"id"] longLongValue],    [r[@"epoch"] longLongValue],
            [r[@"track"] longLongValue], [r[@"geometry"] longLongValue],
            [r[@"width"] longLongValue], [r[@"height"] longLongValue],
            [r[@"dpi"] longLongValue]};
  };
  const bool sameContext = [(self.meta[@"display"] ?: @"") isEqual:(row[@"display"] ?: @"")] &&
                           [self.meta[@"owner"] longLongValue] == [row[@"owner"] longLongValue];
  const bool accessChanged =
      [self.meta[@"restricted"] boolValue] != [row[@"restricted"] boolValue];
  const bool migrated = [row[@"migrated"] boolValue];
  const bool sameWindow = !fresh && !accessChanged && [row[@"app"] length] &&
      [self.meta[@"id"] isEqual:row[@"id"]] && [self.meta[@"app"] isEqual:row[@"app"]] &&
      [self.meta[@"epoch"] isEqual:row[@"epoch"]] && ![row[@"menu"] boolValue] &&
      ![row[@"owner"] longLongValue] && ![row[@"secureDialog"] boolValue] &&
      ![row[@"restricted"] boolValue];
  if (!sameWindow || ![row[@"finderDrag"] boolValue]) {
    [self dismissReadyDrag];
    if (finderSession)
      [self discardFilePromises];
  }
  if (!sameWindow || migrated != [self.meta[@"migrated"] boolValue]) {
    beforeFit = NSZeroRect;
    restoreFitPosition = false;
  }
  if (!sameWindow)
    transitionSize = {};
  else if (self.edges || self.inLiveResize || self.issued.width || self.desired.width)
    transitionSize.cancel(migrated);
  else if ((migrated != [self.meta[@"migrated"] boolValue] ||
            (migrated && !sameContext && transitionSize.homeWidth)) &&
           !self.window.miniaturized && !(self.window.styleMask & NSWindowStyleMaskFullScreen))
    transitionSize.remember(NSWidth(self.bounds), NSHeight(self.bounds), CACurrentMediaTime(), migrated);
  const bool allowed = !accessChanged && ![row[@"restricted"] boolValue] &&
                       [self.config[@"canControl"] boolValue] &&
                       ![self.config[@"paused"] boolValue];
  const bool holdTrack = sameContext && !accessChanged && [self hasImage] &&
      ![row[@"restricted"] boolValue] && ![self.config[@"paused"] boolValue] &&
      ![self.config[@"secureDesktop"] boolValue] && ![row[@"secureDialog"] boolValue] &&
      ![self.meta[@"secureDialog"] boolValue] &&
      [(self.meta[@"app"] ?: @"") isEqual:(row[@"app"] ?: @"")] &&
      ([row[@"app"] length] || [self.meta[@"geometry"] isEqual:row[@"geometry"]]) &&
      zeph::canHoldTrack(version(self.meta), version(row));
  const BOOL ownedFlyout =
      [row[@"menu"] boolValue] ||
      ([row[@"owner"] longLongValue] != 0 &&
       ![row[@"systemDialog"] boolValue] &&
       ![row[@"activeDialog"] boolValue]);
  const auto preview = zeph::resizePreview(
      allowed, self.ready, self.issued.width > 0 || ownedFlyout, [self hasImage]);
  const auto change =
      [row[@"app"] length] && [self.meta[@"app"] isEqual:row[@"app"]] &&
              sameContext
          ? zeph::surfaceChange(version(self.meta), version(row), preview)
          : zeph::FrameChange::Clear;
  BOOL changed = ![self.meta[@"track"] isEqual:row[@"track"]] ||
                 ![self.meta[@"geometry"] isEqual:row[@"geometry"]] ||
                 ![self.meta[@"epoch"] isEqual:row[@"epoch"]] ||
                 ![self.meta[@"id"] isEqual:row[@"id"]] ||
                 ![self.meta[@"app"] isEqual:row[@"app"]];
  if (changed || !allowed || !sameContext ||
      [row[@"activeDialog"] boolValue] != [self.meta[@"activeDialog"] boolValue])
    [self cancelPendingPaste];
  if (changed || !allowed || !sameContext || [row[@"activeDialog"] boolValue])
    [self endPanelWait];
  if (changed || accessChanged || !sameContext ||
      ![row[@"inspectable"] boolValue])
    [self discardNodes];
  if ((accessChanged || !sameContext) &&
      (!changed || change == zeph::FrameChange::Reposition)) {
    // A view-only transition can keep the same pixels. Retire the old
    // pointer and press state even if the mouse has not moved.
    if (self.pointerHeld || self.held.count)
      [self action:@"blur" extras:@{}];
    if (self.desired.width || self.issued.width || self.edges)
      [self recoverSize];
    [self expireResizeHold];
    [self clearPointer];
    [self clearInteraction];
  }
  BOOL shapeChanged =
      [self.meta[@"menu"] boolValue] != [row[@"menu"] boolValue] ||
      !![self.meta[@"owner"] longLongValue] != !![row[@"owner"] longLongValue] ||
      [self.meta[@"secureDialog"] boolValue] != [row[@"secureDialog"] boolValue] ||
      [self.meta[@"systemDialog"] boolValue] != [row[@"systemDialog"] boolValue] ||
      ![(self.meta[@"frameInsets"] ?: self.meta[@"cornerInsets"] ?: @"")
          isEqual:(row[@"frameInsets"] ?: row[@"cornerInsets"] ?: @"")] ||
      ![self.meta[@"width"] isEqual:row[@"width"]] ||
      ![self.meta[@"height"] isEqual:row[@"height"]];
  const BOOL popupChanged =
      [self.meta[@"menu"] boolValue] != [row[@"menu"] boolValue] ||
      !![self.meta[@"owner"] longLongValue] != !![row[@"owner"] longLongValue];
  self.meta = row;
  if (popupChanged)
    [self updateTrackingAreas];
  if (changed || accessChanged || !sameContext || [row[@"restricted"] boolValue])
    [self clearFileDrop];
  if (accessChanged)
    [self.window invalidateCursorRectsForView:self];
  if (shapeChanged) {
    self.needsLayout = YES;
    [self.window invalidateShadow];
  }
  NSString *title = row[@"title"] ?: @"Windows";
  if ([self isDesktop] && ![self.config[@"secureDesktop"] boolValue]) {
    title = desktopTitle(self.config, row);
  }
  if (![self.window.title isEqual:title])
    self.window.title = title;
  if (!changed) {
    if (accessChanged || !sameContext)
      [self scheduleVideoRetry];
    [self refreshNotice];
    return;
  }
  const bool resizing = change == zeph::FrameChange::AwaitResize ||
                        change == zeph::FrameChange::ContinueResize;
  [self clearPointer];
  auto continuingDrag =
      allowed && change != zeph::FrameChange::Clear ? self.edges : 0;
  [self clearInteraction];
  self.edges = continuingDrag;
  self.caret = NSZeroPoint;
  if (change == zeph::FrameChange::Reposition) {
    [self refreshNotice];
    self.sentInterest = -1;
    [self reportInterest];
    return;
  }
  self.needsLayout = YES;
  ++_resizeToken;
  self.geometryAt = CACurrentMediaTime();
  self.sentInterest = -1;
  if (!resizing)
    [self.resizeTimer invalidate];
  if (!resizing || NSEqualSizes(self.desired, self.issued))
    self.desired = NSZeroSize;
  self.issued = NSZeroSize;
  const bool wasReady = self.ready;
  self.ready = NO;
  holdingTrack = holdTrack;
  if (holdingTrack) {
    // A new encoder at unchanged size needs no blur, even during an AppKit
    // layout. Disallow input until the first accepted replacement picture.
    [self removeResizeCover];
    self.waiting.hidden = YES;
  }
  // A burst of rebinds shares one deadline. Never make a stalled stream
  // look like a current, interactive picture indefinitely.
  const auto delay = holdingTrack && wasReady ? 1250u :
      zeph::resizeHoldMs(change, [row[@"avc"] isEqual:@YES]);
  if (delay) {
    const auto token = ++_holdToken;
    __weak Surface *weak = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, delay * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                     if (weak.holdToken == token)
                       [weak expireResizeHold];
                   });
  } else if (!resizing && !holdingTrack) {
    [self expireResizeHold];
    self.waiting.hidden = NO;
  }
  self.waiting.stringValue =
      [row[@"track"] longLongValue]
          ? word(self.config, @"等待远端画面", @"等待遠端畫面",
                 @"Waiting for video")
          : word(self.config, @"采集暂停", @"擷取暫停", @"Capture paused");
  [self scheduleVideoRetry];
  if (fresh && allowed && [row[@"owner"] longLongValue] &&
      [row[@"track"] longLongValue] && ![self isDesktop] &&
      ![row[@"activeDialog"] boolValue])
    [self beginPanelWait];
  if (!holdTrack && !self.inLiveResize && !self.edges && self.desired.width == 0) {
    if (resizing && !ownedFlyout) {
      double w = [row[@"width"] doubleValue], h = [row[@"height"] doubleValue];
      NSRect safe = [self available];
      self.scale = MIN(self.scale, MIN(NSWidth(safe) / MAX(1., w),
                                       NSHeight(safe) / MAX(1., h)));
      [self applySize:NSMakeSize(round(w * self.scale), round(h * self.scale))];
    } else if (!resizing && !ownedFlyout) {
      const auto w = [row[@"width"] doubleValue], h = [row[@"height"] doubleValue];
      const NSRect area = [self available];
      const auto scale = transitionSize.scale(w, h, NSWidth(area), NSHeight(area),
                                              CACurrentMediaTime(), migrated);
      if (scale > 0) {
        self.scale = scale;
        const auto [cw, ch] = zeph::restoredWindow(w, h, scale, transitionSize.width,
            transitionSize.height, NSWidth(area), NSHeight(area));
        [self applySize:NSMakeSize(cw, ch)];
      } else {
        [self resetZoom:nil];
      }
    }
  }
}
#ifdef ZP_AX_FIXTURE
- (BOOL)frameData:(NSData *)data width:(int)w height:(int)h {
  id content = prepareLayerFrame(static_cast<const uint8_t *>(data.bytes), data.length, w, h);
  return [self installFrame:content width:w height:h];
}
#endif
- (BOOL)installFrame:(id)content width:(int)w height:(int)h {
  // Recheck against the live window, including resizes during preparation.
  if (!content || !zeph::sameAspect([self.meta[@"width"] doubleValue],
                                    [self.meta[@"height"] doubleValue], w, h))
    return NO;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  ZPVideoPlanes *incoming = [content isKindOfClass:ZPVideoPlanes.class] ? content : nil;
  if (!incoming || ![self drawPlanes:incoming]) {
    if (incoming) {
      NSData *data = [incoming sdr];
      content = prepareLayerFrame(static_cast<const uint8_t *>(data.bytes), data.length, w, h);
      if (!content) {
        [CATransaction commit];
        return NO;
      }
    }
    [self.videoLayer removeFromSuperlayer];
    self.videoLayer = nil;
    self.planes = nil;
    self.edrShown = NO;
    self.pixels.contents = content;
  }
  if (self.planes && self.videoLayer) {
    w = int(self.videoLayer.drawableSize.width);
    h = int(self.videoLayer.drawableSize.height);
  }
  if (framePixelWidth != w || framePixelHeight != h) {
    framePixelWidth = w;
    framePixelHeight = h;
    self.needsLayout = YES;
  }
  if (!self.edges && !self.inLiveResize && !self.desired.width &&
      !self.issued.width)
    [self removeResizeCover];
  const BOOL firstFrame = !self.ready;
  const bool wasHolding = holdingTrack;
  holdingTrack = false;
  self.ready = YES;
  ++_holdToken;
  if (firstFrame) {
    if (self.refitDeferred) [self refitForDisplayChange];
    self.retryVideoButton.hidden = YES;
    [self endPanelWait];
    [self refreshNotice];
    if ([self isOwnedFlyout] &&
        [self.focusOwner respondsToSelector:@selector(positionOwnedWindows)])
      [self.focusOwner positionOwnedWindows];
    self.needsLayout = YES;
    // Clip the first visible drawable before the window can expose its
    // rectangular backing. The app and menu keep their own shadows.
    [self layoutSubtreeIfNeeded];
    if (!wasHolding)
      [self.window invalidateShadow];
    [self.window invalidateCursorRectsForView:self];
  }
  [CATransaction commit];
  if (nextLayer.gesture) {
    // The first subsequent layer update may contain an in-flight frame.
    nextLayer.record("layer");
    nextLayer = {};
  }
  if (firstFrame && self.geometryAt > 0) {
    fprintf(stderr, "metric=geometry_to_layer_ms id=%lld track=%lld ms=%.2f\n",
            [self.meta[@"id"] longLongValue],
            [self.meta[@"track"] longLongValue],
            1000 * (CACurrentMediaTime() - self.geometryAt));
  }
  if (self.activationAt > 0) {
    fprintf(stderr, "metric=activation_to_frame_ms id=%lld ms=%.2f\n",
            [self.meta[@"id"] longLongValue],
            1000 * (CACurrentMediaTime() - self.activationAt));
    self.activationAt = 0;
  }
  [self reportInterest];
  if (self.pendingFocus) {
    self.pendingFocus = NO;
    if (![self.config[@"clickToResume"] boolValue])
      [self action:[self.meta[@"systemDialog"] isEqual:@YES] ? @"followFocus" : @"activate" extras:@{}];
  }
  if (self.desired.width > 0) {
    if (self.edges || self.inLiveResize)
      [self queueLiveResize];
    else
      [self requestSize];
  }
  if (saveAfterResize && !self.desired.width && !self.issued.width &&
      !self.edges && !self.inLiveResize)
    [self reportMacFrame];
  return YES;
}
- (void)queueLiveResize {
  // Keep a single latest size while a migrated HWND is changing layout.
  // A new request waits for the prior geometry's first frame. Mouse-up
  // bypasses this timer and flushes the exact final size.
  if (![self.meta[@"migrated"] boolValue] || [self.meta[@"owner"] longLongValue] ||
      [self.meta[@"systemDialog"] boolValue] || [self isDesktop])
    return;
  self.desired = self.bounds.size;
  if (!self.ready || self.resizeTimer.valid || self.issued.width)
    return;
  __weak Surface *weak = self;
  self.resizeTimer = [NSTimer timerWithTimeInterval:.18 repeats:NO block:^(NSTimer *) {
    if (weak.edges || weak.inLiveResize)
      [weak requestSize];
  }];
  [NSRunLoop.mainRunLoop addTimer:self.resizeTimer forMode:NSRunLoopCommonModes];
}
- (void)requestSize {
  if ([self isDesktop] || !self.ready || self.desired.width == 0 ||
      (self.edges && ![self.meta[@"migrated"] boolValue]))
    return;
  [self.resizeTimer invalidate];
  if ([self.meta[@"restricted"] boolValue] ||
      ![self.config[@"canControl"] boolValue] ||
      [self.config[@"paused"] boolValue]) {
    [self recoverSize];
    return;
  }
  CGFloat scale = 1. / MAX(.05, self.scale);
  if (self.issued.width != 0)
    return;
  int w = lround(self.desired.width * scale),
      h = lround(self.desired.height * scale);
  self.issued = self.desired;
  if (abs(w - [self.meta[@"width"] intValue]) > 1 ||
      abs(h - [self.meta[@"height"] intValue]) > 1) {
    self.needsLayout = YES;
    const auto token = ++_resizeToken;
    [self
        action:@"resize"
        extras:@{@"width" : @(w), @"height" : @(h), @"resizeToken" : @(token)}];
    __weak Surface *weak = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC),
                   dispatch_get_main_queue(), ^{
                     [weak endResize:token];
                   });
  } else {
    if (restoreFitPosition || (saveAfterResize && beforeFit.size.width))
      [self applySize:NSMakeSize(round(self.desired.width), round(self.desired.height))];
    self.issued = NSZeroSize;
    self.desired = NSZeroSize;
    [self removeResizeCover];
    self.needsLayout = YES;
    if (saveAfterResize && !self.inLiveResize)
      [self reportMacFrame];
  }
}
- (void)windowDidChangeScreen:(NSNotification *)n {
  if (self.planes.pq)
    [self drawPlanes:self.planes];
}
- (void)windowDidResize:(NSNotification *)n {
  if (self.applying || self.changingSpace || !self.meta || [self isDesktop] ||
      self.edges || (self.window.styleMask & NSWindowStyleMaskFullScreen))
    return;
  if (self.inLiveResize) {
    beforeFit = NSZeroRect;
    restoreFitPosition = false;
  }
  if (self.inLiveResize && [self.meta[@"migrated"] boolValue]) {
    [self queueLiveResize];
    return;
  }
  if (!self.issued.width && self.scale > 0 &&
      fabs(NSWidth(self.bounds) - [self.meta[@"width"] doubleValue] * self.scale) <= .5 &&
      fabs(NSHeight(self.bounds) - [self.meta[@"height"] doubleValue] * self.scale) <= .5) {
    self.desired = NSZeroSize;
    [self.resizeTimer invalidate];
    return;
  }
  self.desired = self.bounds.size;
  [self.resizeTimer invalidate];
  __weak Surface *weak = self;
  self.resizeTimer = [NSTimer scheduledTimerWithTimeInterval:.12
                                                     repeats:NO
                                                       block:^(NSTimer *t) {
                                                         [weak requestSize];
                                                       }];
}
- (void)windowDidEndLiveResize:(NSNotification *)n {
  if (self.placementDeferred) arrangeDesktop(self.window, true);
  if ([self isDesktop] || self.changingSpace ||
      self.window.styleMask & NSWindowStyleMaskFullScreen)
    return;
  saveAfterResize = true;
  self.desired = self.bounds.size;
  [self requestSize];
}
- (void)reportInterest {
  if (!self.meta || ![self.meta[@"track"] longLongValue] || !self.window ||
      (!self.ready && self.sentInterest != 0) ||
      ([self.window isKindOfClass:RemoteWindow.class] &&
       ((RemoteWindow *)self.window).awaitingFirstFrame))
    return;
  NSInteger level =
      self.window.miniaturized || NSApp.hidden                        ? 0
      : !(self.window.occlusionState & NSWindowOcclusionStateVisible) ? 1
      : self.window.keyWindow                                         ? 3
                                                                      : 2;
  if (level == self.sentInterest)
    return;
  self.sentInterest = level;
  if (!level)
    [self clearPointer];
  emitJSON(@{
    @"type" : @"visibility",
    @"id" : self.meta[@"id"],
    @"epoch" : self.meta[@"epoch"],
    @"geometry" : self.meta[@"geometry"],
    @"track" : self.meta[@"track"],
    @"level" : @(level)
  });
}
- (void)windowDidChangeOcclusionState:(NSNotification *)n {
  [self reportInterest];
}
- (void)windowDidMiniaturize:(NSNotification *)n {
  [self.focusOwner surfaceMinimized:self.window];
  [self discardNodes];
  [self clearPointer];
  [self reportInterest];
}
- (void)windowDidDeminiaturize:(NSNotification *)n {
  if (self.placementDeferred) arrangeDesktop(self.window, true);
  if (self.refitDeferred) [self refitForDisplayChange];
  [self restoreInterest];
}
- (void)restoreInterest {
  // A minimized surface may have lost its last frame. It must resubscribe
  // before (not after) the host can start producing the wake frame.
  if (!self.ready && !self.window.miniaturized)
    self.sentInterest = 0;
  [self reportInterest];
}
- (void)windowDidBecomeKey:(NSNotification *)n {
  [self.focusOwner surfaceBecameKey:self.window];
  if ([self.config[@"clickToResume"] boolValue] || [self.config[@"paused"] boolValue])
    [self refreshNoticeForKey:YES];
  [self reportInterest];
}
- (void)windowDidResignKey:(NSNotification *)n {
  if ([self.config[@"clickToResume"] boolValue] || [self.config[@"paused"] boolValue])
    [self refreshNoticeForKey:NO];
  if (self.edges && !self.issued.width && self.ready)
    [self recoverSize];
  [self reportInterest];
  self.pendingFocus = NO;
  [self action:@"blur" extras:@{}];
  [self clearInteraction];
}
- (BOOL)windowShouldClose:(NSWindow *)w {
  if ([self isDesktop]) {
    emitJSON(@{@"type" : @"view", @"kind" : @"close"});
    return NO;
  }
  [self action:@"close" extras:@{}];
  return NO;
}
- (BOOL)pointerHeld {
  return self.pressedButtons != 0;
}
- (void)pointer:(NSEvent *)e action:(NSString *)name right:(BOOL)right {
  // AppKit can keep routing a gesture to its original view across a pause.
  // A fresh press may drag before its acknowledgement makes the round trip.
  const bool wheel = [name isEqual:@"wheel"];
  if ((wheel || ([name isEqual:@"move"] && !self.pointerHeld)) &&
      [self awaitingInputTarget]) {
    [self discardGestures];
    return;
  }
  auto frame = [self viewport];
  const bool click = [name isEqual:@"down"], up = [name isEqual:@"up"];
  CGFloat rw = [self.meta[@"width"] doubleValue],
          rh = [self.meta[@"height"] doubleValue];
  if (!rw || !rh || !frame.width || !frame.height || self.issued.width > 0 ||
      self.desired.width > 0 || self.edges || !self.ready ||
      [self.meta[@"restricted"] boolValue]) {
    if (up && self.pointerHeld) {
      [self action:@"blur" extras:@{}];
      [self clearInteraction];
    }
    if (click || up)
      fprintf(stderr, "pointer=unavailable gesture=%lu ready=%d resize=%d\n",
              (unsigned long)self.gesture, self.ready,
              self.issued.width > 0 || self.desired.width > 0);
    return;
  }
  NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
  if (!frame.inside(p.x, p.y) && !self.pointerHeld)
    return;
  const auto [x, y] = frame.input(p.x, p.y, rw, rh);
  const bool drag = [name isEqual:@"move"] && self.pointerHeld;
  const NSInteger button =
      right ? 1 : (click || up || drag ? e.buttonNumber : 0);
  if (button < 0 || button > 4)
    return;
  const NSUInteger mask = 1U << button;
  if (click) {
    if ((self.pressedButtons & mask) || [self.config[@"paused"] boolValue] ||
        ![self.config[@"canControl"] boolValue])
      return;
    [self.focusOwner surfacePressed:self.window];
    self.pressedButtons |= mask;
    if (button)
      ++otherGestures[button];
    if (!button && self.pressedButtons == 1 && ![self isDesktop])
      captionRequest.begin(self.gesture);
    self.caret = p;
  }
  if (up) {
    if (!(self.pressedButtons & mask))
      return;
    self.pressedButtons &= ~mask;
  }
  if (wheel) {
    if (e.momentumPhase != NSEventPhaseNone) {
      if (self.waitForScrollStart || ![self.config[@"momentum"] boolValue])
        return;
    } else if (self.waitForScrollStart) {
      // A mouse wheel does not report a phase. Ignore empty end markers
      // so they cannot re-enable the inertia of an interrupted gesture.
      if (e.phase != NSEventPhaseBegan &&
          (e.phase != NSEventPhaseNone ||
           (e.scrollingDeltaX == 0 && e.scrollingDeltaY == 0)))
        return;
      self.waitForScrollStart = NO;
    }
    CGFloat mult = (e.hasPreciseScrollingDeltas ? 8. : 120.) *
                   ([self.config[@"invertWheel"] boolValue] ? -1. : 1.);
    self.wheelX -= e.scrollingDeltaX * mult;
    self.wheelY += e.scrollingDeltaY * mult;
    int step = [self.config[@"smooth"] boolValue] ? 1 : 120;
    for (int axis = 0; axis < 2; ++axis) {
      CGFloat remainder = axis ? self.wheelY : self.wheelX;
      int amount = int(remainder / step) * step;
      if (!amount)
        continue;
      if (axis)
        self.wheelY -= amount;
      else
        self.wheelX -= amount;
      [self action:name
            extras:@{
              @"x" : @(x),
              @"y" : @(y),
              @"horizontal" : @(axis == 0),
              @"delta" : @(amount)
            }];
    }
    return;
  }
  NSDictionary *payload = @{
    @"x" : @(x),
    @"y" : @(y),
    @"button" : @(button),
    @"count" : @(click ? e.clickCount : 0),
    @"shift" :
        @(click && !button && (e.modifierFlags & NSEventModifierFlagShift)),
    @"ctrl" : @(click && !button &&
                (e.modifierFlags &
                 (NSEventModifierFlagControl | NSEventModifierFlagCommand))),
    @"gesture" :
        @(click || up || drag || [name isEqual:@"retake"] ? (button ? otherGestures[button] : self.gesture)
                              : 0)
  };
  if (up && !button && !hadDrag && ![self isDesktop] &&
      NSEqualPoints(self.dragPoint, self.lastMouse) &&
      NSEqualRects(self.dragStart, self.window.frame)) {
    NSMutableDictionary *tap = [payload mutableCopy];
    tap[@"stationary"] = @YES;
    payload = tap;
  }
  [self action:name extras:payload];
}
- (void)cancelHover {
  hover.cancel();
  deferredHover = nil;
}
- (void)mouseEntered:(NSEvent *)e {
  [super mouseEntered:e];
  // AppKit can deliver just an entry event when a submenu appears under
  // the cursor. Forward a normal hover in the already active app without
  // making a flyout key or synthesizing a click.
  if ([self isPopupSurface] && NSApp.active && self.ready &&
      !NSEvent.pressedMouseButtons && e.window == self.window &&
      ![self awaitingInputTarget])
    [self mouseMoved:e];
}
- (void)mouseExited:(NSEvent *)e {
  [self cancelHover];
  [super mouseExited:e];
}
- (void)flushHover:(uint64_t)ticket {
  if (ticket != hover.ticket)
    return;
  auto event = deferredHover;
  deferredHover = nil;
  const BOOL popupActive = [self isPopupSurface] && NSApp.active;
  if (!hover.flush(ticket, CACurrentMediaTime()) || !event ||
      event.window != self.window ||
      (!self.window.isKeyWindow && !popupActive) ||
      self.pointerHeld || self.localDrag || self.panning ||
      NSEvent.pressedMouseButtons || [self awaitingInputTarget])
    return;
  // Don't replay a location after the window or pointer has moved.
  const NSPoint p = self.window.mouseLocationOutsideOfEventStream;
  if (fabs(event.locationInWindow.x - p.x) < 1. &&
      fabs(event.locationInWindow.y - p.y) < 1.)
    [self pointer:event action:@"move" right:NO];
}
- (void)mouseMoved:(NSEvent *)e {
  if (self.commandPopup) {
    [self cancelHover];
    return;
  }
  if (self.floating && ![self.config[@"secureDesktop"] boolValue]) {
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    if (self.bottom ? p.y < 62 : p.y > [self canvasHeight] - 62) {
      [self showTools];
      if (NSPointInRect(p, self.floating.frame)) {
        [self cancelHover];
        return;
      }
    }
  }
  if (self.pointerHeld || self.localDrag || self.panning) {
    [self cancelHover];
    return;
  }
  const auto delay = hover.offer(CACurrentMediaTime());
  if (!delay) {
    deferredHover = nil;
    [self pointer:e action:@"move" right:NO];
    return;
  }
  if ([self awaitingInputTarget] || [self.config[@"secureDesktop"] boolValue]) {
    [self cancelHover];
    return;
  }
  deferredHover = e;
  if (delay > 0) {
    const auto ticket = hover.ticket;
    __weak Surface *owner = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(delay * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{ [owner flushHover:ticket]; });
  }
}
- (void)otherMouseDown:(NSEvent *)e {
  captionRequest = {};
  [self pointer:e action:@"down" right:NO];
}
- (void)otherMouseUp:(NSEvent *)e {
  [self pointer:e action:@"up" right:NO];
}
- (void)otherMouseDragged:(NSEvent *)e {
  if (e.buttonNumber >= 2 && e.buttonNumber <= 4 &&
      (self.pressedButtons & (1U << e.buttonNumber)))
    [self pointer:e action:@"move" right:NO];
}
- (BOOL)canZoomLocally {
  if (!self.ready || self.changingSpace || self.inLiveResize || self.edges ||
      [self.config[@"secureDesktop"] boolValue])
    return NO;
  return [self isDesktop] || !(self.window.styleMask & NSWindowStyleMaskFullScreen);
}
- (void)zoomLocally:(CGFloat)factor at:(NSPoint)point finish:(BOOL)finish {
  if ([self isDesktop]) {
    if (factor == 1.)
      return;
    const auto before = [self viewport];
    const auto current = [self desktopZoom];
    self.desktopPixels = NO;
    self.zoom = std::clamp(current * factor, std::min(1., current),
                           std::max(5., current));
    self.pan = NSZeroPoint;
    const auto [x, y] = zeph::anchoredPan(before, [self viewport], point.x, point.y);
    self.pan = NSMakePoint(x, y);
    [self updateFitButton];
    self.needsLayout = YES;
    return;
  }
  const CGFloat w = [self.meta[@"width"] doubleValue];
  const CGFloat h = [self.meta[@"height"] doubleValue];
  if (!w || !h || self.changingSpace || self.inLiveResize || self.edges ||
      (self.window.styleMask & NSWindowStyleMaskFullScreen)) {
    zoomAnchor = {};
    return;
  }
  if (factor != 1. && !zoomAnchor.active()) {
    zoomAnchor = zeph::WindowZoomAnchor::at([self viewport], point.x, point.y);
    const auto p = [self convertPoint:point toView:nil];
    zoomScreenPoint = [self.window convertPointToScreen:p];
  }
  if (!zoomAnchor.active())
    return;
  if (factor != 1.) {
    const auto area = [self available];
    self.scale = MIN(MIN(NSWidth(area) / w, NSHeight(area) / h),
                     MAX(96. / w, self.scale * factor));
    [self applySize:NSMakeSize(round(w * self.scale), round(h * self.scale))
         keepPointer:YES];
  }
  if (finish) {
    zoomAnchor = {};
    [self reportMacFrame];
  }
}
- (void)localZoomStep:(NSMenuItem *)item {
  if (![self canZoomLocally])
    return;
  zoomAnchor = {};
  const auto point = NSMakePoint(NSMidX(self.bounds), NSMidY(self.bounds));
  [self zoomLocally:(item.tag > 0 ? 1.2 : 1. / 1.2) at:point finish:YES];
}
- (void)magnifyWithEvent:(NSEvent *)e {
  const bool began = e.phase == NSEventPhaseBegan;
  const bool discrete = e.phase == NSEventPhaseNone;
  const bool ended = e.phase == NSEventPhaseEnded || e.phase == NSEventPhaseCancelled;
  if (began || discrete) {
    zoomAnchor = {};
    self.localPinch = NO;
  }
  if (began)
    self.pinch = 0;
  // Keep a local pinch local through its last event, including on desktop
  // surfaces where there is no window resize anchor.
  const bool local = (e.modifierFlags & NSEventModifierFlagOption) || self.localPinch;
  self.localPinch = local && !ended && !discrete;
  if (local) {
    self.pinch = 0;
    self.waitForPinchStart = YES;
    const auto point = [self convertPoint:e.locationInWindow fromView:nil];
    [self zoomLocally:1. + e.magnification at:point finish:ended || discrete];
    return;
  }
  if ([self awaitingInputTarget] || !self.ready ||
      [self.meta[@"restricted"] boolValue]) {
    [self discardGestures];
    return;
  }
  if (self.waitForPinchStart && !began && !(discrete && e.magnification))
    return;
  self.waitForPinchStart = ended;
  const auto amount = self.pinch + e.magnification;
  self.pinch = ended || fabs(amount) >= .06 ? 0. : amount;
  if (e.phase == NSEventPhaseCancelled || fabs(amount) < .06)
    return;
  NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
  auto f = [self viewport];
  if (!f.inside(p.x, p.y))
    return;
  const auto [x, y] = f.input(p.x, p.y, [self.meta[@"width"] doubleValue],
                              [self.meta[@"height"] doubleValue]);
  [self action:@"zoom"
        extras:@{
          @"x" : @(x),
          @"y" : @(y),
          @"delta" : @(amount > 0 ? 120 : -120)
        }];
}
- (void)mouseDown:(NSEvent *)e {
  self.afterChord = nil;
  [self cancelHover];
  if (self.pressedButtons & 1)
    return;
  self.afterPress = nil;
  [self dismissReadyDrag];
  finderOffer = nil;
  outsideDrag = nil;
  ++_gesture;
  hadDrag = false;
  captionRequest = {};
  self.pendingFocus = NO;
  self.dragStart = self.window.frame;
  self.lastMouse = self.dragPoint = eventPosition(e, self.window);
  retaking = [self.config[@"canRetake"] boolValue] &&
             ![self.meta[@"restricted"] boolValue] &&
             !(e.modifierFlags & (NSEventModifierFlagControl | NSEventModifierFlagOption |
                                  NSEventModifierFlagCommand | NSEventModifierFlagShift));
  if (retaking)
    return;
  if (![self isDesktop] && ([self.meta[@"restricted"] boolValue] ||
                            [self.config[@"paused"] boolValue] ||
                            ![self.config[@"canControl"] boolValue])) {
    self.localDrag = YES;
    return;
  }
  if ((e.modifierFlags & NSEventModifierFlagOption) && [self isDesktop] &&
      [self desktopZoom] > 1.) {
    self.panning = YES;
    return;
  }
  if ((e.modifierFlags & NSEventModifierFlagOption) &&
      !(e.modifierFlags & NSEventModifierFlagControl)) {
    if ([self isDesktop])
      [self.window performWindowDragWithEvent:e];
    else
      self.localDrag = YES;
    return;
  }
  NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
  if (![self isDesktop] && !self.changingSpace &&
      !(self.window.styleMask & NSWindowStyleMaskFullScreen)) {
    self.edges = (p.x < edgeWidth ? 1 : 0) |
                 (p.x > NSWidth(self.bounds) - edgeWidth ? 2 : 0) |
                 (p.y < edgeWidth ? 4 : 0) |
                 (p.y > NSHeight(self.bounds) - edgeWidth ? 8 : 0);
    if (self.edges)
      return;
    // Moving this Mac window must not depend on a remote foreground change.
    // Never guess a strip on client-drawn titles, menus or secure surfaces.
    if (e.clickCount == 1 && self.ready && [self.meta[@"systemDialog"] boolValue] &&
        ![self.meta[@"secureDialog"] boolValue] && !self.desired.width &&
        !self.issued.width && !self.pointerHeld &&
        zeph::inDialogTitle([self viewport], p.x, p.y,
                            [self.meta[@"width"] intValue], [self.meta[@"height"] intValue],
                            [self.meta[@"dpi"] intValue],
                            [self.meta[@"dialogCaptionPixels"] intValue])) {
      self.localDrag = YES;
      return;
    }
  }
  [self clickTrace:YES].record("event");
  [self pointer:e action:@"down" right:NO];
}
- (void)moveFromStart {
  NSPoint origin = self.dragStart.origin;
  [self.window
      setFrameOrigin:NSMakePoint(origin.x + self.dragPoint.x - self.lastMouse.x,
                                 origin.y + self.dragPoint.y -
                                     self.lastMouse.y)];
}
- (CGFloat)captionTravel {
  return hypot(self.dragPoint.x - self.lastMouse.x,
               self.dragPoint.y - self.lastMouse.y);
}
- (void)reportMacFrame {
  transitionSize.cancel([self.meta[@"migrated"] boolValue]);
  // Only persist a completed gesture with an accepted size. Mac screen
  // coordinates stay in the viewer, and no remote move is requested.
  saveAfterResize = false;
  [self sendMacFrame:@"macPlacement"];
}
- (NSArray *)macFrameOn:(NSScreen *)destination {
  if (!self.ready || !self.window || [self isDesktop] || self.changingSpace ||
      [self.meta[@"owner"] longLongValue] || [self.meta[@"menu"] boolValue] ||
      [self.meta[@"activeDialog"] boolValue] || [self.meta[@"restricted"] boolValue] ||
      self.window.miniaturized || (self.window.styleMask & NSWindowStyleMaskFullScreen))
    return nil;
  NSScreen *screen = self.window.screen ?: NSScreen.mainScreen;
  if (!screen) return nil;
  const NSRect safe = screen.visibleFrame, frame = self.window.frame;
  const auto x = zeph::anchor(NSMinX(frame) - NSMinX(safe), NSWidth(safe) - NSWidth(frame));
  const auto y = zeph::anchor(NSMaxY(safe) - NSMaxY(frame), NSHeight(safe) - NSHeight(frame));
  return @[(destination ?: screen).deviceDescription[@"NSScreenNumber"] ?: @0, @(x), @(y),
           @(NSWidth(self.bounds)), @(NSHeight(self.bounds))];
}
- (void)sendMacFrame:(NSString *)kind {
  NSArray *placement = [self macFrameOn:nil];
  if (!placement) return;
  const NSRect frame = self.window.frame;
  emitJSON(@{@"type" : kind, @"id" : self.meta[@"id"],
             @"epoch" : self.meta[@"epoch"], @"geometry" : self.meta[@"geometry"],
             @"track" : self.meta[@"track"], @"left" : @(NSMinX(frame)),
             @"top" : @(NSMaxY(frame)),
             @"macFrame" : placement,
             @"viewerGeneration" : self.config[@"viewerGeneration"] ?: @0});
}
- (void)traceCaptionPosition {
  if (!NSEqualPoints(self.window.frame.origin, self.dragStart.origin))
    [self reportMacFrame];
  [self clickTrace:YES].record(
      NSEqualPoints(self.window.frame.origin, self.dragStart.origin)
          ? "local-still"
          : "local-moved");
}
- (void)applyCaption:(zeph::Caption)kind {
  if (kind == zeph::Caption::None || !self.ready || self.edges ||
      [self isDesktop] || self.localDrag ||
      [self.meta[@"restricted"] boolValue] ||
      [self.config[@"paused"] boolValue] ||
      ![self.config[@"canControl"] boolValue] || self.issued.width > 0 ||
      self.desired.width > 0 ||
      !NSEqualRects(self.window.frame, self.dragStart))
    return;
  if (kind == zeph::Caption::Move) {
    self.localDrag = self.pressedButtons == 1;
    [self moveFromStart];
    if (!self.localDrag)
      [self traceCaptionPosition];
  } else if (kind == zeph::Caption::Fit) {
    [self clickTrace:YES].record("local-fit");
    [self fitWindow:nil];
  } else if (kind == zeph::Caption::Minimize) {
    [self clickTrace:YES].record("local-minimize");
    [self.window miniaturize:nil];
  }
}
- (void)receiveCaption:(NSDictionary *)reply {
  if (![reply[@"id"] isEqual:self.meta[@"id"]] ||
      ![reply[@"gesture"] isEqual:@(self.gesture)] ||
      ![reply[@"inputVersion"] isEqual:self.config[@"inputVersion"]] ||
      ![reply[@"epoch"] isEqual:self.meta[@"epoch"]] ||
      ![reply[@"track"] isEqual:self.meta[@"track"]] ||
      ![reply[@"geometry"] isEqual:self.meta[@"geometry"]])
    return;
  const auto kind = [reply[@"kind"] isEqual:@"move"]  ? zeph::Caption::Move
                    : [reply[@"kind"] isEqual:@"fit"] ? zeph::Caption::Fit
                    : [reply[@"kind"] isEqual:@"minimize"]
                        ? zeph::Caption::Minimize
                        : zeph::Caption::None;
  [self applyCaption:captionRequest.receive(self.gesture, kind,
                                            CACurrentMediaTime(),
                                            self.captionTravel)];
}
- (void)discardFilePromises {
  if (finderSession)
    *finderSession = false;
  finderSession.reset();
  auto waiting = std::exchange(finderRequests, {});
  for (auto &[_, ready] : waiting)
    ready({});
}
- (void)receiveFinderFile:(NSDictionary *)j {
  NSString *token = j[@"token"];
  if (!token.length)
    return;
  auto found = finderRequests.find(token.UTF8String);
  if (found == finderRequests.end())
    return;
  auto ready = std::move(found->second);
  finderRequests.erase(found);
  NSString *path = j[@"directory"];
  if (!path.isAbsolutePath || !finderSession || !*finderSession)
    return ready({});
  // Keep the per-item staging area until publication finishes. The viewer
  // gets only the save outcome, never the Finder destination.
  NSNumber *source = self.meta[@"id"], *generation = self.config[@"viewerGeneration"];
  auto finished = [token, source, generation](bool saved, bool copy) {
    dispatch_async(dispatch_get_main_queue(), ^{
      emitJSON(@{@"type": @"finderDone", @"token": token, @"id": source, @"saved": @(saved),
                 @"savedCopy": @(copy), @"viewerGeneration": generation ?: @0});
    });
  };
  ready({path, {}, std::move(finished)});
}
- (void)reportMissedDrag:(NSString *)reason {
  if (!self.meta || !reason || !self.ready)
    return;
  emitJSON(@{@"type": @"finderMiss", @"id": self.meta[@"id"], @"problem": reason,
             @"epoch": self.meta[@"epoch"], @"track": self.meta[@"track"],
             @"geometry": self.meta[@"geometry"], @"inputVersion": self.config[@"inputVersion"] ?: @0,
             @"viewerGeneration": self.config[@"viewerGeneration"] ?: @0});
}
- (BOOL)currentFileSelection:(NSDictionary *)offer {
  return offer && self.ready && !self.localDrag && !self.edges && !self.panning &&
      [self.meta[@"finderDrag"] boolValue] && [self.config[@"canControl"] boolValue] &&
      ![self.config[@"paused"] boolValue] && [offer[@"id"] isEqual:self.meta[@"id"]] &&
      [offer[@"epoch"] isEqual:self.meta[@"epoch"]] &&
      [offer[@"geometry"] isEqual:self.meta[@"geometry"]] &&
      [offer[@"track"] isEqual:self.meta[@"track"]] &&
      [offer[@"inputVersion"] isEqual:self.config[@"inputVersion"]] &&
      [offer[@"viewerGeneration"] isEqual:self.config[@"viewerGeneration"]];
}
- (std::vector<zeph::nativefile::Promise>)filePromises:(NSDictionary *)offer {
  using namespace zeph::nativefile;
  if (!finderSession)
    finderSession = std::make_shared<std::atomic_bool>(true);
  std::vector<Promise> promises;
  __weak Surface *weak = self;
  for (NSDictionary *item in offer[@"items"]) {
    NSString *token = item[@"token"];
    NSDictionary *request = @{@"type": @"finderFile", @"token": token, @"id": self.meta[@"id"],
        @"viewerGeneration": self.config[@"viewerGeneration"]};
    auto ask = [weak, token, request, grant = finderSession](Ready ready) {
      Surface *view = weak;
      if (!view || !*grant || view->finderRequests.size() >= 32 ||
          view->finderRequests.contains(token.UTF8String))
        return ready({});
      view->finderRequests.emplace(token.UTF8String, std::move(ready));
      emitJSON(request);
    };
    promises.push_back({item[@"name"], [item[@"folder"] boolValue] != NO,
                        finderSession, std::move(ask)});
  }
  return promises;
}
- (void)chooseFinderDestination {
  if (!readyDrag || !waitingForSelection || self.pressedButtons || self.window.attachedSheet ||
      ![self currentFileSelection:finderOffer] ||
      ![finderOffer[@"gesture"] isEqual:@(waitingForSelection)])
    return;
  NSDictionary *selection = finderOffer;
  finderOffer = nil;
  [self dismissReadyDrag];
  auto panel = [NSOpenPanel openPanel];
  panel.canChooseFiles = NO;
  panel.canChooseDirectories = YES;
  panel.canCreateDirectories = YES;
  panel.allowsMultipleSelection = NO;
  panel.prompt = word(self.config, @"保存到此处", @"儲存至此處", @"Save here");
  panel.message = word(self.config, @"选择保存位置，重名时保留两份。", @"選擇儲存位置，重名時保留兩份。",
                       @"Choose a folder. If a name is taken, keep both copies.");
  __weak Surface *weak = self;
  [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
    Surface *s = weak;
    NSURL *destination = panel.URL;
    if (response != NSModalResponseOK || !s || !s.window || !destination.isFileURL)
      return;
    if (![s currentFileSelection:selection] || s.pressedButtons || [s.config[@"linkPaused"] boolValue]) {
      [s showFeedback:word(s.config, @"选择已变化，请重新拖出文件", @"選取項目已變更，請重新拖出檔案",
                           @"Selection changed. Drag again.")];
      return;
    }
    auto offers = [s filePromises:selection];
    for (auto &offer : offers) {
      auto save = [destination, name = offer.name, grant = offer.session](zeph::nativefile::Staging root) {
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
          @autoreleasepool {
            zeph::nativefile::publishToFolder(root, grant, name, destination);
          }
        });
      };
      offer.request(std::move(save));
    }
  }];
}
- (BOOL)startFinderDrag:(NSEvent *)event {
  const bool retry = readyDrag && waitingForSelection && !self.pressedButtons;
  if (![self currentFileSelection:finderOffer] || !event || finderOffer[@"problem"] ||
      (!retry && self.pressedButtons != 1) ||
      ![finderOffer[@"gesture"] isEqual:@(retry ? waitingForSelection : self.gesture)])
    return NO;
  auto promises = [self filePromises:finderOffer];
  if (promises.empty())
    return NO;
  if (!retry)
    [self action:@"blur" extras:@{@"finderDrag": @YES, @"gesture": @(self.gesture)}];
  [self clearInteraction];
  const bool started = zeph::nativefile::begin(self, event, std::move(promises));
  if (!started) {
    [self reportMissedDrag:@"wait"];
    [self showFeedback:word(self.config, @"无法开始拖放，请重新拖出文件",
        @"無法開始拖放，請重新拖出檔案", @"Drag the selection out again.")];
  }
  return YES;
}
- (void)lateSelection:(NSDictionary *)j {
  if (!waitingForSelection || ![j[@"gesture"] isEqual:@(waitingForSelection)] ||
      ![self currentFileSelection:j] || readyDrag || [j[@"problem"] isEqual:@"preparing"])
    return;
  NSArray *items = j[@"items"];
  if (!items.count) {
    [self reportMissedDrag:j[@"problem"] ?: @"selection"];
    [self dismissReadyDrag];
    return;
  }
  finderOffer = j;
  NSString *title = items.count == 1 ? items.firstObject[@"name"] :
      [NSString stringWithFormat:word(self.config, @"%lu 个项目", @"%lu 個項目", @"%lu items"),
          (unsigned long)items.count];
  title = [NSString stringWithFormat:@"  ↗  %@  ·  %@  ",
      word(self.config, @"拖到访达或点击另存", @"拖至 Finder 或按一下另存", @"Drag to Finder or click to save"), title];
  auto label = [NSTextField labelWithString:title];
  label.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
  label.textColor = NSColor.whiteColor;
  label.alignment = NSTextAlignmentCenter;
  label.lineBreakMode = NSLineBreakByTruncatingMiddle;
  label.maximumNumberOfLines = 1;
  [label sizeToFit];
  const auto width = fmin(fmin(380., fmax(56., NSWidth(self.bounds) - 16)),
                          fmax(156., ceil(NSWidth(label.frame)) + 24));
  readyDrag = [[ZPReadyDrag alloc] initWithFrame:NSMakeRect(
      round((NSWidth(self.bounds) - width) / 2), fmin(22., NSHeight(self.bounds)/4), width, 34)];
  readyDrag.wantsLayer = YES;
  readyDrag.layer.cornerRadius = 11;
  readyDrag.layer.masksToBounds = YES;
  readyDrag.layer.backgroundColor = [NSColor colorWithSRGBRed:.025 green:.31 blue:.81 alpha:.96].CGColor;
  readyDrag.layer.zPosition = 170;
  label.frame = NSMakeRect(8, round((34 - NSHeight(label.frame)) / 2),
                           width - 16, NSHeight(label.frame));
  label.autoresizingMask = NSViewWidthSizable;
  [readyDrag addSubview:label];
  readyDrag.accessibilityElement = YES;
  readyDrag.accessibilityRole = NSAccessibilityButtonRole;
  readyDrag.toolTip = title;
  readyDrag.accessibilityLabel = title;
  readyDrag.autoresizingMask = NSViewMinXMargin | NSViewMaxXMargin | NSViewMaxYMargin;
  __weak Surface *weak = self;
  readyDrag.take = ^(NSEvent *event) { [weak startFinderDrag:event]; };
  readyDrag.choose = ^{ [weak chooseFinderDestination]; };
  [self addSubview:readyDrag];
  __weak ZPReadyDrag *badge = readyDrag;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
    Surface *owner = weak;
    if (owner && badge && owner->readyDrag == badge) {
      owner->finderOffer = nil;
      [owner dismissReadyDrag];
    }
  });
}
- (void)offerFinderFiles:(NSDictionary *)j {
  if (waitingForSelection) {
    [self lateSelection:j];
    return;
  }
  if (self.pressedButtons != 1 || ![j[@"gesture"] isEqual:@(self.gesture)] ||
      ![self currentFileSelection:j])
    return;
  finderOffer = j;
  if (outsideDrag && [j[@"problem"] isEqual:@"preparing"])
    [self showFeedback:word(self.config, @"正在读取选中项，稍候松开",
        @"正在讀取選取項目，稍後放開", @"Reading selection. Keep holding.")];
  // The immediate path is already in a matching leftMouseDragged callback.
  // An async reply may only start a session while the button remains down.
  if (outsideDrag && (NSEvent.pressedMouseButtons & 1))
    [self startFinderDrag:outsideDrag];
}
- (void)notifyFinderExit:(NSPoint)point {
  // Keep the remote press in Explorer. A point projected onto a different
  // Windows app must not move or release the selected files there.
  const auto area = [self viewport];
  auto [x, y] = area.input(point.x, point.y, [self.meta[@"width"] doubleValue],
                           [self.meta[@"height"] doubleValue]);
  [self action:@"move" extras:@{@"x": @(fmin(.999, fmax(0., x))),
      @"y": @(fmin(.999, fmax(0., y))), @"button": @0, @"gesture": @(self.gesture),
      @"finderOutside": @YES}];
}
- (void)mouseDragged:(NSEvent *)e {
  if (self.panning) {
    self.pan = NSMakePoint(self.pan.x + e.deltaX, self.pan.y - e.deltaY);
    auto f = [self viewport];
    self.pan = NSMakePoint(f.x - (NSWidth(self.bounds) - f.width) / 2,
                           f.y - (NSHeight(self.bounds) - f.height) / 2);
    self.needsLayout = YES;
    return;
  }
  // AppKit can also build a Quartz event from an already queued window-
  // relative location. A stationary release at the last drag coordinate
  // must not add our own left/bottom frame displacement a second time.
  // A new release coordinate still supplies the final coalesced movement.
  if (e.type == NSEventTypeLeftMouseUp && hadDrag &&
      NSEqualPoints(lastDragInWindow, e.locationInWindow) && e.deltaX == 0 &&
      e.deltaY == 0)
    return;
  lastDragInWindow = e.locationInWindow;
  // A coalesced final position is also handled here on mouse-up. Only
  // a genuine drag event invalidates an otherwise stationary title tap.
  if (e.type == NSEventTypeLeftMouseDragged)
    hadDrag = true;
  self.dragPoint = eventPosition(e, self.window);
  if (self.edges) {
    beforeFit = NSZeroRect;
    restoreFitPosition = false;
    NSRect r = self.dragStart;
    NSPoint now = self.dragPoint;
    CGFloat dx = now.x - self.lastMouse.x, dy = now.y - self.lastMouse.y;
    if (self.edges & 1) {
      dx = MIN(dx, NSWidth(r) - 64);
      r.origin.x += dx;
      r.size.width -= dx;
    }
    if (self.edges & 2)
      r.size.width = MAX(64., r.size.width + dx);
    if (self.edges & 4) {
      dy = MIN(dy, NSHeight(r) - 48);
      r.origin.y += dy;
      r.size.height -= dy;
    }
    if (self.edges & 8)
      r.size.height = MAX(48., r.size.height + dy);
    [self.window setFrame:r display:YES];
    [self queueLiveResize];
    return;
  }
  if (self.localDrag) {
    [self moveFromStart];
    return;
  }
  if (self.pressedButtons == 1 && [self.meta[@"finderDrag"] boolValue] &&
      e.type == NSEventTypeLeftMouseDragged) {
    const auto point = [self convertPoint:e.locationInWindow fromView:nil];
    const bool firstOutside = !outsideDrag;
    outsideDrag = NSPointInRect(point, self.bounds) ? nil : e;
    if (outsideDrag) {
      if ([self startFinderDrag:e])
        return;
      // Never leak an outward drag from Fusion Explorer as ordinary remote
      // pointer movement onto whatever Windows window lies behind it, even
      // when selection lookup returned "selection" or is still pending.
      if (firstOutside) {
        [self notifyFinderExit:point];
        if ([finderOffer[@"problem"] isEqual:@"preparing"])
          [self showFeedback:word(self.config, @"正在读取选中项，稍候松开",
              @"正在讀取選取項目，稍後放開", @"Reading selection. Keep holding.")];
      }
      return;
    }
  }
  if (self.pressedButtons & 1)
    [self pointer:e action:@"move" right:NO];
}
- (void)mouseUp:(NSEvent *)e {
  const NSPoint point = [self convertPoint:e.locationInWindow fromView:nil];
  if (self.pressedButtons == 1 && !self.localDrag && !self.edges)
    self.dragPoint = eventPosition(e, self.window);
  if (self.pressedButtons == 1 && !self.localDrag && !self.edges &&
      [self.meta[@"finderDrag"] boolValue] && !NSPointInRect(point, self.bounds) &&
      (outsideDrag || hadDrag || self.captionTravel >= 5.)) {
    NSString *why = finderOffer[@"problem"];
    if ([why isEqual:@"scope"] || [why isEqual:@"preparing"] || !finderOffer || finderOffer[@"items"]) {
      // Never route the final mouse-up to an unrelated Windows window when
      // the selection was not ready or is outside the agreed file roots.
      // AppKit may coalesce the entire outward motion into mouseUp.
      // End the press now and handle the reply as a late selection. No
      // Finder promise may start after release without another user action.
      if (!outsideDrag)
        [self notifyFinderExit:point];
      const auto gesture = self.gesture;
      NSDictionary *offer = finderOffer;
      [self action:@"blur" extras:@{@"finderDrag": @YES, @"gesture": @(gesture)}];
      [self clearInteraction];
      waitingForSelection = gesture;
      if (offer)
        [self lateSelection:offer];
      __weak Surface *weak = self;
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 1550 * NSEC_PER_MSEC),
                     dispatch_get_main_queue(), ^{
        Surface *owner = weak;
        if (owner && owner->waitingForSelection == gesture && !owner->readyDrag) {
          [owner reportMissedDrag:why ?: @"wait"];
          [owner dismissReadyDrag];
        }
      });
      return;
    }
    if ([why isEqual:@"selection"] || [why isEqual:@"unclearItem"]) {
      // Cancel the Windows Explorer drag safely instead of sending a mouse-up
      // outside Explorer bounds onto a background Windows application.
      if (!outsideDrag)
        [self notifyFinderExit:point];
      const auto gesture = self.gesture;
      [self action:@"blur" extras:@{@"finderDrag": @YES, @"gesture": @(gesture)}];
      [self clearInteraction];
      [self reportMissedDrag:why];
      return;
    }
  }
  finderOffer = nil;
  outsideDrag = nil;
  if (retaking) {
    retaking = false;
    const auto position = eventPosition(e, self.window);
    if (!hadDrag && [self.config[@"canRetake"] boolValue] &&
        std::hypot(position.x - self.lastMouse.x, position.y - self.lastMouse.y) <= 3)
      [self pointer:e action:@"retake" right:NO];
    return;
  }
  if (self.panning) {
    self.panning = NO;
    return;
  }
  // Coalesced events may carry the last point only in mouseUp.
  if (self.edges || self.localDrag)
    [self mouseDragged:e];
  if (self.edges) {
    self.edges = 0;
    saveAfterResize = true;
    self.desired = self.bounds.size;
    [self requestSize];
    return;
  }
  if (self.localDrag && (self.pressedButtons & 1))
    [self traceCaptionPosition];
  if (self.localDrag && hadDrag && [self.meta[@"systemDialog"] boolValue] &&
      !NSEqualPoints(self.window.frame.origin, self.dragStart.origin)) {
    emitJSON(@{@"type": @"dialogMoved", @"id": self.meta[@"id"] ?: @0,
               @"track": self.meta[@"track"] ?: @0,
               @"geometry": self.meta[@"geometry"] ?: @0,
               @"viewerGeneration": self.config[@"viewerGeneration"] ?: @0});
  }
  const BOOL clicked = !self.localDrag && !hadDrag;
  self.localDrag = NO;
  // Option-drag never sent a remote button-down.
  if (self.pressedButtons & 1) {
    auto afterPress = self.afterPress;
    self.afterPress = nil;
    [self clickTrace:NO].record("event");
    [self pointer:e action:@"up" right:NO];
    [self
        applyCaption:captionRequest.release(self.gesture, CACurrentMediaTime(),
                                            self.captionTravel)];
    if (clicked && afterPress && self.window.keyWindow)
      afterPress();
  }
}
- (void)rightMouseDown:(NSEvent *)e {
  captionRequest = {};
  [self pointer:e action:@"down" right:YES];
}
- (void)rightMouseDragged:(NSEvent *)e {
  if (self.pressedButtons & 2)
    [self pointer:e action:@"move" right:YES];
}
- (void)rightMouseUp:(NSEvent *)e {
  [self pointer:e action:@"up" right:YES];
}
- (void)scrollWheel:(NSEvent *)e {
  [self pointer:e action:@"wheel" right:NO];
}
static int virtualKey(NSEvent *e) {
  switch (e.keyCode) {
  case 0:
    return 'A';
  case 1:
    return 'S';
  case 2:
    return 'D';
  case 3:
    return 'F';
  case 4:
    return 'H';
  case 5:
    return 'G';
  case 6:
    return 'Z';
  case 7:
    return 'X';
  case 8:
    return 'C';
  case 9:
    return 'V';
  case 11:
    return 'B';
  case 12:
    return 'Q';
  case 13:
    return 'W';
  case 14:
    return 'E';
  case 15:
    return 'R';
  case 16:
    return 'Y';
  case 17:
    return 'T';
  case 18:
    return '1';
  case 19:
    return '2';
  case 20:
    return '3';
  case 21:
    return '4';
  case 22:
    return '6';
  case 23:
    return '5';
  case 24:
    return 0xbb;
  case 25:
    return '9';
  case 26:
    return '7';
  case 27:
    return 0xbd;
  case 28:
    return '8';
  case 29:
    return '0';
  case 30:
    return 0xdd;
  case 31:
    return 'O';
  case 32:
    return 'U';
  case 33:
    return 0xdb;
  case 34:
    return 'I';
  case 35:
    return 'P';
  case 37:
    return 'L';
  case 38:
    return 'J';
  case 39:
    return 0xde;
  case 40:
    return 'K';
  case 41:
    return 0xba;
  case 42:
    return 0xdc;
  case 43:
    return 0xbc;
  case 44:
    return 0xbf;
  case 45:
    return 'N';
  case 46:
    return 'M';
  case 47:
    return 0xbe;
  case 49:
    return 0x20;
  case 50:
    return 0xc0;
  case 36:
  case 76:
    return 13;
  case 48:
    return 9;
  case 51:
    return 8;
  case 117:
    return 46;
  case 53:
    return 27;
  case 123:
    return 37;
  case 124:
    return 39;
  case 125:
    return 40;
  case 126:
    return 38;
  case 115:
    return 36;
  case 119:
    return 35;
  case 116:
    return 33;
  case 121:
    return 34;
  }
  NSString *s = e.charactersIgnoringModifiers.uppercaseString;
  if (s.length == 1) {
    unichar c = [s characterAtIndex:0];
    if (c >= 32 && c <= 90)
      return c;
    if (c >= NSF1FunctionKey && c <= NSF12FunctionKey)
      return 112 + c - NSF1FunctionKey;
  }
  return 0;
}
- (void)key:(int)vk down:(BOOL)down {
  if (!vk)
    return;
  if (down && vk == 'C' && [self.held containsObject:@17])
    [self action:@"key" extras:@{@"vk": @(vk), @"down": @YES, @"copyGesture": @YES}];
  else
    [self action:@"key" extras:@{@"vk" : @(vk), @"down" : @(down)}];
  if (down)
    [self.held addObject:@(vk)];
  else
    [self.held removeObject:@(vk)];
}
static zk::Chord chord(NSEvent *e) {
  unsigned mods = 0;
  auto flags = e.modifierFlags;
  if (flags & NSEventModifierFlagShift)
    mods |= zk::shift;
  if (flags & NSEventModifierFlagControl)
    mods |= zk::control;
  if (flags & NSEventModifierFlagOption)
    mods |= zk::option;
  if (flags & NSEventModifierFlagCommand)
    mods |= zk::command;
  return {virtualKey(e), mods};
}
- (BOOL)performKeyEquivalent:(NSEvent *)e {
  if (e.type == NSEventTypeKeyDown &&
      e.modifierFlags & NSEventModifierFlagCommand) {
    if (!zk::local(chord(e))) {
      [self keyDown:e];
      return YES;
    }
  }
  return [super performKeyEquivalent:e];
}
- (void)syncModifiers:(unsigned)mods {
  for (NSNumber *key in @[ @16, @17, @18 ]) {
    auto mask = key.intValue == 16   ? zk::shift
                : key.intValue == 17 ? zk::control
                                     : zk::option;
    BOOL down = (mods & mask) != 0;
    if (down != [self.held containsObject:key])
      [self key:key.intValue down:down];
  }
}
- (DeskKey)desktopKeyOverride { return deskKey; }
- (BOOL)rawInput {
  if ([self isDesktop]) {
    if (deskKey != DeskKey::Default)
      return deskKey != DeskKey::Mac;
    if ([self.config[@"desktopIme"] isEqual:@"windows"])
      return YES;
  }
  return [self.config[@"rawKeys"] boolValue];
}
- (void)refreshControl {
  auto tr = [&](NSString *zh, NSString *tw, NSString *en) {
    return word(self.config, zh, tw, en);
  };
  if ([self.config[@"linkPaused"] boolValue])
    self.controlState.stringValue = tr(@"控制超时", @"控制逾時", @"Control timeout");
  else if ([self.config[@"manual"] boolValue] || [self.config[@"inputHeld"] boolValue])
    self.controlState.stringValue = tr(@"已暂停", @"已暫停", @"Paused");
  else if ([self.config[@"paused"] boolValue])
    self.controlState.stringValue =
        tr(@"本机优先", @"本機優先", @"Local control");
  else if (![self.config[@"canControl"] boolValue])
    self.controlState.stringValue = tr(@"仅查看", @"僅檢視", @"View only");
  else if ([self.config[@"refreshing"] boolValue])
    self.controlState.stringValue = tr(@"恢复中", @"恢復中", @"Resuming");
  else if ([self.config[@"clickToResume"] boolValue])
    self.controlState.stringValue = tr(@"请点选", @"請點選", @"Click first");
  else if (deskKey == DeskKey::Default)
    self.controlState.stringValue = tr(@"可操作", @"可操作", @"Control");
  else if (deskKey == DeskKey::Raw)
    self.controlState.stringValue = tr(@"直通 ⌃⌥⎋", @"直通 ⌃⌥⎋", @"Raw ⌃⌥⎋");
  else
    self.controlState.stringValue =
        deskKey == DeskKey::Mac ? @"Mac ⌃⌥⎋" : @"Win ⌃⌥⎋";
  if (![self.config[@"canControl"] boolValue])
    self.controlState.toolTip =
        tr(@"仅查看。Windows 未允许使用键盘和鼠标。",
           @"僅檢視。Windows 未允許使用鍵盤和滑鼠。",
           @"View only. Windows has not granted keyboard and mouse access.");
  else if ([self.config[@"linkPaused"] boolValue] || [self.config[@"refreshing"] boolValue])
    self.controlState.toolTip =
        tr(@"正在恢复连接。如 Windows 前台窗口未变，画面更新后可以继续输入。",
           @"正在恢復連線。若 Windows 前景視窗未變，畫面更新後就能繼續輸入。",
           @"Reconnecting. If the same window stays active, typing will resume when the picture updates.");
  else if ([self.config[@"inputHeld"] boolValue] && ![self.config[@"manual"] boolValue])
    self.controlState.toolTip =
        tr(@"已在 Mac 暂停操作。从「更多」菜单恢复控制。",
           @"已在 Mac 暫停操作。從「更多」選單恢復控制。",
           @"Input paused on this Mac. Resume control from More.");
  else if ([self.config[@"manual"] boolValue])
    self.controlState.toolTip =
        tr(@"Windows 端已暂停控制。请等待对方恢复。",
           @"Windows 端已暫停控制。請等待對方恢復。",
           @"Control is paused on Windows. Wait for it to resume.");
  else if ([self.config[@"paused"] boolValue])
    self.controlState.toolTip =
        tr(@"Windows 本机正在操作。交还控制后请重新点击。",
           @"Windows 本機正在操作。交還控制後請重新點選。",
           @"Someone is using Windows. Click again when control returns.");
  else if ([self.config[@"desktopRefusal"] isEqual:@"restricted"])
    self.controlState.toolTip =
        tr(@"请在 Windows 本机操作管理员窗口，点击普通窗口后继续远程输入。",
           @"請在 Windows 本機操作系統管理員視窗，點選一般視窗後繼續遠端輸入。",
           @"Handle the admin window on Windows. Click a standard window to resume input.");
  else if ([self.config[@"clickToResume"] boolValue])
    self.controlState.toolTip =
        tr(@"先点击要操作的窗口，再使用键盘。",
           @"先點選要操作的視窗，再使用鍵盤。",
           @"Click the window you want to control before typing.");
  else
    self.controlState.toolTip =
        tr(@"按 ⌃⌥Esc 释放按键。再次点击远端后继续输入。",
           @"按 ⌃⌥Esc 釋放按鍵。再次點選遠端後繼續輸入。",
           @"Press ⌃⌥Esc to release keys. Click the "
           @"remote desktop to resume typing.");
}
- (BOOL)canType {
  return self.ready && ![self awaitingInputTarget] &&
         ![self.meta[@"restricted"] boolValue] && !self.issued.width && !self.desired.width;
}
- (BOOL)canUseDesktopKeys {
  const BOOL responderReady =
      self.window.firstResponder == self ||
      (self.commandPopup && self.window.firstResponder == self.commandPopup);
  return [self canType] && [self isDesktop] && self.window.isKeyWindow &&
         responderReady && !self.pointerHeld && !self.localDrag;
}
- (BOOL)canUseOverlayDesktopKeys {
  return [self canType] && [self isDesktop] && self.window &&
         !self.pointerHeld && !self.localDrag;
}
- (void)centerOnMac:(id)sender {
  if ([self isDesktop] || self.window.parentWindow || self.window.miniaturized ||
      (self.window.styleMask & NSWindowStyleMaskFullScreen))
    return;
  const auto safe = (self.window.screen ?: NSScreen.mainScreen).visibleFrame;
  const auto size = self.window.frame.size;
  [self.window setFrameOrigin:NSMakePoint(round(NSMidX(safe) - size.width / 2),
                                          round(NSMidY(safe) - size.height / 2))];
  [self reportMacFrame];
}
- (BOOL)validateMenuItem:(NSMenuItem *)item {
  if (item.action == @selector(fitWindow:) && ![self isDesktop]) {
    item.title = beforeFit.size.width
        ? word(self.config, @"还原窗口大小", @"還原視窗大小", @"Restore Window Size")
        : word(self.config, @"适应当前屏幕", @"符合目前螢幕", @"Fit to Screen");
    return self.ready && [self.config[@"canControl"] boolValue] &&
           ![self.config[@"paused"] boolValue] && ![self.meta[@"restricted"] boolValue] &&
           !self.issued.width && !self.desired.width && !(self.window.styleMask & NSWindowStyleMaskFullScreen);
  }
  if (item.action == @selector(centerOnMac:))
    return ![self isDesktop] && !self.window.parentWindow && !self.window.miniaturized &&
           !(self.window.styleMask & NSWindowStyleMaskFullScreen);
  if (item.action == @selector(sendFilesHere:))
    return [self canSendFilesHere];
  if (item.action == @selector(toolsAction:) && item.tag == 27)
    return [self isDesktop] && [self.config[@"privacyAvailable"] boolValue];
  if (item.action == @selector(localZoomStep:))
    return [self canZoomLocally];
  if (item.action != @selector(desktopKey:))
    return YES;
  auto key = DeskKey(item.tag);
  item.state = (key != DeskKey::Default && key == deskKey)
                   ? NSControlStateValueOn
                   : NSControlStateValueOff;
  if (key == DeskKey::Default)
    return [self isDesktop];
  const BOOL overlayItem = [item isKindOfClass:ZPCommandItem.class] ||
                           item.representedObject == self;
  return (overlayItem ? [self canUseOverlayDesktopKeys] : [self canUseDesktopKeys]) &&
         !self.held.count;
}
- (void)releaseDesktopKeys {
  if (![self isDesktop])
    return;
  [self action:@"blur" extras:@{}];
  [self clearInteraction];
}
- (void)desktopKey:(NSMenuItem *)sender {
  if ([self isDesktop] && self.window) {
    if (!self.window.isKeyWindow)
      [self.window makeKeyWindow];
    if (self.window.firstResponder != self)
      [self.window makeFirstResponder:self];
  }
  if (![self validateMenuItem:sender]) {
    if (DeskKey(sender.tag) == DeskKey::Start)
      [self showFeedback:word(self.config, @"请先点选桌面，再打开开始菜单",
                              @"請先點選桌面，再開啟開始功能表", @"Click the desktop first.")];
    return;
  }
  auto key = DeskKey(sender.tag);
  NSString *shortcut = nil;
  int modifier = 0;
  int vk = 9;
  switch (key) {
  case DeskKey::Default:
    [self releaseDesktopKeys];
    return;
  case DeskKey::Raw:
  case DeskKey::Mac:
  case DeskKey::Windows:
    [self cancelComposition];
    deskKey = key == deskKey ? DeskKey::Default : key;
    [self refreshControl];
    [self refreshToolbar];
    [self showTools];
    return;
  case DeskKey::Start:
    shortcut = @"start";
    modifier = 17;
    vk = 27;
    break;
  case DeskKey::Switch:
    shortcut = @"switch";
    modifier = 18;
    break;
  case DeskKey::Tasks:
    shortcut = @"tasks";
    modifier = 91;
    break;
  default:
    return;
  }
  if (self.hasMarkedText)
    return;
  if (shortcut && [self.config[@"desktopShortcut"] boolValue]) {
    [self action:@"desktopShortcut" extras:@{@"shortcut" : shortcut}];
    return;
  }
  [self key:modifier down:YES];
  [self key:vk down:YES];
  [self key:vk down:NO];
  [self key:modifier down:NO];
}
// Keep only the user's own ⌘V. A remote receipt alone must never create
// an input event or retarget an earlier paste to another window.
- (void)cancelPendingPaste {
  if (!pasteTimer && !pendingPaste && !pasteProblem)
    return;
  [pasteTimer invalidate];
  pasteTimer = nil;
  pendingPaste = nil;
  pasteProblem = false;
  [self refreshNotice];
}
- (void)checkPendingPaste {
  const auto elapsed = CACurrentMediaTime() - pasteStarted;
  if (pasteProblem) {
    if (elapsed > 2)
      [self cancelPendingPaste];
    return;
  }
  NSDictionary *state = self.config[@"pasteStatus"];
  if (!pendingPaste || !self.window.isKeyWindow || self.window.firstResponder != self ||
      ![self canType] || self.hasMarkedText || self.pointerHeld || self.localDrag ||
      pasteEpoch != [state[@"epoch"] unsignedIntegerValue] ||
      pasteRevision != NSUInteger(NSPasteboard.generalPasteboard.changeCount + 1)) {
    [self cancelPendingPaste];
    return;
  }
  const BOOL match = pasteRevision == [state[@"revision"] unsignedIntegerValue];
  // Never send a stale Windows Ctrl+V or wait for an impossible receipt
  // for content that predates sharing or was excluded by the source.
  if (elapsed > 8 || pasteRevision == [state[@"unsent"] unsignedIntegerValue] ||
      (match && [state[@"failed"] boolValue])) {
    pendingPaste = nil;
    pasteProblem = true;
    pasteStarted = CACurrentMediaTime();
  } else if (match && [state[@"ready"] boolValue]) {
    NSEvent *userPaste = pendingPaste;
    [self cancelPendingPaste];
    [self keyDown:userPaste];
    [pressedCodes removeIndex:userPaste.keyCode];
    return;
  }
  [self refreshNotice];
}
- (BOOL)waitForClipboard:(NSEvent *)event {
  NSDictionary *state = self.config[@"pasteStatus"];
  if (![state[@"epoch"] unsignedIntegerValue])
    return NO;
  auto board = NSPasteboard.generalPasteboard;
  const auto revision = NSUInteger(board.changeCount + 1);
  if ([board.types containsObject:NSPasteboardTypeFileURL] ||
      [board.types containsObject:@"org.zephpane.clipboard.received"])
    return NO;
  // Inspect formats, not contents. V2 speaks only for pictures. A Windows
  // copy, an explicit file paste or a disabled format keeps its own path.
  const BOOL image = [state[@"images"] boolValue] &&
      [board availableTypeFromArray:@[NSPasteboardTypePNG, NSPasteboardTypeTIFF, @"public.jpeg"]];
  const BOOL text = [state[@"text"] boolValue] &&
      [board availableTypeFromArray:@[NSPasteboardTypeString]];
  if (!image && !text)
    return NO;
  if (revision == [state[@"revision"] unsignedIntegerValue] && [state[@"ready"] boolValue])
    return NO;
  if (event.isARepeat)
    return YES;
  pasteEpoch = [state[@"epoch"] unsignedIntegerValue];
  pasteRevision = revision;
  pendingPaste = event;
  pasteStarted = CACurrentMediaTime();
  __weak Surface *weak = self;
  pasteTimer = [NSTimer scheduledTimerWithTimeInterval:0.2 repeats:YES block:^(NSTimer *timer) {
    Surface *view = weak;
    if (view) [view checkPendingPaste];
    else [timer invalidate];
  }];
  [self checkPendingPaste];
  return YES;
}
- (void)keyDown:(NSEvent *)e {
  if (!e.isARepeat) {
    self.afterChord = nil;
    [self cancelPendingPaste];
  }
  auto modifiers = e.modifierFlags &
                   (NSEventModifierFlagCommand | NSEventModifierFlagOption |
                    NSEventModifierFlagControl | NSEventModifierFlagShift);
  if ([self isDesktop] && e.keyCode == 53 &&
      modifiers == (NSEventModifierFlagControl | NSEventModifierFlagOption)) {
    if (!e.isARepeat)
      [self releaseDesktopKeys];
    return;
  }
  if (![self canType])
    return;
  if (e.isARepeat && ![pressedCodes containsIndex:e.keyCode])
    return;
  if ((e.modifierFlags &
       (NSEventModifierFlagCommand | NSEventModifierFlagControl |
        NSEventModifierFlagOption)) ||
      [self rawInput]) {
    auto input = chord(e);
    NSString *profile = self.config[@"keyProfile"] ?: @"office";
    auto key = bindings.resolve(profile.UTF8String, input);
    if (!key)
      return;
    if ((input.mods & zk::command) && [self.held containsObject:@(key->vk)])
      return;
    if (key->vk == 'V' && key->mods == zk::control &&
        input.mods == zk::command && [self waitForClipboard:e])
      return;
    if (key->vk == 'V' && key->mods == zk::control &&
        [self.config[@"filePaste"] boolValue]) {
      auto board = NSPasteboard.generalPasteboard;
      if ([board.types containsObject:NSPasteboardTypeFileURL] &&
          ![board.types containsObject:@"org.zephpane.clipboard.received"]) {
        if (!e.isARepeat)
          [self action:@"pasteRequest" extras:@{@"board": @(board.changeCount + 1)}];
        return;
      }
    }
    [pressedCodes addIndex:e.keyCode];
    [self syncModifiers:key->mods];
    [self key:key->vk down:YES];
    // AppKit may consume keyUp for Command shortcuts.
    if (input.mods & zk::command) {
      [self key:key->vk down:NO];
      [self syncModifiers:0];
    }
    return;
  }
  [pressedCodes addIndex:e.keyCode];
  self.usedLocalIME = YES;
  [self interpretKeyEvents:@[ e ]];
}
- (void)finishChord {
  if (self.held.count || !self.afterChord)
    return;
  auto done = self.afterChord;
  self.afterChord = nil;
  if (self.window.keyWindow && [self canType])
    done();
}
- (void)keyUp:(NSEvent *)e {
  [pressedCodes removeIndex:e.keyCode];
  int k = virtualKey(e);
  if ([self.held containsObject:@(k)])
    [self key:k down:NO];
  [self finishChord];
}
- (void)flagsChanged:(NSEvent *)e {
  if (!(e.modifierFlags & NSEventModifierFlagOption) &&
      [self.held containsObject:@18])
    [self key:18 down:NO];
  if (!(e.modifierFlags &
        (NSEventModifierFlagControl | NSEventModifierFlagCommand)) &&
      [self.held containsObject:@17])
    [self key:17 down:NO];
  if (!(e.modifierFlags & NSEventModifierFlagShift) &&
      [self.held containsObject:@16])
    [self key:16 down:NO];
  [self finishChord];
}
- (void)doCommandBySelector:(SEL)selector {
  if (![self canType])
    return;
  if (self.hasMarkedText) {
    // Candidate navigation, deletion and Return belong to the input
    // method until it calls insertText: or ends the composition.
    if (selector == @selector(cancelOperation:))
      [self cancelComposition];
    return;
  }
  const auto event = NSApp.currentEvent;
  const BOOL keyboard = event && event.type == NSEventTypeKeyDown;
  int key = 0;
  if (selector == @selector(deleteBackward:))
    key = 8;
  else if (selector == @selector(deleteForward:))
    key = 46;
  else if (selector == @selector(insertNewline:) || selector == @selector(insertLineBreak:))
    key = 13;
  else if (selector == @selector(insertTab:) || selector == @selector(insertBacktab:))
    key = 9;
  else if (selector == @selector(cancelOperation:))
    key = 27;
  else if (keyboard)
    key = virtualKey(event);
  if (!key)
    return;
  // AppKit sends a selector for Shift+arrows/Return/Tab instead of text.
  const bool shift = selector == @selector(insertBacktab:) ||
                     (keyboard && (event.modifierFlags & NSEventModifierFlagShift));
  [self syncModifiers:shift ? zk::shift : 0];
  [self key:key down:YES];
  [self key:key down:NO];
  if (shift)
    [self syncModifiers:0];
}
- (void)insertText:(id)s replacementRange:(NSRange)r {
  [self unmarkText];
  self.caretAt = 0;
  if (![self canType])
    return;
  NSString *text = [s isKindOfClass:NSAttributedString.class] ? [s string] : s;
  if (text.length)
    [self action:@"text" extras:@{@"text" : text}];
}
- (NSPoint)compositionPoint {
  const NSPoint pos = NSEqualPoints(self.caret, NSZeroPoint)
                        ? NSMakePoint(14, NSHeight(self.bounds) - 38)
                        : self.caret;
  return NSMakePoint(MAX(0., MIN(pos.x, NSWidth(self.bounds) - 2)),
                     MAX(0., MIN(pos.y, NSHeight(self.bounds) - 20)));
}
- (void)positionPreedit {
  if (!self.preedit || self.preedit.hidden)
    return;
  const NSPoint pos = [self compositionPoint];
  const CGFloat width = MIN(MAX(28., self.preedit.attributedStringValue.size.width + 16),
                            MAX(1., NSWidth(self.bounds) - 12));
  self.preedit.frame = NSMakeRect(MAX(6., MIN(pos.x - 4, NSWidth(self.bounds) - width - 6)),
      MAX(3., MIN(pos.y, NSHeight(self.bounds) - 26)), width, 23);
}
- (void)setMarkedText:(id)s
        selectedRange:(NSRange)sel
     replacementRange:(NSRange)r {
  if (![self canType])
    return;
  NSString *text = [s isKindOfClass:NSAttributedString.class] ? [s string] : s;
  if (!text.length) {
    [self unmarkText];
    return;
  }
  self.marked = text;
  const auto start = MIN(sel.location, text.length);
  self.markedSelection = NSMakeRange(start, MIN(sel.length, text.length - start));
  if (!self.window || [self.config[@"secureDesktop"] boolValue])
    return;
  if (!self.preedit) {
    self.preedit = [[PreeditLabel alloc] initWithFrame:NSZeroRect];
    self.preedit.editable = self.preedit.selectable = NO;
    self.preedit.bordered = self.preedit.bezeled = NO;
    self.preedit.focusRingType = NSFocusRingTypeNone;
    self.preedit.drawsBackground = YES;
    self.preedit.backgroundColor = NSColor.controlBackgroundColor;
    self.preedit.lineBreakMode = NSLineBreakByTruncatingHead;
    self.preedit.wantsLayer = YES;
    self.preedit.layer.cornerRadius = 5;
    self.preedit.layer.masksToBounds = YES;
    [self addSubview:self.preedit];
  }
  auto display = [[NSMutableAttributedString alloc] initWithString:text attributes:@{
      NSFontAttributeName: [NSFont systemFontOfSize:14],
      NSForegroundColorAttributeName: NSColor.labelColor,
      NSUnderlineStyleAttributeName: @(NSUnderlineStyleSingle)}];
  if (self.markedSelection.length)
    [display addAttribute:NSBackgroundColorAttributeName value:NSColor.selectedTextBackgroundColor
                    range:self.markedSelection];
  self.preedit.attributedStringValue = display;
  self.preedit.hidden = NO;
  [self positionPreedit];
}
- (void)unmarkText {
  self.marked = nil;
  self.markedSelection = NSMakeRange(0, 0);
  self.preedit.hidden = YES;
  self.preedit.stringValue = @"";
}
- (BOOL)hasMarkedText {
  return self.marked.length > 0;
}
- (NSRange)markedRange {
  return self.hasMarkedText ? NSMakeRange(0, self.marked.length)
                            : NSMakeRange(NSNotFound, 0);
}
- (NSRange)selectedRange {
  return self.markedSelection;
}
- (NSArray *)validAttributesForMarkedText {
  return @[ NSUnderlineStyleAttributeName, NSMarkedClauseSegmentAttributeName ];
}
- (NSAttributedString *)attributedSubstringForProposedRange:(NSRange)r
                                                actualRange:(NSRangePointer)a {
  if (a)
    *a = NSMakeRange(NSNotFound, 0);
  if (r.location >= self.marked.length || !r.length)
    return nil;
  r.length = MIN(r.length, self.marked.length - r.location);
  if (a)
    *a = r;
  return [[NSAttributedString alloc] initWithString:[self.marked substringWithRange:r]];
}
- (NSUInteger)characterIndexForPoint:(NSPoint)p {
  return NSNotFound;
}
- (NSRect)firstRectForCharacterRange:(NSRange)r actualRange:(NSRangePointer)a {
  if (a)
    *a = r;
  if (CACurrentMediaTime() - self.caretAt > .24 &&
      [self sendAX:@{@"action" : @"caret"}])
    self.caretAt = CACurrentMediaTime();
  NSPoint pos = [self compositionPoint];
  if (self.hasMarkedText && self.preedit && !self.preedit.hidden) {
    const auto field = self.preedit.frame;
    const auto before = [self.marked substringToIndex:MIN(r.location, self.marked.length)];
    const auto offset = [before sizeWithAttributes:@{NSFontAttributeName:[NSFont systemFontOfSize:14]}].width;
    pos = NSMakePoint(MIN(NSMaxX(field) - 2, NSMinX(field) + 3 + offset), NSMinY(field));
  }
  return [self.window
      convertRectToScreen:[self convertRect:NSMakeRect(pos.x, pos.y, 1, 20)
                                     toView:nil]];
}
- (void)updateDisplayControls {
  if (!self.screenChoice)
    return;
  NSArray *screens = self.config[@"screens"];
  const auto count = screens.count;
  auto tr = [&](NSString *zh, NSString *tw, NSString *en) {
    return word(self.config, zh, tw, en);
  };
  auto setup = [](NSButton *button, bool available, bool on, NSString *symbol, NSString *label) {
    button.hidden = !available;
    button.image = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:nil];
    button.contentTintColor = on ? NSColor.controlAccentColor : NSColor.labelColor;
    button.toolTip = label;
    [button setAccessibilityLabel:label];
  };
  const bool privateScreen = [self.config[@"privacyOn"] boolValue];
  const bool canUsePrivacy = [self.config[@"privacyAvailable"] boolValue];
  NSString *privacyLabel = tr(@"Windows 隐私屏", @"Windows 隱私螢幕", @"Windows privacy screen");
  self.privacyButton.toolTip =
      (!canUsePrivacy || (!privateScreen && [self.config[@"privacyReason"] length])) ?
                      [NSString stringWithFormat:@"%@ · %@", privacyLabel,
                       self.config[@"privacyReason"] ?: @"—"] :
      privateScreen ? tr(@"关闭隐私屏", @"關閉隱私螢幕", @"Turn off privacy screen")
                    : tr(@"开启 Windows 隐私屏", @"開啟 Windows 隱私螢幕",
                         @"Turn on Windows privacy screen");
  self.privacyButton.enabled = canUsePrivacy;
  self.privacyButton.state = privateScreen ? NSControlStateValueOn : NSControlStateValueOff;
  [self.privacyButton setAccessibilityLabel:privacyLabel];
  [self.privacyButton setAccessibilityHelp:self.privacyButton.toolTip];
  if (self.tools)
    [self refreshToolbar];
  const bool matched = [self.config[@"desktopMatched"] boolValue] ||
                       [self.config[@"desktopRestorePending"] boolValue];
  setup(self.aspectButton, [self.config[@"desktopMatchAvailable"] boolValue], matched,
        matched ? @"aspectratio.fill" : @"aspectratio",
        matched ? tr(@"还原 Windows 分辨率", @"還原 Windows 解析度", @"Restore Windows resolution")
                : tr(@"匹配 Mac 比例", @"符合 Mac 比例", @"Match Mac aspect"));
  const bool quick = count >= 2 && count <= 3 && ![self.config[@"secureDesktop"] boolValue];
  self.quickScreens.hidden = !quick;
  self.screenChoice.hidden = quick || count < 2;
  if (count < 2)
    return;
  const auto selected = [self.config[@"allScreens"] boolValue] ? count :
      [screens indexOfObject:self.config[@"display"] ?: @""];
  const auto caption = tr(@"选择 Windows 显示器", @"選擇 Windows 顯示器", @"Choose a Windows display");
  [self.screenChoice setAccessibilityLabel:caption];
  [self.quickScreens setAccessibilityLabel:caption];
  if (quick)
    self.quickScreens.segmentCount = count + 1;
  else
    [self.screenChoice removeAllItems];
  NSArray *virtuals = self.config[@"virtualDisplays"];
  for (NSUInteger i = 0; i <= count; ++i) {
    const bool all = i == count;
    const bool virtualScreen = !all && [virtuals containsObject:screens[i]];
    NSString *label = nil;
    if (all)
      label = tr(@"全部", @"全部", @"All");
    else
      label = screenName(self.config, screens[i]);
    NSString *tip = all ? tr(@"每块屏幕各开一个窗口", @"每個螢幕各開一個視窗",
                              @"Open a window for each display") : label;
    if (virtualScreen) {
      NSDictionary *v = self.config[@"virtualInfo"][screens[i]];
      if ([v[@"name"] length] && [v[@"width"] intValue] && [v[@"height"] intValue]) {
        tip = [NSString stringWithFormat:@"%@ · %@ × %@", v[@"name"], v[@"width"], v[@"height"]];
        if ([v[@"hz"] intValue])
          tip = [tip stringByAppendingFormat:@" · %@ Hz", v[@"hz"]];
        if ([v[@"hdr"] boolValue])
          tip = [tip stringByAppendingString:@" · HDR"];
      }
      if ([v[@"fit"] boolValue] && i != selected)
        tip = [tip stringByAppendingString:tr(@" · 切换并匹配 Mac 比例", @" · 切換並符合 Mac 比例",
                                              @" · Switch and match Mac aspect")];
    }
    if (quick) {
      [self.quickScreens setLabel:label forSegment:i];
      [self.quickScreens setToolTip:tip forSegment:i];
      [self.quickScreens setWidth:0 forSegment:i];
    } else {
      [self.screenChoice addItemWithTitle:label];
      self.screenChoice.lastItem.toolTip = tip;
    }
  }
  if (quick)
    self.quickScreens.selectedSegment = selected == NSNotFound ? -1 : (NSInteger)selected;
  else if (selected != NSNotFound)
    [self.screenChoice selectItemAtIndex:selected];
  self.needsLayout = YES;
}
- (void)screenSelected:(NSControl *)sender {
  NSArray *screens = self.config[@"screens"];
  NSInteger choice = sender == self.quickScreens ? self.quickScreens.selectedSegment :
      self.screenChoice.indexOfSelectedItem;
  if (choice < 0 || (NSUInteger)choice > screens.count || screens.count < 2)
    return;
  const auto idx = (NSUInteger)choice;
  // Reflect the last confirmed screen until the host changes the view.
  // A denied request must never leave the wrong display highlighted.
  [self updateDisplayControls];
  const bool all = idx == screens.count;
  if (all == [self.config[@"allScreens"] boolValue] &&
      (all || [screens[idx] isEqual:self.config[@"display"]]))
    return;
  emitJSON(@{@"type" : @"view", @"kind" : @"screen",
             @"epoch": self.meta[@"epoch"] ?: @0,
             @"viewerGeneration": self.config[@"viewerGeneration"] ?: @0,
             @"display" : all ? @"" : screens[idx], @"all" : @(all)});
}
- (void)toggleFusion:(id)sender {
  if ([self.config[@"secureDesktop"] boolValue])
    emitJSON(@{@"type" : @"view", @"kind" : @"sas"});
  else
    emitJSON(@{@"type" : @"view", @"kind" : @"fusion"});
}
- (void)sendDisplayControl:(NSString *)control enabled:(BOOL)enabled {
  if (![self isDesktop] || [self.config[@"secureDesktop"] boolValue])
    return;
  emitJSON(@{@"type": @"displayControl", @"control": control, @"enabled": @(enabled),
             @"display": self.config[@"display"] ?: @"", @"epoch": self.meta[@"epoch"] ?: @0,
             @"viewerGeneration": self.config[@"viewerGeneration"] ?: @0});
}
- (void)togglePrivacy:(id)sender {
  if (![self.config[@"privacyAvailable"] boolValue])
    return;
  const BOOL enable = ![self.config[@"privacyOn"] boolValue];
  [self showFeedback:enable ? word(self.config, @"正在开启隐私屏…", @"正在開啟隱私螢幕…", @"Turning privacy on…")
                            : word(self.config, @"正在关闭隐私屏…", @"正在關閉隱私螢幕…", @"Turning privacy off…")];
  [self sendDisplayControl:@"privacy" enabled:enable];
}
- (void)toggleAspect:(id)sender {
  [self sendDisplayControl:@"match" enabled:![self.config[@"desktopMatched"] boolValue] &&
                                          ![self.config[@"desktopRestorePending"] boolValue]];
}
- (void)toolsAction:(NSMenuItem *)sender {
  switch (sender.tag) {
  case 31:
    [self toggleTools:sender];
    break;
  case 30:
    emitJSON(@{@"type": @"desktopStatus", @"enabled": @(self.desktopBanner.hidden),
               @"viewerGeneration": self.config[@"viewerGeneration"] ?: @0,
               @"epoch": self.meta[@"epoch"] ?: @0});
    break;
  case 27:
    [self togglePrivacy:sender];
    break;
  case 28:
  case 29:
    [self sendDisplayControl:@"match" enabled:sender.tag == 29];
    break;
  case 25:
  case 26:
    if ([self isDesktop] && [self.config[@"systemSound"] boolValue])
      emitJSON(@{@"type": @"audioControl", @"control": sender.tag == 25 ? @"listen" : @"mute",
                 @"enable": @(sender.state != NSControlStateValueOn),
                 @"epoch": self.meta[@"epoch"] ?: @0,
                 @"viewerGeneration": self.config[@"viewerGeneration"] ?: @0});
    break;
  case 24:
    emitJSON(@{@"type" : @"view", @"kind" : @"sas"});
    break;
  case 20:
    self.bottom = !self.bottom;
    [self refreshToolbar];
    [self showTools];
    break;
  case 21:
    self.pinned = !self.pinned;
    [self showTools];
    break;
  case 22:
    [self.window toggleFullScreen:nil];
    break;
  case 23:
    [self windowShouldClose:self.window];
    break;
  default:
    workspace(sender.tag);
    break;
  }
}
- (void)pickPicture:(NSMenuItem *)sender {
  if (![self isDesktop] || ![self.config[@"pictureMenu"] boolValue] ||
      ![sender.representedObject isKindOfClass:NSString.class])
    return;
  emitJSON(@{@"type": @"picturePreset", @"name": sender.representedObject,
             @"epoch": self.meta[@"epoch"] ?: @0,
             @"viewerGeneration": self.config[@"viewerGeneration"] ?: @0});
}
- (void)desktopDestination:(NSMenuItem *)sender {
  if (![self isDesktop] || [self.config[@"secureDesktop"] boolValue] ||
      ![sender.representedObject isKindOfClass:NSString.class])
    return;
  emitJSON(@{@"type": @"desktopDestination", @"target": sender.representedObject,
             @"epoch": self.meta[@"epoch"] ?: @0,
             @"viewerGeneration": self.config[@"viewerGeneration"] ?: @0});
}
- (void)showTools {
  if (!self.floating || [self.config[@"secureDesktop"] boolValue])
    return;
  self.floating.hidden = NO;
  self.floatingShadow.hidden = NO;
  [self.dismiss invalidate];
  if (self.pinned || self.collapsed || self.commandPopup)
    return;
  __weak Surface *weak = self;
  self.dismiss = [NSTimer
      scheduledTimerWithTimeInterval:2.5
                             repeats:NO
                               block:^(NSTimer *t) {
                                 Surface *s = weak;
                                 if (!s || !s.floating || s.pinned || s.collapsed || s.commandPopup)
                                   return;
                                 NSPoint p = [s
                                     convertPoint:
                                         s.window
                                             .mouseLocationOutsideOfEventStream
                                         fromView:nil];
                                 if (NSPointInRect(p, s.floating.frame))
                                   [s showTools];
                                 else {
                                   s.floating.hidden = YES;
                                   s.floatingShadow.hidden = YES;
                                 }
                               }];
}
- (void)windowWillEnterFullScreen:(NSNotification *)n {
  [self.commandPopup dismiss];
  self.changingSpace = YES;
  [self.resizeTimer invalidate];
}
- (void)windowDidEnterFullScreen:(NSNotification *)n {
  self.changingSpace = NO;
  if (!self.tools)
    return;
  self.tools.hidden = YES;
  [self refreshToolbar];
  [self placeTools];
  [self showTools];
}
- (void)windowWillExitFullScreen:(NSNotification *)n {
  [self.commandPopup dismiss];
  self.changingSpace = YES;
  [self.resizeTimer invalidate];
}
- (void)windowDidExitFullScreen:(NSNotification *)n {
  [self.dismiss invalidate];
  if (self.tools && self.floating) {
    [self refreshToolbar];
    [self placeTools];
    if (![self.config[@"secureDesktop"] boolValue])
      [self showTools];
  }
  [(RemoteWindow *)self.window finishFullscreenResize];
  self.changingSpace = NO;
  if (self.placementDeferred) arrangeDesktop(self.window, true);
  if (self.refitDeferred) [self refitForDisplayChange];
}
- (void)windowDidFailToEnterFullScreen:(NSWindow *)window {
  [(RemoteWindow *)window finishFullscreenResize];
  self.changingSpace = NO;
  if (self.placementDeferred) arrangeDesktop(self.window, true);
  if (self.refitDeferred) [self refitForDisplayChange];
}
- (void)windowDidFailToExitFullScreen:(NSWindow *)window {
  self.changingSpace = NO;
}
- (void)installDesktopToolbar {
  self.tools = [NSTitlebarAccessoryViewController new];
  self.tools.layoutAttribute = NSLayoutAttributeRight;
  self.screenChoice =
      [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 0, 104, 25)
                                 pullsDown:NO];
  self.screenChoice.target = self;
  self.screenChoice.action = @selector(screenSelected:);
  self.quickScreens = [NSSegmentedControl segmentedControlWithLabels:@[@"1", @"2"]
      trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(screenSelected:)];
  self.quickScreens.controlSize = NSControlSizeSmall;
  self.quickScreens.segmentStyle = NSSegmentStyleAutomatic;
  self.controlState = [NSTextField labelWithString:@""];
  self.controlState.lineBreakMode = NSLineBreakByTruncatingTail;
  [self.controlState setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                              forOrientation:NSLayoutConstraintOrientationHorizontal];
  self.fusionButton = [NSButton buttonWithTitle:@"Fusion"
                                         target:self
                                         action:@selector(toggleFusion:)];
  self.fitButton = [NSButton buttonWithTitle:@"Fit"
                                      target:self
                                      action:@selector(toggleDesktopScale:)];
  self.aspectButton = [NSButton buttonWithTitle:@"" target:self action:@selector(toggleAspect:)];
  self.aspectButton.imagePosition = NSImageOnly;
  self.aspectButton.controlSize = NSControlSizeSmall;
  self.aspectButton.imageScaling = NSImageScaleProportionallyDown;
  [self buildDesktopControls];
  self.tools.view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 1, 1)];
  self.tools.hidden = YES;
  self.floating = [[NSVisualEffectView alloc] initWithFrame:NSZeroRect];
  self.floating.material = NSVisualEffectMaterialPopover;
  self.floating.blendingMode = NSVisualEffectBlendingModeWithinWindow;
  self.floating.state = NSVisualEffectStateActive;
  self.floating.wantsLayer = YES;
  self.floating.layer.cornerRadius = 14;
  self.floating.layer.cornerCurve = kCACornerCurveContinuous;
  self.floating.layer.borderWidth = 1;
  self.floating.layer.masksToBounds = YES;
  self.floating.hidden = YES;
  self.collapsed = ![self.config[@"toolbar"] boolValue];
  [self addSubview:self.floating];
  [self.floating addSubview:self.buttons];
  [self configure:self.config];
  [self placeTools];
  if (![self.config[@"secureDesktop"] boolValue])
    [self showTools];
}
@end
#include "DesktopChrome.h"
#include "DesktopCommands.h"
#ifdef ZP_AX_FIXTURE
#include "../../../tests/e2e/ClickFixture.h"
#endif
static zeph::ActivationIntent::Target activationTarget(NSDictionary *row) {
  return {[row[@"id"] longLongValue], [row[@"epoch"] longLongValue],
          [row[@"track"] longLongValue]};
}
// Use relative origins within the available travel. This retains edge
// alignment after the Dock, menu bar or display resolution changes.
static NSArray *desktopBounds(NSWindow *w) {
  NSScreen *screen = w.screen;
  if (!screen || !w.visible || w.miniaturized ||
      (w.styleMask & NSWindowStyleMaskFullScreen)) return nil;
  const NSRect safe = NSInsetRect(screen.visibleFrame, 6., 6.), rect = w.frame;
  if (!NSIntersectsRect(safe, rect)) return nil;
  const auto relative = [](CGFloat offset, CGFloat travel) -> double {
    return travel > 0 ? std::clamp(double(offset / travel), 0., 1.) : .5;
  };
  return @[screen.deviceDescription[@"NSScreenNumber"] ?: @0,
           @(relative(NSMinX(rect)-NSMinX(safe), NSWidth(safe)-NSWidth(rect))),
           @(relative(NSMinY(rect)-NSMinY(safe), NSHeight(safe)-NSHeight(rect))),
           @(NSWidth(rect)), @(NSHeight(rect))];
}
// Move only the local window. Moving a screen preview must never resize the
// remote monitor or send geometry back to a Windows application.
static bool arrangeDesktop(NSWindow *w, bool topologyChange) {
  Surface *surface = (Surface *)w.contentView;
  surface.placementDeferred = NO;
  if (![surface isDesktop] || !surface.meta || [surface.config[@"secureDesktop"] boolValue])
    return false;
  NSDictionary *route = surface.config[@"desktopRoutes"][surface.meta[@"display"] ?: @""];
  if (surface.changingSpace || surface.inLiveResize || w.miniaturized ||
      (w.styleMask & NSWindowStyleMaskFullScreen)) {
    // Re-resolve the current route on restore. Do not retain NSScreen,
    // an old frame or a display number across a dock/disconnect.
    surface.placementDeferred = route != nil || (topologyChange && w.miniaturized);
    return false;
  }
  NSScreen *dst = nil;
  for (NSScreen *screen in NSScreen.screens)
    if ([screen.deviceDescription[@"NSScreenNumber"] isEqual:route[@"screen"]]) { dst = screen; break; }
  if (!route) {
    if (!topologyChange) return false;
    for (NSScreen *screen in NSScreen.screens)
      if (NSContainsRect(screen.visibleFrame, w.frame)) return false;
    dst = w.screen;
  }
  if (!dst) dst = NSScreen.screens.firstObject;
  if (!dst) return false;
  const NSInteger count = MAX(1, MIN(32, [route[@"count"] integerValue]));
  const NSInteger slot = MAX(0, MIN(count-1, [route[@"slot"] integerValue]));
  const NSRect safe = NSInsetRect(dst.visibleFrame, 6., 6.);
  const auto columns = MIN(count, (NSInteger)std::ceil(std::sqrt(count * NSWidth(safe) /
                                     MAX(1., NSHeight(safe)) * .625)));
  if (columns <= 0) return false;
  const auto rows = (count + columns - 1) / columns;
  const auto cellW = std::floor(NSWidth(safe) / columns);
  const auto cellH = std::floor(NSHeight(safe) / rows);
  NSRect frame = NSMakeRect(NSMinX(safe) + (slot % columns) * cellW + 3,
                            NSMaxY(safe) - (slot / columns + 1) * cellH + 3,
                            MAX(w.minSize.width,cellW - 6), MAX(w.minSize.height,cellH - 6));
  NSArray *bounds = route[@"bounds"];
  if ([bounds isKindOfClass:NSArray.class] && bounds.count == 5 &&
      [bounds[0] isEqual:dst.deviceDescription[@"NSScreenNumber"]]) {
    frame.size.width = MAX(w.minSize.width, [bounds[3] doubleValue]);
    frame.size.height = MAX(w.minSize.height, [bounds[4] doubleValue]);
    frame.origin.x = NSMinX(safe) + std::round([bounds[1] doubleValue] * MAX(0., NSWidth(safe)-NSWidth(frame)));
    frame.origin.y = NSMinY(safe) + std::round([bounds[2] doubleValue] * MAX(0., NSHeight(safe)-NSHeight(frame)));
  }
  frame.size.width = MIN(NSWidth(frame),NSWidth(safe));
  frame.size.height = MIN(NSHeight(frame),NSHeight(safe));
  frame.origin.x = MIN(NSMinX(frame),NSMaxX(safe)-NSWidth(frame));
  frame.origin.y = MIN(NSMinY(frame),NSMaxY(safe)-NSHeight(frame));
  surface.applying = YES;
  [w setFrame:frame display:w.visible animate:NO];
  surface.applying = NO;
  return true;
}

static bool restoreMacFrame(NSWindow *w, NSArray *frame) {
  Surface *surface = (Surface *)w.contentView;
  if (![frame isKindOfClass:NSArray.class] || frame.count != 5 ||
      ![surface.meta[@"app"] length] || [surface.meta[@"owner"] longLongValue] ||
      [surface.meta[@"menu"] boolValue] || [surface.meta[@"restricted"] boolValue])
    return false;
  for (id field in frame)
    if (![field isKindOfClass:NSNumber.class] || !std::isfinite([field doubleValue]))
      return false;
  NSScreen *screen = NSScreen.mainScreen;
  for (NSScreen *candidate in NSScreen.screens)
    if ([candidate.deviceDescription[@"NSScreenNumber"] isEqual:frame[0]]) {
      screen = candidate;
      break;
    }
  const auto area = screen.visibleFrame;
  const auto chrome = MAX(0., NSHeight(w.frame) - NSHeight(surface.bounds));
  const double width = [surface.meta[@"width"] doubleValue],
               height = [surface.meta[@"height"] doubleValue];
  const auto scale = zeph::restoredScale(width, height, [frame[3] doubleValue],
                                          [frame[4] doubleValue], NSWidth(area),
                                          NSHeight(area) - chrome);
  if (scale <= 0)
    return false;
  surface.applying = YES;
  surface.scale = scale;
  const auto [cw, ch] = zeph::restoredWindow(width, height, scale, [frame[3] doubleValue],
      [frame[4] doubleValue], NSWidth(area), NSHeight(area) - chrome);
  [w setContentSize:NSMakeSize(cw, ch)];
  const auto x = NSMinX(area) + [frame[1] doubleValue] * MAX(0., NSWidth(area) - NSWidth(w.frame));
  const auto y = NSMaxY(area) - [frame[2] doubleValue] * MAX(0., NSHeight(area) - NSHeight(w.frame));
  [w setFrameTopLeftPoint:NSMakePoint(round(x), round(y))];
  surface.applying = NO;
  surface.needsLayout = YES;
  return true;
}

static bool restoreMacOrigin(NSWindow *w, NSArray *origin) {
  if (![origin isKindOfClass:NSArray.class] || origin.count != 2 ||
      ![origin[0] isKindOfClass:NSNumber.class] ||
      ![origin[1] isKindOfClass:NSNumber.class])
    return false;
  const NSPoint top = NSMakePoint([origin[0] doubleValue], [origin[1] doubleValue]);
  if (!std::isfinite(top.x) || !std::isfinite(top.y))
    return false;
  for (NSScreen *screen in NSScreen.screens) {
    const NSRect safe = screen.visibleFrame;
    if (!NSPointInRect(NSMakePoint(top.x, top.y - 1), screen.frame) ||
        NSWidth(w.frame) > NSWidth(safe) || NSHeight(w.frame) > NSHeight(safe))
      continue;
    const CGFloat x = MIN(MAX(top.x, NSMinX(safe)), NSMaxX(safe) - NSWidth(w.frame));
    const CGFloat y = MAX(MIN(top.y, NSMaxY(safe)), NSMinY(safe) + NSHeight(w.frame));
    [w setFrameTopLeftPoint:NSMakePoint(x, y)];
    return true;
  }
  return false;
}

// Accessory apps have no Dock tile. A local reveal can move their existing
// window between Spaces, but must never resize the Windows dialog or send input.
static void placeDialog(RemoteWindow *w) {
  w.level = NSFloatingWindowLevel;
  w.excludedFromWindowsMenu = YES;
  w.collectionBehavior = NSWindowCollectionBehaviorMoveToActiveSpace |
                         NSWindowCollectionBehaviorFullScreenAuxiliary;
  NSScreen *screen = w.screen ?: NSScreen.mainScreen;
  const NSPoint pointer = NSEvent.mouseLocation;
  for (NSScreen *candidate in NSScreen.screens) {
    if (NSPointInRect(pointer, candidate.frame)) {
      screen = candidate;
      break;
    }
  }
  const NSRect area = NSInsetRect(screen.visibleFrame, 12, 12);
  if (NSIsEmptyRect(area))
    return;
  Surface *surface = (Surface *)w.contentView;
  const NSSize size = surface.bounds.size;
  const CGFloat width = NSWidth(area) - MAX(0., NSWidth(w.frame) - size.width);
  const CGFloat height = NSHeight(area) - MAX(0., NSHeight(w.frame) - size.height);
  const BOOL applying = surface.applying;
  surface.applying = YES;
  if (width > 0 && height > 0 && size.width > 0 && size.height > 0 &&
      (size.width > width || size.height > height)) {
    const CGFloat factor = MIN(width / size.width, height / size.height);
    surface.scale *= factor;
    [w setContentSize:NSMakeSize(floor(size.width * factor), floor(size.height * factor))];
    surface.needsLayout = YES;
  }
  [w setFrameOrigin:NSMakePoint(round(NSMidX(area) - NSWidth(w.frame) / 2),
                                round(NSMidY(area) - NSHeight(w.frame) / 2))];
  surface.applying = applying;
}

@interface Agent : NSObject <NSApplicationDelegate, NSMenuDelegate, SurfaceFocus> {
  zeph::ActivationIntent wake;
}
@property(nonatomic, copy) NSDictionary *options;
@property(nonatomic, strong) NSImage *remoteIcon;
@property(nonatomic, weak) RemoteWindow *recent;
@property(nonatomic, strong) NSMutableArray<RemoteWindow *> *closing;
@property(nonatomic) CFTimeInterval closeUntil;
- (void)installMenu;
- (NSArray<NSNumber *> *)switchableKeys;
@property(nonatomic, strong)
    NSMutableDictionary<NSNumber *, RemoteWindow *> *windows;
@end
@implementation Agent
// Both sides must agree on the direct owner. Never use the last child as
// evidence of modality: Office toolbars and menus also have owners.
- (BOOL)canFollow:(RemoteWindow *)child owner:(RemoteWindow *)owner {
  if (!owner || owner == child || child.parentWindow != owner ||
      ![self.options[@"canControl"] boolValue] ||
      [self.options[@"clickToResume"] boolValue] ||
      [self.options[@"paused"] boolValue] || wake.waiting())
    return NO;
  auto parent = (Surface *)owner.contentView;
  auto view = (Surface *)child.contentView;
  if ([parent isDesktop] || ![parent.meta[@"app"] isEqual:view.meta[@"app"]] ||
      ![parent.meta[@"epoch"] isEqual:view.meta[@"epoch"]] ||
      ![parent.meta[@"id"] isEqual:view.meta[@"owner"]])
    return NO;
  for (RemoteWindow *window in @[ owner, child ]) {
    auto s = (Surface *)window.contentView;
    if (!s.ready || !s.meta[@"id"] || self.windows[s.meta[@"id"]] != window ||
        [s.meta[@"restricted"] boolValue] || s.pointerHeld || s.localDrag ||
        s.edges || s.inLiveResize || s.changingSpace || s.issued.width ||
        s.desired.width || s.held.count || window.miniaturized)
      return NO;
  }
  return YES;
}
- (BOOL)followWindow:(RemoteWindow *)window {
  if (!NSApp.active || NSApp.hidden || !window.visible ||
      !window.onActiveSpace || window.miniaturized)
    return NO;
  [window makeKeyWindow];
  if (!window.keyWindow)
    return NO;
  self.recent = window;
  auto s = (Surface *)window.contentView;
  s.pendingFocus = NO;
  [s action:@"followFocus" extras:@{}];
  return YES;
}
- (BOOL)followChild:(RemoteWindow *)child owner:(RemoteWindow *)owner {
  if (!child || !owner.keyWindow || NSApp.keyWindow != owner ||
      !owner.visible || !owner.onActiveSpace ||
      ![((Surface *)child.contentView).meta[@"activeDialog"] boolValue] ||
      ![self canFollow:child owner:owner] || ![self followWindow:child])
    return NO;
  child.dialogOwner = owner;
  return YES;
}
- (BOOL)followDialog {
  RemoteWindow *owner = (RemoteWindow *)NSApp.keyWindow;
  if (![owner isKindOfClass:RemoteWindow.class] || !owner.visible ||
      !owner.onActiveSpace || !NSApp.active || NSApp.hidden)
    return NO;
  for (RemoteWindow *child in owner.childWindows) {
    if (![child isKindOfClass:RemoteWindow.class])
      continue;
    if ([self followChild:child owner:owner])
      return YES;
    Surface *parent = (Surface *)owner.contentView;
    Surface *popup = (Surface *)child.contentView;
    const BOOL heldChord = parent.held.count && !parent.pointerHeld;
    if ((parent.pressedButtons == 1 || heldChord) && !parent.localDrag && popup.ready &&
        [popup.meta[@"activeDialog"] boolValue]) {
      // A modal can paint its only frame before the user releases the
      // triggering mouse button or chord. Finish that input on its owner
      // first. Never replay it, or follow a replacement window.
      __weak Agent *agent = self;
      __weak RemoteWindow *expected = child;
      __weak RemoteWindow *original = owner;
      NSDictionary *row = popup.meta;
      auto resume = ^{
        RemoteWindow *target = expected;
        if (target && ((Surface *)target.contentView).meta == row)
          [agent followChild:target owner:original];
      };
      if (heldChord)
        parent.afterChord = resume;
      else
        parent.afterPress = resume;
    }
  }
  return NO;
}
// NSApp.keyWindow can be a local panel. A removed surface can also stay
// alive while its Dock menu is tracking. Only act on a live proxy.
- (RemoteWindow *)registeredWindow:(NSWindow *)candidate {
  if (![candidate isKindOfClass:RemoteWindow.class] ||
      ![candidate.contentView isKindOfClass:Surface.class])
    return nil;
  NSNumber *key = ((Surface *)candidate.contentView).meta[@"id"];
  return key && self.windows[key] == candidate ? (RemoteWindow *)candidate : nil;
}
- (void)surfacePressed:(NSWindow *)window {
  auto s = (Surface *)[self registeredWindow:window].contentView;
  if (s)
    wake.select(activationTarget(s.meta), NSApp.active);
}
- (void)surfaceMinimized:(NSWindow *)window {
  auto s = (Surface *)[self registeredWindow:window].contentView;
  if (wake.concerns([s.meta[@"id"] longLongValue]))
    wake.cancel();
}
- (void)surfaceBecameKey:(NSWindow *)window {
  RemoteWindow *w = [self registeredWindow:window];
  if (!w || NSApp.hidden || w.miniaturized)
    return;
  const auto target = activationTarget(((Surface *)w.contentView).meta);
  const auto op = wake.observe(target, w.keyWindow && NSApp.keyWindow == w,
                               NSApp.active);
  if (op)
    fprintf(stderr, "confirmed_activation op=%lld id=%lld key=1 active=1\n",
            op, target.id);
}
- (void)focus:(RemoteWindow *)w {
  w = [self registeredWindow:w];
  Surface *s = (Surface *)w.contentView;
  if (!s || w.keepsOwnerKey || [s isDesktop] || s.pointerHeld || s.localDrag ||
      [s.meta[@"restricted"] boolValue])
    return;
  self.recent = w;
  wake.select(activationTarget(s.meta), NSApp.active);
  s.activationAt = CACurrentMediaTime();
  if (s.ready)
    [s action:[s.meta[@"systemDialog"] isEqual:@YES] ? @"followFocus" : @"activate" extras:@{}];
  else
    s.pendingFocus = YES;
}
- (void)applicationDidChangeScreenParameters:(NSNotification *)n {
  // Let the window server finish placing moved windows before testing them.
  dispatch_async(dispatch_get_main_queue(), ^{
    for (RemoteWindow *window in self.windows.allValues) {
      arrangeDesktop(window, true);
      [(Surface *)window.contentView refitForDisplayChange];
    }
  });
}
- (void)applicationDidHide:(NSNotification *)n {
  wake.cancel();
  for (NSWindow *window in self.windows.allValues)
    [(Surface *)window.contentView reportInterest];
}
- (void)applicationDidUnhide:(NSNotification *)n {
  for (NSWindow *window in self.windows.allValues)
    [(Surface *)window.contentView restoreInterest];
}
- (void)applicationDidBecomeActive:(NSNotification *)n {
  if (wake.consumeActivation()) {
    [self surfaceBecameKey:NSApp.keyWindow];
    return;
  }
  // Bringing the application back to the front can happen without a click,
  // for example when a temporary pause window closes.
  if (!NSApp.hidden && ![self.options[@"paused"] boolValue] &&
      ![self.options[@"clickToResume"] boolValue] && ![self followDialog])
    [self focus:(RemoteWindow *)NSApp.keyWindow];
}
- (void)applicationDidResignActive:(NSNotification *)n {
  wake.cancel();
}
- (void)closeRemote:(id)sender {
  RemoteWindow *w = [self registeredWindow:NSApp.keyWindow];
  [(Surface *)w.contentView windowShouldClose:w];
}
- (RemoteWindow *)modalFor:(RemoteWindow *)w {
  for (NSUInteger depth = 0; depth < self.windows.count; ++depth) {
    RemoteWindow *child = (RemoteWindow *)w.childWindows.lastObject;
    if (!child || ![child isKindOfClass:RemoteWindow.class])
      break;
    w = child;
  }
  return w;
}
- (void)closeNext {
  RemoteWindow *w = self.closing.firstObject;
  Surface *s = (Surface *)w.contentView;
  if (!w || self.windows[s.meta[@"id"]] != w || w.childWindows.count ||
      !s.ready || [s isDesktop] || [self.options[@"paused"] boolValue] ||
      ![self.options[@"canControl"] boolValue]) {
    self.closing = nil;
    return;
  }
  self.closeUntil = CACurrentMediaTime() + 3.;
  [s action:@"close" extras:@{}];
}
- (void)quitWindows:(id)sender {
  if (self.closing.count && self.closeUntil >= CACurrentMediaTime())
    return;
  NSMutableArray *targets = [NSMutableArray array];
  for (RemoteWindow *w in self.windows.allValues) {
    if (w.parentWindow) {
      [w makeKeyAndOrderFront:nil];
      emitJSON(@{@"type" : @"modalNotice"});
      return;
    }
    if (w == NSApp.keyWindow)
      [targets insertObject:w atIndex:0];
    else
      [targets addObject:w];
  }
  self.closing = targets;
  [self closeNext];
}
- (void)minimizeRemote:(id)sender {
  [[self registeredWindow:NSApp.keyWindow] miniaturize:nil];
}
- (BOOL)applicationShouldHandleReopen:(NSApplication *)a
                    hasVisibleWindows:(BOOL)b {
  RemoteWindow *current = [self registeredWindow:NSApp.keyWindow] ?:
                          [self registeredWindow:self.recent];
  if (!current || current.keepsOwnerKey)
    current = self.windows[self.switchableKeys.firstObject ?: @0];
  if (!current)
    return NO;
  RemoteWindow *w = [self modalFor:current];
  [w deminiaturize:nil];
  [w makeKeyAndOrderFront:nil];
  [self focus:(RemoteWindow *)w];
  return NO;
}
- (void)quitLocal:(id)sender {
  for (RemoteWindow *window in self.windows.allValues) {
    if (window.parentWindow) {
      [window makeKeyAndOrderFront:nil];
      emitJSON(@{@"type" : @"modalNotice"});
      NSBeep();
      return;
    }
  }
  if ([((Surface *)self.windows.allValues.firstObject.contentView) isDesktop]) {
    emitJSON(@{@"type" : @"view", @"kind" : @"close"});
    return;
  }
  emitJSON(@{@"type" : @"quitLocal"});
  [NSApp terminate:nil];
}
- (void)pickWindow:(NSMenuItem *)item {
  // A selector may run after a source has closed and its numeric id has
  // been reused. The represented window and session must still match.
  NSDictionary *choice = item.representedObject;
  RemoteWindow *candidate = [self registeredWindow:choice[@"window"]];
  if (!candidate ||
      ![choice[@"epoch"] isEqual:((Surface *)candidate.contentView).meta[@"epoch"] ?: @0])
    return;
  RemoteWindow *window = [self modalFor:candidate];
  if (window) {
    [window deminiaturize:nil];
    [window makeKeyAndOrderFront:nil];
    [self focus:window];
  }
}
- (NSMenu *)applicationDockMenu:(NSApplication *)sender {
  NSMenu *menu = [NSMenu new];
  NSMenuItem *caption =
      [menu addItemWithTitle:self.options[@"label"] ?: @"Windows"
                      action:NULL
               keyEquivalent:@""];
  caption.enabled = NO;
  [menu addItem:NSMenuItem.separatorItem];
  NSArray *keys = [self.windows.allKeys sortedArrayUsingSelector:@selector(compare:)];
  NSCountedSet *titles = [NSCountedSet set];
  NSCountedSet *seen = [NSCountedSet set];
  for (NSNumber *key in keys) {
    auto w = self.windows[key];
    [titles addObject:w.title.length ? w.title : @"Windows"];
  }
  for (NSNumber *k in keys) {
    auto w = self.windows[k];
    NSString *title = w.title.length ? w.title : @"Windows";
    NSUInteger count = [titles countForObject:title];
    if (count > 1) {
      [seen addObject:title];
      title = [NSString stringWithFormat:@"%lu/%lu · %@",
               (unsigned long)[seen countForObject:title], (unsigned long)count, title];
    }
    NSMenuItem *item =
        [menu addItemWithTitle:title action:@selector(pickWindow:) keyEquivalent:@""];
    item.representedObject = @{
      @"window" : w, @"epoch" : ((Surface *)w.contentView).meta[@"epoch"] ?: @0
    };
    item.target = self;
    if (w == NSApp.keyWindow)
      item.state = NSControlStateValueOn;
  }
  if (![self.options[@"isDesktop"] boolValue] &&
      [self.options[@"canControl"] boolValue] &&
      ![self.options[@"paused"] boolValue]) {
    [menu addItem:NSMenuItem.separatorItem];
    [menu addItemWithTitle:word(self.options, @"请求退出 Windows 应用",
                                @"要求結束 Windows 應用程式",
                                @"Request quit on Windows")
                    action:@selector(quitWindows:)
             keyEquivalent:@""]
        .target = self;
  }
  return menu;
}
- (NSArray<NSNumber *> *)switchableKeys {
  // A Win11 context menu can be two or three independent surfaces.
  // Cycling through them steals Esc from Explorer and can cause Windows
  // to reject foreground activation of an intentionally passive HWND.
  NSMutableArray<NSNumber *> *keys = [NSMutableArray array];
  for (NSNumber *key in self.windows) {
    RemoteWindow *window = self.windows[key];
    NSDictionary *row = ((Surface *)window.contentView).meta;
    if (!window.keepsOwnerKey &&
        (![row[@"popupSurface"] boolValue] || [row[@"activeDialog"] boolValue] ||
         [row[@"systemDialog"] boolValue]))
      [keys addObject:key];
  }
  return [keys sortedArrayUsingSelector:@selector(compare:)];
}
- (void)cycle:(id)sender {
  auto keys = [self switchableKeys];
  if (!keys.count)
    return;
  auto current = [self registeredWindow:NSApp.keyWindow];
  NSNumber *key = ((Surface *)current.contentView).meta[@"id"];
  auto index = key ? [keys indexOfObject:key] : NSNotFound;
  auto next = index == NSNotFound ? 0 : (index + 1) % keys.count;
  auto target = [self modalFor:self.windows[keys[next]]];
  [target deminiaturize:nil];
  [target makeKeyAndOrderFront:nil];
  [self focus:target];
}
- (void)appMenu:(NSMenuItem *)item {
  Surface *view = (Surface *)[self registeredWindow:NSApp.keyWindow].contentView;
  if (!view || [view isDesktop] || [view.meta[@"systemDialog"] boolValue] ||
      [self.options[@"secureDesktop"] boolValue])
    return;
  emitJSON(@{@"type": @"appMenu", @"kind": item.representedObject,
             @"id": view.meta[@"id"] ?: @0, @"epoch": view.meta[@"epoch"] ?: @0,
             @"track": view.meta[@"track"] ?: @0,
             @"viewerGeneration": self.options[@"viewerGeneration"] ?: @0});
}
- (void)menuNeedsUpdate:(NSMenu *)menu {
  Surface *s = (Surface *)[self registeredWindow:NSApp.keyWindow].contentView;
  for (NSMenuItem *item in menu.itemArray) {
    if (item.action == @selector(appMenu:) && [item.representedObject isEqual:@"solo"])
      item.title = [self.options[@"solo"] boolValue]
          ? word(self.options, @"显示全部应用", @"顯示所有應用程式", @"Show All Remote Apps")
          : word(self.options, @"收起其他应用", @"收起其他應用程式", @"Hide Other Remote Apps");
    if (item.tag == 900) {
      item.hidden = !s;
      const CGFloat zoom = [s isDesktop] ? [s desktopZoom] : s.scale * s.window.backingScaleFactor;
      item.title = [NSString stringWithFormat:word(self.options, @"当前缩放 · %.0f%%",
          @"目前縮放 · %.0f%%", @"Zoom · %.0f%%"), zoom * 100.];
    }
  }
}
- (void)showCommands:(id)sender {
  workspace(10);
}
- (void)maximizeRemote:(id)sender {
  RemoteWindow *w = [self registeredWindow:NSApp.keyWindow];
  [(Surface *)w.contentView action:@"maximize" extras:@{}];
}
- (void)positionOwnedWindows {
  struct FlyoutPlacement {
    RemoteWindow *child;
    RemoteWindow *parent;
    Surface *view;
    NSRect raw;
    double scale;
  };
  std::map<RemoteWindow *, std::vector<FlyoutPlacement>> groups;
  for (RemoteWindow *child in self.windows.allValues) {
    Surface *view = (Surface *)child.contentView;
    if ([view.meta[@"systemDialog"] isEqual:@YES])
      continue;
    RemoteWindow *parent = self.windows[view.meta[@"owner"] ?: @0];
    if (child.parentWindow && child.parentWindow != parent)
      [child.parentWindow removeChildWindow:child];
    if (!parent || parent == child)
      continue;
    Surface *owner = (Surface *)parent.contentView;
    NSDictionary *root = owner.meta;
    const auto image = [owner viewport];
    const double width = [root[@"width"] doubleValue], height = [root[@"height"] doubleValue];
    if (width <= 0 || height <= 0 || image.width <= 0 || image.height <= 0)
      continue;
    // Use the displayed image, including letterboxing and the two independently
    // aligned axes. Snap the result once: AppKit rounds window origins and a
    // fractional destination could otherwise move a popup on every catalog update.
    const auto sx = image.width / width, sy = image.height / height;
    const auto dx = [view.meta[@"x"] doubleValue] - [root[@"x"] doubleValue];
    const auto dy = [view.meta[@"y"] doubleValue] - [root[@"y"] doubleValue];
    const NSPoint anchor = NSMakePoint(image.x + dx * sx, image.y + image.height - dy * sy);
    NSPoint top = [parent convertPointToScreen:[owner convertPoint:anchor toView:nil]];
    const BOOL flyout =
        [view.meta[@"menu"] boolValue] ||
        ([view.meta[@"owner"] longLongValue] != 0 &&
         ![view.meta[@"systemDialog"] boolValue] &&
         ![view.meta[@"activeDialog"] boolValue]);
    if (flyout) {
      if ([view.meta[@"blankPopup"] boolValue])
        continue;
      // Collect sibling flyouts (such as Win11 Explorer's top Command Bar +
      // bottom Menu List) so screen-edge clamping shifts the whole group as
      // one rigid unit and never pushes one part on top of another.
      NSRect safe = (parent.screen ?: NSScreen.mainScreen).visibleFrame;
      const double w = [view.meta[@"width"] doubleValue], h = [view.meta[@"height"] doubleValue];
      NSSize size = child.frame.size;
      double scale = view.scale;
      // Hold the current frame size while a resized flyout awaits its replacement
      // frame so the previous crisp pixels never stretch or flash mid-layout.
      const BOOL holdSize = !view.ready && [view hasImage] && !child.awaitingFirstFrame;
      if (!holdSize && w > 0 && h > 0 && !NSIsEmptyRect(safe)) {
        scale = std::min({sx, sy, NSWidth(safe) / w, NSHeight(safe) / h});
        size = NSMakeSize(MAX(1., round(w * scale)), MAX(1., round(h * scale)));
      }
      NSRect raw = NSMakeRect(round(top.x), round(top.y) - size.height, size.width, size.height);
      groups[parent].push_back({child, parent, view, raw, scale});
      continue;
    }
    NSSize size = child.frame.size;
    auto frame = NSMakeRect(round(top.x), round(top.y) - size.height, size.width, size.height);
    if ([view.meta[@"activeDialog"] boolValue]) {
      // The document can straddle two displays. Keep its modal reachable
      // even if the corresponding Windows monitor extends beyond the Mac.
      const NSRect safe = (parent.screen ?: NSScreen.mainScreen).visibleFrame;
      if (!NSIsEmptyRect(safe)) {
        frame.origin.x = MAX(NSMinX(safe), MIN(frame.origin.x, NSMaxX(safe) - size.width));
        frame.origin.y = MIN(NSMaxY(safe) - size.height, MAX(frame.origin.y, NSMinY(safe)));
      }
    }
    if (!NSEqualRects(frame, child.frame)) {
      view.applying = YES;
      [child setFrame:frame display:NO];
      view.applying = NO;
    }
    if (!child.parentWindow && !child.awaitingFirstFrame &&
        !parent.awaitingFirstFrame && ![view.meta[@"blankPopup"] boolValue])
      [parent addChildWindow:child ordered:NSWindowAbove];
  }
  for (auto &[parent, items] : groups) {
    NSRect safe = (parent.screen ?: NSScreen.mainScreen).visibleFrame;
    NSRect box = NSZeroRect;
    for (const auto &it : items)
      box = NSIsEmptyRect(box) ? it.raw : NSUnionRect(box, it.raw);
    CGFloat shiftX = 0, shiftY = 0;
    if (!NSIsEmptyRect(safe) && !NSIsEmptyRect(box)) {
      if (NSMaxX(box) > NSMaxX(safe))
        shiftX = NSMaxX(safe) - NSMaxX(box);
      if (NSMinX(box) + shiftX < NSMinX(safe))
        shiftX = NSMinX(safe) - NSMinX(box);
      if (NSMinY(box) < NSMinY(safe))
        shiftY = NSMinY(safe) - NSMinY(box);
      if (NSMaxY(box) + shiftY > NSMaxY(safe))
        shiftY = NSMaxY(safe) - NSMaxY(box);
    }
    shiftX = round(shiftX);
    shiftY = round(shiftY);
    for (const auto &it : items) {
      it.view.scale = it.scale;
      const auto frame = NSOffsetRect(it.raw, shiftX, shiftY);
      if (!NSEqualRects(frame, it.child.frame)) {
        it.view.applying = YES;
        [it.child setFrame:frame display:NO];
        it.view.applying = NO;
      }
      if (!it.child.parentWindow && !it.child.awaitingFirstFrame &&
          !parent.awaitingFirstFrame && ![it.view.meta[@"blankPopup"] boolValue])
        [parent addChildWindow:it.child ordered:NSWindowAbove];
    }
  }
}
- (void)revealNewWindow:(RemoteWindow *)window {
  if (!window.awaitingFirstFrame || [self registeredWindow:window] != window)
    return;
  Surface *view = (Surface *)window.contentView;
  if ([view.meta[@"blankPopup"] boolValue])
    return;
  const BOOL flyout =
      [view.meta[@"menu"] boolValue] ||
      ([view.meta[@"owner"] longLongValue] != 0 &&
       ![view.meta[@"systemDialog"] boolValue] &&
       ![view.meta[@"activeDialog"] boolValue]);
  if (flyout || [view.meta[@"outlinePending"] boolValue]) {
    if (!view.ready)
      return;
    // The first video frame occasionally overtakes the reliable metadata.
    // Keep a new menu/popup offscreen for at most one short network round trip.
    if ([view.meta[@"outlinePending"] boolValue]) {
      if (!window.outlineDeadline) {
        window.outlineDeadline = CACurrentMediaTime() + .060;
        __weak RemoteWindow *pending = window;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 65 * NSEC_PER_MSEC),
                       dispatch_get_main_queue(), ^{
                         [self revealNewWindow:pending];
                       });
      }
      if (CACurrentMediaTime() < window.outlineDeadline)
        return;
    }
  }
  window.awaitingFirstFrame = NO;
  [view layoutSubtreeIfNeeded];
  [self positionOwnedWindows];
  // An owned window follows its parent, including the parent's Space and
  // minimization state. Do not activate an unrelated app underneath it.
  RemoteWindow *parent = self.windows[view.meta[@"owner"] ?: @0];
  if (!window.miniaturized && !NSApp.hidden && !window.visible) {
    if (!parent || parent == window || [view.meta[@"systemDialog"] boolValue])
      [window orderFront:nil];
    else if (window.parentWindow == parent && !parent.miniaturized && parent.visible)
      [window orderWindow:NSWindowAbove relativeTo:parent.windowNumber];
  }
  [view reportInterest];
}
- (void)presentFrame:(id)content track:(uint32_t)source serial:(uint32_t)serial
               width:(int)width height:(int)height {
  NSNumber *track = @(source);
  BOOL shown = NO, edr = NO, metal = NO, edrCapable = NO;
  NSInteger displayHz = 0;
  for (NSWindow *w in self.windows.allValues) {
    Surface *s = (Surface *)w.contentView;
    if (![s.meta[@"track"] isEqual:track])
      continue;
    BOOL first = !s.ready;
    shown = [s installFrame:content width:width height:height];
    edr = shown && s.edrShown;
    edrCapable = w.screen.maximumPotentialExtendedDynamicRangeColorComponentValue > 1.0;
    metal = shown && s.planes;
    if (@available(macOS 12.0, *))
      displayHz = w.screen.maximumFramesPerSecond;
    if (shown && first) {
      [self revealNewWindow:(RemoteWindow *)w];
      [self followDialog];
    }
    break;
  }
  emitJSON(@{@"frameRead" : track, @"serial" : @(serial),
             @"shown" : @(shown), @"windows" : @(self.windows.count),
             @"metal" : @(metal), @"edr" : @(edr),
             @"edrCapable" : @(edrCapable), @"displayHz" : @(displayHz)});
}
- (void)packet:(NSData *)data {
  NSDictionary *j = [NSJSONSerialization JSONObjectWithData:data
                                                    options:0
                                                      error:nil];
  if (!j)
    return;
  NSNumber *key = j[@"id"];
  RemoteWindow *w = key ? self.windows[key] : nil;
  NSString *t = j[@"type"];
#ifdef ZP_AX_FIXTURE
  if ([t isEqual:@"fixtureDock"]) {
    auto row = ((Surface *)w.contentView).meta;
    const NSInteger index = [j[@"index"] integerValue];
    if ((index == 2 || index == 3) && self.windows.count == 2 &&
        [w.title hasPrefix:@"Zephpane QA "] && [w.title isEqual:j[@"title"]] &&
        [[row[@"app"] lowercaseString] hasSuffix:@"\\desktop_probe.exe"] &&
        [row[@"epoch"] isEqual:j[@"epoch"]] && [row[@"track"] isEqual:j[@"track"]]) {
      auto menu = [self applicationDockMenu:NSApp];
      auto entry = [menu itemAtIndex:index];
      if (entry.action == @selector(pickWindow:) &&
          [entry.representedObject objectForKey:@"window"] == w &&
          [entry.title hasPrefix:index == 2 ? @"1/2 · " : @"2/2 · "])
        [menu performActionForItemAtIndex:index];
    }
    return;
  }
  if ([t isEqual:@"fixturePointer"]) {
    exerciseClickFixture(w, j);
    return;
  }
  // Only the test agent exercises the selector against its signed-in fixture.
  if ([t isEqual:@"fixtureAX"] &&
      [w.title isEqual:@"Zephpane UIA synthetic clear"]) {
    Surface *s = (Surface *)w.contentView;
    if (j[@"checkTurn"]) {
      exerciseCheckFixture(w, j);
    } else if ([j[@"read"] boolValue]) {
      (void)[s accessibilityChildren];
    } else {
      for (RemoteElement *e in s.controls.allValues)
        if ([e.accessibilityLabel isEqual:@"Synthetic Invoke"] &&
            [e.accessibilityRole isEqual:NSAccessibilityButtonRole] &&
            [e isAccessibilitySelectorAllowed:@selector(
                                                  accessibilityPerformPress)]) {
          [e accessibilityPerformPress];
          break;
        }
    }
    return;
  }
#endif
  if ([t isEqual:@"captureDesktopFrames"]) {
    NSMutableDictionary *frames = [NSMutableDictionary dictionary];
    for (RemoteWindow *window in self.windows.allValues) {
      Surface *s = (Surface *)window.contentView;
      NSString *screen = s.meta[@"display"];
      if (![s isDesktop] || !screen.length || !s.ready || s.changingSpace || s.inLiveResize ||
          [s.config[@"paused"] boolValue] || [s.config[@"secureDesktop"] boolValue] ||
          ![s.meta[@"epoch"] isEqual:j[@"epoch"]] ||
          ![s.config[@"viewerGeneration"] isEqual:j[@"viewerGeneration"]]) continue;
      if (frames[screen]) { [frames removeAllObjects]; break; }
      frames[screen] = desktopBounds(window);
    }
    emitJSON(@{@"type":@"desktopFrames", @"frames":frames,
               @"epoch":j[@"epoch"] ?: @0, @"serial":j[@"serial"] ?: @0,
               @"viewerGeneration":j[@"viewerGeneration"] ?: @0});
    return;
  }
  if ([t isEqual:@"desktopMetrics"]) {
    for (RemoteWindow *window in self.windows.allValues) {
      Surface *s = (Surface *)window.contentView;
      if (s.desktopBanner && !s.desktopBanner.hidden &&
          [s.meta[@"epoch"] isEqual:j[@"epoch"]] &&
          [s.config[@"viewerGeneration"] isEqual:j[@"viewerGeneration"]]) {
        s.metrics = j;
        [s updateDesktopBanner];
      }
    }
    return;
  }
  if ([t isEqual:@"applicationMenu"]) {
    Surface *surface = (Surface *)w.contentView;
    if (!w || !surface.ready || [surface isDesktop] ||
        ![surface.meta[@"epoch"] isEqual:j[@"epoch"]] ||
        ![surface.meta[@"track"] isEqual:j[@"track"]] ||
        ![self.options[@"inputVersion"] isEqual:j[@"inputVersion"]] ||
        [self.options[@"paused"] boolValue])
      return;
    if ([j[@"action"] isEqual:@"quitLocal"])
      [self quitLocal:nil];
    else if ([j[@"action"] isEqual:@"quitWindows"] && [self.options[@"canControl"] boolValue])
      [self quitWindows:nil];
    return;
  }
  if ([t isEqual:@"dropPreview"]) {
    [(Surface *)w.contentView applyDropHint:j];
    return;
  }
  if ([t isEqual:@"finderOffer"]) {
    [(Surface *)w.contentView offerFinderFiles:j];
    return;
  }
  if ([t isEqual:@"finderReady"]) {
    [(Surface *)w.contentView receiveFinderFile:j];
    return;
  }
  if ([t isEqual:@"notice"]) {
    [(Surface *)w.contentView showFeedback:j[@"text"]];
    return;
  }
  if ([t isEqual:@"pointer"]) {
    [(Surface *)w.contentView receivePointer:j];
    return;
  }
  if ([t isEqual:@"accessibility"]) {
    [(Surface *)w.contentView receiveAX:j];
    return;
  }
  if ([t isEqual:@"dropAccessibility"]) {
    for (RemoteWindow *current in self.windows.allValues)
      [(Surface *)current.contentView discardNodes];
    return;
  }
  if ([t isEqual:@"config"]) {
    BOOL updateMenu = ![self.options[@"language"] isEqual:j[@"language"]] ||
                      ![self.options[@"quitRemote"] isEqual:j[@"quitRemote"]] ||
                      ![self.options[@"isDesktop"] isEqual:j[@"isDesktop"]];
    if (![self.options[@"inputVersion"] isEqual:j[@"inputVersion"]] ||
        [j[@"paused"] boolValue])
      self.closing = nil;
    if ([self.options[@"inputVersion"] longLongValue] != [j[@"inputVersion"] longLongValue] ||
        [self.options[@"viewerGeneration"] longLongValue] != [j[@"viewerGeneration"] longLongValue] ||
        [self.options[@"canControl"] boolValue] != [j[@"canControl"] boolValue] ||
        [j[@"paused"] boolValue] || [j[@"clickToResume"] boolValue])
      wake.cancel();
    NSDictionary *oldRoutes = self.options[@"desktopRoutes"];
    self.options = j;
    if (updateMenu)
      [self installMenu];
    NSString *badge = [j[@"badgeStyle"] isEqual:@"platform"]   ? @"Win"
                      : [j[@"badgeStyle"] isEqual:@"zephpane"] ? @"Z"
                                                               : @"↗";
    NSApp.dockTile.badgeLabel = [j[@"badge"] boolValue] ? badge : nil;
    for (RemoteWindow *current in self.windows.allValues) {
      Surface *surface = (Surface *)current.contentView;
      [surface configure:j];
      NSString *display = surface.meta[@"display"] ?: @"";
      if (j[@"desktopRoutes"][display] &&
          ![oldRoutes[display] isEqual:j[@"desktopRoutes"][display]])
        arrangeDesktop(current);
    }
    return;
  }
  if ([t isEqual:@"ack"] && [j[@"action"] isEqual:@"resize"]) {
    [(Surface *)w.contentView receiveResize:j];
    return;
  }
  if ([t isEqual:@"identity"]) {
    if (auto *icon = catalogImage(j[@"icon"], 32))
      NSApp.applicationIconImage = icon;
    return;
  }
  if ([t isEqual:@"remove"]) {
    if (wake.concerns(key.longLongValue))
      wake.cancel();
    const BOOL next = w && w == self.closing.firstObject &&
                      self.closeUntil >= CACurrentMediaTime();
    RemoteWindow *owner = w.dialogOwner;
    const BOOL restore = owner && w.keyWindow && NSApp.active &&
                         !NSApp.hidden && [self canFollow:w owner:owner];
    if (w.parentWindow)
      [w.parentWindow removeChildWindow:w];
    [w orderOut:nil];
    Surface *closed = (Surface *)w.contentView;
    [closed discardFilePromises];
    [closed.resizeTimer invalidate];
    closed.ready = NO;
    [closed expireResizeHold];
    w.delegate = nil;
    [w close];
    [self.windows removeObjectForKey:key];
    if (restore && (!NSApp.keyWindow || NSApp.keyWindow == owner))
      [self followWindow:owner];
    if (next) {
      [self.closing removeObjectAtIndex:0];
      [self closeNext];
    } else
      self.closing = nil;
    return;
  }
  if ([t isEqual:@"activate"] && w) {
    if (w.keepsOwnerKey)
      return;
    // An explicit wake has its own reveal before the first frame. A hide
    // or minimize since then wins over a reply already in the pipe.
    if (NSApp.hidden || w.miniaturized)
      return;
    self.recent = w;
    Surface *s = (Surface *)w.contentView;
    s.pendingFocus = NO;
    s.activationAt = CACurrentMediaTime();
    const long long op = [j[@"op"] longLongValue];
    wake.begin(activationTarget(s.meta), op, NSApp.active);
    [NSApp activate];
    [w makeKeyAndOrderFront:nil];
    [self surfaceBecameKey:w];
    // Sample the original deadline for diagnostics only. A slow AppKit
    // handoff must not grant a fresh request to change Windows focus.
    dispatch_after(
        dispatch_time(DISPATCH_TIME_NOW, 160 * NSEC_PER_MSEC),
        dispatch_get_main_queue(), ^{
          if (self->wake.pending(op) && self.windows[key] == w) {
            [self surfaceBecameKey:w];
            if (!self->wake.pending(op))
              return;
            fprintf(stderr,
                    "activation_pending op=%lld id=%lld key=%d active=%d\n",
                    op, [key longLongValue], w.keyWindow, NSApp.active);
          }
        });
    return;
  }
  if ([t isEqual:@"caption"]) {
    [(Surface *)w.contentView receiveCaption:j];
    return;
  }
  if ([t isEqual:@"local"]) {
    if ([j[@"kind"] isEqual:@"workspaceSnapshot"] && w) {
      Surface *s = (Surface *)w.contentView;
      if (!s.inLiveResize && !s.issued.width && !s.desired.width &&
          !s.pointerHeld && !s.localDrag && ![s.config[@"secureDesktop"] boolValue])
        [s sendMacFrame:@"workspacePlacement"];
      return;
    }
    const bool moveWindow = [j[@"kind"] isEqual:@"moveMacWindow"];
    if (moveWindow || [j[@"kind"] isEqual:@"workspaceFrame"]) {
      Surface *s = (Surface *)w.contentView;
      if (!s || ![s.config[@"viewerGeneration"] isEqual:j[@"viewerGeneration"]] ||
          ![s.meta[@"track"] isEqual:j[@"track"]] || ![s.meta[@"epoch"] isEqual:j[@"epoch"]]) return;
      NSArray *target = j[@"frame"];
      if (moveWindow) {
        target = nil;
        for (NSScreen *screen in NSScreen.screens)
          if ([screen.deviceDescription[@"NSScreenNumber"] isEqual:j[@"screen"]]) {
            target = [s macFrameOn:screen];
            break;
          }
      }
      const bool placed = [s.meta[@"geometry"] isEqual:j[@"geometry"]] && s.ready &&
          !w.miniaturized && !s.inLiveResize && !s.changingSpace &&
          !s.pointerHeld && !s.localDrag && !s.issued.width && !s.desired.width &&
          !(w.styleMask & NSWindowStyleMaskFullScreen) && ![s.config[@"secureDesktop"] boolValue] &&
          ![s.config[@"paused"] boolValue] && restoreMacFrame(w, target);
      if (moveWindow) {
        if (placed) [s reportMacFrame];
        emitJSON(@{@"type": @"macWindowMoved", @"id": s.meta[@"id"] ?: @0,
                   @"track": j[@"track"], @"epoch": j[@"epoch"],
                   @"viewerGeneration": j[@"viewerGeneration"], @"ok": @(placed)});
        return;
      }
      // Read the actual placement after AppKit constrains it to the live
      // screen. It belongs to this restore only, not a new user gesture.
      NSArray *applied = placed ? [s macFrameOn:nil] : nil;
      emitJSON(@{@"type": @"workspaceApplied", @"serial": j[@"serial"] ?: @0,
                 @"macFrame": applied ?: @[], @"left": @(NSMinX(w.frame)), @"top": @(NSMaxY(w.frame)),
                 @"id": s.meta[@"id"] ?: @0, @"track": j[@"track"], @"geometry": j[@"geometry"],
                 @"epoch": j[@"epoch"], @"viewerGeneration": j[@"viewerGeneration"], @"ok": @(placed)});
      return;
    }
    if ([j[@"kind"] isEqual:@"showDialog"] && w) {
      Surface *surface = (Surface *)w.contentView;
      if ([surface.meta[@"restricted"] boolValue] || [surface.meta[@"blankPopup"] boolValue])
        return;
      if (![surface.meta[@"systemDialog"] boolValue] &&
          ![surface.meta[@"secureDialog"] boolValue]) {
        RemoteWindow *parent = self.windows[surface.meta[@"owner"] ?: @0];
        if (!parent || parent != w.parentWindow || ![surface.meta[@"activeDialog"] boolValue] ||
            [surface.meta[@"popupSurface"] boolValue] || [surface.meta[@"menu"] boolValue])
          return;
        if (parent.miniaturized) [parent deminiaturize:nil];
        if (NSApp.hidden) [NSApp unhideWithoutActivation];
        [NSApp activate];
        [parent orderFront:nil];
        [w makeKeyAndOrderFront:nil];
        if (w.keyWindow && [self canFollow:w owner:parent]) {
          w.dialogOwner = parent;
          [self followWindow:w];
        }
        [surface reportInterest];
        return;
      }
      if (NSApp.hidden)
        [NSApp unhideWithoutActivation];
      if (w.miniaturized)
        [w deminiaturize:nil];
      placeDialog(w);
      [NSApp activate];
      [w makeKeyAndOrderFront:nil];
      [surface reportInterest];
      return;
    }
    if ([j[@"kind"] isEqual:@"rememberHomeSize"])
      [(Surface *)w.contentView rememberHomeSize];
    if ([j[@"kind"] isEqual:@"clearPointer"])
      [(Surface *)w.contentView clearPointer];
    if ([j[@"kind"] isEqual:@"invalidateAX"])
      [(Surface *)w.contentView invalidateAX];
    if ([j[@"kind"] isEqual:@"fit"])
      [(Surface *)w.contentView fitWindow:nil];
    if ([j[@"kind"] isEqual:@"pixel"])
      [(Surface *)w.contentView actualPixels:w];
    if ([j[@"kind"] isEqual:@"reset"])
      [(Surface *)w.contentView resetZoom:w];
    if ([j[@"kind"] isEqual:@"minimize"])
      [w miniaturize:nil];
    if ([j[@"kind"] isEqual:@"reveal"] && w) {
      if (NSApp.hidden)
        [NSApp unhideWithoutActivation];
      if (w.miniaturized)
        [w deminiaturize:nil];
      [(Surface *)w.contentView reportInterest];
    }
    return;
  }
  if (![t isEqual:@"source"])
    return;
  wake.invalidate(activationTarget(j));
  if (wake.concerns(key.longLongValue) &&
      [((Surface *)w.contentView).meta[@"restricted"] boolValue] !=
          [j[@"restricted"] boolValue])
    wake.cancel();
  const BOOL chooser = [j[@"systemDialog"] isEqual:@YES];
  const BOOL takeFocus = chooser && [j[@"dialogForeground"] isEqual:@YES] &&
      ![((Surface *)w.contentView).meta[@"dialogForeground"] isEqual:@YES];
  BOOL activated =
      [j[@"activeDialog"] boolValue] &&
      ![((Surface *)w.contentView).meta[@"activeDialog"] boolValue];
  BOOL fresh = !w;
  if (fresh) {
    self.closing = nil;
    BOOL desktop = [j[@"app"] length] == 0;
    w = makeRemoteWindow(desktop, NSMakeRect(80, 80, 450, 280));
    Surface *s = [[Surface alloc] initWithFrame:w.contentView.bounds];
    s.focusOwner = self;
    w.contentView = s;
    w.delegate = s;
    [s configure:self.options ?: @{}];
    if (desktop)
      [s installDesktopToolbar];
    [w makeFirstResponder:s];
    self.windows[key] = w;
  }
  w.keepsOwnerKey = [j[@"owner"] longLongValue] != 0 &&
                    ([j[@"menu"] boolValue] || [j[@"passivePopup"] boolValue]) &&
                    ![j[@"systemDialog"] boolValue] && ![j[@"activeDialog"] boolValue];
  [(Surface *)w.contentView update:j];
  const BOOL flyout =
      [j[@"menu"] boolValue] ||
      ([j[@"owner"] longLongValue] != 0 &&
       ![j[@"systemDialog"] boolValue] &&
       ![j[@"activeDialog"] boolValue]);
  if ([j[@"blankPopup"] boolValue]) {
    w.outlineDeadline = 0;
    if (w.parentWindow)
      [w.parentWindow removeChildWindow:w];
    [w orderOut:nil];
    w.awaitingFirstFrame = YES;
  } else if (w.awaitingFirstFrame && flyout &&
             ![j[@"outlinePending"] boolValue] && ((Surface *)w.contentView).ready) {
    [self revealNewWindow:w];
  }
  if (chooser) {
    // Match a Windows foreground change once. Never let delayed metadata
    // activate a different Windows target or steal focus on every refresh.
    if (fresh) {
      placeDialog(w);
      [w orderFront:nil];
    }
    if (takeFocus && ![self.options[@"paused"] boolValue] &&
        ![self.options[@"clickToResume"] boolValue] &&
        [self.options[@"canControl"] boolValue] && ![j[@"restricted"] boolValue]) {
      [NSApp activate];
      [w makeKeyAndOrderFront:nil];
      [self focus:w];
    }
  } else if (fresh) {
    if ([j[@"secureDialog"] boolValue]) {
      placeDialog(w);
      [NSApp activate];
      [w makeKeyAndOrderFront:nil];
      [self focus:w];
    } else {
      NSArray *frame = j[@"macFrame"];
      if (!frame && [j[@"macTarget"] isKindOfClass:NSNumber.class] && !flyout)
        frame = @[ j[@"macTarget"], @0.5, @0.5, @(NSWidth(w.contentView.bounds)),
                   @(NSHeight(w.contentView.bounds)) ];
      const bool restored = arrangeDesktop(w) || restoreMacFrame(w, frame);
      if (!restoreMacOrigin(w, j[@"macOrigin"]) && !restored) {
        [w center];
        NSRect available = (w.screen ?: NSScreen.mainScreen).visibleFrame;
        auto offset = 14 * ((self.windows.count - 1) % 7);
        [w setFrameOrigin:NSMakePoint(MIN(NSMaxX(available) - NSWidth(w.frame),
                                          NSMinX(w.frame) + offset),
                                      MIN(NSMaxY(available) - NSHeight(w.frame),
                                          NSMinY(w.frame) + offset))];
      }
      // Wait briefly for actual pixels instead of ordering an empty desktop
      // or a stack of black windows. Owned panels reserve their hit region
      // immediately and a silent source still gets a visible waiting state.
      if ((flyout || [j[@"outlinePending"] boolValue] ||
           [j[@"blankPopup"] boolValue]) &&
          ![self.options[@"secureDesktop"] boolValue]) {
        // Transient menus and Win11 XAML popups often disappear within a frame
        // or carry a blank command bar. Keep them offscreen until valid pixels arrive.
        w.animationBehavior = NSWindowAnimationBehaviorNone;
        w.excludedFromWindowsMenu = YES;
        w.awaitingFirstFrame = YES;
      } else if ([j[@"track"] longLongValue] > 0 && ![self.options[@"secureDesktop"] boolValue]) {
        w.awaitingFirstFrame = YES;
        __weak RemoteWindow *pending = w;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 330 * NSEC_PER_MSEC),
                       dispatch_get_main_queue(), ^{
                         [self revealNewWindow:pending];
                       });
      } else {
        [w orderFront:nil];
      }
    }
  }
  [self positionOwnedWindows];
  if (activated)
    [self followDialog];
}
- (void)installMenu {
  NSMenu *bar = [NSMenu new];
  NSMenuItem *item = [NSMenuItem new];
  [bar addItem:item];
  NSMenu *menu = [NSMenu new];
  item.submenu = menu;
  auto tr = [&](NSString *zh, NSString *tw, NSString *en) {
    return word(self.options, zh, tw, en);
  };
  const bool desktop = [self.options[@"isDesktop"] boolValue];
  auto appAction = [&](NSMenu *target, NSString *title, NSString *kind) {
    auto action = [target addItemWithTitle:title action:@selector(appMenu:) keyEquivalent:@""];
    action.target = self;
    action.representedObject = kind;
  };
  if (!desktop) {
    menu.delegate = self;
    appAction(menu, tr(@"应用设置…", @"應用程式設定…", @"App Settings…"), @"options");
    appAction(menu, tr(@"收起其他应用", @"收起其他應用程式", @"Hide Other Remote Apps"), @"solo");
    [menu addItem:NSMenuItem.separatorItem];
  }
  [menu addItemWithTitle:tr(@"命令面板", @"命令面板", @"Command Palette")
                  action:@selector(showCommands:)
           keyEquivalent:@"k"];
  [menu
      addItemWithTitle:desktop ? tr(@"关闭桌面", @"關閉桌面", @"Close Desktop")
                               : tr(@"关闭远端窗口", @"關閉遠端視窗",
                                    @"Close Remote Window")
                action:@selector(closeRemote:)
         keyEquivalent:@"w"];
  [menu addItemWithTitle:tr(@"隐藏本地应用", @"隱藏本機應用程式",
                            @"Hide Local App")
                  action:@selector(hide:)
           keyEquivalent:@"h"];
  [menu addItem:NSMenuItem.separatorItem];
  const bool quits = [self.options[@"quitRemote"] boolValue] && !desktop;
  if (!desktop)
    [menu addItemWithTitle:tr(@"请求退出 Windows 应用",
                              @"要求結束 Windows 應用程式",
                              @"Request Quit on Windows")
                    action:@selector(quitWindows:)
             keyEquivalent:quits ? @"q" : @""];
  [menu addItemWithTitle:desktop ? tr(@"结束桌面查看", @"結束桌面檢視",
                                      @"End Desktop View")
                                 : tr(@"退出本地代理", @"結束本機代理",
                                      @"Quit Local Proxy")
                  action:@selector(quitLocal:)
           keyEquivalent:quits ? @"" : @"q"];
  NSMenuItem *viewItem = [NSMenuItem new];
  [bar addItem:viewItem];
  NSMenu *view = [[NSMenu alloc] initWithTitle:tr(@"显示", @"顯示", @"View")];
  viewItem.submenu = view;
  view.delegate = self;
  [view addItemWithTitle:@"" action:NULL keyEquivalent:@""].tag = 900;
  [view addItem:NSMenuItem.separatorItem];
  NSMenuItem *windowItem = [NSMenuItem new];
  [bar addItem:windowItem];
  NSMenu *windows = [[NSMenu alloc] initWithTitle:tr(@"窗口", @"視窗", @"Window")];
  windowItem.submenu = windows;
  if (!desktop) {
    [windows addItemWithTitle:tr(@"在 Mac 屏幕居中", @"在 Mac 螢幕置中", @"Center on Mac Display")
                    action:@selector(centerOnMac:) keyEquivalent:@""];
    [windows addItemWithTitle:tr(@"发送文件到此窗口…", @"傳送檔案到此視窗…", @"Send Files to This Window…")
                    action:@selector(sendFilesHere:) keyEquivalent:@""];
    [windows addItem:NSMenuItem.separatorItem];
  }
  [windows addItemWithTitle:tr(@"最小化", @"最小化", @"Minimize")
                     action:@selector(minimizeRemote:) keyEquivalent:@"m"];
  [windows addItemWithTitle:tr(@"下一个窗口", @"下一個視窗", @"Next Window")
                  action:@selector(cycle:)
           keyEquivalent:@"`"];
  [view addItemWithTitle:tr(@"适应当前屏幕", @"符合目前螢幕", @"Fit to Screen")
                  action:@selector(fitWindow:)
           keyEquivalent:@""];
  [view addItemWithTitle:tr(@"在 Mac 上放大", @"在 Mac 上放大", @"Zoom In on Mac")
                  action:@selector(localZoomStep:) keyEquivalent:@""].tag = 1;
  [view addItemWithTitle:tr(@"在 Mac 上缩小", @"在 Mac 上縮小", @"Zoom Out on Mac")
                  action:@selector(localZoomStep:) keyEquivalent:@""].tag = -1;
  [view addItemWithTitle:tr(@"原始像素", @"原始像素", @"Actual Pixels")
                  action:@selector(actualPixels:)
           keyEquivalent:@""];
  [view addItemWithTitle:tr(@"重置缩放", @"重設縮放", @"Reset Zoom")
                  action:@selector(resetZoom:)
           keyEquivalent:@""];
  if (!desktop) {
    [view addItem:NSMenuItem.separatorItem];
    appAction(view, tr(@"窗口设置…", @"視窗設定…", @"Window Settings…"), @"options");
    [windows addItemWithTitle:tr(@"在远端最大化或还原", @"在遠端最大化或還原",
                              @"Maximize or Restore on Windows")
                    action:@selector(maximizeRemote:)
             keyEquivalent:@""];
  }
  auto full = [view addItemWithTitle:tr(@"进入或退出全屏", @"進入或離開全螢幕",
                                        @"Toggle Full Screen")
                              action:@selector(toggleFullScreen:)
                       keyEquivalent:@"f"];
  full.keyEquivalentModifierMask =
      NSEventModifierFlagCommand | NSEventModifierFlagControl;
  if (desktop) {
    auto entry = [NSMenuItem new];
    [bar addItem:entry];
    entry.submenu = desktopKeys(self.options, nil);
  }
  NSApp.mainMenu = bar;
  NSApp.windowsMenu = windows;
}
- (void)applicationDidFinishLaunching:(NSNotification *)n {
  self.windows = [NSMutableDictionary dictionary];
  [self installMenu];
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    bool mixedVideo = false;
    for (;;) {
      @autoreleasepool {
        uint32_t size;
        if (fread(&size, 4, 1, stdin) != 1)
          break;
        size = ntohl(size);
        if (!size || size > 80 * 1024 * 1024)
          break;
        NSMutableData *d = [NSMutableData dataWithLength:size];
        if (fread(d.mutableBytes, 1, size, stdin) != size)
          break;
        const auto *bytes = static_cast<const uint8_t *>(d.bytes);
        if (*bytes == 'F' || *bytes == 'M' || *bytes == 'N' || *bytes == 'n' ||
            *bytes == 'P' || *bytes == 'p') {
          const auto frame = sharedPixels.picture(bytes, size);
          if (!frame.track || !frame.serial)
            continue;
          const auto track = frame.track, serial = frame.serial;
          const int width = int(frame.width), height = int(frame.height);
          // A still refresh used to detach CAMetalLayer and the next video
          // frame attached an empty one again. Keep both on the same layer.
          mixedVideo |= frame.video && metalDevice() != nil;
          id content = frame.video || mixedVideo
              ? [ZPVideoPlanes copyFrom:frame.pixels length:frame.length width:width
                                 height:height pq:frame.pq bgra:!frame.video]
              : prepareLayerFrame(frame.pixels, frame.length, width, height);
          // Keep wire order and one outstanding frame. Only the immutable
          // content and header cross queues, never the borrowed pixel view.
          dispatch_sync(dispatch_get_main_queue(), ^{
            [self presentFrame:content track:track serial:serial width:width height:height];
          });
        } else {
          dispatch_sync(dispatch_get_main_queue(), ^{
            [self packet:d];
          });
        }
      }
    }
    dispatch_async(dispatch_get_main_queue(), ^{
      [NSApp terminate:nil];
    });
  });
}
@end
#ifdef ZP_AX_FIXTURE
#include "../../../tests/e2e/KeyEventFixture.h"
#include "../../../tests/e2e/SurfaceFixture.h"
#include "../../../tests/e2e/DockFixture.h"
// The shell sees only the low eight bits of a process status. Preserve
// fixture diagnostics such as 256 without accidentally reporting success.
static int fixtureResult(const char *name, int code) {
  if (code != 0)
    fprintf(stderr, "%s failed at check %d\n", name, code);
  return code < 0 || code > 255 ? 1 : code;
}
#endif
int main(int argc, char **argv) {
  @autoreleasepool {
    if (argc == 3 && !strcmp(argv[1], "--frame-fd") &&
        !sharedPixels.receive(atoi(argv[2])))
      return 2;
#ifdef ZP_AX_FIXTURE
    if (argc == 2 && !strcmp(argv[1], "--layer-copy"))
      return fixtureResult(argv[1], layerFrameProbe());
#endif
    [NSApplication sharedApplication];
#ifdef ZP_AX_FIXTURE
    if (argc == 2 && !strcmp(argv[1], "--file-drag-check")) {
      [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
      return fixtureResult(argv[1], fileDragProbe());
    }
    if (argc == 2 && !strcmp(argv[1], "--dock-probe"))
      return fixtureResult(argv[1], dockProbe());
    if (argc == 2 && !strcmp(argv[1], "--key-probe"))
      return fixtureResult(argv[1], keyProbe());
    if (argc == 2 && !strcmp(argv[1], "--surface-probe"))
      return fixtureResult(argv[1], surfaceProbe());
    if (argc == 2 && !strcmp(argv[1], "--fullscreen-probe"))
      return fixtureResult(argv[1], fullscreenProbe());
    if (argc == 2 && !strcmp(argv[1], "--dialog-probe"))
      return fixtureResult(argv[1], dialogProbe());
#endif
    Agent *agent = [Agent new];
    NSApp.delegate = agent;
    const BOOL accessory = [[NSBundle.mainBundle objectForInfoDictionaryKey:@"LSUIElement"] boolValue];
    [NSApp setActivationPolicy:accessory ? NSApplicationActivationPolicyAccessory
                                       : NSApplicationActivationPolicyRegular];
    [NSApp run];
  }
  return 0;
}
