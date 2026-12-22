//! Non-authenticating reachability check. Use the same TLS roots, URL
//! restrictions, issuer pin and bounded responses as the session client.
use super::{Http, Instant, Url, exact, hash, json, random};
use std::time::Duration;
use tokio::{net::UdpSocket, time::timeout};

const NETWORK: i32 = -1;
const PIN: i32 = -2;
const DIRECT: i32 = -3;
const NO_REPLY: i32 = -4;

async fn check(origin: &str, pin: &str) -> i32 {
    let Ok(http) = Http::new(origin) else {
        return NETWORK;
    };
    let Ok(info) = http.call("/v1/info", None, None).await else {
        return NETWORK;
    };
    let Ok(key) = exact::<32>(&json!(pin)) else {
        return PIN;
    };
    if info["v"] != 1
        || info["origin"] != origin
        || info["public_key"] != pin
        || info["instance"] != hash(key)
    {
        return PIN;
    }
    // Never follow a server-provided hostname or contact other devices.
    let Some(port @ 1024..=65535) = info["turn_udp_port"].as_u64() else {
        return DIRECT;
    };
    let Ok(url) = Url::parse(origin) else {
        return NETWORK;
    };
    let host = url.host_str().unwrap_or_default().trim_matches(['[', ']']);
    let Ok(mut addresses) = tokio::net::lookup_host((host, port as u16)).await else {
        return NO_REPLY;
    };
    let Some(addr) = addresses.next() else {
        return NO_REPLY;
    };
    let Ok(udp) = UdpSocket::bind(if addr.is_ipv4() {
        "0.0.0.0:0"
    } else {
        "[::]:0"
    })
    .await
    else {
        return NO_REPLY;
    };
    let Ok(nonce) = random::<12>() else {
        return NO_REPLY;
    };
    let mut binding = [0u8; 20];
    binding[1] = 1;
    binding[4..8].copy_from_slice(&0x2112_a442u32.to_be_bytes());
    binding[8..].copy_from_slice(&nonce);
    if udp.connect(addr).await.is_err() {
        return NO_REPLY;
    }
    let start = Instant::now();
    if udp.send(&binding).await.is_err() {
        return NO_REPLY;
    }
    let mut reply = [0u8; 1024];
    let Ok(Ok(size)) = timeout(Duration::from_millis(900), udp.recv(&mut reply)).await else {
        return NO_REPLY;
    };
    if size < 20
        || reply[..2] != [1, 1]
        || reply[4..20] != binding[4..]
        || usize::from(u16::from_be_bytes([reply[2], reply[3]])) + 20 != size
    {
        return NO_REPLY;
    }
    start.elapsed().as_millis().max(1) as i32
}

/// Positive values are measured STUN binding RTT at the configured TURN
/// endpoint. They are not an allocation or a claim about the media route.
///
/// # Safety
/// The caller keeps both UTF-8 buffers readable for the supplied lengths.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn zp_service_health(
    origin: *const u8,
    len: usize,
    pin: *const u8,
    n: usize,
) -> i32 {
    if origin.is_null() || pin.is_null() || !(8..=240).contains(&len) || n != 43 {
        return NETWORK;
    }
    let Ok(origin) = std::str::from_utf8(unsafe { std::slice::from_raw_parts(origin, len) }) else {
        return NETWORK;
    };
    let Ok(pin) = std::str::from_utf8(unsafe { std::slice::from_raw_parts(pin, n) }) else {
        return PIN;
    };
    let Ok(rt) = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
    else {
        return NETWORK;
    };
    let code = rt.block_on(async {
        timeout(Duration::from_millis(2550), check(origin, pin))
            .await
            .unwrap_or(NETWORK)
    });
    rt.shutdown_background();
    code
}
