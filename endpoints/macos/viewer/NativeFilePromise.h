#pragma once
// Shared by the AppKit surface process and the Qt file browser.
#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace zeph::nativefile {
using Session = std::shared_ptr<std::atomic_bool>;
struct Staging {
  NSString *directory{};
  std::shared_ptr<void> lifetime;
  // Report the outcome without exposing the receiver's chosen path or name.
  std::function<void(bool saved, bool copy)> finished{};
  NSError *complete(NSError *error, bool copy = false) const {
    if (finished)
      finished(!error, !error && copy);
    return error;
  }
};
using Ready = std::function<void(Staging)>;
struct Promise {
  NSString *name{};
  bool folder{};
  Session session;
  std::function<void(Ready)> request;
};
namespace {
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
  if (!root.directory.length || !*session || !*drag || !acceptable(destination, name))
    return denied();
  NSURL *source = [[NSURL fileURLWithPath:root.directory isDirectory:YES]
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
NSError *publish(const Staging &root, const Session &grant, const Session &drag,
                 NSString *name, NSURL *target) {
  auto error = deliver(root, grant, drag, name, target);
  // The receiving volume can change Unicode normalization on an ordinary
  // save. Only an accepted alternative name counts as a second copy.
  return root.complete(error, ![target.lastPathComponent.precomposedStringWithCanonicalMapping
      isEqualToString:name.precomposedStringWithCanonicalMapping]);
}
// A user who released too early can explicitly choose a folder instead.
// Reserve no files up front. The final rename is still exclusive, including
// on a second volume and when a concurrent copy wins the same name.
NSError *publishToFolder(const Staging &root, const Session &grant, NSString *name, NSURL *folder) {
  if (!folder.isFileURL || !name.length || [name containsString:@"/"] || !grant || !*grant)
    return root.complete(denied());
  auto *fm = NSFileManager.defaultManager;
  NSURL *target = [folder URLByAppendingPathComponent:name];
  if (!acceptable(target, name))
    return root.complete(denied());
  for (unsigned n = 2; n <= 1000 && *grant && [fm fileExistsAtPath:target.path]; ++n) {
    NSString *leaf = [name.stringByDeletingPathExtension stringByAppendingFormat:@" %u", n];
    if (name.pathExtension.length)
      leaf = [leaf stringByAppendingPathExtension:name.pathExtension];
    if (!leaf)
      return root.complete(denied());
    target = [folder URLByAppendingPathComponent:leaf];
  }
  return publish(root, grant, grant, name, target);
}
} // namespace
} // namespace zeph::nativefile

@interface ZPFinderSource : NSObject <NSDraggingSource> {
@public
  zeph::nativefile::Session valid;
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
  zeph::nativefile::Promise item;
  ZPFinderSource *source;
}
@end

@implementation ZPFileOffer
- (NSString *)filePromiseProvider:(NSFilePromiseProvider *)provider
                fileNameForType:(NSString *)fileType {
  return item.name;
}
- (NSOperationQueue *)operationQueueForFilePromiseProvider:(NSFilePromiseProvider *)provider {
  // This callback just enqueues work. Network I/O and publication
  // both run off the UI thread.
  return NSOperationQueue.mainQueue;
}
- (void)filePromiseProvider:(NSFilePromiseProvider *)provider
         writePromiseToURL:(NSURL *)url
         completionHandler:(void (^)(NSError *))complete {
  using namespace zeph::nativefile;
  NSString *name = item.name;
  if (!acceptable(url, name) || !*item.session || !*source->valid) {
    complete(denied());
    return;
  }
  auto session = item.session;
  auto drag = source->valid;
  item.request([session, drag, name, url, complete](Staging dir) {
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      @autoreleasepool {
        complete(publish(dir, session, drag, name, url));
      }
    });
  });
}
@end

namespace zeph::nativefile {
namespace {
NSFilePromiseProvider *providerFor(Promise item, ZPFinderSource *source) {
  auto *owner = [ZPFileOffer new];
  owner->item = std::move(item);
  owner->source = source;
  auto ext = owner->item.name.pathExtension;
  UTType *kind = owner->item.folder ? UTTypeDirectory
      : (ext.length ? [UTType typeWithFilenameExtension:ext] : nil);
  if (!owner->item.folder && (!kind || ![kind conformsToType:UTTypeData]))
    kind = UTTypeData;
  // AppKit can reject a UTType (including public.folder on some builds)
  // with NSInvalidArgumentException. Keep failures inside the drag handler.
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

inline bool begin(NSView *view, NSEvent *event, std::vector<Promise> items) {
  if (!view || items.empty() || !NSThread.isMainThread)
    return false;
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
  @try {
    auto *session = [view beginDraggingSessionWithItems:drag event:event source:source];
    session.draggingFormation = NSDraggingFormationStack;
    return session != nil;
  } @catch (NSException *exception) {
    *source->valid = false;
    return false;
  }
}

} // namespace zeph::nativefile
