//! Offline trial-package verification. No network, device keys, registry,
//! automatic activation or code execution from the candidate packages.
//! A caller must supply the build ID and the full, independently trusted
//! trial public key. A key found alongside a download is never trusted.
use ed25519_dalek::{Signature, Signer, SigningKey, VerifyingKey};
use sha2::{Digest, Sha256};
use std::fs::{self, File};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
#[cfg(any(windows, target_os = "macos"))]
use std::process::Command;
use std::process::ExitCode;
use zeroize::Zeroizing;

type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;
const DOMAIN: &str = "org.zephpane.trial-release/1";
const MANIFEST: &str = "trial.sha256";
const SIGNATURE: &str = "trial.sig";
const MAX_PACKAGE: u64 = 1024 * 1024 * 1024;

fn check(ok: bool, reason: &'static str) -> Result<()> {
    if ok { Ok(()) } else { Err(reason.into()) }
}

fn hex(raw: &[u8]) -> String {
    use std::fmt::Write;
    let mut text = String::with_capacity(raw.len() * 2);
    for b in raw {
        write!(&mut text, "{b:02x}").unwrap();
    }
    text
}

fn valid_hex(text: &str, len: usize) -> bool {
    text.len() == len && text.bytes().all(|c| matches!(c,b'0'..=b'9'|b'a'..=b'f'))
}

fn public(key: &str) -> Result<VerifyingKey> {
    check(valid_hex(key, 64), "expected a 64-digit trial public key")?;
    let mut bytes = [0; 32];
    for (i, b) in bytes.iter_mut().enumerate() {
        *b = u8::from_str_radix(&key[2 * i..2 * i + 2], 16)?;
    }
    Ok(VerifyingKey::from_bytes(&bytes)?)
}

fn files(build: &str) -> Result<[String; 3]> {
    check(
        build
            .strip_prefix("phase1-")
            .is_some_and(|s| valid_hex(s, 12)),
        "invalid build ID",
    )?;
    Ok([
        "mac/Zephpane-mac-arm64.zip".to_owned(),
        format!("mac/Zephpane-{build}-mac-arm64.dmg"),
        format!("windows/Zephpane-{build}-win-x64.zip"),
    ])
}

fn regular(path: &Path, max: u64) -> Result<File> {
    let m = fs::symlink_metadata(path)?;
    check(
        m.is_file() && m.len() > 0 && m.len() <= max,
        "unexpected file or size",
    )?;
    let file = File::open(path)?;
    check(file.metadata()?.is_file(), "not a regular file")?;
    Ok(file)
}

fn small(path: &Path, limit: u64) -> Result<Vec<u8>> {
    let mut data = vec![];
    regular(path, limit)?
        .take(limit + 1)
        .read_to_end(&mut data)?;
    check(data.len() as u64 <= limit, "oversized release metadata")?;
    Ok(data)
}

fn package_hash(path: &Path) -> Result<String> {
    let mut hash = Sha256::new();
    let mut file = regular(path, MAX_PACKAGE)?.take(MAX_PACKAGE + 1);
    let size = std::io::copy(&mut file, &mut hash)?;
    check((1..=MAX_PACKAGE).contains(&size), "unexpected package size")?;
    Ok(hex(&hash.finalize()))
}

fn fresh(path: &Path, bytes: &[u8]) -> Result<()> {
    let mut file = File::create_new(path)?;
    file.write_all(bytes)?;
    file.sync_all()?;
    Ok(())
}

fn trial_seal(root: &Path, build: &str) -> Result<String> {
    let mut text = format!("{DOMAIN}\n{build}\n");
    for name in files(build)? {
        let digest = package_hash(&root.join(&name))?;
        text.push_str(&format!("{digest}  {name}\n"));
    }
    // Single-use test key, separate from every endpoint and server identity.
    let mut seed = Zeroizing::new([0u8; 32]);
    getrandom::fill(seed.as_mut()).map_err(|_| "no randomness")?;
    let key = SigningKey::from_bytes(&seed);
    let signature = key.sign(text.as_bytes());
    let id = hex(key.verifying_key().as_bytes());
    fresh(&root.join(MANIFEST), text.as_bytes())?;
    fresh(&root.join(SIGNATURE), &signature.to_bytes())?;
    Ok(id)
}

struct Entry {
    name: String,
    hash: String,
}
impl Entry {
    fn verify(&self, root: &Path) -> Result<()> {
        check(
            package_hash(&root.join(&self.name))? == self.hash,
            "package digest mismatch",
        )
    }
}

