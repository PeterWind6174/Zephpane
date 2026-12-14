//! One timebase per broker. A wall clock adjustment cannot revive a session.
//! Only the pinned issuer may compensate a small *initial* device skew.
use super::*;
use std::sync::OnceLock;

#[derive(Clone)]
struct Anchor {
    at: i64,
    start: Duration,
}

pub(super) struct Lease {
    start: Instant,
    wall: i64,
    anchor: OnceLock<Anchor>,
    fault: AtomicBool,
    latest: AtomicI64,
    deadline: AtomicI64,
}

impl Lease {
    pub(super) fn new() -> Self {
        Self {
            start: Instant::now(),
            wall: now(),
            anchor: OnceLock::new(),
            fault: AtomicBool::new(false),
            latest: AtomicI64::new(0),
            deadline: AtomicI64::new(0),
        }
    }

    // New media session, same login. Carry forward the original signed
    // clock and its high-water mark, never the previous media deadline.
    pub(super) fn next_session(&self) -> R<Self> {
        let time = self.clock()?;
        Ok(Self {
            start: self.start,
            wall: self.wall,
            anchor: self.anchor.clone(),
            fault: AtomicBool::new(false),
            latest: AtomicI64::new(time),
            deadline: AtomicI64::new(0),
        })
    }

    pub(super) async fn synchronize(&self, http: &Http, info: &J) -> R<()> {
        match info.get("time_proof") {
            None => self.legacy(info, now()),
            Some(J::Bool(true)) => {
                let nonce = b64(random::<32>()?);
                let sent = self.start.elapsed();
                let proof = http
                    .call("/v1/time", Some(json!({"nonce":nonce})), None)
                    .await?;
                self.sample(info, &proof, &nonce, sent, self.start.elapsed(), now())
            }
            _ => Err(INVALID),
        }
    }

    // Older instances get the previous five-second admission check and
    // no correction. Never fall back after a failed signature or late reply.
    fn legacy(&self, info: &J, wall: i64) -> R<()> {
        if integer(&info["server_time"])?.abs_diff(wall) > 5 {
            return Err("clock");
        }
        self.anchor
            .set(Anchor {
                at: self.wall,
                start: Duration::ZERO,
            })
            .map_err(|_| INVALID)
    }

    fn sample(
        &self,
        info: &J,
        proof: &J,
        nonce: &str,
        sent: Duration,
        received: Duration,
        wall: i64,
    ) -> R<()> {
        let data = verify(proof, &info["public_key"], SERVER_PREFIX)?;
        exact::<24>(&info["boot"])?;
        guard(
            data["kind"] == "time"
                && data["instance"] == info["instance"]
                && data["origin"] == info["origin"]
                && data["boot"] == info["boot"]
                && data["nonce"] == nonce,
        )?;
        let issued = integer(&data["issued"])?;
        let delay = received.checked_sub(sent).ok_or("clock")?;
        if delay > Duration::from_secs(2)
            || issued <= 0
            || issued.abs_diff(wall) > 30
            || issued.abs_diff(integer(&info["server_time"])?) > 5
        {
            return Err("clock");
        }
        // The issuer rounds down to seconds. Start at request dispatch and
        // round up, so transit time can only shorten the signed lease.
        let at = issued.checked_add(1).ok_or("clock")?;
        self.anchor
            .set(Anchor { at, start: sent })
            .map_err(|_| INVALID)
    }

    fn at(&self, elapsed: Duration, wall: i64) -> R<i64> {
        let expected = self.wall + elapsed.as_secs() as i64;
        if expected.abs_diff(wall) >= 5 {
            self.fault.store(true, Ordering::Release);
        }
        if self.fault.load(Ordering::Acquire) {
            return Err("clock");
        }
        let anchor = self.anchor.get().ok_or("clock")?;
        let since = elapsed.checked_sub(anchor.start).ok_or("clock")?;
        // A forward adjustment can shorten a lease. Never move backwards
        // when the wall clock returns to normal, even between two polls.
        let current = anchor.at + since.as_secs() as i64 + (wall - expected).max(0);
        Ok(self
            .latest
            .fetch_max(current, Ordering::AcqRel)
            .max(current))
    }

