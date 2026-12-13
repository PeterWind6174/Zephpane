#import <AppKit/AppKit.h>
#import <CommonCrypto/CommonDigest.h>

#ifdef ZP_SHORTCUT_FIXTURE
static NSString *const viewerIdentifier = @"org.zephpane.qa.finder";
#else
static NSString *const viewerIdentifier = @"org.zephpane.viewer";
#endif

// A shortcut carries opaque IDs only. It cannot choose a remote executable,
// issue a command, supply a remote address, or access a viewer credential.
static NSURL *resource(NSString *name, NSString *ext) {
  return [NSBundle.mainBundle URLForResource:name withExtension:ext];
}
static BOOL matches(NSURL *url, NSData *expected) {
  if (!url.isFileURL || expected.length != CC_SHA256_DIGEST_LENGTH)
    return NO;
  NSBundle *bundle = [NSBundle bundleWithURL:url];
  if (![bundle.bundleIdentifier isEqualToString:viewerIdentifier] ||
      !bundle.executableURL.isFileURL)
    return NO;
  NSData *file = [NSData dataWithContentsOfURL:bundle.executableURL
                                       options:NSDataReadingMappedIfSafe
                                         error:nullptr];
  if (!file.length || file.length > 256 * 1024 * 1024)
    return NO;
  unsigned char digest[CC_SHA256_DIGEST_LENGTH];
  CC_SHA256(file.bytes, (CC_LONG)file.length, digest);
  return !memcmp(digest, expected.bytes, sizeof(digest));
}

@interface Shortcut : NSObject <NSApplicationDelegate>
@property(nonatomic, strong) NSMutableArray<NSURL *> *files;
@property(nonatomic) BOOL invalid;
@property(nonatomic) BOOL sending;
@end

@implementation Shortcut
- (void)application:(NSApplication *)app openURLs:(NSArray<NSURL *> *)urls {
  // Never forward a URL scheme, filename interpreted as a command-line
  // argument, or partial batch. The viewer checks filesystem identities.
  if (self.sending || self.files.count + urls.count > 32) {
    self.invalid = YES;
    return;
  }
  for (NSURL *url in urls) {
    if (!url.isFileURL || url.host.length || url.query || url.fragment ||
        !url.path.isAbsolutePath ||
        [url.pathExtension.lowercaseString isEqualToString:@"zplnk"]) {
      self.invalid = YES;
      return;
    }
    [self.files addObject:url];
  }
}
- (void)applicationDidFinishLaunching:(NSNotification *)note {
  // Finder delivers the initial document event while the app is launching.
  dispatch_async(dispatch_get_main_queue(), ^{
    [self forward];
  });
}
- (void)forward {
  self.sending = YES;
  NSURL *link = resource(@"Target", @"zplnk");
  NSWorkspace *ws = NSWorkspace.sharedWorkspace;
  NSString *identifier = viewerIdentifier;
  NSData *expected =
      [NSData dataWithContentsOfURL:resource(@"Viewer", @"sha256")];
  NSURL *app = nil;
  // Multiple builds can share the bundle ID. A document path must not be
  // sent to a different build just because Launch Services chose it first.
  for (NSRunningApplication *running in [NSRunningApplication
           runningApplicationsWithBundleIdentifier:identifier]) {
    if (!running.isTerminated && matches(running.bundleURL, expected)) {
      app = running.bundleURL;
      break;
    }
  }
  if (!app) {
    NSURL *candidate = [ws URLForApplicationWithBundleIdentifier:identifier];
    if (matches(candidate, expected))
      app = candidate;
  }
#ifdef ZP_SHORTCUT_FIXTURE
  fprintf(stderr, "fixture handoff app=%d marker=%d invalid=%d files=%lu\n",
          app != nil, link.isFileURL, self.invalid,
          (unsigned long)self.files.count);
  fflush(stderr);
  if (!app || !link.isFileURL || self.invalid) {
    [NSApp terminate:nil];
    return;
  }
#endif
  if (!app || !link.isFileURL || self.invalid) {
    NSAlert *alert = [NSAlert new];
    alert.messageText = @"Zephpane";
    alert.informativeText =
        self.invalid
            ? @"请一次拖入 1 至 32 个本地项目。\nDrop 1–32 local items at a "
              @"time."
            : @"请先打开创建此入口的 Zephpane。升级后请重新固定。\nOpen the "
              @"original Zephpane build. After upgrading, recreate this "
              @"shortcut.";
    [alert runModal];
    [NSApp terminate:nil];
    return;
  }
  NSWorkspaceOpenConfiguration *options =
      [NSWorkspaceOpenConfiguration configuration];
  options.activates = YES;
  options.createsNewApplicationInstance = NO;
  [ws openURLs:[@[ link ] arrayByAddingObjectsFromArray:self.files]
      withApplicationAtURL:app
             configuration:options
         completionHandler:^(NSRunningApplication *viewer, NSError *err) {
           dispatch_async(dispatch_get_main_queue(), ^{
#ifdef ZP_SHORTCUT_FIXTURE
             fprintf(stderr, "fixture activation err=%ld\n", (long)err.code);
             fflush(stderr);
#else
             if (err)
               [NSApp presentError:err];
#endif
             [NSApp terminate:nil];
           });
         }];
}
@end

int main(int argc, const char **argv) {
  @autoreleasepool {
    NSURL *link = resource(@"Target", @"zplnk");
    NSURL *identity = resource(@"Viewer", @"sha256");
    if (!link.isFileURL || !identity.isFileURL)
      return 2;
    if (argc == 2 && !strcmp(argv[1], "--check"))
      return [[NSFileManager defaultManager] isReadableFileAtPath:link.path] &&
                     [NSData dataWithContentsOfURL:identity].length ==
                         CC_SHA256_DIGEST_LENGTH
                 ? 0
                 : 3;
    [NSApplication sharedApplication];
    __attribute__((objc_precise_lifetime)) Shortcut *delegate = [Shortcut new];
    delegate.files = [NSMutableArray array];
    NSApp.delegate = delegate;
    [NSApp run];
    NSApp.delegate = nil;
    return 0;
  }
}
