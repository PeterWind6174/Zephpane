//! Reversible, single-file removal. The remote side can name an existing
//! ordinary file for preview. Only this host derives the recovery name and
//! holds the receipt. A receipt never grants access to an arbitrary path.
use super::*;

#[derive(PartialEq)]
enum State {
    Preview,
    Stored,
    Restored,
}

pub(super) struct Receipt {
    grant: Arc<Grant>,
    path: String,
    stored: String,
    stamp: Stamp,
    digest: Hash,
    pub key: CString,
    pub sha: CString,
    pub size: u64,
    state: State,
}

impl Receipt {
    pub fn prepare(grant: Arc<Grant>, path: &str) -> Result<Self> {
        grant.check(READ | CREATE | RECYCLE)?;
        grant.leaf(path)?;
        let (parent, name) = split(path);
        let mut token = [0u8; 32];
        getrandom::fill(&mut token).map_err(|_| Error::Io)?;
        let key = hex(&token);
        // Keep the leaf readable for local recovery even after disconnection.
        let stored = format!("{PRIVATE}bin-{}-{name}", &key[..32]);
        if stored.len() > 255 || join(parent, &stored).len() > MAX_PATH {
            return Err(Error::Limit);
        }
        let dir = grant.directory(parent, false)?;
        let mut budget = MAX_ENTRIES;
        if !dir.names(&mut budget, &grant)?.iter().any(|s| s == name) {
            return Err(Error::Missing);
        }
        let mut file = dir.open(name, Open::Read)?;
        file.try_lock_shared().map_err(|_| Error::Busy)?;
        let stamp = Stamp::read(&file)?;
        let digest = hash_file(&grant, &mut file, stamp)?;
        dir.verify(name, &file)?;
        grant.check(RECYCLE)?;
        Ok(Self {
            grant,
            path: path.to_owned(),
            stored,
            stamp,
            digest,
            key: CString::new(key).unwrap(),
            sha: CString::new(hex(&digest)).unwrap(),
            size: stamp.size,
            state: State::Preview,
        })
    }

    pub fn apply(&mut self, undo: bool) -> Result<()> {
        self.grant.check(READ | CREATE | RECYCLE)?;
        let (parent, name) = split(&self.path);
        let (from, to) = match (&self.state, undo) {
            (State::Preview, false) => (name, self.stored.as_str()),
            (State::Stored, true) => (self.stored.as_str(), name),
            _ => return Err(Error::State),
        };
        let dir = self.grant.directory(parent, false)?;
        let mut file = dir.open_recyclable(from)?;
        file.try_lock().map_err(|_| Error::Busy)?;
        if Stamp::read(&file)? != self.stamp
            || hash_file(&self.grant, &mut file, self.stamp)? != self.digest
        {
            return Err(Error::Changed);
        }
        let _guard = self.grant.enter()?;
        dir.verify(from, &file)?;
        if Stamp::read(&file)? != self.stamp {
            return Err(Error::Changed);
        }
        // Never replace another file, including one created after preview.
        dir.move_exclusive(from, to, &file)?;
        self.state = if undo { State::Restored } else { State::Stored };
        Ok(())
    }
}
