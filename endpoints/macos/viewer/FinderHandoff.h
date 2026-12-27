#pragma once
#import <Foundation/Foundation.h>
#import <CommonCrypto/CommonDigest.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

// A marker URL can also be delivered to the viewer by another app. Only
// accept the single file the running shortcut actually handed to AppKit.
// The short-lived receipt contains no document contents or readable paths.
static NSString *handoffPath(pid_t pid) {
  return [NSTemporaryDirectory() stringByAppendingPathComponent:
      [NSString stringWithFormat:@"org.zephpane.open-%d", pid]];
}
static NSData *handoffDigest(NSString *path) {
  NSData *data = [path.precomposedStringWithCanonicalMapping dataUsingEncoding:NSUTF8StringEncoding];
  unsigned char digest[CC_SHA256_DIGEST_LENGTH];
  CC_SHA256(data.bytes, (CC_LONG)data.length, digest);
  return [NSData dataWithBytes:digest length:sizeof digest];
}
static bool writeHandoff(NSString *path) {
  const char *name = handoffPath(getpid()).fileSystemRepresentation;
  int fd = open(name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0) return false;
  auto digest = handoffDigest(path);
  const bool written = write(fd, digest.bytes, digest.length) == (ssize_t)digest.length;
  close(fd);
  if (!written) unlink(name);
  return written;
}
static bool takeHandoff(pid_t pid, NSString *file) {
  const char *name = handoffPath(pid).fileSystemRepresentation;
  int fd = open(name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0) return false;
  struct stat info{};
  unsigned char bytes[CC_SHA256_DIGEST_LENGTH];
  const bool matches = !fstat(fd, &info) && S_ISREG(info.st_mode) &&
      info.st_uid == getuid() && info.st_nlink == 1 && info.st_size == sizeof bytes &&
      read(fd, bytes, sizeof bytes) == sizeof bytes &&
      !memcmp(bytes, handoffDigest(file).bytes, sizeof bytes) && !unlink(name);
  close(fd);
  return matches;
}
