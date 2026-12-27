#import <AppKit/AppKit.h>
#import "FinderHandoff.h"
#import <CoreServices/CoreServices.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QCryptographicHash>
#include <QHash>
#include <algorithm>
#include <functional>
#include <memory>

QVariantList localMacScreens() {
  QVariantList result;
  for (NSScreen *screen in NSScreen.screens) {
    const auto number = [screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
    CFUUIDRef uuid = CGDisplayCreateUUIDFromDisplayID(number);
    if (!uuid) continue;
    auto bytes = CFUUIDGetUUIDBytes(uuid);
    CFRelease(uuid);
    // This digest stays local. The renderer needs only the current display number.
    const auto key = QCryptographicHash::hash(
        QByteArrayView(reinterpret_cast<const char *>(&bytes), sizeof(bytes)), QCryptographicHash::Sha256).toHex();
    result << QVariantMap{{"key", QString::fromLatin1(key)}, {"number", number},
                          {"name", QString::fromNSString(screen.localizedName)},
                          {"x", int(screen.frame.origin.x)}, {"y", int(screen.frame.origin.y)},
                          {"scale", double(screen.backingScaleFactor)},
                          {"width", int(screen.frame.size.width)}, {"height", int(screen.frame.size.height)}};
  }
  return result;
}

QStringList finderTypes(const QStringList &extensions) {
  @autoreleasepool {
    // A restricted or freshly created Launch Services database can answer
    // even .txt with a dynamic UTI. Include canonical UTIs independently.
    static const QHash<QString,QString> known{
      {"txt","public.plain-text"}, {"rtf","public.rtf"}, {"md","net.daringfireball.markdown"},
      {"csv","public.comma-separated-values-text"}, {"tsv","public.tab-separated-values-text"},
      {"docx","org.openxmlformats.wordprocessingml.document"},
      {"xlsx","org.openxmlformats.spreadsheetml.sheet"},
      {"pptx","org.openxmlformats.presentationml.presentation"},
      {"odt","org.oasis-open.opendocument.text"}, {"ods","org.oasis-open.opendocument.spreadsheet"},
      {"odp","org.oasis-open.opendocument.presentation"}, {"pdf","com.adobe.pdf"},
      {"jpg","public.jpeg"}, {"png","public.png"}, {"bmp","com.microsoft.bmp"},
      {"tiff","public.tiff"}, {"webp","org.webmproject.webp"}, {"xml","public.xml"},
      {"json","public.json"}, {"c","public.c-source"}, {"cpp","public.c-plus-plus-source"},
      {"sln","org.zephpane.vs-solution"}, {"slnx","org.zephpane.vs-xml-solution"},
      {"h","public.c-header"}, {"hpp","public.c-plus-plus-header"}
    };
    QStringList names;
    for (const auto &ext : extensions) {
      if (known.contains(ext)) names << known.value(ext);
      UTType *type = [UTType typeWithFilenameExtension:ext.toNSString()];
      if (!type || [type.identifier isEqualToString:@"public.data"])
        continue;
      const auto identifier = QString::fromNSString(type.identifier);
      if (!identifier.isEmpty() && !names.contains(identifier) &&
          (!type.dynamic || !known.contains(ext) || ext == "sln" || ext == "slnx"))
        names << identifier;
    }
    return names;
  }
}

bool consumeFinderOpen(const QString &bundle, const QString &key, const QString &file) {
  @autoreleasepool {
    NSString *identity = [@"org.zephpane.shortcut." stringByAppendingString:key.toNSString()];
    NSURL *expected = [NSURL fileURLWithPath:bundle.toNSString() isDirectory:YES].URLByResolvingSymlinksInPath;
    for (NSRunningApplication *app in [NSRunningApplication runningApplicationsWithBundleIdentifier:identity]) {
      if (app.terminated || app.processIdentifier <= 0 ||
          ![app.bundleURL.URLByResolvingSymlinksInPath.path isEqualToString:expected.path]) continue;
      if (takeHandoff(app.processIdentifier, file.toNSString())) return true;
    }
  }
  return false;
}

void registerFinderShortcut(const QString &path) {
#ifndef ZP_VIEWER_BINARY
  NSURL *url = [NSURL fileURLWithPath:path.toNSString() isDirectory:YES];
  // Register one newly published app, without changing a default file handler.
  LSRegisterURL((__bridge CFURLRef)url, true);
#else
  (void)path;
#endif
}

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
