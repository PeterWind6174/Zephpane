//! Self-hosted v1 account client. It owns the short device grant and the
//! signaling key. A local socket, UI, Agent or relay cannot widen this grant.
//! Server messages are untrusted until the issuer and peer proofs agree.
use base64::{Engine as _, engine::general_purpose::URL_SAFE_NO_PAD as B64};
use ed25519_dalek::{Signature, Signer, SigningKey, VerifyingKey};
use reqwest::{Client, Url, redirect::Policy};
use ring::{aead, agreement, hkdf, rand::SystemRandom};
use serde_json::{Value as J, json};
use sha2::{Digest, Sha256};
use std::{
    sync::{
        Arc,
        atomic::{AtomicBool, AtomicI64, AtomicU64, Ordering},
        mpsc,
    },
    thread,
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};
use zeroize::{Zeroize, Zeroizing};
mod clock;
mod health;
mod release;
mod release_key;
use clock::Lease;

type R<T> = Result<T, &'static str>;
const INVALID: &str = "invalid-proof";
const CLIENT_PREFIX: &[u8] = b"ZP-DEVICE-V1\0";
const SERVER_PREFIX: &[u8] = b"ZP-SERVER-V1\0";
const SCOPES: [&str; 17] = [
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
const STANDARD: u32 = 15;
const AGENTS: u32 = 0x1f0;
const AGENT_CONNECT: u32 = 0x100;

// This flag is part of the signed viewer request. Never derive it from the
// device list, the server's "trusted" hint or an unauthenticated message.
fn personal_intent(request: &J, temporary: bool, requested: u32) -> R<bool> {
    let Some(value) = request.get("personal") else {
        return Ok(false);
    };
    let personal = value.as_bool().ok_or(INVALID)?;
    guard(!personal || (!temporary && requested & AGENT_CONNECT == 0))?;
    Ok(personal)
}
const UNTIL_REVOKED: i64 = 253_402_300_799;
fn permitted_renewal(info: &J, issued: i64, expires: i64, until: i64) -> bool {
    expires <= until
        && (until <= issued.saturating_add(30 * 86400)
            || (info["personal_devices"] == true
                && info["persistent_device"] == true
                && until == UNTIL_REVOKED))
}

const MAX_SDP: usize = 16384 - 28;
const REQUEST_TIMEOUT: Duration = Duration::from_secs(6);

// Opt-in timing only. Use monotonic offsets for durations and never log
// service values, credentials, keys, session IDs or network addresses.
fn timing(host: bool, phase: &'static str) {
    if std::env::var("ZP_TRACE_TIMING").as_deref() != Ok("1") {
        return;
    }
    static START: std::sync::OnceLock<Instant> = std::sync::OnceLock::new();
    let elapsed = START.get_or_init(Instant::now).elapsed().as_millis();
    let side = if host { "host" } else { "viewer" };
    eprintln!("signal_side={side} phase={phase} elapsed_ms={elapsed}");
}

fn guard(condition: bool) -> R<()> {
    condition.then_some(()).ok_or(INVALID)
}
fn string(j: &J) -> R<&str> {
    j.as_str().ok_or(INVALID)
}
fn integer(j: &J) -> R<i64> {
    j.as_i64().ok_or(INVALID)
}
fn array(j: &J) -> R<&[J]> {
    j.as_array().map(Vec::as_slice).ok_or(INVALID)
}
fn b64(v: impl AsRef<[u8]>) -> String {
    B64.encode(v)
}
fn decode(v: &J) -> R<Vec<u8>> {
    B64.decode(string(v)?).map_err(|_| INVALID)
}
fn exact<const N: usize>(v: &J) -> R<[u8; N]> {
    decode(v)?.try_into().map_err(|_| INVALID)
}
fn hash(data: impl AsRef<[u8]>) -> String {
    b64(Sha256::digest(data))
}
fn random<const N: usize>() -> R<[u8; N]> {
    let mut bytes = [0; N];
    getrandom::fill(&mut bytes).map_err(|_| "entropy")?;
    Ok(bytes)
}
fn scopes(mask: u32) -> Vec<&'static str> {
    SCOPES
        .iter()
        .enumerate()
        .filter_map(|(i, s)| (mask & (1 << i) != 0).then_some(*s))
        .collect()
}
fn rights(value: &J) -> R<u32> {
    let mut result = 0;
    for entry in array(value)? {
        let str = string(entry)?;
        let i = SCOPES.iter().position(|&s| s == str).ok_or(INVALID)?;
        guard(result & (1 << i) == 0)?;
        result |= 1 << i;
    }
    guard(result != 0)?;
    Ok(result)
}
// This local receipt is independent of the LAN device key and server hints.
// Both ends derive the same value from verified device grants. A re-enrollment,
// account change, different issuer, swapped role or key rotation changes it.
fn binding(info: &J, user: &J, host: &J, viewer: &J) -> R<String> {
    let mut hash = Sha256::new();
    hash.update(b"ZP-SERVICE-PAIR-V1\0");
    hash.update(exact::<32>(&info["instance"])?);
    hash.update(exact::<18>(user)?);
    for device in [host, viewer] {
        hash.update(exact::<18>(&device["device"])?);
        hash.update(exact::<32>(&device["public_key"])?);
    }
    Ok(format!("{:X}", hash.finalize()))
}

// A display choice or local, saved ceiling can only narrow what the signed
// session will allow. The caller never supplies a replacement grant.
fn limited(mask: u32, cmd: &J) -> R<u32> {
    let Some(request) = cmd.get("limit") else {
        return Ok(mask);
    };
    let value = u32::try_from(integer(request)?).map_err(|_| "scope")?;
    if value >= (1 << SCOPES.len()) || value & mask & 3 == 0 {
        return Err("scope");
    }
    Ok(value & mask)
}

fn now() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs() as i64
}
fn verify(proof: &J, public: &J, domain: &[u8]) -> R<J> {
    let payload = decode(&proof["payload"])?;
    let key = VerifyingKey::from_bytes(&exact(public)?).map_err(|_| INVALID)?;
    let sig = Signature::from_bytes(&exact(&proof["signature"])?);
    key.verify_strict(&[domain, &payload].concat(), &sig)
        .map_err(|_| INVALID)?;
    let data: J = serde_json::from_slice(&payload).map_err(|_| INVALID)?;
    guard(data["v"] == 1)?;
    Ok(data)
}
fn grant(proof: &J, info: &J, kind: &str, at: i64) -> R<J> {
    let data = verify(proof, &info["public_key"], SERVER_PREFIX)?;
    let start = integer(&data["issued"])?;
    let end = integer(&data["expires"])?;
    guard(
        data["kind"] == kind
            && data["instance"] == info["instance"]
            && start > 0
            && start <= at + 5
            && end > at
            && end > start
            && end - start <= 300,
    )?;
    if kind == "device" {
        for id in ["device", "user", "grant"] {
            exact::<18>(&data[id])?;
        }
        exact::<32>(&data["public_key"])?;
    }
    Ok(data)
}
fn peer_command(proof: &J, device: &J, info: &J) -> R<J> {
    let data = verify(proof, &device["public_key"], CLIENT_PREFIX)?;
    guard(
        data["instance"] == info["instance"]
            && data["boot"] == info["boot"]
            && data["device"] == device["device"],
    )?;
    Ok(data["command"].clone())
}

