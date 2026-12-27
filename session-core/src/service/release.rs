//! A saved service can mirror our releases, but cannot sign code or choose a download URL.
use super::{Http, J, Sha256, b64, exact, hash, integer, json, now, release_key, string, verify};
use sha2::Digest;
use std::sync::{Arc, Mutex};
use std::{ffi::c_void, time::Duration};
use zeroize::Zeroizing;

pub struct ReleasePass {
    origin: String,
    pin: String,
    token: Zeroizing<String>,
}
#[derive(Default, Clone)]
pub(super) struct SharedPass(Arc<Mutex<Option<Arc<ReleasePass>>>>);
impl SharedPass {
    pub(super) fn set(&self, info: &J, reply: &J) {
        if let Ok(mut guard) = self.0.lock() {
            *guard = exact::<32>(&reply["download"]).ok().map(|secret| {
                Arc::new(ReleasePass {
                    origin: info["origin"].as_str().unwrap_or_default().to_owned(),
                    pin: info["public_key"].as_str().unwrap_or_default().to_owned(),
                    token: Zeroizing::new(format!(
                        "{}.{}",
                        reply["device"].as_str().unwrap_or_default(),
                        b64(secret)
                    )),
                })
            });
        }
    }
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_release_pass(broker: &super::Service) -> *const ReleasePass {
    if broker.stop.load(super::Ordering::Acquire) {
        return std::ptr::null();
    }
    broker
        .releases
        .0
        .lock()
        .ok()
        .and_then(|p| p.clone())
        .map_or(std::ptr::null(), Arc::into_raw)
}
/// # Safety
/// Only pass a retained snapshot from zp_release_pass, once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn zp_release_free(pass: *const ReleasePass) {
    if !pass.is_null() {
        drop(unsafe { Arc::from_raw(pass) });
    }
}

const DOMAIN: &[u8] = b"ZP-RELEASE-V1\0";
const NETWORK: i32 = -1;
const PIN: i32 = -2;
const MISSING: i32 = -3;
const INVALID: i32 = -4;
const EXPIRED: i32 = -5;
const CHANGED: i32 = -6;
const DISK: i32 = -7;
const CHECKSUM: i32 = -8;
const CANCEL: i32 = -9;
type Sink = extern "C" fn(*mut c_void, i32, *const u8, usize) -> i32;
type ResultOf<T> = Result<T, i32>;

fn validate(proof: &J, key: &str, timestamp: i64) -> ResultOf<J> {
    let mut data = verify(proof, &json!(key), DOMAIN).map_err(|_| INVALID)?;
    let build = string(&data["build"]).map_err(|_| INVALID)?;
    let notes = string(&data["notes"]).map_err(|_| INVALID)?;
    if build.len() != 19
        || !build.starts_with("phase1-")
        || !build[7..]
            .bytes()
            .all(|c| c.is_ascii_hexdigit() && !c.is_ascii_uppercase())
        || notes.trim().is_empty()
        || notes.len() > 4096
        || notes
            .chars()
            .any(|c| c.is_control() && !matches!(c, '\n' | '\r' | '\t'))
    {
        return Err(INVALID);
    }
    let issued = integer(&data["issued"]).map_err(|_| INVALID)?;
    let expiry = integer(&data["expires"]).map_err(|_| INVALID)?;
    if data.get("protoMin").is_some() || data.get("protoMax").is_some() {
        let first = data["protoMin"].as_u64().ok_or(INVALID)?;
        let last = data["protoMax"].as_u64().ok_or(INVALID)?;
        if first == 0 || first > last || last > 65535 {
            return Err(INVALID);
        }
    }
    if issued < release_key::EARLIEST
        || issued > timestamp + 300
        || expiry <= issued
        || expiry > issued + 90 * 86400
        || timestamp >= expiry
    {
        return Err(EXPIRED);
    }
    for platform in ["windows", "mac"] {
        if !matches!(data[platform]["bytes"].as_u64(), Some(1..=1_073_741_824))
            || exact::<32>(&data[platform]["sha256"]).is_err()
        {
            return Err(INVALID);
        }
    }
    // Bind user approval to all fields, including notes and hashes.
    data["ticket"] = json!(hash(string(&proof["payload"]).map_err(|_| INVALID)?));
    Ok(data)
}

// Keep the same read future while checking for a user cancellation. The
// overall request timeout must not leave a cancelled download waiting for
// a whole response when a laptop changes networks.
async fn read_part<T>(
    future: impl Future<Output = reqwest::Result<T>>,
    write: &mut impl FnMut(i32, &[u8]) -> ResultOf<()>,
) -> ResultOf<T> {
    let mut pending = std::pin::pin!(future);
    for _ in 0..40 {
        match tokio::time::timeout(Duration::from_millis(300), &mut pending).await {
            Ok(result) => return result.map_err(|_| NETWORK),
            Err(_) => write(0, &[])?,
        }
    }
    Err(NETWORK)
}

