use crate::{
    crypto::{exact, hash, matches_password, password, random},
    device::Device,
    error::*,
    relay::Limits,
    service::{LOGIN_TTL, Service},
    storage::{audit, list},
};
use rusqlite::{OptionalExtension, params};
use serde::Deserialize;
use serde_json::{Value, json};
use std::fs;

#[derive(Clone)]
pub struct Account {
    pub id: String,
    pub login: String,
    pub admin: bool,
    pub expires: i64,
    pub device_key: Option<String>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Credentials {
    login: String,
    password: String,
    #[serde(default)]
    code: String,
    #[serde(default)]
    device_key: Option<String>,
}

#[derive(Deserialize)]
#[serde(tag = "op", rename_all = "snake_case", deny_unknown_fields)]
pub enum AdminCommand {
    Overview {},
    Invite {},
    CancelInvite { id: String },
    Disable { user: String },
    Reset { user: String },
    EnableOidc { user: String },
    Revoke { device: String },
    End { session: String },
    Node { id: String, limits: Limits },
    Backup {},
    ClearAudit {},
}

fn login_name(input: &str) -> Result<String> {
    let name = input.to_ascii_lowercase();
    if !(3..=48).contains(&name.len())
        || name.starts_with("oidc-")
        || !name
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"._-".contains(&b))
    {
        return Err(BAD);
    }
    Ok(name)
}
fn consume(tx: &rusqlite::Connection, code: &str, account: Option<&str>, at: i64) -> Result<()> {
    let count = tx.execute(
        "DELETE FROM invites WHERE digest=? AND account IS ? AND expires>? AND id!='setup'",
        params![hash(code), account, at],
    )?;
    if count != 1 {
        return Err(AUTH);
    }
    Ok(())
}

impl Service {
    pub fn authorize(&self, bearer: &str, admin: bool) -> Result<Account> {
        let account = self.accounts.get(&hash(bearer)).ok_or(AUTH)?;
        if admin && !account.admin {
            return Err(DENIED);
        }
        Ok(account.clone())
    }

    fn login_session(&mut self, id: String, at: i64) -> Result<Value> {
        self.login_for(id, at, None)
    }

    fn login_for(&mut self, id: String, at: i64, device_key: Option<String>) -> Result<Value> {
        let db = &self.store.db;
        let (login, admin): (String, bool) = db
            .query_row(
                "SELECT login,admin FROM users WHERE id=? AND disabled=0",
                [&id],
                |r| Ok((r.get(0)?, r.get(1)?)),
            )
            .optional()?
            .ok_or(AUTH)?;
        let token = random::<32>()?;
        // A fresh desktop login can only enroll its own signing key. Never
        // turn it into a general admin session, even for the server owner.
        let admin = admin && device_key.is_none();
        let expires = at + if device_key.is_some() { 120 } else { LOGIN_TTL };
        let value = json!({"token":token,"user":id,"login":login,"admin":admin,"expires":expires});
        audit(db, at, "login", &id)?;
        self.accounts.insert(
            hash(token),
            Account {
                id,
                login,
                admin,
                expires,
                device_key,
            },
        );
        Ok(value)
    }