struct Http {
    client: Client,
    origin: String,
}
impl Http {
    fn new(origin: &str) -> R<Self> {
        let url = Url::parse(origin).map_err(|_| "address")?;
        if !(url.origin().ascii_serialization() == origin
            && url.username().is_empty()
            && url.password().is_none()
            && (url.scheme() == "https"
                || (url.scheme() == "http"
                    && matches!(url.host_str(), Some("127.0.0.1" | "[::1]")))))
        {
            return Err("address");
        }
        let mut builder = Client::builder()
            .no_proxy()
            .redirect(Policy::none())
            .timeout(REQUEST_TIMEOUT)
            .connect_timeout(Duration::from_secs(4));
        // Optional enterprise CA, explicitly provisioned by the local operator.
        // Neither an import URL nor a server response can select a trust root.
        if url.scheme() == "https" && std::env::var("ZP_CA_ORIGIN").as_deref() == Ok(origin) {
            let path = std::path::PathBuf::from(std::env::var_os("ZP_CA_FILE").ok_or("address")?);
            let meta = std::fs::metadata(&path).map_err(|_| "address")?;
            if !path.is_absolute() || !meta.is_file() || meta.len() > 65536 {
                return Err("address");
            }
            let pem = std::fs::read(path).map_err(|_| "address")?;
            let ca = reqwest::Certificate::from_pem(&pem).map_err(|_| "address")?;
            builder = builder.add_root_certificate(ca);
        }
        let client = builder.build().map_err(|_| "network")?;
        Ok(Http {
            client,
            origin: origin.to_owned(),
        })
    }
    async fn call(&self, path: &str, body: Option<J>, token: Option<&str>) -> R<J> {
        let url = format!("{}{}", self.origin, path);
        let mut req = if let Some(mut value) = body {
            let request = self.client.post(url).json(&value);
            if let Some(J::String(password)) = value.get_mut("password") {
                password.zeroize();
            }
            request
        } else {
            self.client.get(url)
        };
        if let Some(t) = token {
            req = req.bearer_auth(t);
        }
        let mut reply = req.send().await.map_err(|_| "network")?;
        if !reply.status().is_success() {
            return Err(match reply.status().as_u16() {
                401 => "unauthorized",
                403 => "denied",
                409 => "busy",
                404 => "gone",
                429 => "limited",
                502..=504 => "service-unavailable",
                _ => "request",
            });
        }
        let mut bytes = Zeroizing::new(Vec::new());
        while let Some(chunk) = reply.chunk().await.map_err(|_| "network")? {
            if bytes.len() + chunk.len() > 1024 * 1024 {
                return Err("response-size");
            }
            bytes.extend_from_slice(&chunk);
        }
        serde_json::from_slice(&bytes).map_err(|_| "response")
    }
}

struct Signals {
    send: aead::LessSafeKey,
    receive: aead::LessSafeKey,
    sid: J,
    seen: bool,
    sent: bool,
}
impl Signals {
    fn new(
        pair: agreement::EphemeralPrivateKey,
        other: &J,
        sid: &J,
        instance: &J,
        local: &J,
        peer: &J,
    ) -> R<Self> {
        let key = agreement::UnparsedPublicKey::new(&agreement::X25519, exact::<32>(other)?);
        let salt = hkdf::Salt::new(hkdf::HKDF_SHA256, &exact::<18>(sid)?);
        let secret =
            agreement::agree_ephemeral(pair, &key, |raw| salt.extract(raw)).map_err(|_| INVALID)?;
        let derive = |sender: &J| -> R<aead::LessSafeKey> {
            let info = format!("ZP-SIGNAL-V1\0{}\0{}", string(instance)?, string(sender)?);
            let mut material = Zeroizing::new([0u8; 32]);
            secret
                .expand(&[info.as_bytes()], &aead::AES_256_GCM)
                .map_err(|_| INVALID)?
                .fill(&mut *material)
                .map_err(|_| INVALID)?;
            Ok(aead::LessSafeKey::new(
                aead::UnboundKey::new(&aead::AES_256_GCM, &*material).map_err(|_| INVALID)?,
            ))
        };
        guard(peer != local)?;
        Ok(Self {
            send: derive(local)?,
            receive: derive(peer)?,
            sid: sid.clone(),
            seen: false,
            sent: false,
        })
    }
    fn seal(&mut self, kind: &str, sdp: &[u8]) -> R<J> {
        guard(!self.sent && (1..=MAX_SDP).contains(&sdp.len()))?;
        let mut bytes = sdp.to_vec();
        let iv = random::<12>()?;
        let aad = json!([self.sid, kind, 1]).to_string();
        self.send
            .seal_in_place_append_tag(
                aead::Nonce::assume_unique_for_key(iv),
                aead::Aad::from(aad.as_bytes()),
                &mut bytes,
            )
            .map_err(|_| INVALID)?;
        self.sent = true;
        Ok(
            json!({"op":"signal","session":self.sid,"kind":kind,"sequence":1,"data":b64([iv.as_slice(),&bytes].concat())}),
        )
    }
    fn open(&mut self, kind: &str, cmd: &J) -> R<Vec<u8>> {
        guard(
            !self.seen
                && cmd["op"] == "signal"
                && cmd["session"] == self.sid
                && cmd["kind"] == kind
                && cmd["sequence"] == 1,
        )?;
        let bytes = decode(&cmd["data"])?;
        guard((29..=16384).contains(&bytes.len()))?;
        let (nonce, packet) = bytes.split_at(12);
        let mut packet = packet.to_vec();
        let aad = json!([self.sid, kind, 1]).to_string();
        let clear = self
            .receive
            .open_in_place(
                aead::Nonce::try_assume_unique_for_key(nonce).map_err(|_| INVALID)?,
                aead::Aad::from(aad.as_bytes()),
                &mut packet,
            )
            .map_err(|_| INVALID)?;
        self.seen = true;
        Ok(clear.to_vec())
    }
}

