use crate::{
    auth::Account,
    crypto::{Proof, decode, exact, hash, matches_hash, random},
    error::*,
    service::{GRANT_TTL, REMEMBER_LIMIT, RENEWAL_LIMIT, Service, UNTIL_REVOKED},
    session::{Request, Scopes},
    storage::audit,
};
use rusqlite::{Connection, OptionalExtension, params};
use serde::Deserialize;
use serde_json::{Value, json};

#[derive(Clone)]
pub struct Device {
    pub id: String,
    pub user: String,
    pub key: String,
    pub name: String,
    pub state: String,
    pub paused: bool,
}

impl Device {
    fn row(r: &rusqlite::Row<'_>) -> rusqlite::Result<Self> {
        Ok(Self {
            id: r.get(0)?,
            user: r.get(1)?,
            key: r.get(2)?,
            name: r.get(3)?,
            state: r.get(4)?,
            paused: r.get(5)?,
        })
    }
    pub fn by_id(db: &Connection, id: &str) -> Result<Self> {
        db.query_row(
            "SELECT id,user_id,public_key,name,state,paused FROM devices WHERE id=?",
            [id],
            Self::row,
        )
        .optional()?
        .ok_or(MISSING)
    }
    pub fn for_user(db: &Connection, user: &str) -> Result<Vec<Self>> {
        let mut query=db.prepare("SELECT id,user_id,public_key,name,state,paused FROM devices WHERE user_id=? ORDER BY name")?;
        Ok(query
            .query_map([user], Self::row)?
            .collect::<rusqlite::Result<_>>()?)
    }
    pub fn revoke(&self, tx: &Connection) -> Result<()> {
        tx.execute("UPDATE devices SET state='revoked' WHERE id=?", [&self.id])?;
        tx.execute(
            "DELETE FROM trust WHERE host=? OR viewer=?",
            params![self.id, self.id],
        )?;
        Ok(())
    }
}

pub struct Grant {
    pub id: String,
    release_digest: String,
    pub proof: Proof,
    pub expires: i64,
    pub renew_until: i64,
    pub seen: i64,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Envelope {
    v: u8,
    instance: String,
    boot: String,
    at: i64,
    nonce: String,
    #[serde(default)]
    device: String,
    #[serde(default)]
    grant: String,
    command: Command,
}

#[derive(Deserialize)]
#[serde(tag = "op", rename_all = "snake_case", deny_unknown_fields)]
enum Command {
    Enroll {
        account: String,
        public_key: String,
        name: String,
        #[serde(default)]
        remember_hash: Option<String>,
        #[serde(default)]
        until_revoked: bool,
    },
    Resume {
        account: String,
        public_key: String,
    },
    Poll {},
    Renew {},
    Logoff {
        #[serde(default)]
        forget_login: bool,
    },
    Approve {
        device: String,
    },
    Revoke {
        device: String,
    },
    Pause {
        paused: bool,
    },
    Trust {
        viewer: String,
        scopes: Scopes,
    },
    Assist {
        scopes: Scopes,
    },
    CancelAssist {},
    Connect {
        host: String,
        #[serde(default)]
        code: Option<String>,
        #[serde(default)]
        personal: bool,
        scopes: Scopes,
        fingerprint: String,
        key_exchange: String,
    },
    Accept {
        session: String,
        scopes: Scopes,
        fingerprint: String,
        key_exchange: String,
    },
    End {
        session: String,
    },
    Signal {
        session: String,
        sequence: u64,
        kind: String,
        data: String,
    },
    Ack {
        session: String,
        sequence: u64,
    },
    Relay {
        session: String,
        node: String,
    },
}

impl Service {
    fn verify(&mut self, proof: &Proof, bearer: Option<&str>, at: i64) -> Result<Envelope> {
        let data = decode(&proof.payload)?;
        let envelope: Envelope = serde_json::from_slice(&data)?;
        if envelope.v != 1
            || envelope.instance != self.store.issuer.id
            || envelope.boot != self.boot
            || envelope.at.abs_diff(at) > 30
        {
            return Err(AUTH);
        }
        exact::<18>(&envelope.nonce)?;
        let public_key = match (&envelope.command, bearer) {
            (
                Command::Enroll {
                    account,
                    public_key,
                    ..
                }
                | Command::Resume {
                    account,
                    public_key,
                },
                Some(bearer),
            ) => {
                if !matches_hash(bearer, account)
                    || !envelope.device.is_empty()
                    || !envelope.grant.is_empty()
                {
                    return Err(AUTH);
                }
                public_key.clone()
            }
            (Command::Enroll { .. } | Command::Resume { .. }, None) | (_, Some(_)) => {
                return Err(BAD);
            }
            (_, None) => {
                let g = self.grants.get(&envelope.device).ok_or(AUTH)?;
                if g.id != envelope.grant || g.expires <= at {
                    return Err(AUTH);
                }
                let d = Device::by_id(&self.store.db, &envelope.device)?;
                if d.state != "active" {
                    return Err(AUTH);
                }
                d.key
            }
        };
        proof.verify(&public_key, &data)?;
        if self.nonces.len() >= 50_000 {
            return Err(LIMITED);
        }
        let key = (public_key, envelope.nonce.clone());
        if self.nonces.contains_key(&key) {
            return Err(AUTH);
        }
        self.nonces.insert(key, at + 65);
        Ok(envelope)
    }