async fn fetch(
    request: &J,
    key: &str,
    pass: Option<&ReleasePass>,
    mut write: impl FnMut(i32, &[u8]) -> ResultOf<()>,
) -> ResultOf<()> {
    let origin = string(&request["origin"]).map_err(|_| PIN)?;
    let pin = exact::<32>(&request["pin"]).map_err(|_| PIN)?;
    let http = Http::new(origin).map_err(|_| PIN)?;
    let info = http
        .call("/v1/info", None, None)
        .await
        .map_err(|_| NETWORK)?;
    if info["v"] != 1
        || info["origin"] != origin
        || info["instance"] != hash(pin)
        || info["public_key"] != request["pin"]
    {
        return Err(PIN);
    }
    write(0, &[])?;
    let bearer = pass
        .filter(|p| p.origin == origin && p.pin == request["pin"])
        .map(|p| p.token.as_str());
    let proof = http
        .call("/v1/releases/stable.json", None, bearer)
        .await
        .map_err(|e| match e {
            "gone" => MISSING,
            "unauthorized" | "denied" => -15,
            "response" | "response-size" => INVALID,
            _ => NETWORK,
        })?;
    let data = validate(&proof, key, now())?;
    if request["ticket"].is_null() {
        return write(1, data.to_string().as_bytes());
    }
    if data["ticket"] != request["ticket"] {
        return Err(CHANGED);
    }
    let platform = if cfg!(target_os = "windows") {
        "windows"
    } else {
        "mac"
    };
    let build = data["build"].as_str().ok_or(INVALID)?;
    let size = data[platform]["bytes"].as_u64().ok_or(INVALID)?;
    let url = format!("{origin}/v1/releases/{build}/{platform}");
    let mut digest = Sha256::new();
    let mut left = size;
    // Retry only the same read-only object. A short disconnect should not
    // discard most of a large package. Keep one digest and one temporary
    // file. Never append a 200 response to a partial file.
    let deadline = tokio::time::Instant::now() + Duration::from_secs(600);
    for attempt in 0..=2 {
        if attempt != 0 {
            write(3, &[])?;
            for _ in 0..(attempt * 2) {
                tokio::time::sleep(Duration::from_millis(250)).await;
                write(0, &[])?;
            }
        }
        let remaining = deadline.saturating_duration_since(tokio::time::Instant::now());
        if remaining.is_zero() {
            return Err(NETWORK);
        }
        if data["expires"].as_i64().is_none_or(|t| t <= now()) {
            return Err(EXPIRED);
        }
        let offset = size - left;
        let mut req = http
            .client
            .get(&url)
            .timeout(remaining)
            .header("Accept-Encoding", "identity");
        if let Some(token) = bearer {
            req = req.bearer_auth(token);
        }
        if offset != 0 {
            req = req.header("Range", format!("bytes={offset}-"));
        }
        let mut reply = match read_part(req.send(), &mut write).await {
            Err(NETWORK) => continue,
            other => other?,
        };
        match reply.status().as_u16() {
            401 | 403 => return Err(-15),
            502..=504 => continue,
            200 if offset == 0 => {}
            206 if offset != 0 => {
                let range = format!("bytes {offset}-{}/{size}", size - 1);
                if reply
                    .headers()
                    .get("content-range")
                    .and_then(|v| v.to_str().ok())
                    != Some(range.as_str())
                {
                    return Err(CHECKSUM);
                }
            }
            _ => return Err(NETWORK),
        }
        if reply.content_length().is_some_and(|n| n != left) {
            return Err(CHECKSUM);
        }
        loop {
            match read_part(reply.chunk(), &mut write).await {
                Err(NETWORK) if left != 0 => break,
                Ok(None) if left != 0 => break,
                Ok(None) => {
                    if data[platform]["sha256"] != b64(digest.finalize()) {
                        return Err(CHECKSUM);
                    }
                    return write(0, &[]);
                }
                Ok(Some(chunk)) => {
                    left = left.checked_sub(chunk.len() as u64).ok_or(CHECKSUM)?;
                    digest.update(&chunk);
                    write(2, &chunk)?;
                }
                Err(code) => return Err(code),
            }
        }
    }
    Err(NETWORK)
}

/// # Safety
/// UTF-8 buffer and callback context stay live for this blocking call.
/// The caller publishes the temporary file only after a successful return.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn zp_release_fetch(
    input: *const u8,
    len: usize,
    pass: Option<&ReleasePass>,
    context: *mut c_void,
    sink: Option<Sink>,
) -> i32 {
    if input.is_null() || !(1..=2048).contains(&len) {
        return INVALID;
    }
    let Some(sink) = sink else { return INVALID };
    let Ok(request) = serde_json::from_slice(unsafe { std::slice::from_raw_parts(input, len) })
    else {
        return INVALID;
    };
    let Ok(rt) = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
    else {
        return NETWORK;
    };
    let result = rt.block_on(fetch(
        &request,
        release_key::PUBLISHER,
        pass,
        |kind, data| match sink(context, kind, data.as_ptr(), data.len()) {
            1 => Ok(()),
            0 => Err(CANCEL),
            _ => Err(DISK),
        },
    ));
    rt.shutdown_background();
    result.err().unwrap_or(0)
}