// An approval belongs to the online state the user actually saw. Keep the
// generation inside the two local queues, never in a wire or GUI payload.
type Message = (u64, Vec<u8>);
struct Continuation {
    io: Channels,
    fingerprint: [u8; 32],
    lobby_only: bool,
}
struct Channels {
    releases: release::SharedPass,
    resume: mpsc::Receiver<Continuation>,
    generation: u64,
    out: mpsc::SyncSender<Message>,
    input: mpsc::Receiver<Message>,
    stop: Arc<AtomicBool>,
    forget: Arc<AtomicBool>,
    network_lost: Arc<AtomicBool>,
    valid: Arc<Lease>,
}
impl Channels {
    fn event(&self, kind: u8, body: &[u8]) -> R<()> {
        guard(!body.is_empty() && body.len() < 128 * 1024 && !body.contains(&0))?;
        self.out
            .try_send((self.generation, [&[kind][..], body].concat()))
            .map_err(|_| "backpressure")
    }
    fn state(&self, status: J) -> R<()> {
        self.event(b'J', status.to_string().as_bytes())
    }
}
struct Exchange {
    id: J,
    public: String,
    private: Option<agreement::EphemeralPrivateKey>,
    request: J,
    peer: J,
    rights: u32,
    signals: Option<Signals>,
}
impl Exchange {
    // A named account request can return to the device list if no media
    // ticket was ever accepted. Guest codes, unpinned requests and active
    // sessions keep their terminal path and cannot inherit a fresh login.
    fn pending_for_device(&self) -> bool {
        self.signals.is_none()
            && self.private.is_some()
            && !self.peer.is_null()
            && self.request["code"].is_null()
    }
    fn new() -> R<Self> {
        let private =
            agreement::EphemeralPrivateKey::generate(&agreement::X25519, &SystemRandom::new())
                .map_err(|_| "entropy")?;
        let public = b64(private.compute_public_key().map_err(|_| "entropy")?);
        Ok(Self {
            id: J::Null,
            public,
            private: Some(private),
            request: J::Null,
            peer: J::Null,
            rights: 0,
            signals: None,
        })
    }
}
// Keep only public metadata and local secrets here. Session plaintext never goes
// to the GUI queue. It is consumed directly by the WebRTC adapter.
struct ClientState {
    io: Channels,
    http: Http,
    info: J,
    host: bool,
    identity: SigningKey,
    fingerprint: String,
    device: J,
    remembered: bool,
    session: Option<Exchange>,
    incoming: J,
    node: String,
    mode: String,
    allowed: u32,
    public_status: J,
    previous: J,
}
// Each sign-in has its own secret, independent of the account password and
// of the device signing key. Never copy it into events, ICE or session grants.
fn login_receipt(args: &mut J) -> R<Option<Zeroizing<String>>> {
    let resume = args.get("resume").is_some();
    if !resume && args.get("remember").is_none() {
        return Ok(None);
    }
    if resume {
        guard(args.get("password").is_none() && args.get("remember").is_none())?;
        exact::<18>(&args["device"])?;
    }
    let field = if resume { "resume" } else { "remember" };
    let J::String(token) = args[field].take() else {
        return Err(INVALID);
    };
    let token = Zeroizing::new(token);
    let raw = token.strip_prefix("r1.").ok_or(INVALID)?;
    let bytes = Zeroizing::new(B64.decode(raw).map_err(|_| INVALID)?);
    guard(bytes.len() == 32 && bytes.iter().any(|b| *b != 0))?;
    Ok(Some(token))
}
impl ClientState {
    fn clock(&self) -> R<i64> {
        self.io.valid.clock()
    }
    fn sign(&self, command: J) -> R<J> {
        let mut envelope = json!({"v":1,"instance":self.info["instance"],"boot":self.info["boot"],
       "nonce":b64(random::<18>()?),"at":self.clock()?,"command":command});
        if !self.device.is_null() {
            envelope["device"] = self.device["device"].clone();
            envelope["grant"] = self.device["grant"].clone();
        }
        let bytes = envelope.to_string().into_bytes();
        let sig = self.identity.sign(&[CLIENT_PREFIX, &bytes].concat());
        Ok(json!({"payload":b64(bytes),"signature":b64(sig.to_bytes())}))
    }
    async fn call(&self, cmd: J) -> R<J> {
        self.http
            .call("/v1/device", Some(self.sign(cmd)?), None)
            .await
    }
    fn set_device(&mut self, reply: &J, user: Option<&J>) -> R<()> {
        let proof = grant(&reply["authorization"], &self.info, "device", self.clock()?)?;
        guard(
            proof["public_key"] == b64(self.identity.verifying_key().as_bytes())
                && user.is_none_or(|id| proof["user"] == *id)
                && proof["device"] == reply["device"]
                && proof["grant"] == reply["grant"]
                && proof["expires"] == reply["expires"]
                && (self.device.is_null() || self.device["device"] == proof["device"]),
        )?;
        if self.remembered {
            let until = integer(&proof["renew_until"])?;
            guard(
                reply["renew_until"] == until
                    && permitted_renewal(
                        &self.info,
                        integer(&proof["issued"])?,
                        integer(&proof["expires"])?,
                        until,
                    )
                    && (self.device.is_null() || self.device["renew_until"] == until),
            )?;
        }
        self.io.releases.set(&self.info, reply);
        self.device = proof;
        Ok(())
    }
    async fn login(&mut self, mut args: J) -> R<()> {
        let resume = args.get("resume").is_some();
        let receipt = login_receipt(&mut args)?;
        self.remembered = receipt.is_some();
        let pin = exact::<32>(&args["pin"]).map_err(|_| "pin")?;
        self.info = self.http.call("/v1/info", None, None).await?;
        if self.info["v"] != 1
            || self.info["origin"] != self.http.origin
            || self.info["public_key"] != args["pin"]
            || self.info["instance"] != hash(pin)
        {
            return Err("pin");
        }
        if self.remembered
            && (self.info["remember_seconds"] != 30 * 86400 || self.info["time_proof"] != true)
        {
            return Err("remember-unsupported");
        }
        self.io.valid.synchronize(&self.http, &self.info).await?;
        let public = b64(self.identity.verifying_key().as_bytes());
        if resume {
            let secret = receipt.ok_or(INVALID)?;
            let signed = self.sign(json!({"op":"resume","public_key":public,
                "account":hash(secret.as_bytes())}))?;
            let reg = self
                .http
                .call("/v1/enroll", Some(signed), Some(&secret))
                .await
                .map_err(|e| {
                    if e == "unauthorized" {
                        "login-expired"
                    } else {
                        e
                    }
                })?;
            guard(reg["state"] == "active" && args["device"] == reg["device"])?;
            return self.set_device(&reg, None);
        }
        let remember_hash = receipt.map(|secret| hash(secret.as_bytes()));
        let personal = self.info["personal_devices"] == true;
        let mut credentials = json!({"login":args["login"]});
        credentials["password"] = args["password"].take();
        if personal {
            credentials["device_key"] = json!(public);
        }
        let mut response = self.http.call("/v1/login", Some(credentials), None).await;
        let mut login = response.as_mut().map_err(|e| *e)?.take();
        let token = match login["token"].take() {
            J::String(t) => Zeroizing::new(t),
            _ => return Err(INVALID),
        };
        exact::<18>(&login["user"])?;
        let custom_name = args["device_name"].as_str().map(str::trim).filter(|s| {
            !s.is_empty() && s.len() <= 80 && !s.chars().any(char::is_control)
        });
        let name = custom_name.unwrap_or(if self.host { "Windows" } else { "Mac" });
        let mut pending = J::Null;
        while !self.io.stop.load(Ordering::Acquire) {
            let mut command = json!({"op":"enroll","public_key":public,"account":hash(token.as_bytes()),"name":name});
            if let Some(digest) = &remember_hash {
                command["remember_hash"] = json!(digest);
                if personal && self.info["persistent_device"] == true {
                    command["until_revoked"] = json!(true);
                }
            }
            let signed = self.sign(command)?;
            let reg = self
                .http
                .call("/v1/enroll", Some(signed), Some(&token))
                .await?;
            exact::<18>(&reg["device"])?;
            guard(pending.is_null() || pending == reg["device"])?;
            if reg["state"] == "active" {
                self.set_device(&reg, Some(&login["user"]))?;
                if !personal {
                    let _ = self
                        .http
                        .call("/v1/logout", Some(json!({})), Some(&token))
                        .await;
                }
                return Ok(());
            }
            guard(!personal && reg["state"] == "pending")?;
            if pending.is_null() {
                pending = reg["device"].clone();
                self.io
                    .state(json!({"state":"pending","device":pending,"key":public}))?;
            }
            for _ in 0..20 {
                if self.io.stop.load(Ordering::Acquire) {
                    break;
                }
                thread::sleep(Duration::from_millis(100));
            }
        }
        let _ = self
            .http
            .call("/v1/logout", Some(json!({})), Some(&token))
            .await;
        Err("closed")
    }
    async fn connect(&mut self, cmd: &J) -> R<()> {
        guard(!self.host && self.session.is_none())?;
        let mut x = Exchange::new()?;
        let code = cmd["code"].as_str().unwrap_or_default();
        let mask = if code.is_empty() {
            self.allowed
        } else {
            self.allowed & !AGENTS
        };
        let mask = limited(mask, cmd)?;
        exact::<18>(&cmd["host"])?;
        if let Some(key) = cmd.get("key") {
            exact::<32>(key)?;
            guard(
                code.is_empty()
                    && array(&self.previous["devices"])?.iter().any(|d| {
                        d["device"] == cmd["host"]
                            && d["public_key"] == *key
                            && d["state"] == "active"
                    }),
            )?;
            x.peer = key.clone();
        }
        let mut request = json!({"op":"connect","host":cmd["host"],"key_exchange":x.public,
        "fingerprint":self.fingerprint,"scopes":scopes(mask)});
        if personal_intent(cmd, !code.is_empty(), mask)? {
            guard(self.info["personal_devices"] == true && !x.peer.is_null())?;
            request["personal"] = J::Bool(true);
        }
        if !code.is_empty() {
            request["code"] = json!(code);
        }
        timing(self.host, "send-request");
        let reply = self.call(request.clone()).await?;
        timing(self.host, "request-received");
        exact::<18>(&reply["session"])?;
        x.id = reply["session"].clone();
        x.request = request;
        x.rights = mask;
        self.session = Some(x);
        Ok(())
    }
    async fn accept(&mut self, cmd: &J) -> R<()> {
        guard(
            self.host
                && self.session.is_none()
                && !self.incoming.is_null()
                && cmd["session"] == self.incoming["id"],
        )?;
        let mut x = Exchange::new()?;
        x.id = self.incoming["id"].clone();
        x.request = self.incoming["request"].clone();
        x.peer = self.incoming["public_key"].clone();
        x.rights = limited(rights(&self.incoming["scopes"])? & self.allowed, cmd)?;
        guard(x.rights & 3 != 0)?;
        timing(self.host, "approve");
        self.call(json!({"op":"accept","session":x.id,"key_exchange":x.public,"fingerprint":self.fingerprint,"scopes":scopes(x.rights)})).await?;
        timing(self.host, "approved");
        self.session = Some(x);
        Ok(())
    }
    async fn local(&mut self, mut data: Vec<u8>) -> R<()> {
        if data[0] == b'S' {
            let kind = if self.host { "offer" } else { "answer" };
            let packet = self
                .session
                .as_mut()
                .and_then(|s| s.signals.as_mut())
                .ok_or(INVALID)?
                .seal(kind, &data[1..])?;
            data.zeroize();
            timing(self.host, "publish-description");
            self.call(packet).await?;
            return Ok(());
        }
        let cmd: J = serde_json::from_slice(&data[1..]).map_err(|_| "command")?;
        match string(&cmd["op"])? {
            "connect" => self.connect(&cmd).await,
            "accept" => self.accept(&cmd).await,
            "approve" | "revoke" => {
                let id = &cmd["device"];
                exact::<18>(id)?;
                guard(
                    *id != self.device["device"]
                        && array(&self.previous["devices"])?
                            .iter()
                            .any(|d| d["device"] == *id && d["public_key"] == cmd["key"]),
                )?;
                self.call(json!({"op":cmd["op"],"device":id})).await?;
                Ok(())
            }
            "assist" if self.host && self.session.is_none() => {
                let reply = self
                    .call(json!({"op":"assist","scopes":scopes(self.allowed & !AGENTS)}))
                    .await?;
                self.public_status = json!({"code":reply["code"],"until":reply["expires"]});
                Ok(())
            }
            "cancel_assist" if self.host => {
                self.call(json!({"op":"cancel_assist"})).await?;
                self.public_status = J::Null;
                Ok(())
            }
            "reject"
                if self.host
                    && !self.incoming.is_null()
                    && cmd["session"] == self.incoming["id"] =>
            {
                self.call(json!({"op":"end","session":cmd["session"]}))
                    .await?;
                self.incoming = J::Null;
                Ok(())
            }
            _ => Err("command"),
        }
    }

