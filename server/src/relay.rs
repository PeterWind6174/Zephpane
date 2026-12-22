use crate::{
    crypto::{exact, hash, matches_hash, turn_password},
    error::*,
    service::Service,
    storage::audit,
};
use rusqlite::{OptionalExtension, Row, params};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use url::Url;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Node {
    pub id: String,
    urls: Vec<String>,
    secret: String,
    report_hash: Option<String>,
}

impl Drop for Node {
    fn drop(&mut self) {
        zeroize::Zeroize::zeroize(&mut self.secret);
    }
}

impl Node {
    pub fn diagnostic_port(&self, origin: &str) -> Option<u16> {
        let server = Url::parse(origin).ok()?;
        self.urls.iter().find_map(|entry| {
            let endpoint = entry
                .strip_prefix("turn:")?
                .strip_suffix("?transport=udp")?;
            let relay = Url::parse(&format!("turn://{endpoint}")).ok()?;
            (relay.host_str() == server.host_str())
                .then(|| relay.port())
                .flatten()
        })
    }

    pub fn validate(&self) -> Result<()> {
        if self.id.is_empty()
            || self.id.len() > 32
            || !self
                .id
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b"_-".contains(&b))
            || !(1..=12).contains(&self.urls.len())
            || self.secret.len() < 32
            || !self.secret.bytes().all(|b| b.is_ascii_graphic())
        {
            return Err(CONFIG);
        }
        if let Some(hash) = &self.report_hash {
            exact::<32>(hash).map_err(|_| CONFIG)?;
        }
        for entry in &self.urls {
            let (scheme, rest) = entry.split_once(':').ok_or(CONFIG)?;
            let (host, transport) = rest.split_once("?transport=").ok_or(CONFIG)?;
            if !matches!(
                (scheme, transport),
                ("turn", "tcp" | "udp") | ("turns", "tcp")
            ) || host.is_empty()
                || !host
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b":[].-".contains(&b))
            {
                return Err(CONFIG);
            }
            let url = Url::parse(&format!("http://{host}")).map_err(|_| CONFIG)?;
            if url.host().is_none() || !matches!(url.port(), Some(1..=65535)) {
                return Err(CONFIG);
            }
        }
        Ok(())
    }
}

#[derive(Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Limits {
    enabled: bool,
    sessions: i64,
    kbps: i64,
    quota: i64,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Report {
    node: String,
    at: i64,
    bytes: i64,
    load: i64,
    healthy: bool,
}

struct Usage {
    limits: Limits,
    reported: i64,
    bytes: i64,
    load: i64,
    healthy: bool,
}

impl Usage {
    fn row(r: &Row<'_>) -> rusqlite::Result<Self> {
        Ok(Self {
            limits: Limits {
                enabled: r.get(0)?,
                sessions: r.get(1)?,
                kbps: r.get(2)?,
                quota: r.get(3)?,
            },
            reported: r.get(4)?,
            bytes: r.get(5)?,
            load: r.get(6)?,
            healthy: r.get(7)?,
        })
    }
    fn current(&self, at: i64) -> bool {
        self.reported / 86400 == at / 86400 && self.reported.abs_diff(at) <= 60
    }
    fn allowed(&self, node: &Node, at: i64) -> bool {
        self.limits.enabled
            && (if node.report_hash.is_none() {
                self.limits.quota == 0 && self.limits.kbps == 0
            } else {
                self.current(at)
                    && self.healthy
                    && (self.limits.quota == 0 || self.bytes < self.limits.quota)
                    && (self.limits.kbps == 0 || self.load < self.limits.kbps)
            })
    }
}

