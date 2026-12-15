//! Local device authentication, on the already encrypted control channel.
//!
//! A certificate fingerprint alone identifies a transport, not a saved device.
//! The same ordered transcript is signed by both Ed25519 keys, with separate
//! role tags. The host and viewer independently display a 128-bit comparison
//! value. Trust/pinning and local grants are decisions of the endpoints.
use ed25519_dalek::{Signature, Signer, SigningKey, VerifyingKey};
use sha2::{Digest, Sha256};
use zeroize::{Zeroize, Zeroizing};

const DOMAIN: &[u8] = b"org.zephpane.pair\x00v2\x00ed25519\x00dtls-sha256\x00";
const HOST: &[u8] = b"\x00host";
const VIEWER: &[u8] = b"\x00viewer";

type Block = [u8; 32];
type Pair = [u8; 64];

#[derive(PartialEq, Eq)]
enum Step {
    Start,
    Hello,
    Challenge,
    Used,
}

pub struct Proof {
    host: bool,
    key: SigningKey,
    local: Pair,   // public key, random nonce
    binding: Pair, // host and viewer certificate fingerprints
    realm: Block,  // zero is reserved for independent LAN pairing
    remote: Option<VerifyingKey>,
    transcript: Vec<u8>,
    step: Step,
}

impl Proof {
    fn new(host: bool, seed: &Block, realm: &Block) -> Option<Self> {
        let key = SigningKey::from_bytes(seed);
        let mut local = [0_u8; 64];
        local[..32].copy_from_slice(key.verifying_key().as_bytes());
        getrandom::fill(&mut local[32..]).ok()?;
        Some(Self {
            host,
            key,
            local,
            binding: [0; 64],
            realm: *realm,
            remote: None,
            transcript: vec![],
            step: Step::Start,
        })
    }
    fn start(&mut self, binding: &Pair, hello: &mut Pair) -> bool {
        if self.step != Step::Start
            || binding[..32] == binding[32..]
            || binding[..32] == [0; 32]
            || binding[32..] == [0; 32]
        {
            return false;
        }
        self.binding = *binding;
        *hello = self.local;
        self.step = Step::Hello;
        true
    }
    fn sign(&mut self, hello: &Pair, signature: &mut Pair) -> bool {
        if self.step != Step::Hello {
            return false;
        }
        self.step = Step::Used;
        if self.local[..32] == hello[..32]
            || self.local[32..] == hello[32..]
            || hello[32..] == [0; 32]
        {
            return false;
        }
        let mut key = [0_u8; 32];
        key.copy_from_slice(&hello[..32]);
        let Ok(peer) = VerifyingKey::from_bytes(&key) else {
            return false;
        };
        if peer.is_weak() {
            return false;
        }
        let (h, v) = if self.host {
            (&self.local, hello)
        } else {
            (hello, &self.local)
        };
        self.transcript = [DOMAIN, &self.realm, &self.binding, h, v].concat();
        let tag = if self.host { HOST } else { VIEWER };
        *signature = self
            .key
            .sign(&[self.transcript.as_slice(), tag].concat())
            .to_bytes();
        self.remote = Some(peer);
        self.step = Step::Challenge;
        true
    }
    fn finish(&mut self, signature: &Pair, remote: &mut Block, comparison: &mut [u8; 16]) -> bool {
        if self.step != Step::Challenge {
            return false;
        }
        self.step = Step::Used;
        let Some(peer) = self.remote.take() else {
            return false;
        };
        let tag = if self.host { VIEWER } else { HOST };
        if peer
            .verify_strict(
                &[self.transcript.as_slice(), tag].concat(),
                &Signature::from_bytes(signature),
            )
            .is_err()
        {
            return false;
        }
        *remote = peer.to_bytes();
        let digest = Sha256::new()
            .chain_update(&self.transcript)
            .chain_update(b"\x00compare")
            .finalize();
        comparison.copy_from_slice(&digest[..16]);
        true
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn zp_device_seed(seed: &mut Block) -> bool {
    seed.zeroize();
    let mut buffer = Zeroizing::new([0_u8; 32]);
    if getrandom::fill(buffer.as_mut()).is_err() {
        return false;
    }
    seed.copy_from_slice(buffer.as_slice());
    true
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_erase_seed(seed: &mut Block) {
    seed.zeroize()
}

#[unsafe(no_mangle)]
pub extern "C" fn zp_proof_new(host: bool, seed: &Block, realm: &Block) -> *mut Proof {
    if *seed == [0; 32] {
        return std::ptr::null_mut();
    }
    Proof::new(host, seed, realm).map_or(std::ptr::null_mut(), |s| Box::into_raw(Box::new(s)))
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_proof_free(_: Box<Proof>) {}
#[unsafe(no_mangle)]
pub extern "C" fn zp_proof_start(s: &mut Proof, binding: &Pair, hello: &mut Pair) -> bool {
    s.start(binding, hello)
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_proof_sign(s: &mut Proof, hello: &Pair, sig: &mut Pair) -> bool {
    s.sign(hello, sig)
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_proof_finish(
    s: &mut Proof,
    sig: &Pair,
    remote: &mut Block,
    comparison: &mut [u8; 16],
) -> bool {
    s.finish(sig, remote, comparison)
}
#[unsafe(no_mangle)]
pub extern "C" fn zp_device_public(seed: &Block, pk: &mut Block) -> bool {
    if *seed == [0; 32] {
        return false;
    }
    *pk = SigningKey::from_bytes(seed).verifying_key().to_bytes();
    true
}

// Discovery is a hint about where to dial. Never use this signature as
// proof of a live connection or as permission to view a desktop.
const PRESENCE: &[u8] = b"org.zephpane.lan\x00v3\x00address\x00";
fn presence_message(header: &[u8; 18]) -> Vec<u8> {
    [PRESENCE, header].concat()
}

#[unsafe(no_mangle)]
pub extern "C" fn zp_presence_sign(seed: &Block, header: &[u8; 18], signature: &mut Pair) {
    *signature = SigningKey::from_bytes(seed)
        .sign(&presence_message(header))
        .to_bytes();
}

#[unsafe(no_mangle)]
pub extern "C" fn zp_presence_verify(pk: &Block, header: &[u8; 18], signature: &Pair) -> bool {
    let Ok(key) = VerifyingKey::from_bytes(pk) else {
        return false;
    };
    key.verify_strict(&presence_message(header), &Signature::from_bytes(signature))
        .is_ok()
}

// An account binding commits to the verified issuer, user, both registered
// devices, their keys and roles. Its signature associates a local device card
// with that one pair. It never authenticates a session or confers a grant.
// Sign only fixed-size bindings, never a server- or user-supplied message.
const ROUTE_CARD: &[u8] = b"org.zephpane.route-card\x00v1\x00";

fn card_message(binding: &Block) -> Vec<u8> {
    [ROUTE_CARD, binding].concat()
}

#[unsafe(no_mangle)]
pub extern "C" fn zp_route_card_sign(seed: &Block, binding: &Block, signature: &mut Pair) -> bool {
    if *seed == [0; 32] || *binding == [0; 32] {
        return false;
    }
    *signature = SigningKey::from_bytes(seed)
        .sign(&card_message(binding))
        .to_bytes();
    true
}

#[unsafe(no_mangle)]
pub extern "C" fn zp_route_card_verify(pk: &Block, binding: &Block, signature: &Pair) -> bool {
    let Ok(key) = VerifyingKey::from_bytes(pk) else {
        return false;
    };
    *binding != [0; 32]
        && key
            .verify_strict(&card_message(binding), &Signature::from_bytes(signature))
            .is_ok()
}

#[cfg(test)]
mod tests {
    #[test]
    fn card_signature_only_links_the_original_account_pair() {
        let seed = [17; 32];
        let pk = SigningKey::from_bytes(&seed).verifying_key().to_bytes();
        let other = SigningKey::from_bytes(&[19; 32]).verifying_key().to_bytes();
        let binding = [23; 32];
        let mut sig = [0; 64];
        assert!(!zp_route_card_sign(&seed, &[0; 32], &mut sig));
        assert!(!zp_route_card_sign(&[0; 32], &binding, &mut sig));
        assert!(zp_route_card_sign(&seed, &binding, &mut sig));
        assert!(zp_route_card_verify(&pk, &binding, &sig));
        assert!(!zp_route_card_verify(&other, &binding, &sig));
        assert!(!zp_route_card_verify(&pk, &[0; 32], &sig));
        assert!(!zp_presence_verify(&pk, &[23; 18], &sig));
        for i in 0..32 {
            let mut modified = binding;
            modified[i] ^= 1;
            assert!(!zp_route_card_verify(&pk, &modified, &sig));
        }
        sig[0] ^= 1;
        assert!(!zp_route_card_verify(&pk, &binding, &sig));
        zp_presence_sign(&seed, &[23; 18], &mut sig);
        assert!(!zp_route_card_verify(&pk, &binding, &sig));
    }

    #[test]
    fn lan_address_signature_binds_every_byte_and_is_not_a_device_proof() {
        let key = SigningKey::from_bytes(&[91; 32]);
        let id = key.verifying_key().to_bytes();
        let mut header = *b"ZPL3--ip--time----";
        let mut sig = [0; 64];
        zp_presence_sign(&key.to_bytes(), &header, &mut sig);
        assert!(zp_presence_verify(&id, &header, &sig));
        assert!(!zp_presence_verify(&[0; 32], &header, &sig));
        assert!(!zp_presence_verify(
            &id,
            &header,
            &key.sign(&header).to_bytes()
        ));
        for i in 0..header.len() {
            header[i] ^= 1;
            assert!(!zp_presence_verify(&id, &header, &sig));
            header[i] ^= 1;
        }
    }

    use super::*;
    fn setup() -> (Proof, Proof, Pair) {
        let a = Proof::new(true, &[1; 32], &[0; 32]).unwrap();
        let b = Proof::new(false, &[2; 32], &[0; 32]).unwrap();
        let mut binding = [3; 64];
        binding[32..].fill(4);
        (a, b, binding)
    }
    fn sign(a: &mut Proof, b: &mut Proof, ab: Pair, ba: Pair) -> (Pair, Pair) {
        let (mut ah, mut bh, mut asig, mut bsig) = ([0; 64], [0; 64], [0; 64], [0; 64]);
        assert!(a.start(&ab, &mut ah) && b.start(&ba, &mut bh));
        assert!(a.sign(&bh, &mut asig) && b.sign(&ah, &mut bsig));
        (asig, bsig)
    }
    fn accept(p: &mut Proof, s: &Pair) -> bool {
        p.finish(s, &mut [0; 32], &mut [0; 16])
    }
    #[test]
    fn draws_distinct_seeds_and_erases_them() {
        let (mut a, mut b) = ([0; 32], [0; 32]);
        assert!(zp_device_seed(&mut a) && zp_device_seed(&mut b));
        assert_ne!(a, b);
        zp_erase_seed(&mut a);
        assert_eq!(a, [0; 32]);
        assert!(zp_proof_new(false, &a, &b).is_null());
    }
    #[test]
    fn signed_transport_mutual_and_one_use() {
        let (mut a, mut b, f) = setup();
        let (sa, sb) = sign(&mut a, &mut b, f, f);
        let (mut x, mut y, mut pk) = ([0; 16], [0; 16], [0; 32]);
        assert!(a.finish(&sb, &mut pk, &mut x));
        assert_eq!(pk, b.local[..32]);
        assert!(b.finish(&sa, &mut pk, &mut y));
        assert_eq!(pk, a.local[..32]);
        assert_ne!(x, [0; 16]);
        assert_eq!(x, y);
        assert!(!accept(&mut a, &sb));
        assert!(!a.start(&f, &mut [0; 64]));
    }
    #[test]
    fn declines_replay_wrong_context_and_reflection() {
        let (mut a, mut b, f) = setup();
        let (sa, sb) = sign(&mut a, &mut b, f, f);
        assert!(!accept(&mut a, &sa));
        let (mut c, mut d, _) = setup();
        let _ = sign(&mut c, &mut d, f, f);
        assert!(!accept(&mut c, &sb));
        for mismatch in 0..5 {
            let (mut c, mut d, mut g) = setup();
            match mismatch {
                0 => g[31] ^= 1,
                1 => g[63] ^= 2,
                2 => d.realm[31] = 1,
                3 => d.host = true,
                _ => g.rotate_left(32),
            }
            let (s, t) = sign(&mut c, &mut d, f, g);
            assert!(!accept(&mut c, &t));
            assert!(!accept(&mut d, &s));
        }
    }
    #[test]
    fn invalid_key_nonce_signature_and_duplicate_do_not_advance() {
        let (mut a, mut b, f) = setup();
        assert!(!a.sign(&b.local, &mut [0; 64]));
        let mut h = [0; 64];
        assert!(!a.start(&[1; 64], &mut h));
        assert!(a.start(&f, &mut h));
        assert!(!a.sign(&h, &mut [0; 64]));
        assert!(!a.sign(&b.local, &mut [0; 64]));
        assert!(b.start(&f, &mut h));
        h[..32].fill(0);
        h[32..].fill(7);
        assert!(!b.sign(&h, &mut [0; 64]));
        let (mut a, mut b, f) = setup();
        let (_, good) = sign(&mut a, &mut b, f, f);
        let mut bad = good;
        bad[53] ^= 1;
        assert!(!accept(&mut a, &bad));
        assert!(!accept(&mut a, &good));
    }
}