#[cfg(test)]
mod tests {
    use super::*;
    use ed25519_dalek::{Signer, SigningKey};
    use std::io::{Read, Write};

    fn signed(key: &SigningKey, body: &J) -> J {
        let raw = body.to_string();
        json!({"payload":b64(&raw), "signature":b64(key.sign(&[DOMAIN,raw.as_bytes()].concat()).to_bytes())})
    }
    #[test]
    fn update_manifest_and_stream() {
        let key = SigningKey::from_bytes(&[7; 32]);
        let public = b64(key.verifying_key().to_bytes());
        let pkg = json!({"bytes":4,"sha256":hash(b"file")});
        let mut data = json!({"v":1,"build":"phase1-010203040506","notes":"文字与滚动",
            "issued":now(), "expires":now()+3600,"mac":pkg, "windows":pkg});
        let mut ranges = data.clone();
        ranges["protoMin"] = json!(2);
        assert_eq!(
            validate(&signed(&key, &ranges), &public, now()),
            Err(INVALID)
        );
        ranges["protoMax"] = json!(1);
        assert_eq!(
            validate(&signed(&key, &ranges), &public, now()),
            Err(INVALID)
        );
        ranges["protoMax"] = json!(3);
        assert!(validate(&signed(&key, &ranges), &public, now()).is_ok());
        let proof = signed(&key, &data);
        let ticket = validate(&proof, &public, now()).unwrap()["ticket"].clone();
        assert_eq!(
            validate(&proof, release_key::PUBLISHER, now()),
            Err(INVALID)
        );
        assert_eq!(validate(&proof, &public, now() + 3601), Err(EXPIRED));
        data["build"] = json!("phase1-../123456789");
        assert_eq!(validate(&signed(&key, &data), &public, now()), Err(INVALID));
        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()
            .unwrap();
        for (contents, expected) in [
            ("file", Ok(())),
            ("fake", Err(CHECKSUM)),
            ("excess", Err(CHECKSUM)),
            ("resumed", Ok(())),
            ("ignored", Err(NETWORK)),
            ("wrong", Err(CHECKSUM)),
            ("cancel", Err(CANCEL)),
        ] {
            let listener = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
            let origin = format!("http://{}", listener.local_addr().unwrap());
            let info =
                json!({"v":1,"origin":origin,"instance":hash([3;32]),"public_key":b64([3;32])});
            let replies = [info.to_string(), proof.to_string(), contents.to_owned()];
            let server = std::thread::spawn(move || {
                for (index, reply) in replies.into_iter().enumerate() {
                    let (mut client, _) = listener.accept().unwrap();
                    let mut buf = [0u8; 1024];
                    let _ = client.read(&mut buf).unwrap();
                    if index == 2 && matches!(contents, "resumed" | "ignored" | "wrong" | "cancel")
                    {
                        write!(
                            client,
                            "HTTP/1.1 200 OK\r\nContent-Length: 4\r\nConnection: close\r\n\r\nfi"
                        )
                        .unwrap();
                        drop(client);
                        if contents == "cancel" {
                            return;
                        }
                        let (mut resumed, _) = listener.accept().unwrap();
                        let n = resumed.read(&mut buf).unwrap();
                        assert!(
                            String::from_utf8_lossy(&buf[..n])
                                .to_lowercase()
                                .contains("range: bytes=2-")
                        );
                        if contents == "ignored" {
                            write!(resumed,"HTTP/1.1 200 OK\r\nContent-Length: 4\r\nConnection: close\r\n\r\nfile").unwrap();
                        } else {
                            let at = if contents == "wrong" { 1 } else { 2 };
                            write!(resumed,"HTTP/1.1 206 Partial Content\r\nContent-Length: 2\r\nContent-Range: bytes {at}-3/4\r\nConnection: close\r\n\r\nle").unwrap();
                        }
                        return;
                    }
                    write!(
                        client,
                        "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}",
                        reply.len(),
                        reply
                    )
                    .unwrap();
                }
            });
            let request = json!({"origin":origin,"pin":b64([3;32]),"ticket":ticket});
            let mut out = vec![];
            let result = rt.block_on(fetch(&request, &public, None, |kind, slice| {
                if kind == 3 && contents == "cancel" {
                    return Err(CANCEL);
                }
                if kind == 2 {
                    out.extend_from_slice(slice);
                }
                Ok(())
            }));
            assert_eq!(result, expected);
            if result.is_ok() {
                assert_eq!(out, b"file");
            } else if matches!(contents, "ignored" | "wrong" | "cancel") {
                assert_eq!(out, b"fi");
            }
            server.join().unwrap();
        }
    }
}