fn read_manifest(root: &Path, build: &str, key: &str) -> Result<Vec<Entry>> {
    let names = files(build)?;
    let message = small(&root.join(MANIFEST), 2048)?;
    let sig = Signature::from_slice(&small(&root.join(SIGNATURE), 64)?)?;
    public(key)?
        .verify_strict(&message, &sig)
        .map_err(|_| "trial signature mismatch")?;
    let text = std::str::from_utf8(&message)?;
    let mut rows = text.split('\n');
    check(
        rows.next() == Some(DOMAIN) && rows.next() == Some(build),
        "wrong channel or build",
    )?;
    let mut result = vec![];
    for name in names {
        let (hash, path) = rows
            .next()
            .and_then(|s| s.split_once("  "))
            .ok_or("invalid release entry")?;
        check(path == name && valid_hex(hash, 64), "wrong release entry")?;
        result.push(Entry {
            name,
            hash: hash.to_owned(),
        });
    }
    check(
        rows.next() == Some("") && rows.next().is_none(),
        "unexpected release entries",
    )?;
    Ok(result)
}

fn payload(items: &[Entry]) -> Result<&Entry> {
    if cfg!(all(target_os = "macos", target_arch = "aarch64")) {
        Ok(&items[0])
    } else if cfg!(all(target_os = "windows", target_arch = "x86_64")) {
        Ok(&items[2])
    } else {
        Err("no trial for this platform".into())
    }
}

fn unpack(archive: &Path, dest: &Path) -> Result<()> {
    // Only extract a package whose exact bytes have been verified against
    // the externally pinned key. System unpackers run with user privileges.
    #[cfg(target_os = "macos")]
    {
        check(
            Command::new("/usr/bin/ditto")
                .args(["-x", "-k"])
                .arg(archive)
                .arg(dest)
                .status()?
                .success(),
            "cannot extract the Mac bundle",
        )?;
        let app = dest.join("Zephpane.app");
        check(
            Command::new("/usr/bin/codesign")
                .args([
                    "--verify",
                    "--deep",
                    "--strict",
                    "-R",
                    "=identifier \"org.zephpane.viewer\"",
                ])
                .arg(&app)
                .status()?
                .success(),
            "invalid Mac signature or bundle ID",
        )?;
        for file in ["Zephpane", "ZephpaneAgent", "ZephpaneShortcut"] {
            regular(&app.join("Contents/MacOS").join(file), MAX_PACKAGE)?;
        }
        Ok(())
    }
    #[cfg(windows)]
    {
        let tar = PathBuf::from(std::env::var_os("SystemRoot").ok_or("missing Windows directory")?)
            .join("System32")
            .join("tar.exe");
        check(
            tar.is_absolute() && tar.is_file(),
            "Windows tar unavailable",
        )?;
        check(
            Command::new(tar)
                .arg("-xf")
                .arg(archive)
                .arg("-C")
                .arg(dest)
                .status()?
                .success(),
            "cannot extract the Windows package",
        )?;
        for file in ["ZephpaneHost.exe", "Start-Host.cmd", "Notices/LICENSE"] {
            regular(&dest.join(file), MAX_PACKAGE)?;
        }
        for state in ["device-id.txt", "host-last.log", "Exchange"] {
            check(!dest.join(state).try_exists()?, "unexpected host state")?;
        }
        Ok(())
    }
    #[cfg(not(any(windows, target_os = "macos")))]
    {
        let _ = (archive, dest);
        Err("unsupported trial target".into())
    }
}

fn stage(parent: &Path, root: &Path, build: &str, item: &Entry) -> Result<PathBuf> {
    item.verify(root)?;
    let parent = parent.canonicalize()?;
    check(
        parent.is_dir() && parent.parent().is_some(),
        "choose a private staging directory",
    )?;
    let folder = parent.join(build);
    // Never touch an installed/previous folder, even on a retry.
    let builder = fs::DirBuilder::new();
    #[cfg(unix)]
    let builder = {
        use std::os::unix::fs::DirBuilderExt;
        let mut private = builder;
        private.mode(0o700);
        private
    };
    builder.create(&folder)?;
    let archive = folder.join("verified.zip");
    let mut output = File::create_new(&archive)?;
    let mut input = regular(&root.join(&item.name), MAX_PACKAGE)?.take(MAX_PACKAGE + 1);
    check(
        std::io::copy(&mut input, &mut output)? <= MAX_PACKAGE,
        "file grew during copy",
    )?;
    output.sync_all()?;
    drop(output);
    check(
        package_hash(&archive)? == item.hash,
        "package changed while copying",
    )?;
    let dest = folder.join("payload");
    builder.create(&dest)?;
    unpack(&archive, &dest)?;
    fresh(
        &folder.join("READY"),
        format!("{build}\n{}\n", item.hash).as_bytes(),
    )?;
    Ok(dest)
}

