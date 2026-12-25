use super::*;
use std::io::Write;

// Two private files next to the destination. A checkpoint belongs to a
// particular transfer and pair of physical files, never just a user-supplied
// name. Records describe only complete, locally verified chunks.
const MAGIC: &[u8; 8] = b"ZPFT\x01\0\0\0";
const HEADER: usize = 8 + 32 + 16 + 16 + 32;
const RECORD: usize = 8 + 32;

pub(super) struct Receiver {
    body: File,
    log: File,
    part: String,
    blocks: String,
    log_end: u64,
    base: Option<Hash>,
    original: Hash,
}

pub(super) fn suffix(name: &str, label: &str) -> String {
    let (mut stem, extension) = match name.rfind('.') {
        Some(index) if index > 0 && name.len() - index <= 32 => name.split_at(index),
        _ => (name, ""),
    };
    while stem.len() + extension.len() + label.len() + 3 > 255 {
        stem = &stem[..stem.char_indices().next_back().unwrap().0];
    }
    format!("{stem} ({label}){extension}")
}

fn target(dir: &Directory, name: &str) -> Result<Option<Stamp>> {
    match dir.info(name) {
        Err(Error::Missing) => Ok(None),
        Ok((true, _)) => Err(Error::Unsafe),
        Ok((false, _)) => match dir.open(name, Open::Read) {
            Ok(file) => Stamp::read(&file).map(Some),
            // A Windows editor can deny data access while the directory
            // still verifies a regular file. No original identity means
            // writeback can only create a separate copy, even if unlocked.
            Err(Error::Busy) => Ok(None),
            Err(e) => Err(e),
        },
        Err(e) => Err(e),
    }
}

pub(super) fn append_record(
    body: &mut impl Write,
    log: &mut impl Write,
    bytes: &[u8],
    record: &[u8],
) -> Result<()> {
    body.write_all(bytes)?;
    log.write_all(record)?;
    Ok(())
}

impl Receiver {
    pub(super) fn open(
        grant: &Grant,
        dir: &Directory,
        path: &str,
        size: u64,
        hash: Hash,
        base: Option<Hash>,
    ) -> Result<(Self, u64)> {
        let name = split(path).1;
        let original = if base.is_some() {
            target(dir, name)?.map(Stamp::token).unwrap_or_default()
        } else {
            match dir.info(name) {
                Ok((false, _)) | Err(Error::Missing) => (),
                Ok((true, _)) => return Err(Error::Unsafe),
                Err(e) => return Err(e),
            }
            Hash::default()
        };
        let mut key = Sha256::new();
        key.update(MAGIC);
        key.update(size.to_le_bytes());
        key.update(hash);
        key.update([base.is_some() as u8]);
        key.update(base.unwrap_or_default());
        key.update(path.as_bytes());
        let key: Hash = key.finalize().into();
        let prefix = format!("{PRIVATE}v1-{}", hex(&key));
        let part = format!("{prefix}.part");
        let blocks = format!("{prefix}.blocks");
        let guard = grant.enter()?;
        dir.ensure()?;
        let new = match (dir.info(&part), dir.info(&blocks)) {
            (Err(Error::Missing), Err(Error::Missing)) => true,
            (Ok((false, _)), Ok((false, _))) => false,
            (Err(Error::Busy), _) | (_, Err(Error::Busy)) => return Err(Error::Busy),
            _ => return Err(Error::Unsafe),
        };
        let mode = if new { Open::New } else { Open::Existing };
        let body = dir.open(&part, mode)?;
        body.try_lock().map_err(|_| Error::Busy)?;
        // Only clean up a file we won with CREATE_NEW and still own.
        let log = match dir.open(&blocks, mode) {
            Ok(file) => file,
            Err(e) => {
                if new {
                    let _ = dir.remove(&part, &body);
                }
                return Err(e);
            }
        };
        log.try_lock().map_err(|_| Error::Busy)?;
        let mut task = Self {
            body,
            log,
            part,
            blocks,
            log_end: HEADER as u64,
            base,
            original,
        };
        let mut header = Vec::with_capacity(HEADER);
        header.extend(MAGIC);
        header.extend(key);
        for file in [&task.body, &task.log] {
            let id = identity(file)?;
            header.extend(id.0.to_le_bytes());
            header.extend(id.1.to_le_bytes());
        }
        header.extend(original);
        if new {
            if let Err(err) = task.log.write_all(&header) {
                let _ = task.cancel(dir);
                return Err(err.into());
            }
            return Ok((task, 0));
        }
        drop(guard);
        let mut saved = [0; HEADER];
        task.log
            .read_exact(&mut saved)
            .map_err(|_| Error::Integrity)?;
        if saved[..HEADER - 32] != header[..HEADER - 32] {
            return Err(Error::Integrity);
        }
        task.original.copy_from_slice(&saved[HEADER - 32..]);
        let offset = task.resume(grant, dir, size)?;
        task.verify(dir, offset)?;
        grant.check(CREATE)?;
        Ok((task, offset))
    }

