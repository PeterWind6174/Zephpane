use super::*;
use crate::{
    auth::Account,
    crypto::{CLIENT_PREFIX, Proof, decode, encode, hash, random},
    service::{GRANT_TTL, HEARTBEAT_TTL, RENEWAL_LIMIT},
    storage::now,
};
use ring::{
    rand::SystemRandom,
    signature::{Ed25519KeyPair, KeyPair},
};
use serde_json::{Value, json};
use std::path::PathBuf;

struct Scratch(PathBuf);

impl Drop for Scratch {
    fn drop(&mut self) {
        std::fs::remove_dir_all(&self.0).expect("clean isolated fixture");
    }
}

fn fixture() -> (Scratch, Service) {
    let path = std::env::temp_dir().join(format!("zp-test-{}", random::<18>().unwrap()));
    let store = Store::create(path.clone(), None).unwrap();
    let service = Service::new(store, "http://127.0.0.1:7474".into(), false, vec![]).unwrap();
    (Scratch(path), service)
}

#[test]
fn signed_time_is_bound_to_boot_and_challenge_without_issuing_a_grant() {
    let (_scratch, mut service) = fixture();
    let before = now().unwrap();
    let info = service.info(before).unwrap();
    assert_eq!(info["time_proof"], true);
    let nonce = random::<32>().unwrap();
    let body = json!({"nonce":nonce}).to_string();
    let answer = service.route("time", "", body.as_bytes()).unwrap();
    let proof: Proof = serde_json::from_value(answer).unwrap();
    let bytes = decode(&proof.payload).unwrap();
    let payload: Value = serde_json::from_slice(&bytes).unwrap();
    ring::signature::UnparsedPublicKey::new(
        &ring::signature::ED25519,
        decode(&service.store.issuer.public_key).unwrap(),
    )
    .verify(
        &[crypto::SERVER_PREFIX, &bytes].concat(),
        &decode(&proof.signature).unwrap(),
    )
    .unwrap();
    let issued = payload["issued"].as_i64().unwrap();
    assert!((before..=now().unwrap()).contains(&issued));
    assert_eq!(
        payload,
        json!({"v":1,"kind":"time","issued":issued,"nonce":nonce,
        "boot":info["boot"],"instance":info["instance"],"origin":info["origin"]})
    );
    for invalid in [
        json!({}),
        json!({"nonce":random::<31>().unwrap()}),
        json!({"nonce":format!("{nonce}=")}),
        json!({"nonce":nonce,"kind":"session"}),
        json!({"nonce":nonce,"issued":0}),
    ] {
        assert!(
            service
                .route("time", "", invalid.to_string().as_bytes())
                .is_err()
        );
    }
    assert!(
        service
            .route("time", "unexpected", body.as_bytes())
            .is_err()
    );
    for _ in 1..120 {
        service.route("time", "", body.as_bytes()).unwrap();
    }
    assert_eq!(
        service.route("time", "", body.as_bytes()).unwrap_err().1,
        "limit"
    );
    assert!(service.login_budget(now().unwrap()).is_ok());
    assert!(
        service.grants.is_empty() && service.accounts.is_empty() && service.sessions.is_empty()
    );
}

struct DeviceKey {
    id: String,
    key: Ed25519KeyPair,
}

fn signed(key: &Ed25519KeyPair, envelope: Value) -> Proof {
    let payload = serde_json::to_vec(&envelope).unwrap();
    Proof {
        payload: encode(&payload),
        signature: encode(key.sign(&[CLIENT_PREFIX, &payload].concat())),
    }
}