    async fn session(&mut self, s: &J, nodes: &J) -> R<()> {
        let at = self.clock()?;
        let other = grant(&s["peer"], &self.info, "device", at)?;
        let (host, viewer) = if self.host {
            (&self.device, &other)
        } else {
            (&other, &self.device)
        };
        let sid = &s["id"];
        let temporary = s["temporary"].as_bool().ok_or(INVALID)?;
        exact::<18>(sid)?;
        guard(
            s["host"] == host["device"]
                && s["viewer"] == viewer["device"]
                && s["host"] != s["viewer"]
                && (temporary || host["user"] == viewer["user"]),
        )?;
        let pair = if temporary {
            String::new()
        } else {
            binding(&self.info, &self.device["user"], host, viewer)?
        };
        let request = peer_command(&s["request"], viewer, &self.info)?;
        let requested = rights(&request["scopes"])?;
        let personal = personal_intent(&request, temporary, requested)?;
        let mask = rights(&s["scopes"])?;
        guard(
            request["op"] == "connect"
                && request["host"] == host["device"]
                && !request["code"].is_null() == temporary
                && (!temporary || mask & AGENTS == 0)
                && mask & !requested == 0,
        )?;
        exact::<32>(&request["key_exchange"])?;
        exact::<32>(&request["fingerprint"])?;
        if s["answer"].is_null() {
            guard(s["authorization"].is_null() && array(&s["signals"])?.is_empty())?;
            if self.host {
                // Preserve the intent of the signed request. A server narrowing
                // an expanded request must not turn it into unattended access.
                if self.incoming.is_null() {
                    timing(self.host, "incoming-verified");
                }
                self.incoming = json!({"id":sid,"temporary":temporary,"personal":personal,"device":other["device"],
                    "public_key":other["public_key"],"binding":pair,"scopes":s["scopes"],
                    "requested":requested,"mask":mask,"request":request});
            } else {
                let x = self.session.as_ref().ok_or(INVALID)?;
                guard(x.id == *sid && x.request == request && x.signals.is_none())?;
            }
            return Ok(());
        }
        let answer = peer_command(&s["answer"], host, &self.info)?;
        let ticket = grant(&s["authorization"], &self.info, "session", at)?;
        guard(
            ticket["session"] == *sid
                && ticket["host"] == s["host"]
                && ticket["viewer"] == s["viewer"]
                && ticket["temporary"] == temporary
                && ticket["host_grant"] == host["grant"]
                && ticket["viewer_grant"] == viewer["grant"]
                && integer(&ticket["expires"])?
                    <= integer(&host["expires"])?.min(integer(&viewer["expires"])?)
                && ticket["request_hash"] == hash(string(&s["request"]["payload"])?)
                && ticket["answer_hash"] == hash(string(&s["answer"]["payload"])?)
                && ticket["host_fingerprint"] == answer["fingerprint"]
                && ticket["viewer_fingerprint"] == request["fingerprint"]
                && answer["op"] == "accept"
                && answer["session"] == *sid
                && rights(&ticket["scopes"])? == mask
                && mask & !rights(&answer["scopes"])? == 0,
        )?;
        let (local, peer) = if self.host {
            (&answer, &request)
        } else {
            (&request, &answer)
        };
        let x = self.session.as_mut().ok_or(INVALID)?;
        guard(
            x.id == *sid
                && x.request == request
                && (x.peer.is_null() || x.peer == other["public_key"])
                && local["key_exchange"] == x.public
                && local["fingerprint"] == self.fingerprint
                && mask & !x.rights == 0
                && mask & 3 != 0,
        )?;
        if let Some(private) = x.private.take() {
            x.signals = Some(Signals::new(
                private,
                &peer["key_exchange"],
                sid,
                &self.info["instance"],
                &self.device["device"],
                &other["device"],
            )?);
            x.peer = other["public_key"].clone();
            x.rights = mask;
            self.incoming = J::Null;
            self.public_status = J::Null;
            let mut record = Vec::with_capacity(512);
            let realm = Sha256::digest(format!(
                "ZP-SELFHOST-V1\0{}\0{}",
                string(&self.info["instance"])?,
                string(sid)?
            ));
            // Only fixed-length byte strings and length-checked ASCII fields are
            // exposed through this private in-process interface (never a UI message).
            for bytes in [
                realm.as_slice(),
                &exact::<32>(&other["public_key"])?,
                &exact::<32>(&peer["fingerprint"])?,
            ] {
                for b in bytes {
                    record.extend_from_slice(format!("{b:02X}").as_bytes());
                }
            }
            record.extend_from_slice(
                format!(
                    "\n{mask}\n{}\n{pair}\n{}\n",
                    if personal { 2 } else { u8::from(temporary) },
                    self.mode
                )
                .as_bytes(),
            );
            if let Some(node) = session_node(&self.mode, &self.node, &s["node"], nodes) {
                let resp = self
                    .call(json!({"op":"relay","session":sid,"node":node}))
                    .await?;
                guard(
                    integer(&resp["expires"])? > self.clock()?
                        && (1..=12).contains(&array(&resp["urls"])?.len()),
                )?;
                for part in [&resp["username"], &resp["credential"]]
                    .into_iter()
                    .chain(array(&resp["urls"])?)
                {
                    let field = string(part)?;
                    guard(
                        (1..=512).contains(&field.len())
                            && field.bytes().all(|c| c.is_ascii_graphic()),
                    )?;
                    record.extend_from_slice(field.as_bytes());
                    record.push(b'\n');
                }
            }
            self.io.valid.authorize(integer(&ticket["expires"])?)?;
            timing(self.host, "route-authorized");
            self.io.event(b'R', &record)?;
            record.zeroize();
        } else {
            guard(mask == x.rights)?;
            self.io.valid.authorize(integer(&ticket["expires"])?)?;
        }
        for proof in array(&s["signals"])? {
            let cmd = peer_command(proof, &other, &self.info)?;
            let kind = if self.host { "answer" } else { "offer" };
            let plain = self
                .session
                .as_mut()
                .and_then(|x| x.signals.as_mut())
                .ok_or(INVALID)?
                .open(kind, &cmd)?;
            timing(self.host, "receive-description");
            self.io.event(b'S', &plain)?;
            self.call(json!({"op":"ack","session":sid,"sequence":1}))
                .await?;
        }
        Ok(())
    }
    async fn read_status(&mut self) -> R<J> {
        // Only an already online, idle device may retry this read-only
        // query. Never repeat a login, renewal, decision or signaling write.
        let idle = self.session.is_none() && !self.previous.is_null();
        let mut retries = 0;
        loop {
            match self.call(json!({"op":"poll"})).await {
                Err("network") if idle && retries < 2 => {
                    if retries == 0 {
                        self.io.state(json!({"state":"offline"}))?;
                        self.io.generation = self.io.generation.checked_add(1).ok_or("closed")?;
                        self.previous = J::Null;
                        self.incoming = J::Null;
                    }
                    for _ in 0..20 {
                        tokio::time::sleep(Duration::from_millis(100)).await;
                        if self.io.stop.load(Ordering::Acquire) {
                            return Err("closed");
                        }
                    }
                    if integer(&self.device["expires"])?
                        <= self.clock()? + REQUEST_TIMEOUT.as_secs() as i64
                    {
                        return Err("ended");
                    }
                    retries += 1;
                }
                result => return result,
            }
        }
    }
    async fn poll(&mut self) -> R<()> {
        let at = self.clock()?;
        if self.remembered && integer(&self.device["renew_until"])? <= at {
            return Err("login-expired");
        }
        if integer(&self.device["expires"])? <= at + 60
            && self.device["expires"] != self.device["renew_until"]
        {
            let result = self.call(json!({"op":"renew"})).await?;
            self.set_device(&result, Some(&self.device["user"].clone()))?;
        }
        let state = self.read_status().await?;
        let at = self.clock()?;
        guard(integer(&state["server_time"])?.abs_diff(at) <= 5)?;
        let s = &state["session"];
        let mut request_ended = false;
        if !s.is_null() {
            self.session(s, &state["nodes"]).await?;
        } else {
            if let Some(exchange) = &self.session {
                if self.host
                    || !exchange.pending_for_device()
                    || self.io.valid.active()
                    || integer(&self.device["expires"])? <= at
                {
                    return Err("ended");
                }
                // Drop the unaccepted key exchange and reject commands from
                // the old display generation. Only a new local choice can dial.
                self.session = None;
                self.io.generation = self.io.generation.checked_add(1).ok_or("closed")?;
                request_ended = true;
            }
            self.incoming = J::Null;
        }
        let mut devices = array(&state["devices"])?.to_vec();
        guard(devices.len() <= 128)?;
        // A list entry is only for display. Never honor a remote binding or a
        // server-side "trusted" hint. Recompute it from proofs on attachment.
        for device in &mut devices {
            let (host, viewer) = if self.host {
                (&self.device, &*device)
            } else {
                (&*device, &self.device)
            };
            device["binding"] = J::String(binding(&self.info, &self.device["user"], host, viewer)?);
        }
        // The server consumes outstanding codes on admission to the queue,
        // even if the host subsequently rejects the request. Older instances
        // omit assist_active, so also invalidate on any observed session.
        if !s.is_null()
            || state["assist_active"].as_bool() == Some(false)
            || self.public_status["until"]
                .as_i64()
                .is_some_and(|t| t <= at)
        {
            self.public_status = J::Null;
        }
        let mut incoming = self.incoming.clone();
        if let Some(obj) = incoming.as_object_mut() {
            obj.remove("request");
        }
        let phase = if !s["authorization"].is_null() {
            "bound"
        } else if !s.is_null() {
            "request"
        } else {
            "online"
        };
        let mut status = json!({"state":phase,"device":self.device["device"],"key":self.device["public_key"],
      "personalDevices":self.info["personal_devices"] == true,
      "incoming":incoming,"devices":devices,"nodes":state["nodes"],"assist":self.public_status});
        if phase == "online" {
            status["relayState"] = json!(relay_state(&self.mode, &self.node, &state["nodes"]));
        }
        if self.remembered {
            status["loginUntil"] = self.device["renew_until"].clone();
            status["persistentLogin"] = json!(self.device["renew_until"] == UNTIL_REVOKED);
        }
        if request_ended || self.previous != status {
            let mut event = status.clone();
            if request_ended {
                event["requestEnded"] = J::Bool(true);
            }
            self.io.state(event)?;
            self.previous = status;
        }
        Ok(())
    }
    async fn online(&mut self) -> R<()> {
        let mut next = Instant::now();
        let mut interrupted = false;
        while !self.io.stop.load(Ordering::Acquire) {
            if Instant::now() >= next {
                let r = self.poll().await;
                match r {
                    Err("network") if self.io.valid.active() => {
                        self.io.network_lost.store(true, Ordering::Release);
                        if !interrupted {
                            self.io.state(json!({"state":"offline"}))?;
                            interrupted = true;
                        }
                        next = Instant::now() + Duration::from_secs(2);
                    }
                    Err(err) => return Err(err),
                    Ok(()) => {
                        if interrupted {
                            self.io.network_lost.store(false, Ordering::Release);
                            self.io.state(self.previous.clone())?;
                            interrupted = false;
                        }
                        let opening = self
                            .session
                            .as_ref()
                            .is_some_and(|x| x.signals.as_ref().is_none_or(|s| !s.seen));
                        // Short polling is limited to the signed handshake.
                        // An idle viewer doesn't need the host's responsiveness.
                        // Keep active-session lease refreshes unchanged.
                        next = Instant::now()
                            + Duration::from_millis(if opening {
                                110
                            } else if self.session.is_some() {
                                2400
                            } else if self.host {
                                700
                            } else {
                                1300
                            });
                    }
                }
            }
            match self.io.input.recv_timeout(Duration::from_millis(40)) {
                Ok((generation, mut data)) => {
                    if generation != self.io.generation {
                        data.zeroize();
                        continue;
                    }
                    let action = data[0] == b'J';
                    match self.local(data).await {
                        Err(code @ ("busy" | "denied" | "command" | "gone" | "limited"))
                            if action =>
                        {
                            self.io
                                .state(json!({"state":"action-error","reason":code}))?;
                        }
                        result => result?,
                    }
                    next = Instant::now();
                }
                Err(mpsc::RecvTimeoutError::Disconnected) => break,
                Err(mpsc::RecvTimeoutError::Timeout) => {}
            }
        }
        Ok(())
    }
}

