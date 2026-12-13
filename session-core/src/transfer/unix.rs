//! Descend with directory descriptors, never following a path component.
//! Keep the descriptors for subsequent mutations. Reopen and compare the
//! authorized absolute location as well, so a moved directory stops a task.
use super::*;
use std::ffi::CStr;
use std::mem::MaybeUninit;
use std::os::fd::{AsRawFd, FromRawFd, IntoRawFd};
use std::os::unix::fs::MetadataExt;
use std::path::PathBuf;

pub(super) struct Directory {
    path: PathBuf,
    fd: File,
}

#[derive(Clone, Copy, PartialEq)]
pub(super) enum Open {
    Read,
    Existing,
    New,
}

fn c_name(name: &str) -> CString {
    // Names passed here are single components checked by the transfer layer.
    CString::new(name).unwrap()
}

fn checked(code: i32) -> Result<()> {
    if code < 0 {
        Err(io::Error::last_os_error().into())
    } else {
        Ok(())
    }
}

fn open_at(parent: &File, name: &CStr, flags: i32) -> Result<File> {
    // SAFETY: valid descriptor and C string, mode supplied for O_CREAT.
    let fd = unsafe {
        libc::openat(
            parent.as_raw_fd(),
            name.as_ptr(),
            flags | libc::O_CLOEXEC | libc::O_NOFOLLOW | libc::O_NONBLOCK,
            0o600_u32,
        )
    };
    checked(fd)?;
    // SAFETY: newly opened descriptor, now uniquely owned by File.
    Ok(unsafe { File::from_raw_fd(fd) })
}

#[cfg(target_os = "macos")]
fn open_absolute(path: &Path) -> Result<File> {
    use std::os::unix::fs::OpenOptionsExt;
    Ok(File::options()
        .read(true)
        .custom_flags(libc::O_DIRECTORY | libc::O_NOFOLLOW_ANY)
        .open(path)?)
}

#[cfg(not(target_os = "macos"))]
fn open_absolute(path: &Path) -> Result<File> {
    use std::os::unix::ffi::OsStrExt;
    let mut fd = File::open("/")?;
    for part in path.components() {
        if let std::path::Component::Normal(name) = part {
            let name = CString::new(name.as_bytes()).map_err(|_| Error::Invalid)?;
            fd = open_at(&fd, &name, libc::O_RDONLY | libc::O_DIRECTORY)?;
        }
    }
    Ok(fd)
}

pub(super) fn identity(file: &File) -> Result<Identity> {
    let m = file.metadata()?;
    if !m.is_file() || m.nlink() != 1 {
        return Err(Error::Unsafe);
    }
    Ok((m.dev(), m.ino()))
}

impl Directory {
    pub(super) fn root(path: &Path) -> Result<Arc<Self>> {
        let fd = open_absolute(path)?;
        Ok(Arc::new(Self {
            path: path.to_owned(),
            fd,
        }))
    }

    pub(super) fn ensure(&self) -> Result<()> {
        let live = open_absolute(&self.path)?.metadata()?;
        let pinned = self.fd.metadata()?;
        if (pinned.dev(), pinned.ino()) != (live.dev(), live.ino()) {
            return Err(Error::Changed);
        }
        Ok(())
    }

    pub(super) fn child(&self, name: &str) -> Result<Arc<Self>> {
        let fd = open_at(&self.fd, &c_name(name), libc::O_DIRECTORY | libc::O_RDONLY)?;
        if fd.metadata()?.dev() != self.fd.metadata()?.dev() {
            return Err(Error::Unsafe);
        }
        Ok(Arc::new(Self {
            path: self.path.join(name),
            fd,
        }))
    }

    pub(super) fn mkdir(&self, name: &str) -> Result<()> {
        // SAFETY: a single validated name and an open directory.
        checked(unsafe { libc::mkdirat(self.fd.as_raw_fd(), c_name(name).as_ptr(), 0o700) })
    }

    fn stat(&self, name: &str) -> Result<libc::stat> {
        let mut stat = MaybeUninit::<libc::stat>::uninit();
        // SAFETY: fstatat initializes stat on success and does not follow links.
        checked(unsafe {
            libc::fstatat(
                self.fd.as_raw_fd(),
                c_name(name).as_ptr(),
                stat.as_mut_ptr(),
                libc::AT_SYMLINK_NOFOLLOW,
            )
        })?;
        let stat = unsafe { stat.assume_init() };
        match stat.st_mode & libc::S_IFMT {
            libc::S_IFREG if stat.st_nlink == 1 => (),
            libc::S_IFDIR => (),
            _ => return Err(Error::Unsafe),
        }
        if stat.st_dev as u64 != self.fd.metadata()?.dev() {
            return Err(Error::Unsafe);
        }
        Ok(stat)
    }

    pub(super) fn info(&self, name: &str) -> Result<(bool, u64)> {
        let stat = self.stat(name)?;
        let dir = stat.st_mode & libc::S_IFMT == libc::S_IFDIR;
        Ok((dir, if dir { 0 } else { stat.st_size as u64 }))
    }