    pub fn credentials(&mut self, endpoint: &str, req: Credentials, at: i64) -> Result<Value> {
        let login = login_name(&req.login)?;
        if let Some(key) = &req.device_key
            && (endpoint != "login" || exact::<32>(key)? == [0; 32])
        {
            return Err(BAD);
        }
        let db = &mut self.store.db;
        match endpoint {
            "login" => {
                let row:Option<(String,String)>=db.query_row(
                    "SELECT id,passhash FROM users WHERE login=? AND disabled=0 AND passhash IS NOT NULL",
                    [&login],|r|Ok((r.get(0)?,r.get(1)?))).optional()?;
                let dummy = "pbkdf2-sha256:600000:00000000000000000000000000000000:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
                if !matches_password(row.as_ref().map_or(dummy, |p| &p.1), &req.password)
                    || row.is_none()
                {
                    audit(db, at, "login_failed", "")?;
                    return Err(AUTH);
                }
                self.login_for(row.ok_or(AUTH)?.0, at, req.device_key)
            }
            "setup" => {
                let tx = db.transaction()?;
                if tx.execute(
                    "DELETE FROM invites WHERE id='setup' AND digest=? AND expires>?",
                    params![hash(req.code), at],
                )? != 1
                {
                    return Err(AUTH);
                }
                let id: String = tx
                    .query_row("SELECT id FROM users WHERE admin=1", [], |r| r.get(0))
                    .optional()?
                    .unwrap_or(random::<18>()?);
                let pass = password(&req.password)?;
                tx.execute("INSERT INTO users(id,login,passhash,admin) VALUES(?,?,?,1)
                    ON CONFLICT(id) DO UPDATE SET login=excluded.login,passhash=excluded.passhash,disabled=0,bootstrap=1",
                    params![id,login,pass]).map_err(|_|BUSY)?;
                audit(&tx, at, "setup_completed", &id)?;
                tx.commit()?;
                let _ = fs::remove_file(self.store.dir.join("setup.key"));
                self.login_session(id, at)
            }
            "register" => {
                let tx = db.transaction()?;
                consume(&tx, &req.code, None, at)?;
                let id = random::<18>()?;
                tx.execute(
                    "INSERT INTO users(id,login,passhash) VALUES(?,?,?)",
                    params![id, login, password(&req.password)?],
                )
                .map_err(|_| BUSY)?;
                audit(&tx, at, "registered", &id)?;
                tx.commit()?;
                self.login_session(id, at)
            }
            "reset" => {
                let tx = db.transaction()?;
                let id: String = tx
                    .query_row(
                        "SELECT id FROM users WHERE login=? AND admin=0 AND provider_key IS NULL",
                        [&login],
                        |r| r.get(0),
                    )
                    .optional()?
                    .ok_or(AUTH)?;
                consume(&tx, &req.code, Some(&id), at)?;
                tx.execute(
                    "UPDATE users SET passhash=?,disabled=0,bootstrap=1 WHERE id=?",
                    params![password(&req.password)?, id],
                )?;
                audit(&tx, at, "password_reset", &id)?;
                tx.commit()?;
                self.login_session(id, at)
            }
            _ => Err(BAD),
        }
    }

    pub fn provider_session(&mut self, provider_key: &str, invite: &str, at: i64) -> Result<Value> {
        let db = &mut self.store.db;
        let id: Option<String> = db
            .query_row(
                "SELECT id FROM users WHERE provider_key=?",
                [provider_key],
                |r| r.get(0),
            )
            .optional()?;
        if let Some(id) = id {
            return self.login_session(id, at);
        }
        let tx = db.transaction()?;
        consume(&tx, invite, None, at)?;
        let id = random::<18>()?;
        let login = format!("oidc-{}", &id[..12]);
        tx.execute(
            "INSERT INTO users(id,login,provider_key) VALUES(?,?,?)",
            params![id, login, provider_key],
        )?;
        audit(&tx, at, "registered", &id)?;
        tx.commit()?;
        self.login_session(id, at)
    }

    fn invitation(&mut self, account: Option<&str>, at: i64) -> Result<Value> {
        let code = random::<24>()?;
        let id = random::<18>()?;
        let expires = at + 900;
        let tx = self.store.db.transaction()?;
        tx.execute(
            "DELETE FROM invites WHERE expires<=? OR account=? ",
            params![at, account],
        )?;
        let count: i64 = tx.query_row("SELECT count(*) FROM invites", [], |r| r.get(0))?;
        if count >= 100 {
            return Err(LIMITED);
        }
        tx.execute(
            "INSERT INTO invites(id,digest,account,expires) VALUES(?,?,?,?)",
            params![id, hash(&code), account, expires],
        )?;
        audit(
            &tx,
            at,
            if account.is_some() {
                "reset_issued"
            } else {
                "invited"
            },
            &id,
        )?;
        tx.commit()?;
        Ok(json!({"id":id,"code":code,"expires":expires}))
    }

    fn disable(&mut self, user: &str, at: i64) -> Result<bool> {
        let db = &self.store.db;
        let oidc: bool = db
            .query_row(
                "SELECT provider_key IS NOT NULL FROM users WHERE id=? AND admin=0",
                [user],
                |r| r.get(0),
            )
            .optional()?
            .ok_or(DENIED)?;
        let devices = Device::for_user(db, user)?;
        let tx = self.store.db.transaction()?;
        tx.execute(
            "UPDATE users SET disabled=1,passhash=NULL,bootstrap=0 WHERE id=?",
            [user],
        )?;
        tx.execute("DELETE FROM invites WHERE account=?", [user])?;
        for device in &devices {
            device.revoke(&tx)?;
        }
        audit(&tx, at, "disabled", user)?;
        tx.commit()?;
        self.accounts.retain(|_, a| a.id != user);
        for device in &devices {
            self.forget(device, at)?;
        }
        Ok(oidc)
    }

