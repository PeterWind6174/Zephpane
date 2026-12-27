use crate::{
    auth::{Account, AdminCommand},
    crypto::{Proof, encode, exact, hash, random},
    device::{Device, Grant},
    error::*,
    relay::{Node, Report},
    session::{Assistance, Session},
    storage::{Store, audit, now},
};
use serde_json::{Value, json};
use std::{collections::HashMap, sync::Mutex, time::Instant};

pub const POLL_INTERVAL: i64 = 5;
pub const HEARTBEAT_TTL: i64 = 25;
pub const GRANT_TTL: i64 = 300;
pub const LOGIN_TTL: i64 = 900;
pub const RENEWAL_LIMIT: i64 = 86400;
pub const REMEMBER_LIMIT: i64 = 30 * 86400;
// A stable marker in the existing positive Unix-time column. Only the
// receipt can persist. The live device grant is always short lived.
pub const UNTIL_REVOKED: i64 = 253_402_300_799;

/// A single short critical section serializes the trust/occupancy checks with their mutations.
/// All SQLite and KDF work runs on Tokio's blocking pool, never on a reactor thread.
pub struct Service {
    pub store: Store,
    pub boot: String,
    pub origin: String,
    pub oidc: bool,
    pub accounts: HashMap<String, Account>,
    pub grants: HashMap<String, Grant>,
    pub nonces: HashMap<(String, String), i64>,
    pub sessions: HashMap<String, Session>,
    pub connection_times: crate::connection_times::Recent,
    pub codes: HashMap<String, Assistance>,
    pub nodes: HashMap<String, Node>,
    pub last_backup: i64,
    pub executable_sha256: Option<String>,
    start: Instant,
    pub started: i64,
    login_attempts: Vec<i64>,
    time_requests: Vec<i64>,
}

// Match the checksum reported by the maintenance CLI. Read once before
// accepting connections and never return a filesystem path to the browser.
fn executable_digest() -> Option<String> {
    use ring::digest::{Context, SHA256};
    use std::io::Read;
    #[cfg(target_os = "linux")]
    let mut file = std::fs::File::open("/proc/self/exe").ok()?;
    #[cfg(not(target_os = "linux"))]
    let mut file = std::fs::File::open(std::env::current_exe().ok()?).ok()?;
    let mut digest = Context::new(&SHA256);
    let mut buf = [0u8; 16384];
    loop {
        let count = file.read(&mut buf).ok()?;
        if count == 0 {
            break;
        }
        digest.update(&buf[..count]);
    }
    Some(
        digest
            .finish()
            .as_ref()
            .iter()
            .map(|b| format!("{b:02x}"))
            .collect(),
    )
}

impl Service {
    pub fn new(store: Store, origin: String, oidc: bool, nodes: Vec<Node>) -> Result<Self> {
        let mut node_map = HashMap::new();
        for node in nodes {
            node.validate()?;
            store
                .db
                .execute("INSERT OR IGNORE INTO nodes(id) VALUES(?)", [&node.id])?;
            if node_map.insert(node.id.clone(), node).is_some() {
                return Err(CONFIG);
            }
        }
        Ok(Self {
            store,
            origin,
            oidc,
            nodes: node_map,
            boot: random::<24>()?,
            accounts: HashMap::new(),
            grants: HashMap::new(),
            nonces: HashMap::new(),
            sessions: HashMap::new(),
            connection_times: Default::default(),
            codes: HashMap::new(),
            last_backup: 0,
            executable_sha256: executable_digest(),
            start: Instant::now(),
            started: now()?,
            login_attempts: Vec::new(),
            time_requests: Vec::new(),
        })
    }

    pub fn tick(&mut self) -> Result<i64> {
        let at = now()?;
        if (self.started + self.start.elapsed().as_secs() as i64).abs_diff(at) > 5 {
            // A later clock correction must not revive authority from the uncertain interval.
            self.accounts.clear();
            self.grants.clear();
            self.sessions.clear();
            self.codes.clear();
            return Err(CLOCK);
        }
        self.expire(at)?;
        Ok(at)
    }
    pub fn expire(&mut self, at: i64) -> Result<()> {
        self.accounts.retain(|_, a| a.expires > at);
        self.nonces.retain(|_, expires| *expires > at);
        self.codes.retain(|_, a| a.expires > at);
        self.grants.retain(|_, a| a.expires > at);
        let stale: Vec<_> = self
            .sessions
            .iter()
            .filter_map(|(id, s)| {
                let dead = !self.online(&s.host, at)
                    || !self.online(&s.viewer, at)
                    || (s.answer.is_none() && s.opened + 60 <= at);
                dead.then(|| id.clone())
            })
            .collect();
        for id in stale {
            self.close(&id, at, "expired")?;
        }
        Ok(())
    }
    pub fn online(&self, device: &str, at: i64) -> bool {
        self.grants
            .get(device)
            .is_some_and(|g| g.seen + HEARTBEAT_TTL > at && g.expires > at)
    }

