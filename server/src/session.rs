use crate::{
    crypto::{Proof, decode, exact, hash, random},
    device::Device,
    error::*,
    service::Service,
    storage::audit,
};
use rusqlite::{OptionalExtension, params};
use serde_json::{Value, json};
use std::collections::{BTreeSet, VecDeque};

const PERMISSIONS: [&str; 17] = [
    "desktop",
    "fusion",
    "input",
    "launch",
    "agent.query",
    "agent.capture",
    "agent.input",
    "agent.background",
    "agent.connect",
    "clipboard.text",
    "clipboard.image",
    "clipboard.file",
    "file.send",
    "file.receive",
    "tcp",
    "audio",
    "layout",
];
pub type Scopes = BTreeSet<String>;

fn validate(scopes: &Scopes, temporary: bool) -> Result<()> {
    if scopes.is_empty()
        || scopes
            .iter()
            .any(|v| !PERMISSIONS.contains(&v.as_str()) || (temporary && v.starts_with("agent.")))
    {
        return Err(DENIED);
    }
    Ok(())
}

pub struct Assistance {
    pub host: String,
    pub scopes: Scopes,
    pub expires: i64,
}
pub struct Request {
    pub host: String,
    pub code: Option<String>,
    pub scopes: Scopes,
    pub fingerprint: String,
    pub proof: Proof,
}

#[derive(Default)]
struct Channel {
    sent: u64,
    queue: VecDeque<(u64, Proof)>,
}
impl Channel {
    fn push(&mut self, sequence: u64, proof: Proof) -> Result<()> {
        if sequence != self.sent + 1 {
            return Err(BUSY);
        }
        if self.queue.len() >= 16 {
            return Err(LIMITED);
        }
        self.sent = sequence;
        self.queue.push_back((sequence, proof));
        Ok(())
    }
    fn ack(&mut self, sequence: u64) -> Result<()> {
        if sequence > self.sent {
            return Err(BAD);
        }
        self.queue.retain(|(n, _)| *n > sequence);
        Ok(())
    }
}

pub struct Session {
    timing: crate::connection_times::Timing,
    pub host: String,
    pub viewer: String,
    pub opened: i64,
    pub temporary: bool,
    pub answer: Option<Proof>,
    pub node: Option<String>,
    request: Proof,
    viewer_fp: String,
    host_fp: Option<String>,
    scopes: Scopes,
    to_viewer: Channel,
    to_host: Channel,
}

impl Service {
    pub fn occupied(&self, id: &str) -> Option<String> {
        self.sessions
            .iter()
            .find(|(_, s)| s.host == id || s.viewer == id)
            .map(|(id, _)| id.clone())
    }
    pub fn member(&self, actor: &str, session: &str) -> Result<&Session> {
        self.sessions
            .get(session)
            .filter(|s| s.host == actor || s.viewer == actor)
            .ok_or(MISSING)
    }
    pub fn close(&mut self, id: &str, at: i64, reason: &'static str) -> Result<()> {
        let session = self.sessions.remove(id).ok_or(MISSING)?;
        self.connection_times.finish(session.timing);
        audit(&self.store.db, at, reason, id)
    }
    pub fn set_trust(
        &mut self,
        host: &Device,
        viewer: &str,
        scopes: &Scopes,
        at: i64,
    ) -> Result<()> {
        let target = Device::by_id(&self.store.db, viewer)?;
        if target.user != host.user || target.id == host.id || target.state != "active" {
            return Err(DENIED);
        }
        if scopes.is_empty() {
            self.store.db.execute(
                "DELETE FROM trust WHERE host=? AND viewer=?",
                params![host.id, viewer],
            )?;
        } else {
            validate(scopes, false)?;
            self.store.db.execute(
                "INSERT OR REPLACE INTO trust(host,viewer,scopes) VALUES(?,?,?)",
                params![host.id, viewer, serde_json::to_string(scopes)?],
            )?;
        }
        if let Some(id) = self.occupied(&host.id)
            && self.sessions[&id].viewer == viewer
        {
            self.close(&id, at, "ended")?;
        }
        audit(
            &self.store.db,
            at,
            if scopes.is_empty() {
                "untrusted"
            } else {
                "trusted"
            },
            viewer,
        )
    }
    fn trust(&self, host: &str, viewer: &str) -> Result<Scopes> {
        let row: Option<String> = self
            .store
            .db
            .query_row(
                "SELECT scopes FROM trust WHERE host=? AND viewer=?",
                params![host, viewer],
                |r| r.get(0),
            )
            .optional()?;
        Ok(serde_json::from_str(row.as_deref().unwrap_or("[]"))?)
    }
    pub fn assist(&mut self, host: &Device, scopes: Scopes, at: i64) -> Result<Value> {
        validate(&scopes, true)?;
        if host.paused {
            return Err(DENIED);
        }
        if self.occupied(&host.id).is_some() {
            return Err(BUSY);
        }
        self.codes.retain(|_, a| a.host != host.id);
        let code = random::<12>()?;
        let expires = at + 300;
        self.codes.insert(
            hash(&code),
            Assistance {
                host: host.id.clone(),
                scopes,
                expires,
            },
        );
        audit(&self.store.db, at, "assistance", &host.id)?;
        Ok(json!({"code":code,"host":host.id,"expires":expires}))
    }

