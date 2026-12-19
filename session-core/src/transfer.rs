//! Session-scoped directory grants per peer and direction. The transport owns the
//! authenticated session, operation IDs, flow control and the user's decisions.
//! A task borrows no C++ storage and may outlive the view that started it.
mod ffi;
#[cfg(unix)]
#[path = "transfer/unix.rs"]
mod platform;
#[cfg(windows)]
#[path = "transfer/windows.rs"]
mod platform;
mod receive;
mod recycle;
#[cfg(test)]
mod tests;

use platform::{Directory, Open, identity};
use receive::Receiver;
use sha2::{Digest, Sha256};
use std::ffi::CString;
use std::fs::File;
use std::io::{self, Read, Seek, SeekFrom};
use std::path::Path;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};
use std::time::SystemTime;

const READ: u32 = 1;
const CREATE: u32 = 2;
const WRITEBACK: u32 = 4;
const RECYCLE: u32 = 8;
const CHUNK: usize = 65536;
const MAX_PATH: usize = 4096;
const MAX_DEPTH: usize = 64;
const MAX_ENTRIES: usize = 100_000;
const PRIVATE: &str = ".zephpane-";
type Hash = [u8; 32];
type Identity = (u64, u64);
type Result<T> = std::result::Result<T, Error>;

#[derive(Debug, Eq, PartialEq, Clone, Copy)]
#[repr(i32)]
enum Error {
    Invalid = -1,
    Denied = -2,
    Unsafe = -3,
    Missing = -4,
    Busy = -5,
    Io = -6,
    Integrity = -7,
    Offset = -8,
    Changed = -9,
    State = -10,
    Limit = -11,
    Stopped = -12,
    Full = -13,
}

impl From<io::Error> for Error {
    fn from(err: io::Error) -> Self {
        #[cfg(unix)]
        if err.raw_os_error() == Some(libc::ELOOP) {
            return Self::Unsafe;
        }
        #[cfg(windows)]
        if matches!(err.raw_os_error(), Some(32 | 33)) {
            return Self::Busy;
        }
        match err.kind() {
            io::ErrorKind::AlreadyExists | io::ErrorKind::WouldBlock => Self::Busy,
            io::ErrorKind::PermissionDenied => Self::Denied,
            io::ErrorKind::NotFound => Self::Missing,
            io::ErrorKind::IsADirectory | io::ErrorKind::NotADirectory => Self::Unsafe,
            io::ErrorKind::StorageFull | io::ErrorKind::QuotaExceeded => Self::Full,
            io::ErrorKind::UnexpectedEof => Self::Changed,
            _ => Self::Io,
        }
    }
}

fn digest(bytes: &[u8]) -> Hash {
    Sha256::digest(bytes).into()
}

fn hex(bytes: &[u8]) -> String {
    use std::fmt::Write;
    let mut value = String::with_capacity(bytes.len() * 2);
    for byte in bytes {
        write!(&mut value, "{byte:02x}").unwrap();
    }
    value
}

// One portable spelling on both sides. Reserving the private namespace also
// keeps a grant with READ from listing or exporting unfinished payloads.
fn component(name: &str) -> Result<()> {
    let stem = name
        .split('.')
        .next()
        .unwrap_or_default()
        .trim_end_matches(' ')
        .to_ascii_uppercase();
    let device = matches!(
        stem.as_str(),
        "CON" | "PRN" | "AUX" | "NUL" | "CONIN$" | "CONOUT$" | "CLOCK$"
    ) || ["COM", "LPT"].iter().any(|p| {
        stem.strip_prefix(p).is_some_and(|n| {
            matches!(
                n,
                "0" | "1" | "2" | "3" | "4" | "5" | "6" | "7" | "8" | "9" | "¹" | "²" | "³"
            )
        })
    });
    if name.is_empty()
        || name.len() > 255
        || name.ends_with(['.', ' '])
        || name
            .chars()
            .any(|c| c.is_control() || matches!(c, '\u{061c}'|'\u{200e}'|'\u{200f}'|'\u{2028}'..='\u{202e}'|'\u{2066}'..='\u{2069}') || "<>:\"/\\|?*".contains(c))
        || name.to_ascii_lowercase().starts_with(PRIVATE)
        || device
    {
        return Err(Error::Unsafe);
    }
    Ok(())
}

fn validate(path: &str) -> Result<()> {
    if path.len() > MAX_PATH || path.split('/').count() > MAX_DEPTH {
        return Err(Error::Limit);
    }
    path.split('/').try_for_each(component)
}

fn join(parent: &str, name: &str) -> String {
    if parent.is_empty() {
        name.to_owned()
    } else {
        format!("{parent}/{name}")
    }
}

fn split(path: &str) -> (&str, &str) {
    path.rsplit_once('/').unwrap_or(("", path))
}