const USAGE: &str = "usage: zephpane-check verify|verify-all ROOT BUILD PUBLIC_KEY\n       zephpane-check stage ROOT BUILD PUBLIC_KEY PRIVATE_PARENT\n       zephpane-check trial-seal ROOT BUILD";
fn run() -> Result<()> {
    let args = std::env::args_os().skip(1).collect::<Vec<_>>();
    let text = |n: usize| args.get(n).and_then(|a| a.to_str()).ok_or(USAGE);
    let verb = text(0)?;
    let build = text(2)?;
    let root = Path::new(&args[1]);
    if verb == "trial-seal" && args.len() == 3 {
        println!("trial_public_key={}", trial_seal(root, build)?);
        return Ok(());
    }
    let list = read_manifest(root, build, text(3)?)?;
    match (verb, args.len()) {
        ("verify-all", 4) => {
            for item in &list {
                item.verify(root)?;
            }
        }
        ("verify", 4) => payload(&list)?.verify(root)?,
        ("stage", 5) => {
            let path = stage(Path::new(&args[4]), root, build, payload(&list)?)?;
            println!("staged={}", path.display());
        }
        _ => return Err(USAGE.into()),
    }
    println!("verified={build}");
    Ok(())
}

fn main() -> ExitCode {
    match run() {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("zephpane-check: {e}");
            ExitCode::FAILURE
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const VERSION: &str = "phase1-000000000000";
    struct Trial(PathBuf);
    impl Trial {
        fn new() -> Self {
            let mut nonce = [0u8; 16];
            getrandom::fill(&mut nonce).unwrap();
            let root = std::env::temp_dir().join(format!("zephpane-release-{}", hex(&nonce)));
            fs::create_dir(&root).unwrap();
            let temp = Self(root);
            fs::create_dir(temp.0.join("mac")).unwrap();
            fs::create_dir(temp.0.join("windows")).unwrap();
            for file in files(VERSION).unwrap() {
                fresh(&temp.0.join(&file), file.as_bytes()).unwrap();
            }
            temp
        }
    }
    impl Drop for Trial {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }
    #[test]
    fn require_external_key_build_and_exact_payloads() {
        let dir = Trial::new();
        let root = &dir.0;
        let public = trial_seal(root, VERSION).unwrap();
        let list = read_manifest(root, VERSION, &public).unwrap();
        for row in &list {
            row.verify(root).unwrap();
        }
        assert!(trial_seal(root, VERSION).is_err());
        assert!(files("phase1-../candidate").is_err());
        assert!(read_manifest(root, "phase1-111111111111", &public).is_err());
        assert!(read_manifest(root, VERSION, &"0".repeat(64)).is_err());
        let other = Trial::new();
        let wrong_key = trial_seal(&other.0, VERSION).unwrap();
        assert!(read_manifest(root, VERSION, &wrong_key).is_err());
        for row in list {
            fs::write(root.join(&row.name), b"different payload").unwrap();
            assert!(row.verify(root).is_err());
            assert!(stage(root, root, VERSION, &row).is_err());
            assert!(!root.join(VERSION).exists());
        }
    }
    #[test]
    fn reject_tampered_or_malformed_manifests_and_reuse() {
        let dir = Trial::new();
        let root = &dir.0;
        let key = trial_seal(root, VERSION).unwrap();
        let list = read_manifest(root, VERSION, &key).unwrap();
        fs::create_dir(root.join(VERSION)).unwrap();
        let keep = root.join(VERSION).join("previous");
        fresh(&keep, b"keep").unwrap();
        assert!(stage(root, root, VERSION, &list[0]).is_err());
        assert_eq!(fs::read(keep).unwrap(), b"keep");
        let signature = fs::read(root.join(SIGNATURE)).unwrap();
        fs::write(root.join(SIGNATURE), &signature[..63]).unwrap();
        assert!(read_manifest(root, VERSION, &key).is_err());
        fs::write(root.join(SIGNATURE), &signature).unwrap();
        let mut raw = fs::read(root.join(MANIFEST)).unwrap();
        raw[0] ^= 1;
        fs::write(root.join(MANIFEST), &raw).unwrap();
        assert!(read_manifest(root, VERSION, &key).is_err());
        fs::write(root.join(MANIFEST), [b'0'; 2049]).unwrap();
        assert!(read_manifest(root, VERSION, &key).is_err());
    }
    #[test]
    fn even_a_signed_manifest_cannot_choose_filenames() {
        let dir = Trial::new();
        let root = &dir.0;
        let key = SigningKey::from_bytes(&[0x21; 32]);
        let id = hex(key.verifying_key().as_bytes());
        let mut rows = format!("{DOMAIN}\n{VERSION}\n");
        for file in files(VERSION).unwrap() {
            rows.push_str(&format!("{}  {file}\n", "0".repeat(64)));
        }
        for bad in [
            rows.replace("windows/", "../"),
            rows.clone() + "extra\n",
            rows.replace(DOMAIN, "prod"),
        ] {
            fs::write(root.join(MANIFEST), &bad).unwrap();
            fs::write(root.join(SIGNATURE), key.sign(bad.as_bytes()).to_bytes()).unwrap();
            assert!(read_manifest(root, VERSION, &id).is_err());
        }
    }
}
