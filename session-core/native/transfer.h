#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ZpFiles ZpFiles;
typedef struct ZpTransfer ZpTransfer;
typedef struct ZpRecycle ZpRecycle;

enum ZpFileRight {
  ZP_FILE_READ = 1,
  ZP_FILE_CREATE = 2,
  ZP_FILE_WRITEBACK = 4,
  ZP_FILE_RECYCLE = 8
};
enum ZpFileStatus {
  ZP_FILE_OK = 0,
  ZP_FILE_INVALID = -1,
  ZP_FILE_DENIED = -2,
  ZP_FILE_UNSAFE = -3,
  ZP_FILE_MISSING = -4,
  ZP_FILE_BUSY = -5,
  ZP_FILE_IO = -6,
  ZP_FILE_INTEGRITY = -7,
  ZP_FILE_OFFSET = -8,
  ZP_FILE_CHANGED = -9,
  ZP_FILE_STATE = -10,
  ZP_FILE_LIMIT = -11,
  ZP_FILE_STOPPED = -12,
  ZP_FILE_FULL = -13
};
enum { ZP_FILE_CHUNK = 65536, ZP_FILE_DIGEST = 65 };

// Local grant for one authenticated peer and direction. Use a canonical,
// existing absolute directory. Never accept a root or rights from the wire.
// All other paths are root-relative UTF-8 with '/' separators. Reject embedded
// NULs before converting wire strings to C strings. Errors are negative.
bool zp_file_valid(const char *relative);
ZpFiles *zp_files_new(const char *absoluteRoot, uint32_t rights);
// Local setup only. Exclusive access before starting the worker or issuing
// any task. No wire-supplied absolute paths or additional rights.
bool zp_files_mount(ZpFiles *, const char *id, const char *absoluteRoot);
// May run concurrently with transfers. Revocation is permanent. Free also
// revokes. Never free an object while another call is using that object.
void zp_files_revoke(const ZpFiles *);
void zp_files_free(ZpFiles *);
const char *zp_file_error(int status);

// The empty directory name denotes the grant root. Directory entries precede
// their children. The path is borrowed for one call. Return false to stop.
// Link, special-file and private staging entries are excluded.
typedef bool (*ZpFileEntry)(void *context, const char *relative, bool directory,
                            uint64_t size);
int zp_files_list(const ZpFiles *, const char *directory, bool recursive,
                  ZpFileEntry, void *context);
int zp_files_mkdir(const ZpFiles *, const char *relative);
// Explicit user action. Fail on a missing parent or occupied name.
int zp_files_create_folder(const ZpFiles *, const char *relative);

// Host-only, session-scoped receipt. Requires READ, CREATE and RECYCLE.
// Preview never moves anything. Apply revalidates identity and SHA-256.
// Storage and undo are no-replace renames in the same directory. Free
// drops the receipt only. It never deletes the local recovery file.
int zp_recycle_prepare(const ZpFiles *, const char *relative, ZpRecycle **out);
const char *zp_recycle_key(const ZpRecycle *);
const char *zp_recycle_sha256(const ZpRecycle *);
uint64_t zp_recycle_size(const ZpRecycle *);
int zp_recycle_apply(ZpRecycle *, bool undo);
// A copy name is generated in the original folder. Owned by the receipt.
int zp_recycle_copy(ZpRecycle *);
const char *zp_recycle_actual(const ZpRecycle *);
void zp_recycle_free(ZpRecycle *);

// Run on file workers. Serialize calls per task. One task is one file.
// Hashes are 64 SHA-256 hex digits followed by NUL. A null base requests a
// separate copy. A non-null base is the original content hash captured before
// editing and requires explicit local writeback approval plus CREATE
// permission. Missing or changed originals keep both versions and set conflict.
int zp_file_send(const ZpFiles *, const char *relative, ZpTransfer **out);
int zp_file_receive(const ZpFiles *, const char *relative, uint64_t size,
                    const char *sha256, const char *baseSha256,
                    ZpTransfer **out);
uint64_t zp_file_size(const ZpTransfer *);
uint64_t zp_file_offset(const ZpTransfer *);
// Borrowed until the next mutating call or free. After receiver finish, path
// names the actual result and backup names the previous file (empty if none).
const char *zp_file_sha256(const ZpTransfer *);
const char *zp_file_path(const ZpTransfer *);
const char *zp_file_backup(const ZpTransfer *);
bool zp_file_conflict(const ZpTransfer *);

// Start at the receiver's verified offset, then advance sequentially. Read
// returns the byte count or 0 at EOF. Write returns 0. Chunks are 1..65536
// bytes. If resuming a fully staged nonempty file, read once at size for EOF.
// Only request receiver finish after sender finish succeeded.
int zp_file_read(ZpTransfer *, uint64_t offset, uint8_t *data, size_t capacity,
                 char hash[ZP_FILE_DIGEST]);
int zp_file_write(ZpTransfer *, uint64_t offset, const uint8_t *data,
                  size_t length, const char *hash);
int zp_file_finish(ZpTransfer *);
// Cancel deletes verified staging data while authorized. Free without cancel
// preserves the checkpoint. Resume by opening a new task after reauthorization.
int zp_file_cancel(ZpTransfer *);
void zp_file_free(ZpTransfer *);

#ifdef __cplusplus
}
#endif
