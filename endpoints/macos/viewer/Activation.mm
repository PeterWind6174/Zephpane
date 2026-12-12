#import <AppKit/AppKit.h>

// The specific user-selected process asks to become active after the host
// confirms the real target. Never force an unrelated active app to resign.
bool yieldToAgent(int pid) {
  if (!NSApp.active || pid <= 0)
    return false;
  NSRunningApplication *agent =
      [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
  if (!agent)
    return false;
  if (@available(macOS 14.0, *))
    [NSApp yieldActivationToApplication:agent];
  return true;
}