pub struct Service {
    releases: release::SharedPass,
    resume: mpsc::SyncSender<Continuation>,
    valid: Arc<Lease>,
    stop: Arc<AtomicBool>,
    forget: Arc<AtomicBool>,
    network_lost: Arc<AtomicBool>,
    admitted: AtomicBool,
    displayed: AtomicU64,
    input: mpsc::SyncSender<Message>,
    output: mpsc::Receiver<Message>,
}
impl Service {
    fn channels(valid: Arc<Lease>) -> (Self, Channels) {
        let (out, output) = mpsc::sync_channel(24);
        let (tx, input) = mpsc::sync_channel(16);
        let (resume, next) = mpsc::sync_channel(1);
        let stop = Arc::new(AtomicBool::new(false));
        let forget = Arc::new(AtomicBool::new(false));
        let network_lost = Arc::new(AtomicBool::new(false));
        let io = Channels {
            releases: release::SharedPass::default(),
            resume: next,
            generation: 0,
            out,
            input,
            stop: stop.clone(),
            forget: forget.clone(),
            network_lost: network_lost.clone(),
            valid: valid.clone(),
        };
        (
            Self {
                releases: io.releases.clone(),
                resume,
                valid,
                stop,
                forget,
                network_lost,
                admitted: AtomicBool::new(false),
                displayed: AtomicU64::new(0),
                input: tx,
                output,
            },
            io,
        )
    }
}
impl Drop for Service {
    fn drop(&mut self) {
        if !self.stop.swap(true, Ordering::AcqRel) {
            self.valid.close();
        }
    }
}
// A listing is a capacity hint, never proof that a network path works.
// Use the in-memory selection for this login, not a saved profile.
// Evaluate availability for this session only. Do not carry a full or
// disabled relay into a new connection. A peer's reservation still counts
// when it is the last slot, in which case the public list omits it.
fn session_node<'a>(mode: &str, node: &'a str, reserved: &'a J, nodes: &'a J) -> Option<&'a str> {
    match mode {
        "direct" => None,
        "relay" => Some(node),
        _ => reserved
            .as_str()
            .into_iter()
            .chain(nodes.as_array().into_iter().flatten().filter_map(J::as_str))
            .find(|id| !id.is_empty() && valid_node(id) && (node.is_empty() || *id == node)),
    }
}

