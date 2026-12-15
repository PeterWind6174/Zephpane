#include "FinderDrag.h"
#include <QCoreApplication>
#include <QDir>
#include <QWindow>
#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <cerrno>
#include <cstdio>
#include <utility>

namespace {
using namespace zeph::finder;
NSError *denied() {
  return [NSError errorWithDomain:NSCocoaErrorDomain code:NSUserCancelledError
                         userInfo:nil];
}
NSError *posixError(int value) {
  return [NSError errorWithDomain:NSPOSIXErrorDomain code:value userInfo:nil];
}

// The receiving application supplies the destination. Do not let it name
// a different file type, replace existing data or expose a partial download.
bool acceptable(NSURL *to, NSString *name) {
  if (!to.isFileURL || !to.path.isAbsolutePath || to.query || to.fragment ||
      (to.host.length && ![to.host isEqualToString:@"localhost"]))
    return false;
  NSString *leaf = to.lastPathComponent.precomposedStringWithCanonicalMapping;
  name = name.precomposedStringWithCanonicalMapping;
  if (!name.length || [leaf hasPrefix:@"."] || [leaf containsString:@"/"])
    return false;
  if ([leaf isEqualToString:name])
    return true;
  // Finder may disambiguate the promised name before calling the source.
  NSString *prefix = [name.stringByDeletingPathExtension stringByAppendingString:@" "];
  if (![leaf.pathExtension isEqualToString:name.pathExtension] ||
      ![leaf.stringByDeletingPathExtension hasPrefix:prefix])
    return false;
  NSString *number = [leaf.stringByDeletingPathExtension substringFromIndex:prefix.length];
  return number.length && number.length <= 8 &&
         [number rangeOfCharacterFromSet:NSCharacterSet.decimalDigitCharacterSet.invertedSet]
                 .location == NSNotFound;
}

NSError *deliver(const Staging &root, const Session &session, const Session &drag,
                 NSString *name, NSURL *destination) {
  if (!root || !*session || !*drag || !acceptable(destination, name))
    return denied();
  auto path = QDir(root->path()).canonicalPath();
  if (path.isEmpty())
    return denied();
  NSURL *source = [[NSURL fileURLWithPath:path.toNSString() isDirectory:YES]
      URLByAppendingPathComponent:name];
  // NSFilePromiseReceiver already coordinates this request. A second
  // coordination for the same URL can wait on the receiver itself.
  const auto from = source.fileSystemRepresentation;
  const auto to = destination.fileSystemRepresentation;
  if (!from || !to || !*session || !*drag)
    return denied();
  if (!renamex_np(from, to, RENAME_EXCL))
    return nil;
  const int problem = errno;
  if (problem != EXDEV)
    return posixError(problem);
  // Different volume. Copy out of sight first, then publish the complete
  // item on that volume with the same no-replace guarantee.
  NSFileManager *fm = NSFileManager.defaultManager;
  NSError *error = nil;
  NSURL *work = [fm URLForDirectory:NSItemReplacementDirectory inDomain:NSUserDomainMask
                   appropriateForURL:destination.URLByDeletingLastPathComponent
                              create:YES error:&error];
  if (!work)
    return error ?: denied();
  NSURL *copy = [work URLByAppendingPathComponent:name];
  if ([fm copyItemAtURL:source toURL:copy error:&error]) {
    if (!*session || !*drag || !copy.fileSystemRepresentation)
      error = denied();
    else if (renamex_np(copy.fileSystemRepresentation, to, RENAME_EXCL))
      error = posixError(errno);
  }
  [fm removeItemAtURL:work error:nil];
  return error;
}
} // namespace

@interface ZPFinderSource : NSObject <NSDraggingSource> {
@public
  zeph::finder::Session valid;
}
@end
@implementation ZPFinderSource
- (instancetype)init {
  self = [super init];
  if (self)
    valid = std::make_shared<std::atomic_bool>(true);
  return self;
}
- (NSDragOperation)draggingSession:(NSDraggingSession *)session
       sourceOperationMaskForDraggingContext:(NSDraggingContext)context {
  return context == NSDraggingContextOutsideApplication ? NSDragOperationCopy
                                                        : NSDragOperationNone;
}
- (void)draggingSession:(NSDraggingSession *)session endedAtPoint:(NSPoint)point
              operation:(NSDragOperation)operation {
  if (!(operation & NSDragOperationCopy))
    *valid = false;
}
@end

