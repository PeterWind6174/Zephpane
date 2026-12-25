#include "FinderDrag.h"
#include <QCoreApplication>
#include <QDir>
#include <QWindow>
#include "NativeFilePromise.h"

namespace zeph::finder {
namespace {
nativefile::Promise native(Promise item) {
  auto request = [start = std::move(item.request), published = std::move(item.published)](nativefile::Ready ready) {
    start([ready = std::move(ready), published](Staging root) {
      if (!root)
        return ready({});
      auto path = QDir(root->path()).canonicalPath();
      ready({path.toNSString(), std::move(root), [published](bool ok, bool copy) {
        // The transfer model belongs to the Qt application thread. Its
        // event dispatcher also runs inside Qt's nested file dialogs.
        if (published)
          QMetaObject::invokeMethod(QCoreApplication::instance(),
                                    [published, ok, copy] { published(ok, copy); },
                                    Qt::QueuedConnection);
      }});
    });
  };
  return {item.name.toNSString(), item.folder, item.session, std::move(request)};
}
} // namespace

bool choose(QWindow *window, std::function<void(QList<QUrl>)> picked) {
  if (!window || !window->isVisible() || !NSThread.isMainThread || !picked)
    return false;
  NSView *view = (__bridge NSView *)(reinterpret_cast<void *>(window->winId()));
  if (!view.window || view.window.attachedSheet)
    return false;
  auto *panel = [NSOpenPanel openPanel];
  panel.canChooseFiles = YES;
  panel.canChooseDirectories = YES;
  panel.allowsMultipleSelection = YES;
  panel.resolvesAliases = NO;
  [panel beginSheetModalForWindow:view.window completionHandler:^(NSModalResponse response) {
    if (response != NSModalResponseOK)
      return;
    QList<QUrl> selection;
    for (NSURL *url in panel.URLs) {
      selection.push_back(QUrl::fromNSURL(url));
      if (selection.size() > 32)
        break; // The normal document review reports the selection limit.
    }
    if (!selection.empty())
      picked(std::move(selection));
  }];
  return true;
}

void reveal(const QString &path) {
  auto *url = [NSURL fileURLWithPath:path.toNSString()];
  [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[url]];
}

bool begin(QWindow *window, QList<Promise> items) {
  if (!window || !window->isVisible() || !NSThread.isMainThread)
    return false;
  NSView *view = (__bridge NSView *)(reinterpret_cast<void *>(window->winId()));
  std::vector<nativefile::Promise> offers;
  for (auto &item : items)
    offers.push_back(native(std::move(item)));
  return nativefile::begin(view, NSApp.currentEvent, std::move(offers));
}

#ifdef ZP_VIEWER_BINARY
bool readable(Promise item) {
  // AppKit allows reading the advertised types here. Calling in the
  // promise itself requires a real drag destination callback.
  auto *board = [NSPasteboard pasteboardWithUniqueName];
  auto *provider = nativefile::providerFor(native(std::move(item)), [ZPFinderSource new]);
  bool valid = false;
  if (provider && [board writeObjects:@[provider]]) {
    auto *objects = [board readObjectsForClasses:@[NSFilePromiseReceiver.class] options:@{}];
    NSFilePromiseReceiver *receiver = objects.firstObject;
    valid = objects.count == 1 &&
            [receiver.fileTypes containsObject:provider.fileType];
  }
  [board releaseGlobally];
  return valid;
}

void fulfill(Promise item, QString target, std::function<void(bool)> done,
             bool cancelled) {
  if (!item.session || !item.request)
    return done(false);
  auto *source = [ZPFinderSource new];
  if (cancelled)
    *source->valid = false;
  auto *provider = nativefile::providerFor(native(std::move(item)), source);
  if (!provider)
    return done(false);
  auto *url = [NSURL fileURLWithPath:target.toNSString()];
  [provider.delegate filePromiseProvider:provider writePromiseToURL:url
                       completionHandler:^(NSError *error) {
    QMetaObject::invokeMethod(QCoreApplication::instance(),
                              [done, ok = (error == nil)] { done(ok); },
                              Qt::QueuedConnection);
  }];
}
#endif
} // namespace zeph::finder