impl DeviceKey {
    fn enroll(service: &mut Service, at: i64, account: &Account, approve: Option<&Self>) -> Self {
        let key = Ed25519KeyPair::from_pkcs8(
            Ed25519KeyPair::generate_pkcs8(&SystemRandom::new())
                .unwrap()
                .as_ref(),
        )
        .unwrap();
        let public = encode(key.public_key().as_ref());
        let bearer = random::<32>().unwrap();
        let enroll = |s: &mut Service| {
            let proof = signed(
                &key,
                json!({
                    "v":1,"instance":s.store.issuer.id,"boot":s.boot,
                    "at":at,"nonce":random::<18>().unwrap(),
                    "command":{"op":"enroll","account":hash(&bearer),"public_key":public,"name":"Synthetic"}
                }),
            );
            s.enroll(&proof, account, &bearer, at).unwrap()
        };
        let reply = enroll(service);
        let id = reply["device"].as_str().unwrap().to_owned();
        if let Some(peer) = approve {
            assert_eq!(reply["state"], "pending");
            peer.run(service, at, json!({"op":"approve","device":id}))
                .unwrap();
            assert_eq!(enroll(service)["state"], "active");
        } else {
            assert_eq!(reply["state"], "active");
        }
        Self { id, key }
    }
    fn proof(&self, s: &Service, at: i64, cmd: Value) -> Proof {
        signed(
            &self.key,
            json!({
                "v":1,"instance":s.store.issuer.id,"boot":s.boot,"device":self.id,"grant":s.grants[&self.id].id,
                "at":at,"nonce":random::<18>().unwrap(),"command":cmd,
            }),
        )
    }
    fn run(&self, s: &mut Service, at: i64, cmd: Value) -> Result<Value> {
        let proof = self.proof(s, at, cmd);
        s.expire(at)?;
        s.device(proof, at)
    }
}

fn pair(s: &mut Service, at: i64) -> (DeviceKey, DeviceKey) {
    let id = random::<18>().unwrap();
    s.store
        .db
        .execute("INSERT INTO users(id,login) VALUES(?,'synthetic')", [&id])
        .unwrap();
    let account = Account {
        id,
        login: "synthetic".to_owned(),
        admin: false,
        device_key: None,
        expires: at + 900,
    };
    let host = DeviceKey::enroll(s, at, &account, None);
    let viewer = DeviceKey::enroll(s, at, &account, Some(&host));
    (host, viewer)
}
fn connect(s: &mut Service, at: i64, host: &DeviceKey, viewer: &DeviceKey) -> String {
    let reply = viewer
        .run(
            s,
            at,
            json!({"op":"connect","host":host.id,"scopes":["desktop"],
        "fingerprint":random::<32>().unwrap(),"key_exchange":random::<32>().unwrap()}),
        )
        .unwrap();
    reply["session"].as_str().unwrap().to_owned()
}
fn accept(s: &mut Service, at: i64, host: &DeviceKey, id: &str) {
    host.run(
        s,
        at,
        json!({"op":"accept","session":id,"scopes":["desktop"],
        "fingerprint":random::<32>().unwrap(),"key_exchange":random::<32>().unwrap()}),
    )
    .unwrap();
}

#[test]
fn two_renewals_and_earlier_peer_expiry() {
    let (_scratch, mut service) = fixture();
    let at = now().unwrap();
    let (host, viewer) = pair(&mut service, at);
    let id = connect(&mut service, at, &host, &viewer);
    accept(&mut service, at, &host, &id);
    let old = viewer.proof(&service, at, json!({"op":"poll"}));
    // Advance a synthetic clock, never the host's. Both peers must keep sending signed pulses.
    for dt in (10..=600).step_by(10) {
        let current = at + dt;
        let host_cmd = if dt == 150 || dt == 350 {
            "renew"
        } else {
            "poll"
        };
        let viewer_cmd = if dt == 200 || dt == 400 {
            "renew"
        } else {
            "poll"
        };
        host.run(&mut service, current, json!({"op":host_cmd}))
            .unwrap();
        viewer
            .run(&mut service, current, json!({"op":viewer_cmd}))
            .unwrap();
    }
    assert_eq!(service.grants[&host.id].expires, at + 350 + GRANT_TTL);
    assert_eq!(service.grants[&viewer.id].expires, at + 400 + GRANT_TTL);
    let poll = viewer
        .run(&mut service, at + 600, json!({"op":"poll"}))
        .unwrap();
    let claim: Value = serde_json::from_slice(
        &decode(
            poll["session"]["authorization"]["payload"]
                .as_str()
                .unwrap(),
        )
        .unwrap(),
    )
    .unwrap();
    assert_eq!(claim["expires"], at + 650);
    assert!(service.device(old, at + 600).is_err());
    for dt in [620, 640] {
        host.run(&mut service, at + dt, json!({"op":"poll"}))
            .unwrap();
        viewer
            .run(&mut service, at + dt, json!({"op":"poll"}))
            .unwrap();
    }
    assert!(
        host.run(&mut service, at + 650, json!({"op":"renew"}))
            .is_err()
    );
    assert!(service.sessions.is_empty());
    assert!(
        viewer
            .run(&mut service, at + 650, json!({"op":"poll"}))
            .unwrap()["session"]
            .is_null()
    );
}