@interface ZPFileOffer : NSObject <NSFilePromiseProviderDelegate> {
@public
  zeph::finder::Promise item;
  ZPFinderSource *source;
}
@end

@implementation ZPFileOffer
- (NSString *)filePromiseProvider:(NSFilePromiseProvider *)provider
                fileNameForType:(NSString *)fileType {
  return item.name.toNSString();
}
- (NSOperationQueue *)operationQueueForFilePromiseProvider:(NSFilePromiseProvider *)provider {
  // This callback just enqueues work. Network I/O and publication
  // both run off the UI thread.
  return NSOperationQueue.mainQueue;
}
- (void)filePromiseProvider:(NSFilePromiseProvider *)provider
         writePromiseToURL:(NSURL *)url
         completionHandler:(void (^)(NSError *))complete {
  NSString *name = item.name.toNSString();
  if (!acceptable(url, name) || !*item.session || !*source->valid) {
    complete(denied());
    return;
  }
  auto session = item.session;
  auto drag = source->valid;
  item.request([session, drag, name, url, complete](Staging dir) {
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      @autoreleasepool {
        complete(deliver(dir, session, drag, name, url));
      }
    });
  });
}
@end

namespace zeph::finder {
namespace {
NSFilePromiseProvider *providerFor(Promise item, ZPFinderSource *source) {
  auto *owner = [ZPFileOffer new];
  owner->item = std::move(item);
  owner->source = source;
  auto ext = owner->item.name.toNSString().pathExtension;
  UTType *kind = owner->item.folder ? UTTypeDirectory
      : (ext.length ? [UTType typeWithFilenameExtension:ext] : nil);
  if (!owner->item.folder && (!kind || ![kind conformsToType:UTTypeData]))
    kind = UTTypeData;
  // AppKit can reject a UTType (including public.folder on some builds)
  // with NSInvalidArgumentException. Never unwind through a Qt event.
  @try {
    auto *provider = [[NSFilePromiseProvider alloc] initWithFileType:kind.identifier
                                                           delegate:owner];
    provider.userInfo = owner; // AppKit's delegate reference is weak.
    return provider;
  } @catch (NSException *exception) {
    return nil;
  }
}
} // namespace

bool begin(QWindow *window, QList<Promise> items) {
  if (!window || items.isEmpty() || !window->isVisible() || !NSThread.isMainThread)
    return false;
  NSView *view = (__bridge NSView *)(reinterpret_cast<void *>(window->winId()));
  NSEvent *event = NSApp.currentEvent;
  if (!event || (event.type != NSEventTypeLeftMouseDragged &&
                 event.type != NSEventTypeLeftMouseDown) ||
      !view.window || event.window != view.window)
    return false;
  const auto point = [view convertPoint:event.locationInWindow fromView:nil];
  NSMutableArray<NSDraggingItem *> *drag = [NSMutableArray array];
  auto *source = [ZPFinderSource new];
  for (auto &item : items) {
    NSImage *image = [NSWorkspace.sharedWorkspace
        iconForContentType:item.folder ? UTTypeFolder : UTTypeData];
    auto *writer = providerFor(std::move(item), source);
    if (!writer)
      return false;
    auto *entry = [[NSDraggingItem alloc] initWithPasteboardWriter:writer];
    const CGFloat offset = 3.0 * MIN(drag.count, 4);
    [entry setDraggingFrame:NSMakeRect(point.x - 17 + offset, point.y - 17 + offset,
                                       34, 34) contents:image];
    [drag addObject:entry];
  }
  auto *session = [view beginDraggingSessionWithItems:drag event:event source:source];
  session.draggingFormation = NSDraggingFormationStack;
  return session != nil;
}

#ifdef ZP_VIEWER_BINARY
bool readable(Promise item) {
  // AppKit allows reading the advertised types here. Calling in the
  // promise itself requires a real drag destination callback.
  auto *board = [NSPasteboard pasteboardWithUniqueName];
  auto *provider = providerFor(std::move(item), [ZPFinderSource new]);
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
  auto *provider = providerFor(std::move(item), source);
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
