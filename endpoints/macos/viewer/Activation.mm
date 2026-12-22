#import <AppKit/AppKit.h>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <functional>
#include <memory>

// The transport and the visible window are separate processes. A control
// session remains interactive while the window is occluded or changing.
// Do not prevent idle system sleep.
std::shared_ptr<void> presentationActivity() {
  id token = [NSProcessInfo.processInfo
      beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep
                        reason:@"Zephpane interactive session"];
  return std::shared_ptr<void>(
      (__bridge_retained void *)token, [](void *retained) {
        if (retained)
          [NSProcessInfo.processInfo
              endActivity:(__bridge_transfer id)retained];
      });
}

// Control must reach the owner thread even during native menu tracking.
// Never reply from a WebRTC thread on behalf of a stalled application.
void postControlWake(std::function<void()> work) {
  dispatch_async(dispatch_get_main_queue(), ^{ work(); });
}

QString searchWords(const QString &text) {
  const QString original = text.left(256).toLower();
  QString normalized = original;
  if (std::any_of(original.cbegin(), original.cend(),
                  [](QChar c) { return c.unicode() > 127; })) {
    @autoreleasepool {
      NSMutableString *words = [original.toNSString() mutableCopy];
      CFStringTransform((__bridge CFMutableStringRef)words, nullptr,
                        kCFStringTransformMandarinLatin, false);
      CFStringTransform((__bridge CFMutableStringRef)words, nullptr,
                        kCFStringTransformStripCombiningMarks, false);
      normalized = QString::fromNSString(words).toLower();
    }
  }
  const auto pieces = normalized.simplified().split(' ', Qt::SkipEmptyParts);
  QString initials;
  for (const auto &word : pieces)
    initials += word.left(1);
  return original + " " + pieces.join("") + " " + initials;
}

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
