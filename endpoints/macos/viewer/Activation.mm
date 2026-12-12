#import <AppKit/AppKit.h>
#include <QString>
#include <QStringList>

QString searchWords(const QString &text) {
  const QString original = text.left(256).toLower();
  @autoreleasepool {
    NSMutableString *words = [original.toNSString() mutableCopy];
    CFStringTransform((__bridge CFMutableStringRef)words, nullptr,
                      kCFStringTransformMandarinLatin, false);
    CFStringTransform((__bridge CFMutableStringRef)words, nullptr,
                      kCFStringTransformStripCombiningMarks, false);
    const auto pieces =
        QString::fromNSString(words).toLower().simplified().split(
            ' ', Qt::SkipEmptyParts);
    QString initials;
    for (const auto &word : pieces)
      initials += word.left(1);
    return original + " " + pieces.join("") + " " + initials;
  }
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
