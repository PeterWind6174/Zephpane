//! Hold each directory open without FILE_SHARE_DELETE while using its path.
//! OPEN_REPARSE_POINT opens the leaf itself. Inspect its attributes before
//! descending, including for the local grant root and its ancestors.
use super::*;
use std::ffi::c_void;
use std::fs;
use std::os::windows::ffi::OsStrExt;
use std::os::windows::fs::{MetadataExt, OpenOptionsExt};
use std::os::windows::io::AsRawHandle;
use std::path::{Component, PathBuf, Prefix};

const READ_SHARE: u32 = 1;
const WRITE_SHARE: u32 = 2;
const DELETE_SHARE: u32 = 4;
const NO_FOLLOW: u32 = 0x0020_0000; // FILE_FLAG_OPEN_REPARSE_POINT
const BACKUP: u32 = 0x0200_0000; // FILE_FLAG_BACKUP_SEMANTICS
const REPARSE: u32 = 0x400;

#[repr(C)]
#[derive(Default)]
struct ByHandleFileInformation {
    attributes: u32,
    timestamps: [u32; 6],
    volume: u32,
    size: [u32; 2],
    links: u32,
    index_high: u32,
    index_low: u32,
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn GetFileInformationByHandle(file: *mut c_void, out: *mut ByHandleFileInformation) -> i32;
    fn SetFileInformationByHandle(
        file: *mut c_void,
        class: i32,
        data: *mut c_void,
        size: u32,
    ) -> i32;
    fn MoveFileExW(from: *const u16, to: *const u16, flags: u32) -> i32;
    fn ReplaceFileW(
        old: *const u16,
        new: *const u16,
        backup: *const u16,
        flags: u32,
        exclude: *mut c_void,
        reserved: *mut c_void,
    ) -> i32;
}

fn inspect(file: &File) -> Result<(Identity, bool)> {
    let mut info = ByHandleFileInformation::default();
    // SAFETY: live handle and writable BY_HANDLE_FILE_INFORMATION.
    if unsafe { GetFileInformationByHandle(file.as_raw_handle(), &mut info) } == 0 {
        return Err(io::Error::last_os_error().into());
    }
    let index = u64::from(info.index_high) << 32 | u64::from(info.index_low);
    let dir = info.attributes & 0x10 != 0;
    if info.attributes & REPARSE != 0 || index == 0 || (!dir && info.links != 1) {
        return Err(Error::Unsafe);
    }
    Ok(((info.volume.into(), index), dir))
}

pub(super) fn identity(file: &File) -> Result<Identity> {
    let (id, dir) = inspect(file)?;
    if dir || !file.metadata()?.is_file() {
        return Err(Error::Unsafe);
    }
    Ok(id)
}

fn metadata_handle(path: &Path) -> Result<File> {
    Ok(File::options()
        .access_mode(0x80) // FILE_READ_ATTRIBUTES
        .share_mode(READ_SHARE | WRITE_SHARE | DELETE_SHARE)
        .custom_flags(NO_FOLLOW | BACKUP)
        .open(path)?)
}

fn wide(path: &Path) -> Vec<u16> {
    path.as_os_str().encode_wide().chain(Some(0)).collect()
}

pub(super) struct Directory {
    path: PathBuf,
    handle: File,
    _parent: Option<Arc<Directory>>,
}

#[derive(Clone, Copy, PartialEq)]
pub(super) enum Open {
    Read,
    Existing,
    New,
}

impl Directory {
    fn pin(path: &Path, parent: Option<Arc<Self>>) -> Result<Arc<Self>> {
        let handle = File::options()
            // FILE_LIST_DIRECTORY participates in share checks. Attribute-
            // only handles would not prevent an ancestor from being renamed.
            .access_mode(0x81)
            .share_mode(READ_SHARE | WRITE_SHARE)
            .custom_flags(NO_FOLLOW | BACKUP)
            .open(path)?;
        if !inspect(&handle)?.1 {
            return Err(Error::Unsafe);
        }
        Ok(Arc::new(Self {
            handle,
            path: path.to_owned(),
            _parent: parent,
        }))
    }