struct Grant {
    root: Arc<Directory>,
    // Populated locally before the file worker starts. A wire path can
    // select a registered root but can never supply an OS path.
    places: std::collections::BTreeMap<String, Arc<Directory>>,
    rights: u32,
    revoked: AtomicBool,
    // Serialize short namespace mutations with revocation. Long hashes and
    // directory callbacks never hold this mutex.
    gate: Mutex<()>,
}

impl Grant {
    fn new(root: &Path, rights: u32) -> Result<Arc<Self>> {
        if rights == 0
            || rights & !(READ | CREATE | WRITEBACK | RECYCLE) != 0
            || (rights & RECYCLE != 0 && rights & (READ | CREATE) != (READ | CREATE))
            || !root.is_absolute()
            || root.parent().is_none()
            || root
                .components()
                .any(|c| c == std::path::Component::ParentDir)
        {
            return Err(Error::Invalid);
        }
        Ok(Arc::new(Self {
            root: Directory::root(root)?,
            places: Default::default(),
            rights,
            revoked: AtomicBool::new(false),
            gate: Mutex::new(()),
        }))
    }

    fn mount(&mut self, id: &str, path: &Path) -> Result<()> {
        self.check(READ | CREATE)?;
        if !(id == "@home"
            || matches!(
                id.as_bytes(),
                [b'@', b'd', b'i', b's', b'k', b'-', b'A'..=b'Z']
            ))
            || !path.is_absolute()
            || path
                .components()
                .any(|c| c == std::path::Component::ParentDir)
            || self.places.contains_key(id)
            || !matches!(self.root.info(id), Err(Error::Missing))
        {
            return Err(Error::Invalid);
        }
        #[cfg(unix)]
        if path.parent().is_none() {
            return Err(Error::Invalid);
        }
        self.places.insert(id.into(), Directory::root(path)?);
        Ok(())
    }

    // Keep selection, read, receive, recovery and directory creation under
    // the same checks. A recursive Exchange job must not visit other roots.
    fn location<'a>(&self, relative: &'a str) -> Result<(&Arc<Directory>, &'a str)> {
        if !relative.is_empty() {
            validate(relative)?;
        }
        let (id, rest) = relative.split_once('/').unwrap_or((relative, ""));
        let Some(place) = self.places.get(id) else {
            if !self.places.is_empty()
                && (id.eq_ignore_ascii_case("@home")
                    || id.to_ascii_lowercase().starts_with("@disk-"))
            {
                return Err(Error::Denied);
            }
            return Ok((&self.root, relative));
        };
        for (depth, part) in rest.split('/').enumerate() {
            let lower = part.to_ascii_lowercase();
            if matches!(
                lower.as_str(),
                ".ssh"
                    | ".gnupg"
                    | ".aws"
                    | ".kube"
                    | ".azure"
                    | ".codex"
                    | ".docker"
                    | "appdata"
                    | "application data"
                    | "authorized_keys"
                    | "$recycle.bin"
                    | "system volume information"
            ) || lower.starts_with("ntuser.")
                || (id != "@home"
                    && depth == 0
                    && matches!(
                        lower.as_str(),
                        "windows"
                            | "program files"
                            | "program files (x86)"
                            | "programdata"
                            | "recovery"
                            | "boot"
                            | "efi"
                            | "pagefile.sys"
                            | "hiberfil.sys"
                            | "swapfile.sys"
                    ))
            {
                return Err(Error::Denied);
            }
        }
        Ok((place, rest))
    }

    fn leaf(&self, path: &str) -> Result<()> {
        if self.location(path)?.1.is_empty() {
            return Err(Error::Unsafe);
        }
        Ok(())
    }

    fn check(&self, rights: u32) -> Result<()> {
        if self.revoked.load(Ordering::Acquire) || self.rights & rights != rights {
            return Err(Error::Denied);
        }
        Ok(())
    }

    fn enter(&self) -> Result<MutexGuard<'_, ()>> {
        let guard = self.gate.lock().map_err(|_| Error::State)?;
        self.check(0)?;
        self.root.ensure()?;
        Ok(guard)
    }

    fn revoke(&self) {
        self.revoked.store(true, Ordering::Release);
        drop(self.gate.lock());
    }

    fn directory(&self, relative: &str, create: bool) -> Result<Arc<Directory>> {
        self.check(if create { CREATE } else { 0 })?;
        self.root.ensure()?;
        let (root, relative) = self.location(relative)?;
        let mut dir = root.clone();
        if !relative.is_empty() {
            for name in relative.split('/') {
                self.check(0)?;
                dir = match dir.child(name) {
                    Err(Error::Missing) if create => {
                        let _guard = self.enter()?;
                        dir.ensure()?;
                        match dir.mkdir(name) {
                            Ok(()) | Err(Error::Busy) => dir.child(name)?,
                            Err(e) => return Err(e),
                        }
                    }
                    result => result?,
                };
            }
        }
        dir.ensure()?;
        Ok(dir)
    }

    // Explicit New Folder must never silently reuse an existing directory
    // or recreate vanished parents. The recursive copy path uses directory().
    fn create_folder(&self, relative: &str) -> Result<()> {
        self.check(CREATE)?;
        self.leaf(relative)?;
        let (parent, name) = split(relative);
        let dir = self.directory(parent, false)?;
        let mut budget = MAX_ENTRIES;
        let folded = name.to_lowercase();
        if dir
            .names(&mut budget, self)?
            .iter()
            .any(|n| n.to_lowercase() == folded)
        {
            return Err(Error::Busy);
        }
        let _guard = self.enter()?;
        dir.ensure()?;
        dir.mkdir(name)
    }

    fn list(
        &self,
        relative: &str,
        recursive: bool,
        mut visit: impl FnMut(&str, bool, u64) -> bool,
    ) -> Result<()> {
        self.check(READ)?;
        let (start, suffix) = self.location(relative)?;
        if recursive && suffix.is_empty() && !relative.is_empty() {
            return Err(Error::Denied);
        }
        let browsing = !Arc::ptr_eq(start, &self.root);
        let mut pending = vec![relative.to_owned()];
        let mut budget = MAX_ENTRIES;
        while let Some(prefix) = pending.pop() {
            self.check(READ)?;
            let dir = self.directory(&prefix, false)?;
            for name in dir.names(&mut budget, self)? {
                self.check(READ)?;
                if component(&name).is_err() {
                    continue;
                }
                let path = join(&prefix, &name);
                match self.leaf(&path) {
                    Err(Error::Denied | Error::Unsafe) => continue,
                    other => other?,
                }
                let (is_dir, size) = match dir.info(&name) {
                    Ok(item) => item,
                    Err(Error::Missing | Error::Unsafe) => continue,
                    Err(Error::Denied | Error::Busy) if browsing && !recursive => continue,
                    Err(e) => return Err(e),
                };
                dir.ensure()?;
                self.root.ensure()?;
                self.check(READ)?;
                if !visit(&path, is_dir, size) {
                    return Err(Error::Stopped);
                }
                if recursive && is_dir {
                    pending.push(path);
                }
            }
        }
        self.check(READ)
    }
}