#[test]
fn release_pass_expires_and_never_grants_a_peer_access() {
    let (_scratch, mut service) = fixture();
    let at = now().unwrap();
    let (host, viewer) = pair(&mut service, at);
    let reply = host
        .run(&mut service, at + 1, json!({"op":"renew"}))
        .unwrap();
    let secret = reply["download"].as_str().unwrap();
    let bearer = format!("{}.{secret}", host.id);
    assert!(service.allow_download(&bearer, at + 3).is_ok());
    assert!(
        service
            .allow_download(&format!("{}.{secret}", viewer.id), at + 3)
            .is_err()
    );
    assert!(
        service
            .allow_download(&bearer, reply["expires"].as_i64().unwrap())
            .is_err()
    );
    host.run(&mut service, at + 4, json!({"op":"renew"}))
        .unwrap();
    assert!(service.allow_download(&bearer, at + 5).is_err());
}

#[test]
fn rolling_grant_cannot_extend_absolute_login_lifetime() {
    let (_scratch, mut service) = fixture();
    let at = now().unwrap();
    let (host, _) = pair(&mut service, at);
    for dt in (240..RENEWAL_LIMIT).step_by(240) {
        let reply = host
            .run(&mut service, at + dt, json!({"op":"renew"}))
            .unwrap();
        assert_eq!(reply["renew_until"], at + RENEWAL_LIMIT);
    }
    assert_eq!(service.grants[&host.id].expires, at + RENEWAL_LIMIT);
    assert!(
        host.run(&mut service, at + RENEWAL_LIMIT, json!({"op":"renew"}))
            .is_err()
    );
}

fn device_login(
    s: &Service,
    key: &DeviceKey,
    token: &str,
    at: i64,
    digest: Option<String>,
) -> Proof {
    let public = encode(key.key.public_key().as_ref());
    let command = if token.starts_with("r1.") {
        json!({"op":"resume","public_key":public,"account":hash(token)})
    } else {
        json!({"op":"enroll","public_key":public,"account":hash(token),
               "name":"Synthetic","remember_hash":digest})
    };
    signed(
        &key.key,
        json!({"v":1,"instance":s.store.issuer.id,"boot":s.boot,
                           "at":at,"nonce":random::<18>().unwrap(),"command":command}),
    )
}

fn remember(s: &mut Service, key: &DeviceKey, at: i64) -> String {
    let account = Account {
        id: crate::device::Device::by_id(&s.store.db, &key.id)
            .unwrap()
            .user,
        login: "synthetic".into(),
        admin: false,
        device_key: None,
        expires: at + 900,
    };
    let token = random::<32>().unwrap();
    let ticket = format!("r1.{}", random::<32>().unwrap());
    let proof = device_login(s, key, &token, at, Some(hash(&ticket)));
    let reply = s.enroll(&proof, &account, &token, at).unwrap();
    assert_eq!(reply["renew_until"], at + service::REMEMBER_LIMIT);
    assert_eq!(reply["expires"], at + GRANT_TTL);
    assert!(!reply.to_string().contains(&ticket));
    ticket
}

#[test]
fn disabled_account_cannot_finish_an_in_flight_login() {
    let (_scratch, mut s) = fixture();
    let login = "synthetic";
    let password = random::<24>().unwrap();
    s.store
        .db
        .execute(
            "INSERT INTO users(id, login, passhash) VALUES(?,?,?)",
            rusqlite::params![
                random::<18>().unwrap(),
                login,
                crypto::password(&password).unwrap()
            ],
        )
        .unwrap();
    let body = json!({"login":login,"password":password}).to_string();
    let check = s.prepare_credentials("login", body.as_bytes()).unwrap();
    s.store
        .db
        .execute("UPDATE users SET disabled=1 WHERE login=?", [login])
        .unwrap();
    let result = check.evaluate().unwrap();
    assert_eq!(
        s.finish_credentials("login", result).unwrap_err().1,
        "unauthorized"
    );
    assert!(s.accounts.is_empty());
}