    pub(super) fn verify(&self, name: &str, file: &File) -> Result<()> {
        self.ensure()?;
        let stat = self.stat(name)?;
        if identity(file)? != (stat.st_dev as u64, stat.st_ino) {
            return Err(Error::Changed);
        }
        Ok(())
    }

    pub(super) fn open(&self, name: &str, mode: Open) -> Result<File> {
        if mode != Open::New && self.info(name)?.0 {
            return Err(Error::Unsafe);
        }
        let flags = match mode {
            Open::Read => libc::O_RDONLY,
            Open::Existing => libc::O_RDWR,
            Open::New => libc::O_RDWR | libc::O_CREAT | libc::O_EXCL,
        };
        let file = open_at(&self.fd, &c_name(name), flags)?;
        self.verify(name, &file)?;
        if mode != Open::Read {
            let m = file.metadata()?;
            if m.uid() != unsafe { libc::geteuid() } || m.mode() & 0o077 != 0 {
                return Err(Error::Unsafe);
            }
        }
        Ok(file)
    }

    pub(super) fn names(&self, budget: &mut usize, grant: &Grant) -> Result<Vec<String>> {
        struct Stream(*mut libc::DIR);
        impl Drop for Stream {
            fn drop(&mut self) {
                // SAFETY: fdopendir transferred one descriptor to this stream.
                unsafe { libc::closedir(self.0) };
            }
        }
        // A dup would share the grant's directory cursor across concurrent lists.
        let fd = open_at(&self.fd, c".", libc::O_RDONLY | libc::O_DIRECTORY)?;
        let raw = unsafe { libc::fdopendir(fd.as_raw_fd()) };
        if raw.is_null() {
            return Err(io::Error::last_os_error().into());
        }
        let _ = fd.into_raw_fd();
        let dir = Stream(raw);
        let mut names = Vec::new();
        loop {
            grant.check(0)?;
            // SAFETY: this thread owns the stream. Copy each name before the
            // next call. POSIX distinguishes end-of-stream from error via errno.
            #[cfg(target_os = "macos")]
            let errno = unsafe { libc::__error() };
            #[cfg(not(target_os = "macos"))]
            let errno = unsafe { libc::__errno_location() };
            unsafe { *errno = 0 };
            let entry = unsafe { libc::readdir(dir.0) };
            if entry.is_null() {
                if unsafe { *errno } != 0 {
                    return Err(io::Error::last_os_error().into());
                }
                break;
            }
            let bytes = unsafe { CStr::from_ptr((*entry).d_name.as_ptr()) };
            if bytes == c"." || bytes == c".." {
                continue;
            }
            *budget = budget.checked_sub(1).ok_or(Error::Limit)?;
            if let Ok(name) = bytes.to_str() {
                names.push(name.to_owned());
            }
        }
        names.sort_unstable();
        Ok(names)
    }

    pub(super) fn remove(&self, name: &str, file: &File) -> Result<()> {
        self.verify(name, file)?;
        // SAFETY: only the verified staging entry in this directory.
        checked(unsafe { libc::unlinkat(self.fd.as_raw_fd(), c_name(name).as_ptr(), 0) })
    }

    fn rename(&self, from: &str, to: &str, swap: bool) -> Result<()> {
        let (from, to) = (c_name(from), c_name(to));
        let fd = self.fd.as_raw_fd();
        // Never fall back to a check followed by an overwriting rename.
        #[cfg(target_os = "macos")]
        let status = unsafe {
            libc::renameatx_np(
                fd,
                from.as_ptr(),
                fd,
                to.as_ptr(),
                if swap {
                    libc::RENAME_SWAP
                } else {
                    libc::RENAME_EXCL
                },
            )
        };
        #[cfg(not(target_os = "macos"))]
        let status = unsafe {
            libc::renameat2(
                fd,
                from.as_ptr(),
                fd,
                to.as_ptr(),
                if swap {
                    libc::RENAME_EXCHANGE
                } else {
                    libc::RENAME_NOREPLACE
                },
            )
        };
        checked(status)
    }

    pub(super) fn open_recyclable(&self, name: &str) -> Result<File> {
        self.open(name, Open::Read)
    }

    pub(super) fn move_exclusive(&self, from: &str, to: &str, file: &File) -> Result<()> {
        self.publish(from, to, file)
    }

    pub(super) fn publish(&self, from: &str, to: &str, body: &File) -> Result<()> {
        self.verify(from, body)?;
        self.rename(from, to, false)?;
        self.verify(to, body).map_err(|_| Error::Changed)
    }

    // First move the complete incoming copy to an unused visible name. The
    // atomic exchange leaves the outgoing original at that name. Even if a
    // competing local editor wins a race, neither version is unlinked.
    pub(super) fn replace(
        &self,
        from: &str,
        to: &str,
        backup: &str,
        body: &mut File,
        (old, expected): (&File, Stamp),
    ) -> Result<bool> {
        self.publish(from, backup, body)?;
        if self.verify(to, old).is_err() || Stamp::read(old) != Ok(expected) {
            return Ok(false);
        }
        self.verify(backup, body)?;
        if self.rename(backup, to, true).is_ok() {
            Ok(true)
        } else {
            self.verify(backup, body)?;
            Ok(false)
        }
    }
}
