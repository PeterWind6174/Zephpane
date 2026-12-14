//! Authority for one interactive session. Each source carries a never-reused
//! track number. Every directory change is applied on the endpoint event loop.
mod identity;
mod service;
mod transfer;

use std::collections::HashMap;
use std::ffi::{CStr, c_char};
use std::hash::{BuildHasher, RandomState};
use std::io::{Read, Write};
use std::net::{SocketAddr, TcpListener, TcpStream};
use std::sync::{
    Arc,
    atomic::{AtomicBool, Ordering},
    mpsc,
};
use std::thread;
use std::time::{Duration, Instant};

#[derive(Default)]
pub struct Session {
    epoch: u64,
    active: bool,
    sequence: u64,
    serial: u64,
    sources: HashMap<u64, (u64, u64)>,
}

impl Session {
    fn reset(&mut self, active: bool) -> u64 {
        self.sources.clear();
        self.epoch += 1;
        self.active = active;
        self.epoch
    }
    fn bind(&mut self, id: u64, geometry: u64) -> u64 {
        if !self.active || id == 0 || geometry == 0 {
            return 0;
        }
        if let Some(&(version, track)) = self.sources.get(&id) {
            if version == geometry {
                return track;
            }
            if version > geometry {
                return 0;
            }
        }
        self.serial += 1;
        self.sources.insert(id, (geometry, self.serial));
        self.serial
    }
    // A move within one display changes the screen mapping but not the pixel
    // grid. Only its current publisher may advance the mapping in place.
    fn reposition(&mut self, epoch: u64, id: u64, track: u64, geometry: u64) -> bool {
        if !self.active || epoch != self.epoch || track == 0 || geometry == 0 {
            return false;
        }
        let Some((version, bound)) = self.sources.get_mut(&id) else {
            return false;
        };
        if *bound != track || version.checked_add(1) != Some(geometry) {
            return false;
        }
        *version = geometry;
        true
    }
    fn accept(&mut self, epoch: u64, id: u64, geometry: u64, track: u64, operation: u64) -> bool {
        if !self.active || epoch != self.epoch || operation <= self.sequence {
            return false;
        }
        self.sequence = operation;
        self.sources.get(&id) == Some(&(geometry, track))
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn zp_session() -> Box<Session> {
    // Keep the wire value exactly representable by both JSON implementations.
    Box::new(Session {
        epoch: RandomState::new().hash_one(0_u64) & ((1 << 48) - 1),
        ..Session::default()
    })
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_session_free(_: Box<Session>) {}
#[unsafe(no_mangle)]
pub extern "C" fn zp_reset(s: &mut Session, active: bool) -> u64 {
    s.reset(active)
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_bind(s: &mut Session, id: u64, geometry: u64) -> u64 {
    s.bind(id, geometry)
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_reposition(s: &mut Session, e: u64, id: u64, track: u64, g: u64) -> bool {
    s.reposition(e, id, track, g)
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_remove(s: &mut Session, id: u64) {
    s.sources.remove(&id);
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_accept(s: &mut Session, e: u64, id: u64, g: u64, t: u64, op: u64) -> bool {
    s.accept(e, id, g, t, op)
}

// TCP carries only initial SDP. Bound the wait, memory, and number of
// peers. Consent and subsequent renegotiations belong to the DTLS peer.
const LIMIT: usize = 256 * 1024;
pub struct Signal {
    stop: Arc<AtomicBool>,
    listener: Option<(thread::Thread, mpsc::Receiver<()>)>,
    #[cfg(test)]
    bound: mpsc::Receiver<SocketAddr>,
    tx: mpsc::SyncSender<Vec<u8>>,
    rx: mpsc::Receiver<Result<Vec<u8>, String>>,
}
fn packet(stream: &mut TcpStream, stop: &AtomicBool) -> Result<Vec<u8>, String> {
    fn fill(stream: &mut TcpStream, mut out: &mut [u8], stop: &AtomicBool) -> Result<(), String> {
        let deadline = Instant::now() + Duration::from_secs(45);
        while !out.is_empty() && !stop.load(Ordering::Acquire) && Instant::now() < deadline {
            match stream.read(out) {
                Ok(0) => return Err("peer disconnected".into()),
                Ok(n) => out = &mut out[n..],
                Err(e)
                    if matches!(
                        e.kind(),
                        std::io::ErrorKind::TimedOut | std::io::ErrorKind::WouldBlock
                    ) => {}
                Err(e) => return Err(e.to_string()),
            }
        }
        if out.is_empty() {
            Ok(())
        } else {
            Err("pairing timed out".into())
        }
    }
    let mut header = [0; 4];
    fill(stream, &mut header, stop)?;
    let n = u32::from_be_bytes(header) as usize;
    if n == 0 || n > LIMIT {
        return Err("invalid SDP length".into());
    }
    let mut body = vec![0; n];
    fill(stream, &mut body, stop)?;
    Ok(body)
}
// Only the unattended direct socket uses this gate. Account signaling never
// downgrades to it. In particular, do not bind an ambiguous wildcard.
fn local_address(addr: SocketAddr) -> bool {
    addr.port() != 0
        && match addr.ip() {
            std::net::IpAddr::V4(ip) => ip.is_loopback() || ip.is_private() || ip.is_link_local(),
            std::net::IpAddr::V6(ip) => {
                ip.is_loopback()
                    || ip.is_unique_local()
                    || ip.is_unicast_link_local()
                    || ip
                        .to_ipv4_mapped()
                        .is_some_and(|v| local_address(SocketAddr::new(v.into(), addr.port())))
            }
        }
}
fn exchange(
    host: bool,
    listening: Option<mpsc::Sender<()>>,
    addr: SocketAddr,
    stop: &AtomicBool,
    rx: mpsc::Receiver<Vec<u8>>,
    tx: &mpsc::SyncSender<Result<Vec<u8>, String>>,
    #[cfg(test)] bound: mpsc::Sender<SocketAddr>,
) -> Result<(), String> {
    // The guard drops after the listener, even on bind failure or cancellation.
    // Never make the caller wait for a peer's SDP, socket I/O or a dial timeout.
    let mut stream = if let Some(_guard) = listening {
        let listener = TcpListener::bind(addr).map_err(|e| e.to_string())?;
        listener.set_nonblocking(true).map_err(|e| e.to_string())?;
        #[cfg(test)]
        if let Ok(local) = listener.local_addr() {
            let _ = bound.send(local);
        }
        loop {
            if stop.load(Ordering::Acquire) {
                return Ok(());
            }
            match listener.accept() {
                Ok((s, remote)) if local_address(remote) => break s,
                Ok(_) => continue,
                Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => {
                    thread::park_timeout(Duration::from_millis(40))
                }
                Err(e) => return Err(e.to_string()),
            }
        }
    } else {
        TcpStream::connect_timeout(&addr, Duration::from_secs(8)).map_err(|e| e.to_string())?
    };
    stream
        .set_read_timeout(Some(Duration::from_millis(200)))
        .map_err(|e| e.to_string())?;
    stream
        .set_write_timeout(Some(Duration::from_secs(5)))
        .map_err(|e| e.to_string())?;
    if !host {
        tx.send(Ok(packet(&mut stream, stop)?))
            .map_err(|e| e.to_string())?
    }
    let outgoing = rx
        .recv_timeout(Duration::from_secs(45))
        .map_err(|e| e.to_string())?;
    stream
        .write_all(&(outgoing.len() as u32).to_be_bytes())
        .and_then(|_| stream.write_all(&outgoing))
        .map_err(|e| e.to_string())?;
    if host {
        tx.send(Ok(packet(&mut stream, stop)?))
            .map_err(|e| e.to_string())?
    }
    Ok(())
}
/// # Safety
/// `addr` must point to a live NUL-terminated UTF-8 socket address.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn zp_signal_new(host: bool, addr: *const c_char) -> *mut Signal {
    let input = unsafe { CStr::from_ptr(addr) }.to_string_lossy();
    let (listen, value) = if let Some(v) = input.strip_prefix("listen@") {
        (true, v)
    } else if let Some(v) = input.strip_prefix("dial@") {
        (false, v)
    } else {
        (host, input.as_ref())
    };
    let Ok(address) = value.parse::<SocketAddr>() else {
        return std::ptr::null_mut();
    };
    if !local_address(address) {
        return std::ptr::null_mut();
    }
    let (tx, read) = mpsc::sync_channel(1);
    let (write, rx) = mpsc::sync_channel(2);
    let stop = Arc::new(AtomicBool::new(false));
    let worker = stop.clone();
    let (guard, released) = mpsc::channel();
    #[cfg(test)]
    let (notify, bound) = mpsc::channel();
    let handle = thread::spawn(move || {
        if let Err(e) = exchange(
            host,
            listen.then_some(guard),
            address,
            &worker,
            read,
            &write,
            #[cfg(test)]
            notify,
        ) {
            let _ = write.try_send(Err(e));
        }
    });
    let listener = listen.then(|| (handle.thread().clone(), released));
    Box::into_raw(Box::new(Signal {
        stop,
        listener,
        #[cfg(test)]
        bound,
        tx,
        rx,
    }))
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_signal_free(s: Box<Signal>) {
    s.stop.store(true, Ordering::Release);
    if let Some((thread, released)) = &s.listener {
        thread.unpark();
        let _ = released.recv();
    }
}
/// # Safety
/// `data` must be readable for `n` bytes during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn zp_signal_send(s: &Signal, data: *const u8, n: usize) -> bool {
    n > 0
        && n <= LIMIT
        && s.tx
            .try_send(unsafe { std::slice::from_raw_parts(data, n) }.to_vec())
            .is_ok()
}
/// # Safety
/// `out` must be writable for `cap` bytes during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn zp_signal_poll(s: &Signal, out: *mut u8, cap: usize) -> i32 {
    let Ok(event) = s.rx.try_recv() else { return 0 };
    let (sign, bytes) = match event {
        Ok(data) => (1, data),
        Err(error) => (-1, error.into_bytes()),
    };
    if bytes.len() > cap {
        return -1;
    }
    unsafe { std::ptr::copy_nonoverlapping(bytes.as_ptr(), out, bytes.len()) };
    sign * bytes.len() as i32
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CString;

    fn listen(addr: SocketAddr) -> Box<Signal> {
        let input = CString::new(format!("listen@{addr}")).unwrap();
        unsafe { Box::from_raw(zp_signal_new(false, input.as_ptr())) }
    }

    #[test]
    fn lan_admission_ignores_untrusted_routes() {
        for addr in [
            "10.0.1.2:1",
            "127.0.0.1:5252",
            "169.254.7.4:65535",
            "192.168.1.4:48730",
            "172.31.0.5:2222",
            "[::1]:10",
            "[fd00::1]:1234",
            "[::ffff:192.168.0.8]:11",
        ] {
            assert!(local_address(addr.parse().unwrap()));
        }
        for addr in [
            "0.0.0.0:1",
            "192.168.0.2:0",
            "172.32.1.1:7",
            "203.0.113.1:80",
            "224.0.0.1:111",
            "255.255.255.255:4444",
            "[::]:1",
            "[::ffff:198.51.100.1]:1",
            "[2001:db8::1]:1",
        ] {
            assert!(!local_address(addr.parse().unwrap()));
            for prefix in ["listen@", "dial@", ""] {
                let invalid = CString::new(format!("{prefix}{addr}")).unwrap();
                assert!(unsafe { zp_signal_new(true, invalid.as_ptr()) }.is_null());
            }
        }
    }
    #[test]
    fn cancellation_releases_port_before_returning() {
        let addr = TcpListener::bind("127.0.0.1:0")
            .unwrap()
            .local_addr()
            .unwrap();
        for delay in [0, 2, 5].into_iter().cycle().take(30) {
            let s = listen(addr);
            thread::sleep(Duration::from_millis(delay));
            zp_signal_free(s);
            drop(TcpListener::bind(addr).unwrap());
        }
    }

    #[test]
    fn occupied_port_remains_an_error() {
        let other = TcpListener::bind("127.0.0.1:0").unwrap();
        let s = listen(other.local_addr().unwrap());
        assert!(s.rx.recv_timeout(Duration::from_secs(2)).unwrap().is_err());
        zp_signal_free(s);
    }

    #[test]
    fn cancelling_does_not_wait_for_a_silent_peer() {
        let addr = TcpListener::bind("127.0.0.1:0")
            .unwrap()
            .local_addr()
            .unwrap();
        let s = listen(addr);
        // Wait for this exact listener, not just any socket accepting a
        // connect while several Windows tests bind and release local ports.
        assert_eq!(s.bound.recv_timeout(Duration::from_secs(2)), Ok(addr));
        let silent = TcpStream::connect_timeout(&addr, Duration::from_secs(1)).unwrap();
        assert_ne!(silent.local_addr().unwrap(), addr);
        assert_eq!(
            s.listener
                .as_ref()
                .unwrap()
                .1
                .recv_timeout(Duration::from_secs(2)),
            Err(mpsc::RecvTimeoutError::Disconnected)
        );
        let start = Instant::now();
        zp_signal_free(s);
        assert!(start.elapsed() < Duration::from_secs(1));
    }
    #[test]
    fn moving_a_window_retires_the_coordinates_but_not_its_video() {
        let mut s = Session::default();
        let e = s.reset(true);
        let a = s.bind(3, 4);
        let b = s.bind(5, 1);
        assert!(s.accept(e, 3, 4, a, 1));
        for (epoch, id, track, geometry) in [
            (e - 1, 3, a, 5),
            (e, 5, a, 2),
            (e, 3, b, 5),
            (e, 3, a, 4),
            (e, 3, a, 6),
            (e, 3, 0, 5),
        ] {
            assert!(!s.reposition(epoch, id, track, geometry));
        }
        assert!(zp_reposition(&mut s, e, 3, a, 5));
        assert_eq!(a, s.bind(3, 5));
        assert!(!s.accept(e, 3, 5, a, 1));
        assert!(!s.accept(e, 3, 4, a, 2));
        assert!(s.accept(e, 3, 5, a, 3));
        assert!(s.accept(e, 5, 1, b, 4));
        for g in 6..=256 {
            assert!(s.reposition(e, 3, a, g));
        }
        let resized = s.bind(3, 257);
        assert_ne!(resized, a);
        assert!(!s.reposition(e, 3, a, 258));
        zp_remove(&mut s, 3);
        assert!(!s.reposition(e, 3, resized, 258));
        s.reset(false);
        assert!(!s.reposition(e, 5, b, 2));
    }
    #[test]
    fn revoking_one_source_preserves_its_neighbour() {
        let mut s = Session::default();
        let epoch = s.reset(true);
        let first = s.bind(41, 1);
        let second = s.bind(42, 1);
        zp_remove(&mut s, 41);
        assert!(!s.accept(epoch, 41, 1, first, 1));
        assert!(s.accept(epoch, 42, 1, second, 2));
        assert_ne!(s.bind(41, 1), first);
    }
    #[test]
    fn refuses_ambiguous_or_wildcard_signaling_addresses() {
        for address in [c"0.0.0.0:48730", c"listen@127.0.0.1:0", c"hostname", c""] {
            assert!(unsafe { zp_signal_new(false, address.as_ptr()) }.is_null());
        }
    }
    #[test]
    fn rejects_early_replayed_stale_and_revoked_operations() {
        let mut s = Session::default();
        assert_eq!(s.bind(1, 1), 0);
        let e = s.reset(true);
        let t = s.bind(1, 1);
        assert_eq!(s.bind(1, 1), t);
        assert!(s.accept(e, 1, 1, t, 1));
        assert!(!s.accept(e, 1, 1, t, 1));
        let newer = s.bind(1, 2);
        assert_ne!(newer, t);
        assert_eq!(s.bind(1, 1), 0);
        assert!(!s.accept(e, 1, 1, t, 2));
        assert!(s.accept(e, 1, 2, newer, 3));
        zp_remove(&mut s, 1);
        assert!(!s.accept(e, 1, 2, newer, 4));
        let replacement = s.bind(2, 1);
        assert_ne!(replacement, t);
        s.reset(false);
        assert!(!s.accept(e, 2, 1, replacement, 5));
        let new_epoch = s.reset(true);
        assert_ne!(new_epoch, e);
        assert!(!s.accept(e, 2, 1, s.serial, 6));
    }
}