#[test]
fn personal_login_binds_a_single_new_key_and_honors_revocation() {
    let (_scratch, mut s) = fixture();
    let at = now().unwrap();
    let (host, viewer) = pair(&mut s, at);
    let password = random::<24>().unwrap();
    s.store
        .db
        .execute(
            "UPDATE users SET passhash=?,admin=1 WHERE login='synthetic'",
            [crypto::password(&password).unwrap()],
        )
        .unwrap();
    let new_key = DeviceKey {
        id: String::new(),
        key: Ed25519KeyPair::from_pkcs8(
            Ed25519KeyPair::generate_pkcs8(&SystemRandom::new())
                .unwrap()
                .as_ref(),
        )
        .unwrap(),
    };
    let login = |s: &mut Service, key: &DeviceKey| {
        let request = json!({"login":"synthetic","password":password,
            "device_key":encode(key.key.public_key().as_ref())});
        let work = s
            .prepare_credentials("login", request.to_string().as_bytes())
            .unwrap();
        let result = s
            .finish_credentials("login", work.evaluate().unwrap())
            .unwrap();
        assert_eq!(result["admin"], false);
        result["token"].as_str().unwrap().to_owned()
    };
    let enroll = |s: &mut Service, key: &DeviceKey, bearer: &str| {
        let proof = device_login(s, key, bearer, now().unwrap(), None);
        s.route("enroll", bearer, &serde_json::to_vec(&proof).unwrap())
    };
    let token = login(&mut s, &new_key);
    assert!(s.authorize(&token, true).is_err());
    assert!(enroll(&mut s, &host, &token).is_err());
    let reply = enroll(&mut s, &new_key, &token).unwrap();
    assert_eq!(reply["state"], "active");
    assert!(enroll(&mut s, &new_key, &token).is_err());
    assert_eq!(s.info(at).unwrap()["personal_devices"], true);
    let roster = host
        .run(&mut s, now().unwrap(), json!({"op":"poll"}))
        .unwrap();
    assert!(
        roster["devices"]
            .as_array()
            .unwrap()
            .iter()
            .any(|d| d["device"] == reply["device"]
                && d["state"] == "active"
                && d["online"] == true)
    );
    s.revoke(&viewer.id, None, at).unwrap();
    let token = login(&mut s, &viewer);
    assert!(enroll(&mut s, &viewer, &token).is_err());
    assert!(!s.grants.contains_key(&viewer.id));
}

#[test]
fn remembered_login_needs_the_enrolled_key_and_live_boot() {
    let (scratch, mut s) = fixture();
    let at = now().unwrap();
    let (host, other) = pair(&mut s, at);
    let ticket = remember(&mut s, &host, at);
    host.run(&mut s, at, json!({"op":"logoff"})).unwrap();
    assert!(!s.online(&host.id, at));
    let old = device_login(&s, &host, &ticket, at, None);
    let instance = s.store.issuer.id.clone();
    drop(s);
    let store = Store::open(scratch.0.clone(), false).unwrap();
    let mut s = Service::new(store, "http://127.0.0.1:7474".into(), false, vec![]).unwrap();
    assert_eq!(s.store.issuer.id, instance);
    assert!(s.resume(&old, &ticket, at).is_err());
    assert!(s.authorize(&ticket, false).is_err());
    let stranger = device_login(&s, &other, &ticket, at, None);
    assert!(s.resume(&stranger, &ticket, at).is_err());
    assert!(s.grants.is_empty());
    let proof = device_login(&s, &host, &ticket, at, None);
    let body = serde_json::to_vec(&proof).unwrap();
    let reply = s.route("enroll", &ticket, &body).unwrap();
    assert_eq!(reply["device"], host.id);
    assert!(s.route("enroll", &ticket, &body).is_err());
    assert!(s.accounts.is_empty() && s.sessions.is_empty());
    assert!(s.online(&host.id, at));
    assert!(!s.online(&other.id, at));
    host.run(&mut s, at, json!({"op":"logoff","forget_login":true}))
        .unwrap();
    let signed = device_login(&s, &host, &ticket, at, None);
    assert!(s.resume(&signed, &ticket, at).is_err());
}