    fn resume(&mut self, grant: &Grant, dir: &Directory, size: u64) -> Result<u64> {
        let len = self.log.metadata()?.len();
        let partial = self.body.metadata()?.len();
        if len < self.log_end || partial > size || (len - self.log_end) / RECORD as u64 > size {
            return Err(Error::Integrity);
        }
        let mut offset = 0;
        let mut record = [0; RECORD];
        let mut bytes = vec![0; CHUNK];
        while len - self.log_end >= RECORD as u64 {
            grant.check(CREATE)?;
            self.log.read_exact(&mut record)?;
            let end = u64::from_le_bytes(record[..8].try_into().unwrap());
            if end <= offset || end > partial || end - offset > CHUNK as u64 {
                return Err(Error::Integrity);
            }
            let chunk = &mut bytes[..(end - offset) as usize];
            self.body.read_exact(chunk)?;
            if digest(chunk) != record[8..] {
                return Err(Error::Integrity);
            }
            self.log_end += RECORD as u64;
            offset = end;
        }
        // An interrupted append may leave a short, unacknowledged tail. Only
        // trim after verifying ownership and every acknowledged prefix byte.
        if len != self.log_end || partial != offset {
            if partial - offset > CHUNK as u64 {
                return Err(Error::Integrity);
            }
            let _guard = grant.enter()?;
            dir.verify(&self.part, &self.body)?;
            dir.verify(&self.blocks, &self.log)?;
            if self.log.metadata()?.len() != len || self.body.metadata()?.len() != partial {
                return Err(Error::Changed);
            }
            self.log.set_len(self.log_end)?;
            self.body.set_len(offset)?;
        }
        Ok(offset)
    }

    fn verify(&self, dir: &Directory, offset: u64) -> Result<()> {
        dir.verify(&self.part, &self.body)?;
        dir.verify(&self.blocks, &self.log)?;
        if self.body.metadata()?.len() != offset || self.log.metadata()?.len() != self.log_end {
            return Err(Error::Changed);
        }
        Ok(())
    }

    pub(super) fn append(
        &mut self,
        dir: &Directory,
        offset: u64,
        bytes: &[u8],
        hash: Hash,
    ) -> Result<()> {
        self.verify(dir, offset)?;
        let end = offset + bytes.len() as u64;
        let mut record = [0; RECORD];
        record[..8].copy_from_slice(&end.to_le_bytes());
        record[8..].copy_from_slice(&hash);
        // If the disk fills mid-append the previously acknowledged prefix is
        // intact. A new receiver revalidates it before resuming.
        append_record(&mut self.body, &mut self.log, bytes, &record)?;
        self.log_end += RECORD as u64;
        Ok(())
    }