impl Service {
    fn usage(&self, id: &str) -> Result<Usage> {
        Ok(self.store.db.query_row(
            "SELECT enabled,sessions,kbps,quota,reported,bytes,load,healthy FROM nodes WHERE id=?",
            [id],
            Usage::row,
        )?)
    }
    fn reserved(&self, node: &str, except: &str, at: i64) -> Result<i64> {
        Ok(self.store.db.query_row(
            "SELECT count(*) FROM leases WHERE node=? AND session!=? AND expires>?",
            params![node, except, at],
            |r| r.get(0),
        )?)
    }
    pub fn configure_node(&mut self, id: &str, limits: Limits, at: i64) -> Result<()> {
        let node = self.nodes.get(id).ok_or(MISSING)?;
        if !(1..=128).contains(&limits.sessions)
            || !(0..=100_000_000).contains(&limits.kbps)
            || !(0..=9_007_199_254_740_991).contains(&limits.quota)
            || (node.report_hash.is_none() && (limits.kbps != 0 || limits.quota != 0))
        {
            return Err(BAD);
        }
        self.store.db.execute(
            "UPDATE nodes SET enabled=?,sessions=?,kbps=?,quota=? WHERE id=?",
            params![
                limits.enabled,
                limits.sessions,
                limits.kbps,
                limits.quota,
                id
            ],
        )?;
        if !limits.enabled {
            let sessions: Vec<_> = self
                .sessions
                .iter()
                .filter(|(_, s)| s.node.as_deref() == Some(id))
                .map(|(id, _)| id.clone())
                .collect();
            for session in sessions {
                self.close(&session, at, "node_disabled")?;
            }
        }
        audit(&self.store.db, at, "configured", id)
    }
    pub fn report(&mut self, report: Report, bearer: &str, at: i64) -> Result<Value> {
        let id = &report.node;
        let expected = self
            .nodes
            .get(id)
            .and_then(|n| n.report_hash.as_ref())
            .ok_or(AUTH)?;
        if bearer.len() < 32 || !matches_hash(bearer, expected) {
            return Err(AUTH);
        }
        let old = self.usage(id)?;
        if report.at > at
            || report.at < at - 30
            || report.at <= old.reported
            || report.at / 86400 != at / 86400
            || !(0..=9_007_199_254_740_991).contains(&report.bytes)
            || !(0..=100_000_000).contains(&report.load)
            || (report.at / 86400 == old.reported / 86400 && report.bytes < old.bytes)
        {
            return Err(BAD);
        }
        self.store.db.execute(
            "UPDATE nodes SET bytes=?,load=?,reported=?,healthy=? WHERE id=?",
            params![report.bytes, report.load, report.at, report.healthy, id],
        )?;
        Ok(json!({"ok":true}))
    }
    pub fn node_list(&self, at: i64) -> Result<Vec<Value>> {
        let mut entries = Vec::new();
        for (id, node) in &self.nodes {
            let u = self.usage(id)?;
            let fresh = u.current(at);
            let count = self.reserved(id, "", at)?;
            entries.push(json!({"id":id,"limits":u.limits,"reporting":node.report_hash.is_some(),
                "reserved":count,"available":u.allowed(node,at)&& count<u.limits.sessions,
                "reported":u.reported,"bytes":(u.reported>0&&u.reported/86400==at/86400).then_some(u.bytes),
                "load":fresh.then_some(u.load),"healthy":fresh.then_some(u.healthy)}));
        }
        Ok(entries)
    }
    pub fn available_nodes(&self, at: i64) -> Result<Vec<String>> {
        let mut entries = Vec::new();
        for (id, node) in &self.nodes {
            let u = self.usage(id)?;
            if u.allowed(node, at) && self.reserved(id, "", at)? < u.limits.sessions {
                entries.push(id.clone())
            }
        }
        entries.sort();
        Ok(entries)
    }
    pub fn relay(&mut self, actor: &str, id: &str, node_id: &str, at: i64) -> Result<Value> {
        let s = self.member(actor, id)?;
        if s.answer.is_none() {
            return Err(DENIED);
        }
        if s.node.as_deref().is_some_and(|node| node != node_id) {
            return Err(BUSY);
        }
        let node = self.nodes.get(node_id).ok_or(MISSING)?;
        let u = self.usage(node_id)?;
        if !u.allowed(node, at) || self.reserved(node_id, id, at)? >= u.limits.sessions {
            return Err(LIMITED);
        }
        // Retry the same short credential. Do not create unbounded usernames for one device.
        let reserved: Option<i64> = self
            .store
            .db
            .query_row(
                "SELECT expires FROM leases WHERE node=? AND session=?",
                params![node_id, id],
                |r| r.get(0),
            )
            .optional()?;
        let limit = self.session_expiry(s)?.min(at + 120);
        let expires = reserved
            .filter(|e| *e > at + 30)
            .unwrap_or(limit)
            .min(limit);
        let opaque = hash(serde_json::to_vec(&(node_id, id, actor))?);
        let username = format!("{expires}:{}", &opaque[..24]);
        let credential = turn_password(&node.secret, &username);
        let tx = self.store.db.transaction()?;
        tx.execute("DELETE FROM leases WHERE expires<=?", [at])?;
        tx.execute(
            "INSERT OR REPLACE INTO leases(node,session,expires) VALUES(?,?,?)",
            params![node_id, id, expires],
        )?;
        audit(&tx, at, "relay", id)?;
        tx.commit()?;
        self.sessions.get_mut(id).ok_or(MISSING)?.node = Some(node_id.to_owned());
        Ok(json!({"urls":node.urls,"username":username,"credential":credential,"expires":expires}))
    }
}