fn relay_state(mode: &str, node: &str, nodes: &J) -> &'static str {
    if mode == "direct" {
        return "direct";
    }
    let Some(nodes) = nodes.as_array() else {
        return "unknown";
    };
    let listed = nodes
        .iter()
        .filter_map(J::as_str)
        .any(|id| !id.is_empty() && valid_node(id) && (node.is_empty() || id == node));
    if listed {
        "listed"
    } else if node.is_empty() {
        "empty"
    } else {
        "missing"
    }
}

fn valid_node(node: &str) -> bool {
    node.len() <= 32
        && node
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || b"_-".contains(&c))
}
fn start(io: Channels, host: bool, secret: SigningKey, fp: [u8; 32], args: J) -> R<()> {
    let node = args["node"].as_str().unwrap_or_default().to_owned();
    let mode = args["mode"].as_str().unwrap_or("direct").to_owned();
    if !valid_node(&node)
        || !(matches!(mode.as_str(), "direct" | "auto" | "relay"))
        || ((mode == "relay") && node.is_empty())
        || ((mode == "direct") && !node.is_empty())
    {
        return Err("route");
    }
    let allowed = match args.get("rights") {
        Some(mask) => u32::try_from(integer(mask)?).map_err(|_| "scope")?,
        None => STANDARD,
    };
    guard(allowed & 3 != 0 && allowed < (1 << SCOPES.len()))?;
    let rt = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
        .map_err(|_| "network")?;
    rt.block_on(async {
        let mut actor = ClientState {
            io,
            http: Http::new(string(&args["origin"])?)?,
            info: J::Null,
            host,
            identity: secret,
            fingerprint: b64(fp),
            device: J::Null,
            remembered: false,
            session: None,
            incoming: J::Null,
            mode,
            node,
            allowed,
            public_status: J::Null,
            previous: J::Null,
        };
        let preferred = actor.node.clone();
        let mut login = actor.login(args).await;
        loop {
            let result = match login {
                Ok(()) => actor.online().await,
                Err(e) => Err(e),
            };
            // Neither an assistance ticket nor an abandoned invitation can
            // be resumed. The *viewer* can separately dispose of either and
            // keep only its own signed login. Never renew a revoked lease.
            let can_return = actor
                .session
                .as_ref()
                .is_some_and(|x| x.signals.is_some() && x.request["code"].is_null())
                && (result.is_ok() || (result == Err("ended") && actor.io.valid.active()));
            let can_list = !actor.host
                && !actor.device.is_null()
                && !actor.io.forget.load(Ordering::Acquire)
                && matches!(
                    result,
                    Ok(()) | Err("ended" | "gone" | "network" | "service-unavailable")
                );
            // A closed lease can be observed before the final queue event,
            // including when the queue is full. Only classify transport loss;
            // an explicit denial/end must never trigger another request.
            actor.io.network_lost.store(
                matches!(result, Err("network" | "service-unavailable")),
                Ordering::Release,
            );
            actor.io.valid.close();
            if let Err(e) = result {
                let _ = actor.io.event(b'E', e.as_bytes());
            }
            if !can_return && !can_list {
                break;
            }
            // The *local* owner must tear down its peer and explicitly request
            // another session. A remote packet cannot produce a continuation.
            let Ok(next) = actor.io.resume.recv_timeout(Duration::from_secs(12)) else {
                break;
            };
            if !(if next.lobby_only {
                can_list
            } else {
                can_return
            }) {
                break;
            }
            let old_id = actor.session.take().map(|s| s.id);
            actor.io = next.io;
            actor.incoming = J::Null;
            actor.previous = J::Null;
            actor.public_status = J::Null;
            actor.node.clone_from(&preferred);
            login = async {
                let fp = b64(next.fingerprint);
                guard(fp != actor.fingerprint)?;
                actor.fingerprint = fp;
                guard(integer(&actor.device["expires"])? > actor.clock()?)?;
                let Some(id) = old_id else { return Ok(()) };
                // Only the old session is ended. A new invitation, if one
                // arrived meanwhile, will be independently checked on poll.
                match actor.call(json!({"op":"end","session":id})).await {
                    Ok(_) | Err("gone") => Ok(()),
                    Err(e) => Err(e),
                }
            }
            .await;
        }
        if !actor.device.is_null() {
            let mut command = json!({"op":"logoff"});
            if actor.remembered && actor.io.forget.load(Ordering::Acquire) {
                command["forget_login"] = J::Bool(true);
            }
            let _ = actor.call(command).await;
        }
        Ok(())
    })
}
/// # Safety
/// Caller passes two initialized 32 byte arrays and a non-null JSON buffer
/// readable for length bytes. Nothing is borrowed after this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn zp_service_new(
    host: bool,
    seed: &[u8; 32],
    fp: &[u8; 32],
    json: *const u8,
    length: usize,
) -> *mut Service {
    if json.is_null() || !(2..=8192).contains(&length) || seed == &[0; 32] || fp == &[0; 32] {
        return std::ptr::null_mut();
    }
    let Ok(args) = serde_json::from_slice(unsafe { std::slice::from_raw_parts(json, length) })
    else {
        return std::ptr::null_mut();
    };
    let fp = *fp;
    let key = SigningKey::from_bytes(seed);
    let (service, io) = Service::channels(Arc::new(Lease::new()));
    let out = io.out.clone();
    if thread::Builder::new()
        .name("account".into())
        .spawn(move || {
            if let Err(e) = start(io, host, key, fp, args) {
                let _ = out.try_send((0, [b"E", e.as_bytes()].concat()));
            }
        })
        .is_err()
    {
        return std::ptr::null_mut();
    }
    Box::into_raw(Box::new(service))
}

