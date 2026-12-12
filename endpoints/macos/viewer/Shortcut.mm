#import <AppKit/AppKit.h>

// A shortcut carries opaque IDs only. It cannot choose an executable, issue a
// command, supply a remote address, or access a viewer credential.
int main(int argc, const char **argv) {
  @autoreleasepool {
    NSURL *link = [[NSBundle mainBundle] URLForResource:@"Target"
                                          withExtension:@"zplnk"];
    if (!link.isFileURL)
      return 2;
    if (argc == 2 && !strcmp(argv[1], "--check"))
      return [[NSFileManager defaultManager] isReadableFileAtPath:link.path]
                 ? 0
                 : 3;
    NSWorkspace *ws = [NSWorkspace sharedWorkspace];
    NSString *identifier = @"org.zephpane.viewer";
    NSURL *app = nil;
    for (NSRunningApplication *running in [NSRunningApplication
             runningApplicationsWithBundleIdentifier:identifier]) {
      if (!running.isTerminated && running.bundleURL.isFileURL) {
        app = running.bundleURL;
        break;
      }
    }
    if (!app)
      app = [ws URLForApplicationWithBundleIdentifier:identifier];
    [NSApplication sharedApplication];
    if (!app || ![[[NSBundle bundleWithURL:app] bundleIdentifier]
                    isEqualToString:identifier]) {
      NSAlert *missing = [NSAlert new];
      missing.messageText = @"Zephpane";
      missing.informativeText =
          @"请先打开 Zephpane。\nPlease open Zephpane first.";
      [missing runModal];
      return 1;
    }
    NSWorkspaceOpenConfiguration *options =
        [NSWorkspaceOpenConfiguration configuration];
    options.activates = YES;
    options.createsNewApplicationInstance = NO;
    [ws openURLs:@[ link ]
        withApplicationAtURL:app
               configuration:options
           completionHandler:^(NSRunningApplication *viewer, NSError *err) {
             dispatch_async(dispatch_get_main_queue(), ^{
               if (err)
                 [NSApp presentError:err];
               [NSApp terminate:nil];
             });
           }];
    [NSApp run];
    return 0;
  }
}