    pub(super) fn cancel(&self, dir: &Directory) -> Result<()> {
        dir.verify(&self.part, &self.body)?;
        dir.verify(&self.blocks, &self.log)?;
        dir.remove(&self.part, &self.body)?;
        dir.remove(&self.blocks, &self.log)
    }

    fn checked_original(
        &self,
        grant: &Grant,
        dir: &Directory,
        name: &str,
    ) -> Result<Option<(File, Stamp)>> {
        let Some(base) = self.base else {
            return Ok(None);
        };
        grant.check(CREATE | WRITEBACK)?;
        if self.original == Hash::default() {
            return Ok(None);
        }
        let mut file = match dir.open(name, Open::Read) {
            Ok(file) => file,
            Err(Error::Missing | Error::Busy) => return Ok(None),
            Err(e) => return Err(e),
        };
        if file.metadata()?.permissions().readonly() || file.try_lock().is_err() {
            return Ok(None);
        }
        // A case-insensitive lookup can open a different spelling. Require
        // an exact directory entry before permitting an in-place replacement.
        let mut budget = MAX_ENTRIES;
        if !dir
            .names(&mut budget, grant)?
            .iter()
            .any(|entry| entry == name)
        {
            return Ok(None);
        }
        let stamp = Stamp::read(&file)?;
        if stamp.token() != self.original || hash_file(grant, &mut file, stamp)? != base {
            return Ok(None);
        }
        Ok(Some((file, stamp)))
    }

    pub(super) fn commit(
        &mut self,
        grant: &Grant,
        dir: &Directory,
        path: &str,
        size: u64,
        hash: Hash,
    ) -> Result<(String, String, bool)> {
        self.verify(dir, size)?;
        self.body.sync_all()?;
        self.log.sync_all()?;
        let stamp = Stamp::read(&self.body)?;
        if hash_file(grant, &mut self.body, stamp)? != hash {
            return Err(Error::Integrity);
        }
        let (parent, name) = split(path);
        let old = self.checked_original(grant, dir, name)?;
        let _guard = grant.enter()?;
        self.verify(dir, size)?;
        if Stamp::read(&self.body)? != stamp {
            return Err(Error::Changed);
        }
        match dir.info(name) {
            Ok((true, _)) => return Err(Error::Unsafe),
            Ok((false, _)) | Err(Error::Missing) => (),
            Err(e) => return Err(e),
        }
        let result = if let Some((file, original)) = old
            && Stamp::read(&file)? == original
            && dir.verify(name, &file).is_ok()
        {
            let mut random = [0; 16];
            getrandom::fill(&mut random).map_err(|_| Error::Io)?;
            let backup = suffix(name, &format!("backup {}", hex(&random)));
            validate(&join(parent, &backup))?;
            grant.check(CREATE | WRITEBACK)?;
            if dir.replace(&self.part, name, &backup, &mut self.body, (&file, original))? {
                dir.verify(name, &self.body).map_err(|_| Error::Changed)?;
                let mismatch =
                    dir.verify(&backup, &file).is_err() || Stamp::read(&file) != Ok(original);
                (path.to_owned(), join(parent, &backup), mismatch)
            } else {
                (join(parent, &backup), String::new(), true)
            }
        } else {
            let mut published = None;
            let first = usize::from(self.base.is_some());
            for n in first..=128 {
                let actual = if n == 0 {
                    name.to_owned()
                } else {
                    suffix(name, &format!("copy {n}"))
                };
                let relative = join(parent, &actual);
                validate(&relative)?;
                grant.check(CREATE)?;
                match dir.publish(&self.part, &actual, &self.body) {
                    Ok(()) => {
                        published = Some((relative, String::new(), n != 0));
                        break;
                    }
                    Err(Error::Busy) => continue,
                    Err(e) => return Err(e),
                }
            }
            published.ok_or(Error::Busy)?
        };
        // Commit has happened. Failure to discard bookkeeping must never make
        // the sender retry an already published file as an additional copy.
        let _ = dir.remove(&self.blocks, &self.log);
        Ok(result)
    }
}