    pub fn enroll(
        &mut self,
        proof: &Proof,
        account: &Account,
        bearer: &str,
        at: i64,
    ) -> Result<Value> {
        let cmd = self.verify(proof, Some(bearer), at)?.command;
        let Command::Enroll {
            public_key,
            name,
            remember_hash,
            until_revoked,
            ..
        } = cmd
        else {
            return Err(BAD);
        };
        if name.trim().is_empty() || name.len() > 80 || name.chars().any(char::is_control) {
            return Err(BAD);
        }
        if let Some(digest) = &remember_hash {
            exact::<32>(digest)?;
        }
        let personal = account.device_key.is_some();
        if account.expires <= at
            || (until_revoked && (!personal || remember_hash.is_none()))
            || account
                .device_key
                .as_ref()
                .is_some_and(|k| k != &public_key)
        {
            return Err(AUTH);
        }
        let db = &mut self.store.db;
        let existing = db
            .query_row(
                "SELECT id,user_id,public_key,name,state,paused FROM devices WHERE public_key=?",
                [&public_key],
                Device::row,
            )
            .optional()?;
        let device = match existing {
            Some(d) if d.state != "revoked" && d.user == account.id => d,
            Some(_) => return Err(DENIED),
            None => {
                let count: i64 = db.query_row(
                    "SELECT count(*) FROM devices WHERE user_id=? AND state!='revoked'",
                    [&account.id],
                    |r| r.get(0),
                )?;
                if count >= 32 {
                    return Err(LIMITED);
                }
                let tx = db.transaction()?;
                let first = tx.execute(
                    "UPDATE users SET bootstrap=0 WHERE id=? AND bootstrap=1 AND disabled=0",
                    [&account.id],
                )? == 1;
                let state = if first || personal {
                    "active"
                } else {
                    "pending"
                };
                let id = random::<18>()?;
                tx.execute(
                    "INSERT INTO devices(id,user_id,public_key,name,state) VALUES(?,?,?,?,?)",
                    params![id, account.id, public_key, name, state],
                )?;
                let event = if first {
                    "first_device"
                } else if personal {
                    "personal_device"
                } else {
                    "pending"
                };
                audit(&tx, at, event, &id)?;
                tx.commit()?;
                Device::by_id(db, &id)?
            }
        };
        if device.state == "pending" && !personal {
            return Ok(json!({"state":"pending","device":device.id}));
        }
        if remember_hash.is_some() && device.paused {
            return Err(DENIED);
        }
        // A new password sign-in supersedes any previous remembered login
        // for this key, even when persistence was not selected this time.
        let tx = self.store.db.transaction()?;
        // This exact key may have a pending request from an older client.
        // A revoked record never reaches this branch. Keep pauses intact.
        if device.state == "pending" {
            if tx.execute(
                "UPDATE devices SET state='active' WHERE id=? AND user_id=? AND state='pending'",
                params![device.id, account.id],
            )? != 1
            {
                return Err(DENIED);
            }
            audit(&tx, at, "personal_device", &device.id)?;
        }
        tx.execute(
            "DELETE FROM remembered_devices WHERE device=? OR expires<=?",
            params![device.id, at],
        )?;
        let renew_until = if let Some(digest) = remember_hash {
            let end = if until_revoked {
                UNTIL_REVOKED
            } else {
                at + REMEMBER_LIMIT
            };
            tx.execute(
                "INSERT INTO remembered_devices(device,digest,issued,expires) VALUES(?,?,?,?)",
                params![device.id, digest, at, end],
            )?;
            audit(&tx, at, "remembered", &device.id)?;
            end
        } else {
            at + RENEWAL_LIMIT
        };
        tx.commit()?;
        if personal {
            self.accounts.remove(&hash(bearer));
        }
        self.end_for(&device.id, at)?;
        self.issue(&device, at, renew_until)
    }