#[derive(Debug, Clone, Copy, Eq, PartialEq)]
struct Stamp {
    id: Identity,
    size: u64,
    modified: SystemTime,
}

impl Stamp {
    fn read(file: &File) -> Result<Self> {
        let metadata = file.metadata()?;
        Ok(Self {
            id: identity(file)?,
            size: metadata.len(),
            modified: metadata.modified()?,
        })
    }

    fn token(self) -> Hash {
        let duration = self.modified.duration_since(SystemTime::UNIX_EPOCH);
        let mut hasher = Sha256::new();
        hasher.update(self.id.0.to_le_bytes());
        hasher.update(self.id.1.to_le_bytes());
        hasher.update(self.size.to_le_bytes());
        hasher.update([duration.is_err() as u8]);
        hasher.update(
            duration
                .unwrap_or_else(|e| e.duration())
                .as_nanos()
                .to_le_bytes(),
        );
        hasher.finalize().into()
    }
}

// Read the actual file again at commit. A streaming digest alone cannot detect
// local edits to a previously hashed source or to a persisted partial file.
fn hash_file(grant: &Grant, file: &mut File, expected: Stamp) -> Result<Hash> {
    grant.check(0)?;
    file.rewind()?;
    let mut buffer = vec![0; 256 * 1024];
    let mut remaining = expected.size;
    let mut state = Sha256::new();
    while remaining != 0 {
        grant.check(0)?;
        let n = remaining.min(buffer.len() as u64) as usize;
        file.read_exact(&mut buffer[..n])?;
        state.update(&buffer[..n]);
        remaining -= n as u64;
    }
    if Stamp::read(file)? != expected {
        return Err(Error::Changed);
    }
    grant.check(0)?;
    Ok(state.finalize().into())
}

enum Direction {
    Send {
        file: File,
        stamp: Stamp,
        started: bool,
    },
    Receive(Box<Receiver>),
    Closed,
}

pub struct ZpTransfer {
    grant: Arc<Grant>,
    dir: Arc<Directory>,
    direction: Direction,
    size: u64,
    offset: u64,
    hash: Hash,
    hex: CString,
    path: CString,
    backup: CString,
    conflict: bool,
}