    pub fn connect(&mut self, actor: &Device, req: Request, at: i64) -> Result<Value> {
        exact::<32>(&req.fingerprint)?;
        let temporary = req.code.is_some();
        validate(&req.scopes, temporary)?;
        if actor.id == req.host {
            return Err(DENIED);
        }
        let host = Device::by_id(&self.store.db, &req.host).map_err(|_| DENIED)?;
        if let Some(code) = &req.code {
            let invitation = self.codes.get(&hash(code)).ok_or(DENIED)?;
            if invitation.host != host.id
                || invitation.expires <= at
                || !req.scopes.is_subset(&invitation.scopes)
            {
                return Err(DENIED);
            }
        } else if host.user != actor.user {
            return Err(DENIED);
        }
        if host.state != "active" || host.paused {
            return Err(DENIED);
        }
        if !self.online(&host.id, at) {
            return Err(OFFLINE);
        }
        if self.occupied(&host.id).is_some() || self.occupied(&actor.id).is_some() {
            return Err(BUSY);
        }
        if self.sessions.len() >= 128 {
            return Err(LIMITED);
        }
        let id = random::<18>()?;
        audit(&self.store.db, at, "requested", &id)?;
        self.codes
            .retain(|_, a| a.host != host.id && a.host != actor.id);
        self.sessions.insert(
            id.clone(),
            Session {
                timing: crate::connection_times::Timing::start(),
                host: host.id,
                viewer: actor.id.clone(),
                opened: at,
                temporary,
                answer: None,
                node: None,
                request: req.proof,
                viewer_fp: req.fingerprint,
                host_fp: None,
                scopes: req.scopes,
                to_viewer: Channel::default(),
                to_host: Channel::default(),
            },
        );
        Ok(json!({"session":id,"state":"pending","expires":at+60}))
    }
    pub fn accept(
        &mut self,
        host: &Device,
        id: &str,
        scopes: Scopes,
        fingerprint: String,
        proof: Proof,
        at: i64,
    ) -> Result<Value> {
        exact::<32>(&fingerprint)?;
        let s = self.sessions.get_mut(id).ok_or(MISSING)?;
        validate(&scopes, s.temporary)?;
        if s.host != host.id
            || host.paused
            || s.answer.is_some()
            || !scopes.is_subset(&s.scopes)
            || fingerprint == s.viewer_fp
        {
            return Err(DENIED);
        }
        audit(&self.store.db, at, "accepted", id)?;
        s.scopes = scopes;
        s.host_fp = Some(fingerprint);
        s.answer = Some(proof);
        s.timing.accept();
        self.poll(host, at)
    }