    pub(super) fn root(path: &Path) -> Result<Arc<Self>> {
        let Some(Component::Prefix(prefix)) = path.components().next() else {
            return Err(Error::Unsafe);
        };
        if !matches!(prefix.kind(), Prefix::Disk(_) | Prefix::VerbatimDisk(_)) {
            return Err(Error::Unsafe);
        }
        let mut dir = None;
        for ancestor in path.ancestors().collect::<Vec<_>>().into_iter().rev() {
            dir = Some(Self::pin(ancestor, dir)?);
        }
        dir.ok_or(Error::Invalid)
    }

    pub(super) fn ensure(&self) -> Result<()> {
        let mut dir = Some(self);
        while let Some(d) = dir {
            if d.handle.metadata()?.file_attributes() & REPARSE != 0 {
                return Err(Error::Unsafe);
            }
            dir = d._parent.as_deref();
        }
        if inspect(&metadata_handle(&self.path)?)? != inspect(&self.handle)? {
            return Err(Error::Changed);
        }
        Ok(())
    }

    fn path_for(&self, name: &str) -> Result<PathBuf> {
        self.ensure()?;
        // Reject ambiguous DOS short names without resolving the target.
        // Even a metadata-only canonicalization might traverse a junction.
        let stem = name.split('.').next().unwrap_or_default();
        if stem.len() <= 8
            && stem
                .rsplit_once('~')
                .is_some_and(|(_, n)| !n.is_empty() && n.as_bytes().iter().all(u8::is_ascii_digit))
        {
            return Err(Error::Unsafe);
        }
        Ok(self.path.join(name))
    }

    pub(super) fn child(self: &Arc<Self>, name: &str) -> Result<Arc<Self>> {
        Self::pin(&self.path_for(name)?, Some(self.clone()))
    }

    pub(super) fn mkdir(&self, name: &str) -> Result<()> {
        Ok(fs::create_dir(self.path_for(name)?)?)
    }

    pub(super) fn info(&self, name: &str) -> Result<(bool, u64)> {
        let file = metadata_handle(&self.path_for(name)?)?;
        let (_, dir) = inspect(&file)?;
        Ok((dir, if dir { 0 } else { file.metadata()?.len() }))
    }

    pub(super) fn verify(&self, name: &str, file: &File) -> Result<()> {
        if identity(file)? != identity(&metadata_handle(&self.path_for(name)?)?)? {
            return Err(Error::Changed);
        }
        Ok(())
    }

    pub(super) fn open(&self, name: &str, mode: Open) -> Result<File> {
        let path = self.path_for(name)?;
        if mode != Open::New && self.info(name)?.0 {
            return Err(Error::Unsafe);
        }
        let file = File::options()
            .read(true)
            .write(mode != Open::Read)
            .create_new(mode == Open::New)
            .custom_flags(NO_FOLLOW)
            .share_mode(READ_SHARE | DELETE_SHARE)
            .open(path)?;
        self.verify(name, &file)?;
        Ok(file)
    }

    pub(super) fn names(&self, budget: &mut usize, grant: &Grant) -> Result<Vec<String>> {
        self.ensure()?;
        let mut names = Vec::new();
        for entry in fs::read_dir(&self.path)? {
            grant.check(0)?;
            *budget = budget.checked_sub(1).ok_or(Error::Limit)?;
            if let Ok(name) = entry?.file_name().into_string() {
                names.push(name);
            }
        }
        names.sort_unstable();
        Ok(names)
    }

    pub(super) fn remove(&self, name: &str, file: &File) -> Result<()> {
        self.verify(name, file)?;
        Ok(fs::remove_file(self.path.join(name))?)
    }

    pub(super) fn open_recyclable(&self, name: &str) -> Result<File> {
        if self.info(name)?.0 {
            return Err(Error::Unsafe);
        }
        let file = File::options()
            .access_mode(0x8001_0000) // GENERIC_READ | DELETE for FileRenameInfo
            .custom_flags(NO_FOLLOW)
            .share_mode(READ_SHARE)
            .open(self.path_for(name)?)?;
        self.verify(name, &file)?;
        Ok(file)
    }

