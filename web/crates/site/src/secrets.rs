//! Keys, encryption of access codes, and the hashes that stand in for secrets.

use aes_gcm::aead::{Aead, KeyInit, Payload};
use aes_gcm::{Aes256Gcm, Key, Nonce};
use base64::Engine;
use base64::engine::general_purpose::{STANDARD, URL_SAFE_NO_PAD};
use hmac::{Hmac, Mac};
use sha2::Sha256;

use crate::platform::Platform;

const NONCE_LENGTH: usize = 12;

/// Keyed hash of several parts. The separator cannot occur in any part but the
/// last, so two different lists never give the same input.
pub fn keyed_hash(key: &[u8; 32], purpose: &str, parts: &[&[u8]]) -> [u8; 32] {
    let mut mac = <Hmac<Sha256>>::new_from_slice(key).expect("HMAC takes any key length");
    mac.update(purpose.as_bytes());
    for part in parts {
        mac.update(&[0]);
        mac.update(part);
    }
    mac.finalize().into_bytes().into()
}

pub fn base64url(bytes: &[u8]) -> String {
    URL_SAFE_NO_PAD.encode(bytes)
}

/// Compares two secrets in a time that does not depend on where they differ.
pub fn same_secret(a: &str, b: &str) -> bool {
    subtle::ConstantTimeEq::ct_eq(a.as_bytes(), b.as_bytes()).into()
}

/// 256 random bits for a cookie or the state of a sign-in.
pub fn new_token(platform: &impl Platform) -> String {
    let mut bytes = [0; 32];
    platform.random(&mut bytes);
    base64url(&bytes)
}

/// A random record ID such as `mem_3q2-7w...`, with 128 random bits.
pub fn new_id(platform: &impl Platform, kind: &str) -> String {
    let mut bytes = [0; 16];
    platform.random(&mut bytes);
    format!("{kind}_{}", base64url(&bytes))
}

/// Reads one 256-bit key in Base64.
pub fn parse_key(text: &str) -> Option<[u8; 32]> {
    STANDARD.decode(text.trim()).ok()?.try_into().ok()
}

/// Named keys. The first is used for new records; the others only to read
/// records that were written before a key change.
pub struct KeyRing(Vec<(String, [u8; 32])>);

impl KeyRing {
    /// Reads `name:base64,name:base64`.
    pub fn parse(text: &str) -> Option<Self> {
        let mut keys: Vec<(String, [u8; 32])> = Vec::new();
        for entry in text.split(',') {
            let (name, key) = entry.trim().split_once(':')?;
            let well_formed = !name.is_empty()
                && name.len() <= 16
                && name.bytes().all(|byte| byte.is_ascii_alphanumeric());
            if !well_formed || keys.iter().any(|(known, _)| known == name) {
                return None;
            }
            keys.push((name.to_owned(), parse_key(key)?));
        }
        Some(Self(keys))
    }

    /// Name of the key for new records.
    pub fn current(&self) -> &str {
        &self.0[0].0
    }

    fn get(&self, name: &str) -> Option<&[u8; 32]> {
        self.0.iter().find(|(known, _)| known == name).map(|(_, key)| key)
    }
}

/// Protects access codes in the database.
pub struct CodeVault {
    pub seal_keys: KeyRing,
    pub lookup_keys: KeyRing,
}

/// The record a sealed code belongs to. A sealed code that was copied to
/// another record cannot be opened there.
#[derive(Clone, Copy)]
pub struct CodeOwner<'a> {
    pub site: &'a str,
    pub area: &'a str,
    pub credential: &'a str,
}

impl CodeOwner<'_> {
    fn binding(&self) -> Vec<u8> {
        ["opengate code", self.site, self.area, self.credential].join("\0").into_bytes()
    }
}

impl CodeVault {
    /// Encrypts a code with the current key.
    pub fn seal(&self, platform: &impl Platform, owner: CodeOwner, code: &str) -> String {
        let key = &self.seal_keys.0[0].1;
        let mut nonce = [0; NONCE_LENGTH];
        platform.random(&mut nonce);
        let sealed = Aes256Gcm::new(&Key::<Aes256Gcm>::from(*key))
            .encrypt(&Nonce::from(nonce), Payload { msg: code.as_bytes(), aad: &owner.binding() })
            .expect("a short code can always be encrypted");
        STANDARD.encode([nonce.as_slice(), &sealed].concat())
    }

    /// Decrypts a code. `None` if the key is missing or anything was altered.
    pub fn open(&self, owner: CodeOwner, key_name: &str, sealed: &str) -> Option<String> {
        let key = self.seal_keys.get(key_name)?;
        let bytes = STANDARD.decode(sealed).ok()?;
        let (nonce, sealed) = bytes.split_at_checked(NONCE_LENGTH)?;
        let nonce: [u8; NONCE_LENGTH] = nonce.try_into().ok()?;
        let code = Aes256Gcm::new(&Key::<Aes256Gcm>::from(*key))
            .decrypt(&Nonce::from(nonce), Payload { msg: sealed, aad: &owner.binding() })
            .ok()?;
        String::from_utf8(code).ok()
    }

    /// The value that finds a code again within one area, under every key. The
    /// first is the one to store.
    pub fn lookups(&self, site: &str, area: &str, code: &str) -> Vec<String> {
        let parts = [site.as_bytes(), area.as_bytes(), code.as_bytes()];
        self.lookup_keys
            .0
            .iter()
            .map(|(_, key)| base64url(&keyed_hash(key, "opengate lookup", &parts)))
            .collect()
    }
}