    pub fn login_budget(&mut self, at: i64) -> Result<()> {
        // Global cap is deliberate. A loopback TLS proxy cannot safely identify a caller by IP here.
        self.login_attempts.retain(|t| *t + 60 > at);
        if self.login_attempts.len() >= 30 {
            return Err(LIMITED);
        }
        self.login_attempts.push(at);
        Ok(())
    }

    pub fn info(&self, at: i64) -> Result<Value> {
        let db = &self.store.db;
        let setup: bool = db.query_row(
            "SELECT EXISTS(SELECT 1 FROM invites WHERE id='setup' AND expires>?)",
            [at],
            |r| r.get(0),
        )?;
        Ok(
            json!({"v":1,"instance":self.store.issuer.id,"public_key":self.store.issuer.public_key,
            "boot":self.boot,"server_time":at,"time_proof":true,"origin":self.origin,"setup":setup,
            "oidc":self.oidc,"poll_seconds":POLL_INTERVAL,"grant_seconds":GRANT_TTL,
            "turn_udp_port":self.nodes.values().filter_map(|n| n.diagnostic_port(&self.origin)).min(),
            "remember_seconds":REMEMBER_LIMIT,"personal_devices":true,"persistent_device":true}),
        )
    }

    /// The HTTP worker already runs on the blocking pool. Drop the state lock
    /// for expensive CPU or file work, never for a trust/session transition.
    pub fn dispatch(
        state: &Mutex<Self>,
        endpoint: &str,
        bearer: &str,
        body: &[u8],
    ) -> Result<Value> {
        let lock = || state.lock().map_err(|_| STORE);
        let mut service = lock()?;
        match endpoint {
            "setup" | "login" | "register" | "reset" => {
                let pending = service.prepare_credentials(endpoint, body)?;
                drop(service);
                let checked = pending.evaluate()?;
                lock()?.finish_credentials(endpoint, checked)
            }
            "admin" => {
                let at = service.tick()?;
                let account = service.authorize(bearer, true)?;
                let cmd: AdminCommand = serde_json::from_slice(body)?;
                if !matches!(cmd, AdminCommand::Backup {}) {
                    return service.admin(cmd, &account, at);
                }
                if service.last_backup + 60 > at {
                    return Err(LIMITED);
                }
                service.last_backup = at;
                let dir = service.store.dir.clone();
                drop(service);
                let file = Store::snapshot(&dir)?;
                let mut service = lock()?;
                let at = service.tick()?;
                audit(&service.store.db, at, "backup", &account.id)?;
                Ok(json!({"file":file,"created":at}))
            }
            _ => service.route(endpoint, bearer, body),
        }
    }

    pub fn route(&mut self, endpoint: &str, bearer: &str, body: &[u8]) -> Result<Value> {
        let at = self.tick()?;
        match endpoint {
            "time" => {
                #[derive(serde::Deserialize)]
                #[serde(deny_unknown_fields)]
                struct Query {
                    nonce: String,
                }
                if !bearer.is_empty() || body.len() > 128 {
                    return Err(BAD);
                }
                let query: Query = serde_json::from_slice(body)?;
                if encode(exact::<32>(&query.nonce)?) != query.nonce {
                    return Err(BAD);
                }
                self.time_requests.retain(|t| *t + 60 > at);
                if self.time_requests.len() >= 120 {
                    return Err(LIMITED);
                }
                self.time_requests.push(at);
                // Sign a purpose-specific statement, never user-supplied fields.
                let proof = self.store.issuer.sign(json!({
                    "v":1, "kind":"time", "instance":self.store.issuer.id, "origin":self.origin,
                    "boot":self.boot, "nonce":query.nonce, "issued":at
                }))?;
                Ok(serde_json::to_value(proof)?)
            }
            "logout" => {
                #[derive(serde::Deserialize)]
                #[serde(deny_unknown_fields)]
                struct Empty {}
                let _: Empty = serde_json::from_slice(body)?;
                let account = self.authorize(bearer, false)?;
                self.accounts.remove(&hash(bearer));
                audit(&self.store.db, at, "logout", &account.id)?;
                Ok(json!({"ok":true}))
            }
            "enroll" if bearer.starts_with("r1.") => {
                let proof: Proof = serde_json::from_slice(body)?;
                self.resume(&proof, bearer, at)
            }
            "enroll" => {
                let account = self.authorize(bearer, false)?;
                let proof: Proof = serde_json::from_slice(body)?;
                self.enroll(&proof, &account, bearer, at)
            }
            "device" => {
                let proof: Proof = serde_json::from_slice(body)?;
                self.device(proof, at)
            }
            "report" => {
                let report: Report = serde_json::from_slice(body)?;
                self.report(report, bearer, at)
            }
            _ => Err(MISSING),
        }
    }

    pub fn end_for(&mut self, id: &str, at: i64) -> Result<()> {
        self.codes.retain(|_, c| c.host != id);
        if let Some(session) = self.occupied(id) {
            self.close(&session, at, "ended")?;
        }
        Ok(())
    }

    pub fn forget(&mut self, device: &Device, at: i64) -> Result<()> {
        self.grants.remove(&device.id);
        self.end_for(&device.id, at)
    }
}