impl ZpTransfer {
    fn send(grant: Arc<Grant>, path: &str) -> Result<Self> {
        grant.check(READ)?;
        grant.leaf(path)?;
        let (parent, name) = split(path);
        let dir = grant.directory(parent, false)?;
        let mut file = dir.open(name, Open::Read)?;
        file.try_lock_shared().map_err(|_| Error::Busy)?;
        let stamp = Stamp::read(&file)?;
        let hash = hash_file(&grant, &mut file, stamp)?;
        dir.verify(name, &file)?;
        grant.check(READ)?;
        Ok(Self {
            grant,
            dir,
            direction: Direction::Send {
                file,
                stamp,
                started: false,
            },
            size: stamp.size,
            offset: 0,
            hash,
            hex: CString::new(hex(&hash)).unwrap(),
            path: CString::new(path).unwrap(),
            backup: CString::default(),
            conflict: false,
        })
    }

    fn receive(
        grant: Arc<Grant>,
        path: &str,
        size: u64,
        hash: Hash,
        base: Option<Hash>,
    ) -> Result<Self> {
        grant.check(CREATE | if base.is_some() { WRITEBACK } else { 0 })?;
        grant.leaf(path)?;
        if size > i64::MAX as u64 {
            return Err(Error::Limit);
        }
        let dir = grant.directory(split(path).0, true)?;
        let (receiver, offset) = Receiver::open(&grant, &dir, path, size, hash, base)?;
        Ok(Self {
            grant,
            dir,
            direction: Direction::Receive(Box::new(receiver)),
            size,
            offset,
            hash,
            hex: CString::new(hex(&hash)).unwrap(),
            path: CString::new(path).unwrap(),
            backup: CString::default(),
            conflict: false,
        })
    }

    fn read(&mut self, offset: u64, buf: &mut [u8]) -> Result<(usize, Hash)> {
        self.grant.check(READ)?;
        let Direction::Send {
            file,
            stamp,
            started,
        } = &mut self.direction
        else {
            return Err(Error::State);
        };
        if offset > self.size || (*started && offset != self.offset) {
            return Err(Error::Offset);
        }
        if buf.is_empty() || buf.len() > CHUNK {
            return Err(Error::Invalid);
        }
        let name = split(self.path.to_str().unwrap()).1;
        self.grant.root.ensure()?;
        self.dir.verify(name, file)?;
        if Stamp::read(file)? != *stamp {
            return Err(Error::Changed);
        }
        let n = (self.size - offset).min(buf.len() as u64) as usize;
        if !*started {
            file.seek(SeekFrom::Start(offset))?;
        }
        file.read_exact(&mut buf[..n])?;
        let hash = digest(&buf[..n]);
        if Stamp::read(file)? != *stamp {
            return Err(Error::Changed);
        }
        self.grant.check(READ)?;
        *started = true;
        self.offset = offset + n as u64;
        Ok((n, hash))
    }

    fn write(&mut self, offset: u64, bytes: &[u8], hash: Hash) -> Result<()> {
        self.grant.check(CREATE)?;
        let Direction::Receive(receiver) = &mut self.direction else {
            return Err(Error::State);
        };
        if bytes.is_empty() || bytes.len() > CHUNK {
            return Err(Error::Invalid);
        }
        if offset != self.offset || bytes.len() as u64 > self.size - offset {
            return Err(Error::Offset);
        }
        if digest(bytes) != hash {
            return Err(Error::Integrity);
        }
        let _guard = self.grant.enter()?;
        receiver.append(&self.dir, offset, bytes, hash)?;
        self.offset += bytes.len() as u64;
        Ok(())
    }

    fn finish(&mut self) -> Result<()> {
        self.grant.check(0)?;
        let path = self.path.to_str().unwrap();
        match &mut self.direction {
            Direction::Closed => return Err(Error::State),
            Direction::Send { file, stamp, .. } => {
                if self.offset != self.size {
                    return Err(Error::Offset);
                }
                let name = split(path).1;
                self.dir.verify(name, file)?;
                if hash_file(&self.grant, file, *stamp)? != self.hash {
                    return Err(Error::Changed);
                }
                self.dir.verify(name, file)?;
                self.grant.root.ensure()?;
                self.grant.check(READ)?;
            }
            Direction::Receive(receiver) => {
                if self.offset != self.size {
                    return Err(Error::Offset);
                }
                let (actual, backup, conflict) =
                    receiver.commit(&self.grant, &self.dir, path, self.size, self.hash)?;
                self.path = CString::new(actual).unwrap();
                self.backup = CString::new(backup).unwrap();
                self.conflict = conflict;
            }
        }
        self.offset = self.size;
        self.direction = Direction::Closed;
        Ok(())
    }

    fn cancel(&mut self) -> Result<()> {
        let _guard = self.grant.enter()?;
        match &self.direction {
            Direction::Closed => return Err(Error::State),
            Direction::Send { .. } => (),
            Direction::Receive(r) => r.cancel(&self.dir)?,
        }
        self.direction = Direction::Closed;
        Ok(())
    }
}
