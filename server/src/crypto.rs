use crate::error::{AUTH, BAD, Result, STORE};
use base64::{
    Engine,
    engine::general_purpose::{STANDARD, URL_SAFE_NO_PAD},
};
use ring::{
    digest, hmac, pbkdf2,
    rand::{SecureRandom, SystemRandom},
    signature::{self, Ed25519KeyPair, KeyPair},
};
use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::num::NonZeroU32;
use subtle::ConstantTimeEq;
use zeroize::Zeroizing;

const KDF_ROUNDS: NonZeroU32 = NonZeroU32::new(600_000).unwrap();
pub const CLIENT_PREFIX: &[u8] = b"ZP-DEVICE-V1\0";
pub const SERVER_PREFIX: &[u8] = b"ZP-SERVER-V1\0";

pub fn random<const N: usize>() -> Result<String> {
    let mut bytes = [0_u8; N];
    SystemRandom::new().fill(&mut bytes).map_err(|_| STORE)?;
    Ok(encode(bytes))
}
pub fn encode(data: impl AsRef<[u8]>) -> String {
    URL_SAFE_NO_PAD.encode(data)
}
pub fn decode(text: &str) -> Result<Vec<u8>> {
    URL_SAFE_NO_PAD.decode(text).map_err(|_| BAD)
}
pub fn exact<const N: usize>(text: &str) -> Result<[u8; N]> {
    decode(text)?.try_into().map_err(|_| BAD)
}
pub fn hash(text: impl AsRef<[u8]>) -> String {
    encode(digest::digest(&digest::SHA256, text.as_ref()))
}

pub fn matches_hash(secret: &str, expected: &str) -> bool {
    let actual = hash(secret);
    bool::from(actual.as_bytes().ct_eq(expected.as_bytes()))
}

pub fn password(secret: &str) -> Result<String> {
    if !(12..=256).contains(&secret.chars().count()) || secret.trim().is_empty() {
        return Err(BAD);
    }
    let salt = random::<24>()?;
    let mut derived = Zeroizing::new([0u8; 32]);
    pbkdf2::derive(
        pbkdf2::PBKDF2_HMAC_SHA256,
        KDF_ROUNDS,
        salt.as_bytes(),
        secret.as_bytes(),
        &mut derived[..],
    );
    Ok(format!(
        "pbkdf2-sha256:600000:{salt}:{}",
        encode(&derived[..])
    ))
}
pub fn matches_password(stored: &str, secret: &str) -> bool {
    let fields: Vec<_> = stored.split(':').collect();
    if fields.len() != 4 || fields[0] != "pbkdf2-sha256" || fields[1] != "600000" {
        return false;
    }
    let Ok(expected) = exact::<32>(fields[3]) else {
        return false;
    };
    pbkdf2::verify(
        pbkdf2::PBKDF2_HMAC_SHA256,
        KDF_ROUNDS,
        fields[2].as_bytes(),
        secret.as_bytes(),
        &expected,
    )
    .is_ok()
}

#[derive(Serialize, Deserialize, Clone)]
#[serde(deny_unknown_fields)]
pub struct Proof {
    pub payload: String,
    pub signature: String,
}
impl Proof {
    pub fn verify(&self, key: &str, data: &[u8]) -> Result<()> {
        let pk = signature::UnparsedPublicKey::new(&signature::ED25519, exact::<32>(key)?);
        pk.verify(
            &[CLIENT_PREFIX, data].concat(),
            &exact::<64>(&self.signature)?,
        )
        .map_err(|_| AUTH)
    }
}
pub struct Issuer {
    key: Ed25519KeyPair,
    pub public_key: String,
    pub id: String,
}
impl Issuer {
    pub fn new(secret: &[u8]) -> Result<Self> {
        let key = Ed25519KeyPair::from_pkcs8(secret).map_err(|_| STORE)?;
        let raw = key.public_key().as_ref();
        Ok(Self {
            public_key: encode(raw),
            id: hash(raw),
            key,
        })
    }
    pub fn sign(&self, value: Value) -> Result<Proof> {
        let bytes = serde_json::to_vec(&value)?;
        Ok(Proof {
            payload: encode(&bytes),
            signature: encode(self.key.sign(&[SERVER_PREFIX, &bytes].concat())),
        })
    }
}

// coturn's TURN REST compatibility mode uses base64(HMAC-SHA1(secret, username)).
pub fn turn_password(secret: &str, username: &str) -> String {
    let key = hmac::Key::new(hmac::HMAC_SHA1_FOR_LEGACY_USE_ONLY, secret.as_bytes());
    STANDARD.encode(hmac::sign(&key, username.as_bytes()))
}