    pub fn admin(&mut self, op: AdminCommand, admin: &Account, at: i64) -> Result<Value> {
        match op {
            AdminCommand::Overview {} => return self.overview(admin, at),
            AdminCommand::Invite {} => return self.invitation(None, at),
            AdminCommand::CancelInvite { id } => {
                if self
                    .store
                    .db
                    .execute("DELETE FROM invites WHERE id=? AND id!='setup'", [&id])?
                    != 1
                {
                    return Err(MISSING);
                }
                audit(&self.store.db, at, "invite_cancelled", &id)?;
            }
            AdminCommand::Disable { user } => {
                self.disable(&user, at)?;
            }
            AdminCommand::Reset { user } => {
                let local:bool=self.store.db.query_row("SELECT EXISTS(SELECT 1 FROM users WHERE id=? AND admin=0 AND provider_key IS NULL)",[&user],|r|r.get(0))?;
                if !local {
                    return Err(DENIED);
                }
                self.disable(&user, at)?;
                return self.invitation(Some(&user), at);
            }
            AdminCommand::EnableOidc { user } => {
                if self.store.db.execute("UPDATE users SET disabled=0,bootstrap=1 WHERE id=? AND disabled=1 AND provider_key IS NOT NULL",[&user])?!=1{return Err(DENIED)}
                audit(&self.store.db, at, "enabled", &user)?;
            }
            AdminCommand::Revoke { device } => self.revoke(&device, None, at)?,
            AdminCommand::End { session } => self.close(&session, at, "admin_ended")?,
            AdminCommand::Node { id, limits } => self.configure_node(&id, limits, at)?,
            AdminCommand::Backup {} => {
                if self.last_backup + 60 > at {
                    return Err(LIMITED);
                }
                self.last_backup = at;
                let file = self.store.backup()?;
                audit(&self.store.db, at, "backup", &admin.id)?;
                return Ok(json!({"file":file}));
            }
            AdminCommand::ClearAudit {} => {
                let tx = self.store.db.transaction()?;
                tx.execute("DELETE FROM audit", [])?;
                audit(&tx, at, "audit_cleared", &admin.id)?;
                tx.commit()?;
            }
        }
        Ok(json!({"ok":true}))
    }

    fn overview(&self, admin: &Account, at: i64) -> Result<Value> {
        let db = &self.store.db;
        let users = list(
            db,
            "SELECT id,login,admin,disabled,provider_key IS NOT NULL FROM users ORDER BY login",
            [],
            |r| {
                Ok(json!({
            "id":r.get::<_,String>(0)?,"login":r.get::<_,String>(1)?,"admin":r.get::<_,bool>(2)?,
            "disabled":r.get::<_,bool>(3)?,"oidc":r.get::<_,bool>(4)?}))
            },
        )?;
        let invites = list(
            db,
            "SELECT id,account,expires FROM invites WHERE id!='setup' AND expires>? ORDER BY expires",
            [&at.to_string()],
            |r| {
                Ok(
                    json!({"id":r.get::<_,String>(0)?,"account":r.get::<_,Option<String>>(1)?,"expires":r.get::<_,i64>(2)?}),
                )
            },
        )?;
        let devices = list(
            db,
            "SELECT id,user_id,name,state,paused FROM devices ORDER BY name",
            [],
            |r| {
                let id = r.get::<_, String>(0)?;
                Ok(
                    json!({"id":id,"user":r.get::<_,String>(1)?,"name":r.get::<_,String>(2)?,"state":r.get::<_,String>(3)?,
                "paused":r.get::<_,bool>(4)?,"online":self.online(&id,at)}),
                )
            },
        )?;
        let events = list(
            db,
            "SELECT at,action,object FROM audit ORDER BY id DESC LIMIT 100",
            [],
            |r| {
                Ok(json!({
            "at":r.get::<_,i64>(0)?,"action":r.get::<_,String>(1)?,"object":r.get::<_,String>(2)?}))
            },
        )?;
        let sessions: Vec<_> = self
            .sessions
            .iter()
            .map(|(id, s)| {
                json!({"id":id,"host":s.host,"viewer":s.viewer,
            "active":s.answer.is_some(),"temporary":s.temporary,"opened":s.opened,"node":s.node})
            })
            .collect();
        Ok(
            json!({"users":users,"devices":devices,"sessions":sessions,"invites":invites,"audit":events,
            "nodes":self.node_list(at)?,"login":admin.login,"version":env!("CARGO_PKG_VERSION"),
            "server_time":at,"origin":self.origin,"oidc":self.oidc}),
        )
    }
}