    pub(super) fn move_exclusive(&self, from: &str, to: &str, file: &File) -> Result<()> {
        // FILE_RENAME_INFO has an inline, variable-length UTF-16 name.
        // A zero ReplaceIfExists and a null RootDirectory use an absolute
        // destination without replacing a competing file.
        #[repr(C)]
        struct Rename {
            flags: u32,
            root: *mut c_void,
            length: u32,
            name: [u16; 1],
        }
        self.verify(from, file)?;
        let dest = wide(&self.path_for(to)?);
        let length = (dest.len() - 1) * 2;
        let size = size_of::<Rename>() + length;
        let mut storage = vec![0usize; size.div_ceil(size_of::<usize>())];
        let data = storage.as_mut_ptr().cast::<Rename>();
        // SAFETY: storage is pointer-aligned and sized for the whole struct
        // and destination (including the trailing NUL). Both buffers and
        // the verified source handle live for the synchronous call.
        let ok = unsafe {
            (*data).length = length as u32;
            std::ptr::copy_nonoverlapping(
                dest.as_ptr(),
                storage
                    .as_mut_ptr()
                    .cast::<u8>()
                    .add(std::mem::offset_of!(Rename, name))
                    .cast::<u16>(),
                dest.len(),
            );
            SetFileInformationByHandle(file.as_raw_handle(), 3, data.cast(), size as u32)
        };
        if ok == 0 {
            return Err(io::Error::last_os_error().into());
        }
        self.verify(to, file).map_err(|_| Error::Changed)
    }

    pub(super) fn publish(&self, from: &str, to: &str, body: &File) -> Result<()> {
        let target = self.path_for(to)?;
        self.verify(from, body)?;
        // SAFETY: two live NUL-terminated paths under our pinned parent. No
        // REPLACE_EXISTING or COPY_ALLOWED, even after a racing creation.
        if unsafe {
            MoveFileExW(
                wide(&self.path.join(from)).as_ptr(),
                wide(&target).as_ptr(),
                0,
            )
        } == 0
        {
            return Err(io::Error::last_os_error().into());
        }
        self.verify(to, body).map_err(|_| Error::Changed)
    }

    pub(super) fn replace(
        &self,
        from: &str,
        to: &str,
        backup: &str,
        body: &mut File,
        (old, expected): (&File, Stamp),
    ) -> Result<bool> {
        let original = self.path_for(to)?;
        let incoming = self.path_for(from)?;
        let saved = self.path_for(backup)?;
        // This fresh 128-bit backup name is never provided by the peer.
        match self.info(backup) {
            Err(Error::Missing) => (),
            Ok(_) => return Err(Error::Busy),
            Err(e) => return Err(e),
        }
        self.verify(from, body)?;
        self.verify(to, old)?;
        // ReplaceFile needs exclusive data access to the incoming file. Keep
        // a metadata handle to its identity and the journal lock throughout.
        let incoming_id = metadata_handle(&incoming)?;
        if identity(&incoming_id)? != identity(body)? {
            return Err(Error::Changed);
        }
        *body = incoming_id;
        self.verify(from, body)?;
        self.verify(to, old)?;
        if Stamp::read(old)? != expected {
            self.publish(from, backup, body)?;
            return Ok(false);
        }
        // SAFETY: all three paths live throughout this synchronous call.
        let ok = unsafe {
            ReplaceFileW(
                wide(&original).as_ptr(),
                wide(&incoming).as_ptr(),
                wide(&saved).as_ptr(),
                0,
                std::ptr::null_mut(),
                std::ptr::null_mut(),
            )
        };
        if ok != 0 {
            return Ok(true);
        }
        let err = io::Error::last_os_error();
        // A filesystem can fail after moving the original to its backup.
        // Restore only that exact original and never clobber a new target.
        if self.verify(backup, old).is_ok() {
            self.publish(backup, to, old)?;
        }
        if self.verify(to, old).is_ok() && self.verify(from, body).is_ok() {
            self.publish(from, backup, body)?;
            return Ok(false);
        }
        Err(err.into())
    }
}
