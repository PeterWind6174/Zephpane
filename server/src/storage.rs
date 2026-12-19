use crate::{
    crypto::{Issuer, hash, random},
    error::*,
};
use ring::{rand::SystemRandom, signature::Ed25519KeyPair};
use rusqlite::{Connection, MAIN_DB, OpenFlags, params};
use serde_json::Value;
#[cfg(unix)]
use std::os::unix::fs::{DirBuilderExt, OpenOptionsExt, PermissionsExt};
use std::{
    fs::{self, File, OpenOptions},
    io::Write,
    path::{Path, PathBuf},
    time::{SystemTime, UNIX_EPOCH},
};

const APP_ID: i64 = 0x5A505331;
const SCHEMA: [&str; 3] = [
    include_str!("../migrations/001.sql"),
    include_str!("../migrations/002.sql"),
    include_str!("../migrations/003.sql"),
];

pub fn now() -> Result<i64> {
    Ok(SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_err(|_| CLOCK)?
        .as_secs() as i64)
}

fn create_dir(path: &Path) -> Result<()> {
    let mut builder = fs::DirBuilder::new();
    #[cfg(unix)]
    builder.mode(0o700);
    builder.create(path)?;
    Ok(())
}

fn private_file(path: &Path) -> Result<File> {
    let mut opt = OpenOptions::new();
    #[cfg(unix)]
    opt.mode(0o600);
    Ok(opt.create_new(true).write(true).open(path)?)
}

fn write_secret(path: &Path, bytes: &[u8]) -> Result<()> {
    let mut f = private_file(path)?;
    f.write_all(bytes)?;
    f.sync_all()?;
    Ok(())
}

pub fn secure_path(path: &Path, directory: bool) -> Result<()> {
    let meta = path.symlink_metadata()?;
    if !(if directory {
        meta.is_dir()
    } else {
        meta.is_file()
    }) {
        return Err(CONFIG);
    }
    #[cfg(unix)]
    if meta.permissions().mode() & 0o077 != 0 {
        return Err(CONFIG);
    }
    Ok(())
}

pub fn audit(db: &Connection, at: i64, action: &'static str, object: &str) -> Result<()> {
    // Only server-created identifiers, never request bodies or site/operator labels.
    db.execute(
        "INSERT INTO audit(at,action,object) VALUES(?,?,?)",
        params![at, action, object],
    )?;
    db.execute("DELETE FROM audit WHERE id <= last_insert_rowid()-2000", [])?;
    Ok(())
}