    /// Refresh only an existing active device. No account login token,
    /// enrollment, grant expansion, approval or automatic peer connection.
    pub fn resume(&mut self, proof: &Proof, bearer: &str, at: i64) -> Result<Value> {
        exact::<32>(bearer.strip_prefix("r1.").ok_or(AUTH)?).map_err(|_| AUTH)?;
        let digest = hash(bearer);
        let (id, expires): (String, i64) = self
            .store
            .db
            .query_row(
                "SELECT d.id,r.expires FROM remembered_devices r
             JOIN devices d ON d.id=r.device JOIN users u ON u.id=d.user_id
             WHERE r.digest=? AND r.issued<=? AND r.expires>? AND d.state='active'
             AND d.paused=0 AND u.disabled=0",
                params![digest, at, at],
                |r| Ok((r.get(0)?, r.get(1)?)),
            )
            .optional()?
            .ok_or(AUTH)?;
        let device = Device::by_id(&self.store.db, &id)?;
        let Command::Resume { public_key, .. } = self.verify(proof, Some(bearer), at)?.command
        else {
            return Err(AUTH);
        };
        if device.key != public_key {
            return Err(AUTH);
        }
        self.end_for(&id, at)?;
        audit(&self.store.db, at, "device_login", &id)?;
        self.issue(&device, at, expires)
    }

    fn issue(&mut self, d: &Device, at: i64, renew_until: i64) -> Result<Value> {
        if renew_until <= at {
            return Err(AUTH);
        }
        let id = random::<18>()?;
        let expires = (at + GRANT_TTL).min(renew_until);
        // A download pass is short-lived and separate from the device
        // authorization exchanged between peers. Never put it in that proof.
        let download = zeroize::Zeroizing::new(random::<32>()?);
        let proof = self.store.issuer.sign(json!({
            "v":1,"kind":"device","instance":self.store.issuer.id,"user":d.user,
            "device":d.id,"public_key":d.key,"grant":id,"issued":at,"expires":expires,
            "renew_until":renew_until
        }))?;
        let reply = json!({"state":"active","device":d.id,"grant":id,"expires":expires,
            "download":download.as_str(),
            "renew_until":renew_until,"authorization":proof});
        self.grants.insert(
            d.id.clone(),
            Grant {
                id,
                release_digest: hash(download.as_bytes()),
                proof,
                expires,
                renew_until,
                seen: at,
            },
        );
        Ok(reply)
    }