    pub fn signal(
        &mut self,
        actor: &str,
        id: &str,
        sequence: u64,
        kind: &str,
        data: &str,
        proof: Proof,
    ) -> Result<()> {
        let session = self.member(actor, id)?;
        if session.answer.is_none() {
            return Err(DENIED);
        }
        if !matches!(kind, "offer" | "answer" | "ice")
            || !(29..=16384).contains(&decode(data)?.len())
        {
            return Err(BAD);
        }
        let s = self.sessions.get_mut(id).ok_or(MISSING)?;
        let channel = if actor == s.host {
            &mut s.to_viewer
        } else {
            &mut s.to_host
        };
        channel.push(sequence, proof)?;
        s.timing.signal(actor == s.host, kind);
        Ok(())
    }
    pub fn ack(&mut self, actor: &str, id: &str, sequence: u64) -> Result<()> {
        self.member(actor, id)?;
        let s = self.sessions.get_mut(id).ok_or(MISSING)?;
        let channel = if actor == s.host {
            &mut s.to_host
        } else {
            &mut s.to_viewer
        };
        channel.ack(sequence)
    }
    pub fn session_expiry(&self, s: &Session) -> Result<i64> {
        let host = self.grants.get(&s.host).ok_or(AUTH)?;
        let viewer = self.grants.get(&s.viewer).ok_or(AUTH)?;
        Ok(host.expires.min(viewer.expires))
    }
    fn session_details(&self, d: &Device, id: &str, at: i64) -> Result<Value> {
        let s = self.member(&d.id, id)?;
        let host = s.host == d.id;
        let (other, channel) = if host {
            (&s.viewer, &s.to_host)
        } else {
            (&s.host, &s.to_viewer)
        };
        let expires = self.session_expiry(s)?;
        let authorization = if let Some(answer) = &s.answer {
            Some(self.store.issuer.sign(
                json!({"v":1,"kind":"session","instance":self.store.issuer.id,
                "session":id,"issued":at,"expires":expires,"host":s.host,"viewer":s.viewer,
                "host_grant":self.grants[&s.host].id,"viewer_grant":self.grants[&s.viewer].id,
                "host_fingerprint":s.host_fp,"viewer_fingerprint":s.viewer_fp,
                "request_hash":hash(&s.request.payload),"answer_hash":hash(&answer.payload),
                "temporary":s.temporary,"scopes":s.scopes}),
            )?)
        } else {
            None
        };
        let trusted = !s.temporary && host && s.scopes.is_subset(&self.trust(&s.host, &s.viewer)?);
        let signals: Vec<_> = channel.queue.iter().map(|(_, p)| p).collect();
        Ok(
            json!({"id":id,"peer":self.grants[other].proof,"temporary":s.temporary,
            "host":s.host,"viewer":s.viewer,"scopes":s.scopes,
            "request":s.request,"answer":s.answer,"trusted":trusted,
            "authorization":authorization,"signals":signals,"node":s.node}),
        )
    }
    pub fn poll(&self, d: &Device, at: i64) -> Result<Value> {
        let devices = Device::for_user(&self.store.db, &d.user)?;
        let mut peers = Vec::new();
        for other in devices {
            peers.push(json!({"device":other.id,"name":other.name,"public_key":other.key,"state":other.state,
                "online":self.online(&other.id,at),"paused":other.paused,
                "scopes":self.trust(&d.id,&other.id)?}));
        }
        let session = self
            .occupied(&d.id)
            .map(|id| self.session_details(d, &id, at))
            .transpose()?;
        // A request may be opened and withdrawn between two host polls.
        // Report only this caller's invitation state, never the code itself.
        let assist_active = self
            .codes
            .values()
            .any(|invitation| invitation.host == d.id && invitation.expires > at);
        Ok(json!({"devices":peers,"session":session,"server_time":at,
                   "assist_active":assist_active,"nodes":self.available_nodes(at)?}))
    }
}