    pub(super) fn clock(&self) -> R<i64> {
        self.at(self.start.elapsed(), now())
    }
    pub(super) fn authorize(&self, expires: i64) -> R<()> {
        let time = self.clock()?;
        if expires <= time {
            return Err("ended");
        }
        self.deadline
            .try_update(Ordering::AcqRel, Ordering::Acquire, |previous| {
                (previous == 0 || previous > time).then_some(expires)
            })
            .map(|_| ())
            .map_err(|_| "ended")
    }
    pub(super) fn active(&self) -> bool {
        let end = self.deadline.load(Ordering::Acquire);
        end > 0 && self.clock().is_ok_and(|at| at < end)
    }
    pub(super) fn close(&self) {
        self.deadline.store(-1, Ordering::Release);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    const START: Duration = Duration::from_millis(950);
    const END: Duration = Duration::from_millis(1050);
    fn statement(skew: i64) -> (J, J, String) {
        let key = SigningKey::from_bytes(&[7; 32]);
        let public = key.verifying_key();
        let nonce = b64([5; 32]);
        let info = json!({"instance":hash(public.as_bytes()),"public_key":b64(public.as_bytes()),
            "boot":b64([3;24]),"origin":"https://example.invalid","server_time":10000+skew});
        let bytes = json!({"v":1,"kind":"time","boot":info["boot"],"instance":info["instance"],
            "origin":info["origin"],"nonce":nonce,"issued":10000+skew})
        .to_string();
        let sig = key.sign(&[SERVER_PREFIX, bytes.as_bytes()].concat());
        (
            info,
            json!({"payload":b64(bytes),"signature":b64(sig.to_bytes())}),
            nonce,
        )
    }
    #[test]
    fn returning_to_idle_carries_the_clock_but_no_media_rights() {
        let first = Lease::new();
        assert!(first.next_session().is_err());
        assert!(
            first
                .anchor
                .set(Anchor {
                    at: 1000,
                    start: Duration::ZERO
                })
                .is_ok()
        );
        first.authorize(1100).unwrap();
        first.latest.store(1009, Ordering::Release);
        let second = first.next_session().unwrap();
        first.close();
        assert!(!first.active() && !second.active());
        assert!(second.clock().unwrap() >= 1009);
        assert!(second.authorize(1008).is_err());
        second.authorize(1100).unwrap();
        assert!(second.active());
        second.fault.store(true, Ordering::Release);
        assert!(second.next_session().is_err());
    }
    #[test]
    fn clock_is_authenticated_once_and_bound_to_the_request() {
        let (info, proof, nonce) = statement(6);
        let lease = Lease::new();
        assert!(lease.clock().is_err() && !lease.active());
        for field in ["instance", "origin", "boot", "public_key"] {
            let mut bad = info.clone();
            bad[field] = json!(b64(if field == "boot" {
                vec![9; 24]
            } else {
                vec![9; 32]
            }));
            assert!(
                lease
                    .sample(&bad, &proof, &nonce, START, END, 10000)
                    .is_err()
            );
        }
        let mut altered = proof.clone();
        altered["signature"] = json!(b64([0; 64]));
        assert!(
            lease
                .sample(&info, &altered, &nonce, START, END, 10000)
                .is_err()
        );
        assert!(
            lease
                .sample(&info, &proof, &b64([6; 32]), START, END, 10000)
                .is_err()
        );
        let mut different = info.clone();
        different["server_time"] = json!(10000);
        assert_eq!(
            lease.sample(&different, &proof, &nonce, START, END, 10000),
            Err("clock")
        );
        assert_eq!(
            lease.sample(
                &info,
                &proof,
                &nonce,
                START,
                START + Duration::from_millis(2001),
                10000
            ),
            Err("clock")
        );
        lease
            .sample(&info, &proof, &nonce, START, END, 10000)
            .unwrap();
        assert!(
            lease
                .sample(&info, &proof, &nonce, START, END, 10000)
                .is_err()
        );
    }
    #[test]
    fn bounded_initial_skew_cannot_extend_a_lease_or_hide_clock_changes() {
        for skew in [-31, -30, -6, 0, 6, 30, 31] {
            let (info, proof, nonce) = statement(skew);
            let mut lease = Lease::new();
            lease.wall = 9999;
            let admitted = lease.sample(&info, &proof, &nonce, START, END, 10000);
            if skew.abs() > 30 {
                assert_eq!(admitted, Err("clock"));
                continue;
            }
            admitted.unwrap();
            assert_eq!(lease.at(END, 10000), Ok(10001 + skew));
            assert_eq!(
                lease.at(END + Duration::from_secs(298), 10298),
                Ok(10299 + skew)
            );
            assert_eq!(
                lease.at(END + Duration::from_secs(299), 10299),
                Ok(10300 + skew)
            );
            assert_eq!(
                lease.at(END + Duration::from_secs(299), 10302),
                Ok(10303 + skew)
            );
            assert_eq!(
                lease.at(END + Duration::from_secs(299), 10297),
                Ok(10303 + skew)
            );
            assert_eq!(
                lease.at(END + Duration::from_secs(299), 10294),
                Err("clock")
            );
            assert_eq!(
                lease.at(END + Duration::from_secs(299), 10299),
                Err("clock")
            );
        }
    }
    #[test]
    fn legacy_never_corrects_and_closed_or_expired_sessions_stay_closed() {
        for skew in [-6, -5, 5, 6] {
            let lease = Lease::new();
            let at = lease.wall;
            let result = lease.legacy(&json!({"server_time":at+skew}), at);
            if skew.abs() > 5 {
                assert_eq!(result, Err("clock"));
                continue;
            }
            result.unwrap();
            assert_eq!(lease.at(Duration::ZERO, at), Ok(at));
            assert_eq!(lease.authorize(at), Err("ended"));
            lease.authorize(at + 100).unwrap();
            assert!(lease.active());
            lease.at(Duration::from_secs(100), at + 100).unwrap();
            assert!(!lease.active());
            assert_eq!(lease.authorize(at + 200), Err("ended"));
            lease.close();
            assert!(!lease.active());
            assert_eq!(lease.authorize(at + 300), Err("ended"));
        }
    }
}