#[test]
fn personal_receipt_requires_both_proofs_and_survives_day_thirty() {
    let (_scratch, mut s) = fixture();
    let at = now().unwrap();
    let (host, other) = pair(&mut s, at);
    let public = encode(host.key.public_key().as_ref());
    let mut account = Account {
        id: crate::device::Device::by_id(&s.store.db, &host.id)
            .unwrap()
            .user,
        login: "synthetic".into(),
        admin: false,
        device_key: None,
        expires: at + 90,
    };
    let ticket = format!("r1.{}", random::<32>().unwrap());
    let login = random::<32>().unwrap();
    let proof = |s: &Service, digest: Option<String>| {
        signed(
            &host.key,
            json!({"v":1,"instance":s.store.issuer.id,"boot":s.boot,
            "at":at,"nonce":random::<18>().unwrap(),
            "command":{"op":"enroll","public_key":public,"account":hash(&login),
            "name":"Synthetic","remember_hash":digest,"until_revoked":true}}),
        )
    };
    let bad = proof(&s, Some(hash(&ticket)));
    assert!(s.enroll(&bad, &account, &login, at).is_err());
    account.device_key = Some(public.clone());
    let missing = proof(&s, None);
    assert!(s.enroll(&missing, &account, &login, at).is_err());
    let enrolled = proof(&s, Some(hash(&ticket)));
    let granted = s.enroll(&enrolled, &account, &login, at).unwrap();
    assert_eq!(granted["renew_until"], service::UNTIL_REVOKED);
    assert_eq!(granted["expires"], at + GRANT_TTL);
    let later = at + 365 * 86400;
    let bad = device_login(&s, &other, &ticket, later, None);
    assert!(s.resume(&bad, &ticket, later).is_err());
    let valid = device_login(&s, &host, &ticket, later, None);
    let renewed = s.resume(&valid, &ticket, later).unwrap();
    assert_eq!(renewed["expires"], later + GRANT_TTL);
    assert_eq!(renewed["renew_until"], service::UNTIL_REVOKED);
    assert!(s.authorize(&ticket, true).is_err());
    host.run(&mut s, later, json!({"op":"pause","paused":true}))
        .unwrap();
    host.run(&mut s, later, json!({"op":"pause","paused":false}))
        .unwrap();
    let rejected = device_login(&s, &host, &ticket, later, None);
    assert!(s.resume(&rejected, &ticket, later).is_err());
}

#[test]
fn remembered_login_rotation_expiry_and_revocation() {
    let (_scratch, mut s) = fixture();
    let at = now().unwrap();
    let (host, _) = pair(&mut s, at);
    let first = remember(&mut s, &host, at);
    let ticket = remember(&mut s, &host, at);
    let resume = |s: &mut Service, secret: &str, when| {
        let proof = device_login(s, &host, secret, when, None);
        s.resume(&proof, secret, when)
    };
    assert!(resume(&mut s, &first, at).is_err());
    let expiry = at + service::REMEMBER_LIMIT;
    assert_eq!(
        resume(&mut s, &ticket, expiry - 2).unwrap()["expires"],
        expiry
    );
    assert!(resume(&mut s, &ticket, expiry).is_err());
    let next = remember(&mut s, &host, expiry);
    host.run(&mut s, expiry, json!({"op":"pause","paused":true}))
        .unwrap();
    assert!(resume(&mut s, &next, expiry).is_err());
    host.run(&mut s, expiry, json!({"op":"pause","paused":false}))
        .unwrap();
    assert!(resume(&mut s, &next, expiry).is_err());
    let next = remember(&mut s, &host, expiry);
    s.store
        .db
        .execute("UPDATE users SET disabled=1", [])
        .unwrap();
    s.store
        .db
        .execute("UPDATE users SET disabled=0", [])
        .unwrap();
    assert!(resume(&mut s, &next, expiry).is_err());
    let next = remember(&mut s, &host, expiry);
    s.revoke(&host.id, None, expiry).unwrap();
    assert!(resume(&mut s, &next, expiry).is_err());
}