/// Transfer one still-signed login to fresh queues after the caller has
/// disposed of its old peer. The caller must free both handles independently.
/// No SDP, session permissions, media certificate or pending command carries over.
#[unsafe(no_mangle)]
pub extern "C" fn zp_service_next(broker: &Service, fp: &[u8; 32]) -> *mut Service {
    fresh_channels(broker, fp, false)
}
/// Abandon a viewer request. The actor checks its signed device lease,
/// forgets the exchange and polls the server afresh before accepting actions.
#[unsafe(no_mangle)]
pub extern "C" fn zp_service_lobby(broker: &Service, fp: &[u8; 32]) -> *mut Service {
    fresh_channels(broker, fp, true)
}
fn fresh_channels(broker: &Service, fp: &[u8; 32], lobby_only: bool) -> *mut Service {
    if fp == &[0; 32]
        || (!lobby_only && !broker.admitted.load(Ordering::Acquire))
        || broker.stop.load(Ordering::Acquire)
    {
        return std::ptr::null_mut();
    }
    let Ok(clock) = broker.valid.next_session() else {
        return std::ptr::null_mut();
    };
    let (mut service, mut io) = Service::channels(Arc::new(clock));
    io.releases = broker.releases.clone();
    service.releases = broker.releases.clone();
    if broker
        .resume
        .try_send(Continuation {
            io,
            fingerprint: *fp,
            lobby_only,
        })
        .is_err()
    {
        return std::ptr::null_mut();
    }
    broker.stop.store(true, Ordering::Release);
    Box::into_raw(Box::new(service))
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_service_free(_broker: Box<Service>) {}
/// Explicit sign-out. Ordinary process exit leaves an opted-in receipt
/// usable. Destroy the local receipt even when the server is unreachable.
#[unsafe(no_mangle)]
pub extern "C" fn zp_service_forget_login(broker: &Service) {
    broker.forget.store(true, Ordering::Release);
    broker.stop.store(true, Ordering::Release);
    broker.valid.close();
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_service_valid(broker: &Service) -> bool {
    !broker.stop.load(Ordering::Acquire) && broker.valid.active()
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_service_network_lost(broker: &Service) -> bool {
    !broker.stop.load(Ordering::Acquire)
        && !broker.valid.active()
        && broker.network_lost.load(Ordering::Acquire)
}
/// # Safety
/// Caller serializes all operations and supplies an initialized buffer of length bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn zp_service_command(
    broker: &Service,
    sdp: bool,
    ptr: *const u8,
    length: usize,
) -> bool {
    if ptr.is_null() || !(1..=MAX_SDP).contains(&length) || (sdp && !zp_service_valid(broker)) {
        return false;
    }
    let bytes = unsafe { std::slice::from_raw_parts(ptr, length) };
    if bytes.contains(&0) {
        return false;
    }
    let prefix = if sdp { b"S" } else { b"J" };
    broker
        .input
        .try_send((
            broker.displayed.load(Ordering::Acquire),
            [prefix.as_slice(), bytes].concat(),
        ))
        .is_ok()
}
/// # Safety
/// Caller owns a writable buffer of capacity bytes, and calls from a single thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn zp_service_poll(broker: &Service, ptr: *mut u8, capacity: usize) -> i32 {
    match broker.output.try_recv() {
        Err(mpsc::TryRecvError::Empty) => 0,
        Err(mpsc::TryRecvError::Disconnected) => -1,
        Ok((generation, mut data)) => {
            if ptr.is_null() || data.len() > capacity {
                return -1;
            }
            unsafe {
                std::ptr::copy_nonoverlapping(data.as_ptr(), ptr, data.len());
            }
            let len = data.len() as i32;
            if data[0] == b'R' {
                broker.admitted.store(true, Ordering::Release);
            } else if data[0] == b'J' {
                broker.displayed.store(generation, Ordering::Release);
            }
            data.zeroize();
            len
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn relay_state_respects_live_selection() {
        let listed = json!(["west", "east"]);
        assert_eq!(relay_state("direct", "", &listed), "direct");
        assert_eq!(relay_state("auto", "", &listed), "listed");
        assert_eq!(relay_state("auto", "", &json!([])), "empty");
        assert_eq!(relay_state("relay", "east", &listed), "listed");
        assert_eq!(relay_state("auto", "gone", &listed), "missing");
        assert_eq!(relay_state("relay", "gone", &J::Null), "unknown");
        assert_eq!(session_node("auto", "gone", &J::Null, &listed), None);
        assert_eq!(session_node("auto", "", &J::Null, &listed), Some("west"));
        assert_eq!(
            session_node("auto", "", &json!("east"), &json!([])),
            Some("east")
        );
        assert_eq!(session_node("direct", "", &json!("east"), &listed), None);
        assert_eq!(
            session_node("relay", "east", &J::Null, &J::Null),
            Some("east")
        );
    }

    #[test]
    fn persistent_login_is_opt_in_and_must_match_the_signed_marker() {
        let info = json!({"personal_devices":true, "persistent_device":true});
        let legacy = json!({"personal_devices":true});
        let at = 1_700_000_000;
        assert!(permitted_renewal(&legacy, at, at + 120, at + 30 * 86400));
        assert!(!permitted_renewal(&legacy, at, at + 120, UNTIL_REVOKED));
        assert!(!permitted_renewal(&info, at, at + 120, at + 30 * 86400 + 1));
        assert!(!permitted_renewal(&info, at, at + 120, UNTIL_REVOKED - 1));
        assert!(!permitted_renewal(&info, at, at + 120, at + 119));
        assert!(permitted_renewal(&info, at, at + 120, UNTIL_REVOKED));
    }
    #[test]
    fn saved_login_cannot_be_mixed_with_password_or_enrollment() {
        let id = b64([3; 18]);
        let token = format!("r1.{}", b64([7; 32]));
        let mut args = json!({"resume":token,"device":id});
        assert_eq!(login_receipt(&mut args).unwrap().unwrap().as_str(), token);
        assert!(args["resume"].is_null());
        for mut bad in [
            json!({"resume":token,"device":id,"password":"pass"}),
            json!({"resume":token,"device":id,"remember":token}),
            json!({"resume":token}),
            json!({"resume":token,"device":true}),
            json!({"remember":b64([1;32])}),
            json!({"remember":format!("r1.{}", b64([0;32]))}),
            json!({"remember":format!("r1.{}", b64([1;31]))}),
            json!({"remember":null}),
        ] {
            assert!(login_receipt(&mut bad).is_err());
        }
        assert!(
            login_receipt(&mut json!({"password":"pass"}))
                .unwrap()
                .is_none()
        );
        let (handle, io) = Service::channels(Arc::new(Lease::new()));
        zp_service_forget_login(&handle);
        assert!(io.forget.load(Ordering::Acquire) && io.stop.load(Ordering::Acquire));
        assert!(!zp_service_valid(&handle));
    }
    #[test]
    fn outage_status_is_local_to_one_attempt() {
        let (handle, io) = Service::channels(Arc::new(Lease::new()));
        assert!(!zp_service_network_lost(&handle));
        io.network_lost.store(true, Ordering::Release);
        io.valid.close();
        assert!(zp_service_network_lost(&handle));
        let (fresh, _) = Service::channels(Arc::new(Lease::new()));
        assert!(!zp_service_network_lost(&fresh));
        zp_service_forget_login(&handle);
        assert!(!zp_service_network_lost(&handle));
    }
    #[test]
    fn idle_actions_follow_observed_status_only() {
        let (out, output) = mpsc::sync_channel(3);
        let (input, received) = mpsc::sync_channel(3);
        let broker = Service {
            releases: release::SharedPass::default(),
            resume: mpsc::sync_channel(1).0,
            valid: Arc::new(Lease::new()),
            stop: Arc::new(AtomicBool::new(false)),
            forget: Arc::new(AtomicBool::new(false)),
            network_lost: Arc::new(AtomicBool::new(false)),
            admitted: AtomicBool::new(false),
            displayed: AtomicU64::new(0),
            input,
            output,
        };
        let pending = br#"{"op":"cancel_assist"}"#;
        let send = || {
            assert!(unsafe { zp_service_command(&broker, false, pending.as_ptr(), pending.len()) });
            received.try_recv().unwrap().0
        };
        let mut bytes = [0; 64];
        out.try_send((0, br#"J{"state":"offline"}"#.to_vec()))
            .unwrap();
        out.try_send((1, br#"J{"state":"online"}"#.to_vec()))
            .unwrap();
        assert_eq!(send(), 0);
        assert!(unsafe { zp_service_poll(&broker, bytes.as_mut_ptr(), bytes.len()) } > 0);
        assert_eq!(send(), 0);
        assert!(unsafe { zp_service_poll(&broker, bytes.as_mut_ptr(), bytes.len()) } > 0);
        assert_eq!(send(), 1);
        assert!(!zp_service_valid(&broker));
    }
    #[test]
    fn only_unanswered_pinned_device_requests_can_return_without_a_grant() {
        let mut x = Exchange::new().unwrap();
        x.request = json!({"op":"connect","host":b64([3;18])});
        assert!(!x.pending_for_device());
        x.peer = json!(b64([4; 32]));
        assert!(x.pending_for_device());
        x.request["code"] = json!(b64([5; 12]));
        assert!(!x.pending_for_device());
        x.request["code"] = J::Null;
        x.private = None;
        assert!(!x.pending_for_device());
    }
    #[test]
    fn receipts_are_scoped_to_the_account_and_both_device_identities() {
        let info = json!({"instance":b64([7;32])});
        let user = json!(b64([9; 18]));
        let host = json!({"device":b64([1;18]),"public_key":b64([2;32])});
        let mut viewer = json!({"device":b64([3;18]),"public_key":b64([4;32])});
        let expected = binding(&info, &user, &host, &viewer).unwrap();
        assert_eq!(expected.len(), 64);
        assert_ne!(expected, binding(&info, &user, &viewer, &host).unwrap());
        assert_ne!(
            expected,
            binding(&json!({"instance":b64([8;32])}), &user, &host, &viewer).unwrap()
        );
        assert_ne!(
            expected,
            binding(&info, &json!(b64([8; 18])), &host, &viewer).unwrap()
        );
        viewer["grant"] = json!(b64([2; 18]));
        viewer["binding"] = json!("untrusted");
        assert_eq!(expected, binding(&info, &user, &host, &viewer).unwrap());
        viewer["device"] = json!(b64([5; 18]));
        assert_ne!(expected, binding(&info, &user, &host, &viewer).unwrap());
        viewer["device"] = json!(b64([3; 18]));
        viewer["public_key"] = json!(b64([6; 32]));
        assert_ne!(expected, binding(&info, &user, &host, &viewer).unwrap());
        viewer["public_key"] = json!(b64([6; 31]));
        assert!(binding(&info, &user, &host, &viewer).is_err());
    }
    #[test]
    fn personal_requests_cannot_mix_assistance_and_agent_handoffs() {
        let direct = json!({"personal":true});
        assert!(personal_intent(&direct, false, STANDARD).unwrap());
        assert!(!personal_intent(&json!({"trusted":true}), false, STANDARD).unwrap());
        assert!(personal_intent(&direct, true, STANDARD).is_err());
        assert!(personal_intent(&direct, false, STANDARD | AGENT_CONNECT).is_err());
        assert!(personal_intent(&json!({"personal":1}), false, STANDARD).is_err());
    }

    #[test]
    fn requested_ceiling_can_only_reduce_a_visual_session() {
        assert_eq!(limited(31, &json!({})).unwrap(), 31);
        assert_eq!(limited(31, &json!({"limit":3})).unwrap(), 3);
        assert_eq!(limited(3, &json!({"limit":31})).unwrap(), 3);
        for limit in [
            json!(-1),
            json!(0),
            json!(2),
            json!(12),
            json!(131073),
            json!("3"),
            J::Null,
        ] {
            assert!(limited(13, &json!({"limit":limit})).is_err());
        }
        let (client, _io) = Service::channels(Arc::new(Lease::new()));
        assert!(zp_service_next(&client, &[1; 32]).is_null());
    }
    #[test]
    fn origin_and_key_separation() {
        for url in [
            "http://192.168.1.4",
            "https://host/path",
            "https://user@host",
            "http://localhost",
            "https://target?key",
            "https://a:b@test",
            "http://127.0.0.1:1/",
            "file:///etc",
        ] {
            assert!(Http::new(url).is_err());
        }
        assert!(Http::new("https://example.invalid").is_ok());
        assert!(Http::new("http://127.0.0.1:43122").is_ok());
        assert!(rights(&json!(["input", "input"])).is_err());
        assert_eq!(rights(&json!(scopes(0x1ffff))).unwrap(), 0x1ffff);
        assert!(rights(&json!(["desktop", "bad"])).is_err());
    }
    #[test]
    fn encrypted_offer_is_directional_one_shot() {
        let a = Exchange::new().unwrap();
        let b = Exchange::new().unwrap();
        let sid = json!(b64([32u8; 18]));
        let server = json!("demo");
        let x = json!("a");
        let y = json!("b");
        let mut sender =
            Signals::new(a.private.unwrap(), &json!(b.public), &sid, &server, &x, &y).unwrap();
        let mut receiver =
            Signals::new(b.private.unwrap(), &json!(a.public), &sid, &server, &y, &x).unwrap();
        let msg = sender.seal("offer", b"sample").unwrap();
        assert!(sender.seal("offer", b"repeat").is_err());
        assert!(sender.open("offer", &msg).is_err());
        assert!(receiver.open("answer", &msg).is_err());
        let mut fake = msg.clone();
        fake["data"] = json!(b64([0u8; 32]));
        assert!(receiver.open("offer", &fake).is_err());
        assert_eq!(receiver.open("offer", &msg).unwrap(), b"sample");
        assert!(receiver.open("offer", &msg).is_err());
    }
}