    pub fn allow_download(&self, pass: &str, at: i64) -> Result<()> {
        let (id, secret) = pass.split_once('.').ok_or(AUTH)?;
        if id.len() != 24 || secret.len() != 43 {
            return Err(AUTH);
        }
        let grant = self.grants.get(id).ok_or(AUTH)?;
        if grant.expires <= at || !matches_hash(secret, &grant.release_digest) {
            return Err(AUTH);
        }
        let device = Device::by_id(&self.store.db, id)?;
        if device.state != "active" || device.paused {
            return Err(DENIED);
        }
        Ok(())
    }
    pub fn revoke(&mut self, id: &str, owner: Option<&str>, at: i64) -> Result<()> {
        let d = Device::by_id(&self.store.db, id)?;
        if owner.is_some_and(|user| user != d.user) {
            return Err(DENIED);
        }
        let tx = self.store.db.transaction()?;
        d.revoke(&tx)?;
        audit(&tx, at, "revoked", id)?;
        tx.commit()?;
        self.forget(&d, at)
    }

    fn approve(&mut self, id: &str, actor: &Device, at: i64) -> Result<()> {
        let db = &self.store.db;
        if db.execute(
            "UPDATE devices SET state='active' WHERE id=? AND user_id=? AND state='pending'",
            params![id, actor.user],
        )? != 1
        {
            return Err(DENIED);
        }
        audit(db, at, "approved", id)
    }

    pub fn device(&mut self, proof: Proof, at: i64) -> Result<Value> {
        let env = self.verify(&proof, None, at)?;
        let actor = Device::by_id(&self.store.db, &env.device)?;
        let g = self.grants.get_mut(&env.device).ok_or(AUTH)?;
        g.seen = at;
        let renew_until = g.renew_until;
        match env.command {
            Command::Enroll { .. } | Command::Resume { .. } => return Err(BAD),
            Command::Poll {} => return self.poll(&actor, at),
            Command::Renew {} => return self.issue(&actor, at, renew_until),
            Command::Logoff { forget_login } => {
                if forget_login {
                    self.store
                        .db
                        .execute("DELETE FROM remembered_devices WHERE device=?", [&actor.id])?;
                    audit(&self.store.db, at, "forgot_login", &actor.id)?;
                }
                self.forget(&actor, at)?;
            }
            Command::Approve { device } => self.approve(&device, &actor, at)?,
            Command::Revoke { device } => self.revoke(&device, Some(&actor.user), at)?,
            Command::Pause { paused } => {
                self.store.db.execute(
                    "UPDATE devices SET paused=? WHERE id=?",
                    params![paused, actor.id],
                )?;
                if paused {
                    self.end_for(&actor.id, at)?;
                }
                audit(
                    &self.store.db,
                    at,
                    if paused { "paused" } else { "resumed" },
                    &actor.id,
                )?;
            }
            Command::Trust { viewer, scopes } => self.set_trust(&actor, &viewer, &scopes, at)?,
            Command::Assist { scopes } => return self.assist(&actor, scopes, at),
            Command::CancelAssist {} => self.codes.retain(|_, c| c.host != actor.id),
            Command::Connect {
                host,
                code,
                personal,
                scopes,
                fingerprint,
                key_exchange,
            } => {
                exact::<32>(&key_exchange)?;
                if personal && (code.is_some() || scopes.contains("agent.connect")) {
                    return Err(DENIED);
                }
                return self.connect(
                    &actor,
                    Request {
                        host,
                        code,
                        scopes,
                        fingerprint,
                        proof,
                    },
                    at,
                );
            }
            Command::Accept {
                session,
                scopes,
                fingerprint,
                key_exchange,
            } => {
                exact::<32>(&key_exchange)?;
                return self.accept(&actor, &session, scopes, fingerprint, proof, at);
            }
            Command::End { session } => {
                self.member(&actor.id, &session)?;
                self.close(&session, at, "ended")?;
            }
            Command::Signal {
                session,
                sequence,
                kind,
                data,
            } => self.signal(&actor.id, &session, sequence, &kind, &data, proof)?,
            Command::Ack { session, sequence } => self.ack(&actor.id, &session, sequence)?,
            Command::Relay { session, node } => return self.relay(&actor.id, &session, &node, at),
        }
        Ok(json!({"ok":true}))
    }
}