pub fn list<const N: usize>(
    db: &Connection,
    sql: &str,
    args: [&str; N],
    row: impl FnMut(&rusqlite::Row<'_>) -> rusqlite::Result<Value>,
) -> Result<Vec<Value>> {
    let mut query = db.prepare(sql)?;
    let entries = query
        .query_map(rusqlite::params_from_iter(args), row)?
        .collect::<rusqlite::Result<Vec<_>>>()?;
    Ok(entries)
}

fn version(db: &Connection) -> Result<usize> {
    db.execute_batch(
        "PRAGMA trusted_schema=OFF; PRAGMA foreign_keys=ON; PRAGMA secure_delete=ON;",
    )?;
    let app: i64 = db.query_row("PRAGMA application_id", [], |row| row.get(0))?;
    let schema = db.query_row("PRAGMA user_version", [], |row| row.get::<_, u32>(0))? as usize;
    if app != APP_ID || !(1..=SCHEMA.len()).contains(&schema) {
        return Err(CONFIG);
    }
    let ok: String = db.query_row("PRAGMA quick_check", [], |row| row.get(0))?;
    if ok != "ok" || db.prepare("PRAGMA foreign_key_check")?.exists([])? {
        return Err(STORE);
    }
    Ok(schema)
}

fn migrate(db: &mut Connection, from: usize) -> Result<()> {
    let tx = db.transaction()?;
    for sql in &SCHEMA[from..] {
        tx.execute_batch(sql)?;
    }
    tx.commit()?;
    version(db)?;
    Ok(())
}

pub struct Store {
    pub dir: PathBuf,
    pub db: Connection,
    pub issuer: Issuer,
    _lock: File,
}

impl Store {
    /// Initialization and restore accept a new destination only. The key is not in SQLite.
    pub fn create(dir: PathBuf, backup: Option<&Path>) -> Result<Self> {
        let source = backup
            .map(|path| -> Result<Connection> {
                secure_path(path, false)?;
                let db = Connection::open_with_flags(path, OpenFlags::SQLITE_OPEN_READ_ONLY)?;
                version(&db)?;
                Ok(db)
            })
            .transpose()?;
        create_dir(&dir)?;
        let lock = private_file(&dir.join("lock"))?;
        lock.try_lock().map_err(|_| BUSY)?;
        let key = Ed25519KeyPair::generate_pkcs8(&SystemRandom::new()).map_err(|_| STORE)?;
        write_secret(&dir.join("signing.key"), key.as_ref())?;
        let path = dir.join("state.sqlite");
        private_file(&path)?;
        if let Some(source) = &source {
            source.backup(MAIN_DB, &path, None::<fn(_)>)?;
        }
        let mut db = Connection::open_with_flags(&path, OpenFlags::SQLITE_OPEN_READ_WRITE)?;
        let from = if source.is_some() { version(&db)? } else { 0 };
        migrate(&mut db, from)?;
        if source.is_some() {
            // Old snapshots may predate a revocation. Never bring back old secrets, grants or trust.
            let tx = db.transaction()?;
            tx.execute_batch(
                "DELETE FROM invites; DELETE FROM trust; UPDATE devices SET state='revoked';
                UPDATE users SET passhash=NULL,disabled=1,bootstrap=0;
                UPDATE nodes SET enabled=0,reported=0,healthy=0,bytes=0,load=0;",
            )?;
            audit(&tx, now()?, "restored", "")?;
            tx.commit()?;
        }
        let mut store = Self {
            dir,
            db,
            issuer: Issuer::new(key.as_ref())?,
            _lock: lock,
        };
        store.recover()?;
        Ok(store)
    }

    pub fn open(dir: PathBuf, upgrade: bool) -> Result<Self> {
        secure_path(&dir, true)?;
        for name in ["signing.key", "lock", "state.sqlite"] {
            secure_path(&dir.join(name), false)?;
        }
        let lock = OpenOptions::new()
            .read(true)
            .write(true)
            .open(dir.join("lock"))?;
        lock.try_lock().map_err(|_| BUSY)?;
        let issuer = Issuer::new(&zeroize::Zeroizing::new(fs::read(dir.join("signing.key"))?))?;
        let db = Connection::open_with_flags(
            dir.join("state.sqlite"),
            OpenFlags::SQLITE_OPEN_READ_WRITE,
        )?;
        let from = version(&db)?;
        let mut store = Self {
            dir,
            db,
            issuer,
            _lock: lock,
        };
        if from < SCHEMA.len() && upgrade {
            store.backup()?;
            migrate(&mut store.db, from)?;
        } else if from < SCHEMA.len() {
            return Err(CONFIG);
        }
        let last: i64 = store
            .db
            .query_row("SELECT coalesce(max(at),0) FROM audit", [], |r| r.get(0))?;
        if last > now()? + 5 {
            return Err(CLOCK);
        }
        Ok(store)
    }

    pub fn recover(&mut self) -> Result<()> {
        let at = now()?;
        let file = self.dir.join("setup.key");
        let temp = self.dir.join(format!("setup-{}.tmp", random::<12>()?));
        let code = random::<32>()?;
        write_secret(&temp, format!("{code}\n").as_bytes())?;
        let tx = self.db.transaction()?;
        tx.execute_batch(
            "DELETE FROM invites;
            UPDATE users SET passhash=NULL,disabled=1,bootstrap=0 WHERE admin=1;
            UPDATE devices SET state='revoked' WHERE user_id IN(SELECT id FROM users WHERE admin=1);
            DELETE FROM trust WHERE host IN(SELECT id FROM devices WHERE state='revoked')
                OR viewer IN(SELECT id FROM devices WHERE state='revoked');",
        )?;
        tx.execute(
            "INSERT INTO invites(id,digest,expires) VALUES('setup',?,?)",
            params![hash(&code), at + 1800],
        )?;
        audit(&tx, at, "setup_opened", "")?;
        tx.commit()?;
        fs::rename(temp, file)?;
        Ok(())
    }

    pub fn backup(&self) -> Result<String> {
        Self::snapshot(&self.dir)
    }

    pub fn snapshot(dir: &Path) -> Result<String> {
        let path = dir.join("state.sqlite");
        secure_path(&path, false)?;
        let source = Connection::open_with_flags(path, OpenFlags::SQLITE_OPEN_READ_ONLY)?;
        let name = format!("backup-{}-{}.sqlite", now()?, random::<9>()?);
        let target = dir.join(&name);
        private_file(&target)?;
        let result = (|| {
            source.backup(MAIN_DB, &target, None::<fn(_)>)?;
            let db = Connection::open_with_flags(&target, OpenFlags::SQLITE_OPEN_READ_ONLY)?;
            version(&db)?;
            Ok(name)
        })();
        if result.is_err() {
            let _ = fs::remove_file(target);
        }
        result
    }
}