#[test]
fn paused_heartbeat_and_unanswered_admission_free_both_slots() {
    let (_scratch, mut service) = fixture();
    let at = now().unwrap();
    let (host, viewer) = pair(&mut service, at);
    let first = connect(&mut service, at, &host, &viewer);
    accept(&mut service, at, &host, &first);
    host.run(&mut service, at + HEARTBEAT_TTL - 1, json!({"op":"poll"}))
        .unwrap();
    assert_eq!(service.sessions.len(), 1);
    service.expire(at + HEARTBEAT_TTL).unwrap();
    assert!(service.sessions.is_empty());
    let second = connect(&mut service, at + HEARTBEAT_TTL, &host, &viewer);
    for dt in [40, 60, 80] {
        host.run(&mut service, at + dt, json!({"op":"poll"}))
            .unwrap();
        viewer
            .run(&mut service, at + dt, json!({"op":"poll"}))
            .unwrap();
    }
    assert!(service.sessions.contains_key(&second));
    service.expire(at + HEARTBEAT_TTL + 60).unwrap();
    assert!(service.sessions.is_empty());
}

#[test]
fn assistance_status_is_private_and_survives_a_missed_request() {
    let (_scratch, mut service) = fixture();
    let at = now().unwrap();
    let (host, viewer) = pair(&mut service, at);
    let code = host
        .run(
            &mut service,
            at,
            json!({"op":"assist","scopes":["desktop"]}),
        )
        .unwrap();
    let poll = |s: &mut Service, device: &DeviceKey| {
        let reply = device.run(s, at, json!({"op":"poll"})).unwrap();
        assert!(!reply.to_string().contains(code["code"].as_str().unwrap()));
        assert!(reply["session"].is_null());
        reply["assist_active"].as_bool().unwrap()
    };
    assert!(poll(&mut service, &host));
    assert!(!poll(&mut service, &viewer));
    let request = || {
        json!({"op":"connect","host":host.id,"code":code["code"],"scopes":["desktop"],
        "fingerprint":random::<32>().unwrap(),"key_exchange":random::<32>().unwrap()})
    };
    let opened = viewer.run(&mut service, at, request()).unwrap();
    viewer
        .run(
            &mut service,
            at,
            json!({"op":"end","session":opened["session"]}),
        )
        .unwrap();
    assert!(!poll(&mut service, &host));
    assert!(viewer.run(&mut service, at, request()).is_err());
    host.run(
        &mut service,
        at,
        json!({"op":"assist","scopes":["desktop"]}),
    )
    .unwrap();
    assert!(poll(&mut service, &host));
    host.run(&mut service, at, json!({"op":"cancel_assist"}))
        .unwrap();
    assert!(!poll(&mut service, &host));
}

#[test]
fn expired_assistance_and_cancelled_code_cannot_be_reused() {
    let (_scratch, mut service) = fixture();
    let at = now().unwrap();
    let (host, viewer) = pair(&mut service, at);
    let code = host
        .run(&mut service, at, json!({"op":"assist","scopes":["input"]}))
        .unwrap();
    host.run(&mut service, at, json!({"op":"cancel_assist"}))
        .unwrap();
    let cmd = |code: &Value| {
        json!({"op":"connect","host":host.id,"code":code["code"],"scopes":["input"],
        "fingerprint":random::<32>().unwrap(),"key_exchange":random::<32>().unwrap()})
    };
    assert!(viewer.run(&mut service, at, cmd(&code)).is_err());
    let code = host
        .run(&mut service, at, json!({"op":"assist","scopes":["input"]}))
        .unwrap();
    for dt in [200, 299] {
        for d in [&host, &viewer] {
            d.run(&mut service, at + dt, json!({"op":"renew"})).unwrap();
        }
    }
    assert!(viewer.run(&mut service, at + 300, cmd(&code)).is_err());
    assert!(service.codes.is_empty());
}

#[test]
fn configured_origin_requires_canonical_https() {
    let addr = "127.0.0.1:7474".parse().unwrap();
    assert!(origin(Some("https://example.invalid:8443".into()), addr).is_ok());
    for invalid in [
        "http://example.invalid",
        "https://example.invalid/path",
        "https://user@example.invalid",
        "https://example.invalid?x=1",
    ] {
        assert!(origin(Some(invalid.to_owned()), addr).is_err());
    }
}

#[test]
fn attempts_limited_and_salted_password_policy() {
    let (_scratch, mut service) = fixture();
    for _ in 0..30 {
        service.login_budget(100).unwrap();
    }
    assert!(service.login_budget(159).is_err());
    assert!(service.login_budget(160).is_ok());
    assert!(crypto::password("四个汉字").is_err());
    assert!(crypto::password("             ").is_err());
}
