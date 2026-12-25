//! Pointer ownership and call serialization are part of native/transfer.h.
//! No C strings, buffers or callbacks are retained. C++ owns the two opaque
//! handles and releases each with its matching free function.
use super::*;
use std::ffi::{CStr, c_char, c_void};
use std::ptr;

pub(super) struct ZpFiles(Arc<Grant>);
type EntryFn = unsafe extern "C" fn(*mut c_void, *const c_char, bool, u64) -> bool;

fn status(result: Result<()>) -> i32 {
    result.map_or_else(|e| e as i32, |()| 0)
}

unsafe fn text<'a>(input: *const c_char) -> Result<&'a str> {
    if input.is_null() {
        return Err(Error::Invalid);
    }
    // SAFETY: caller supplies a NUL-terminated buffer live for this call.
    unsafe { CStr::from_ptr(input) }
        .to_str()
        .map_err(|_| Error::Invalid)
}

unsafe fn parse_hash(input: *const c_char) -> Result<Hash> {
    let value = unsafe { text(input)? };
    if value.len() != 64 || !value.as_bytes().iter().all(u8::is_ascii_hexdigit) {
        return Err(Error::Invalid);
    }
    let mut result = [0; 32];
    for (i, byte) in result.iter_mut().enumerate() {
        *byte = u8::from_str_radix(&value[2 * i..2 * i + 2], 16).map_err(|_| Error::Invalid)?;
    }
    Ok(result)
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_file_error(code: i32) -> *const c_char {
    match code {
        0 => c"ok",
        -1 => c"invalid argument",
        -2 => c"access denied or revoked",
        -3 => c"unsafe path, link or file type",
        -4 => c"file or directory missing",
        -5 => c"file in use or name unavailable",
        -6 => c"file I/O failed",
        -7 => c"checksum or checkpoint mismatch",
        -8 => c"unexpected offset or incomplete transfer",
        -9 => c"file or directory changed",
        -10 => c"invalid transfer state",
        -11 => c"transfer limit exceeded",
        -12 => c"listing interrupted",
        -13 => c"disk full or quota exceeded",
        _ => c"unknown file transfer status",
    }
    .as_ptr()
}

#[unsafe(no_mangle)]
pub(super) unsafe extern "C" fn zp_file_valid(path: *const c_char) -> bool {
    unsafe { text(path) }.and_then(validate).is_ok()
}

#[unsafe(no_mangle)]
pub(super) unsafe extern "C" fn zp_files_new(
    root: *const c_char,
    rights: u32,
) -> Option<Box<ZpFiles>> {
    let path = unsafe { text(root) }.ok()?;
    Grant::new(Path::new(path), rights)
        .ok()
        .map(|g| Box::new(ZpFiles(g)))
}

#[unsafe(no_mangle)]
pub(super) unsafe extern "C" fn zp_files_mount(
    files: Option<&mut ZpFiles>,
    id: *const c_char,
    root: *const c_char,
) -> bool {
    let Some(grant) = files.and_then(|f| Arc::get_mut(&mut f.0)) else {
        return false;
    };
    let (Ok(id), Ok(root)) = (unsafe { text(id) }, unsafe { text(root) }) else {
        return false;
    };
    grant.mount(id, Path::new(root)).is_ok()
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_files_revoke(files: Option<&ZpFiles>) {
    if let Some(f) = files {
        f.0.revoke();
    }
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_files_free(files: Option<Box<ZpFiles>>) {
    zp_files_revoke(files.as_deref());
}

#[unsafe(no_mangle)]
pub(super) unsafe extern "C" fn zp_files_list(
    files: Option<&ZpFiles>,
    path: *const c_char,
    recursive: bool,
    callback: Option<EntryFn>,
    ctx: *mut c_void,
) -> i32 {
    status((|| {
        let grant = &files.ok_or(Error::Invalid)?.0;
        let callback = callback.ok_or(Error::Invalid)?;
        grant.list(unsafe { text(path)? }, recursive, |relative, dir, size| {
            let name = CString::new(relative).unwrap();
            // SAFETY: borrowed path remains valid until the callback returns.
            unsafe { callback(ctx, name.as_ptr(), dir, size) }
        })
    })())
}

#[unsafe(no_mangle)]
pub(super) unsafe extern "C" fn zp_files_mkdir(
    files: Option<&ZpFiles>,
    path: *const c_char,
) -> i32 {
    status((|| {
        let grant = &files.ok_or(Error::Invalid)?.0;
        let relative = unsafe { text(path)? };
        validate(relative)?;
        grant.directory(relative, true)?;
        Ok(())
    })())
}

#[unsafe(no_mangle)]
pub(super) unsafe extern "C" fn zp_files_create_folder(
    files: Option<&ZpFiles>,
    path: *const c_char,
) -> i32 {
    status((|| {
        let grant = &files.ok_or(Error::Invalid)?.0;
        grant.create_folder(unsafe { text(path)? })
    })())
}

unsafe fn output(out: *mut *mut ZpTransfer, open: impl FnOnce() -> Result<ZpTransfer>) -> i32 {
    if out.is_null() {
        return Error::Invalid as i32;
    }
    // SAFETY: the out parameter is writable and points to no owned task.
    unsafe { out.write(ptr::null_mut()) };
    status(open().map(|transfer| unsafe { out.write(Box::into_raw(Box::new(transfer))) }))
}

#[unsafe(no_mangle)]
pub(super) unsafe extern "C" fn zp_file_send(
    files: Option<&ZpFiles>,
    path: *const c_char,
    out: *mut *mut ZpTransfer,
) -> i32 {
    unsafe {
        output(out, || {
            ZpTransfer::send(files.ok_or(Error::Invalid)?.0.clone(), text(path)?)
        })
    }
}

#[unsafe(no_mangle)]
pub(super) unsafe extern "C" fn zp_file_receive(
    files: Option<&ZpFiles>,
    path: *const c_char,
    size: u64,
    hash: *const c_char,
    base: *const c_char,
    out: *mut *mut ZpTransfer,
) -> i32 {
    unsafe {
        output(out, || {
            let original = if base.is_null() {
                None
            } else {
                Some(parse_hash(base)?)
            };
            ZpTransfer::receive(
                files.ok_or(Error::Invalid)?.0.clone(),
                text(path)?,
                size,
                parse_hash(hash)?,
                original,
            )
        })
    }
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_file_size(task: Option<&ZpTransfer>) -> u64 {
    task.map_or(0, |t| t.size)
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_file_offset(task: Option<&ZpTransfer>) -> u64 {
    task.map_or(0, |t| t.offset)
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_file_sha256(task: Option<&ZpTransfer>) -> *const c_char {
    task.map_or(ptr::null(), |t| t.hex.as_ptr())
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_file_path(task: Option<&ZpTransfer>) -> *const c_char {
    task.map_or(ptr::null(), |t| t.path.as_ptr())
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_file_backup(task: Option<&ZpTransfer>) -> *const c_char {
    task.map_or(ptr::null(), |t| t.backup.as_ptr())
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_file_conflict(task: Option<&ZpTransfer>) -> bool {
    task.is_some_and(|t| t.conflict)
}

#[unsafe(no_mangle)]
pub(super) unsafe extern "C" fn zp_file_read(
    task: Option<&mut ZpTransfer>,
    offset: u64,
    data: *mut u8,
    cap: usize,
    hash: *mut c_char,
) -> i32 {
    let Some(task) = task else {
        return Error::Invalid as i32;
    };
    if data.is_null() || hash.is_null() || cap == 0 || cap > CHUNK {
        return Error::Invalid as i32;
    }
    // Never expose stale or unauthorized bytes on a failed read.
    let mut buffer = vec![0; cap];
    match task.read(offset, &mut buffer) {
        Ok((n, digest)) => {
            let encoded = hex(&digest);
            let _guard = match task.grant.enter() {
                Ok(guard) => guard,
                Err(e) => return e as i32,
            };
            // SAFETY: caller supplied capacity bytes and a 65-byte hash buffer.
            unsafe {
                ptr::copy_nonoverlapping(buffer.as_ptr(), data, n);
                ptr::copy_nonoverlapping(encoded.as_ptr().cast(), hash, 64);
                hash.add(64).write(0);
            }
            n as i32
        }
        Err(e) => e as i32,
    }
}

#[unsafe(no_mangle)]
pub(super) unsafe extern "C" fn zp_file_write(
    task: Option<&mut ZpTransfer>,
    offset: u64,
    data: *const u8,
    n: usize,
    hash: *const c_char,
) -> i32 {
    if data.is_null() || n == 0 || n > CHUNK {
        return Error::Invalid as i32;
    }
    status((|| {
        let task = task.ok_or(Error::Invalid)?;
        // SAFETY: caller supplied n readable bytes for this call.
        task.write(
            offset,
            unsafe { std::slice::from_raw_parts(data, n) },
            unsafe { parse_hash(hash)? },
        )
    })())
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_file_finish(task: Option<&mut ZpTransfer>) -> i32 {
    status(task.ok_or(Error::Invalid).and_then(ZpTransfer::finish))
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_file_cancel(task: Option<&mut ZpTransfer>) -> i32 {
    status(task.ok_or(Error::Invalid).and_then(ZpTransfer::cancel))
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_file_free(_: Option<Box<ZpTransfer>>) {}

#[unsafe(no_mangle)]
pub(super) unsafe extern "C" fn zp_recycle_prepare(
    files: Option<&ZpFiles>,
    path: *const c_char,
    out: *mut *mut recycle::Receipt,
) -> i32 {
    if out.is_null() {
        return Error::Invalid as i32;
    }
    // SAFETY: output is one writable, previously unowned handle slot.
    unsafe { out.write(ptr::null_mut()) };
    status((|| {
        let grant = &files.ok_or(Error::Invalid)?.0;
        let receipt = recycle::Receipt::prepare(grant.clone(), unsafe { text(path)? })?;
        unsafe { out.write(Box::into_raw(Box::new(receipt))) };
        Ok(())
    })())
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_recycle_key(receipt: Option<&recycle::Receipt>) -> *const c_char {
    receipt.map_or(ptr::null(), |r| r.key.as_ptr())
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_recycle_sha256(receipt: Option<&recycle::Receipt>) -> *const c_char {
    receipt.map_or(ptr::null(), |r| r.sha.as_ptr())
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_recycle_size(receipt: Option<&recycle::Receipt>) -> u64 {
    receipt.map_or(0, |r| r.size)
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_recycle_apply(
    receipt: Option<&mut recycle::Receipt>,
    undo: bool,
) -> i32 {
    status(receipt.ok_or(Error::Invalid).and_then(|r| r.apply(undo)))
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_recycle_copy(receipt: Option<&mut recycle::Receipt>) -> i32 {
    status(receipt.ok_or(Error::Invalid).and_then(|r| r.recover_copy()))
}

#[unsafe(no_mangle)]
pub(super) extern "C" fn zp_recycle_actual(receipt: Option<&recycle::Receipt>) -> *const c_char {
    receipt
        .and_then(|r| r.restored_copy.as_ref())
        .map_or(ptr::null(), |path| path.as_ptr())
}

#[unsafe(no_mangle)]
pub(super) unsafe extern "C" fn zp_recycle_free(receipt: *mut recycle::Receipt) {
    if !receipt.is_null() {
        // SAFETY: exactly one owned pointer from zp_recycle_prepare.
        drop(unsafe { Box::from_raw(receipt) });
    }
}
