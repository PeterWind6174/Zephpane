use super::*;
use std::fs;
use std::io::Write;
use std::path::PathBuf;
use std::thread;
use std::time::Instant;

struct Sandbox(PathBuf);

impl Sandbox {
    fn new() -> Self {
        let mut id = [0; 16];
        getrandom::fill(&mut id).unwrap();
        let root = std::env::temp_dir()
            .canonicalize()
            .unwrap()
            .join(format!("zp-transfer-{}", hex(&id)));
        fs::create_dir(&root).unwrap();
        Self(root)
    }

    fn grant(&self, rights: u32) -> Arc<Grant> {
        Grant::new(&self.0, rights).unwrap()
    }

    fn file(&self, path: &str) -> Vec<u8> {
        fs::read(self.0.join(path)).unwrap()
    }

    fn put(&self, path: &str, bytes: &[u8]) {
        fs::write(self.0.join(path), bytes).unwrap();
    }

    fn stages(&self) -> (PathBuf, PathBuf) {
        let find = |ext: &str| {
            fs::read_dir(&self.0)
                .unwrap()
                .flatten()
                .map(|f| f.path())
                .find(|p| p.extension().is_some_and(|e| e == ext))
                .unwrap()
        };
        (find("part"), find("blocks"))
    }
}

#[test]
fn personal_locations_have_session_scope_and_never_join_exchange_sync() {
    let exchange = Sandbox::new();
    let home = Sandbox::new();
    let disk = Sandbox::new();
    home.put("notes.txt", b"personal");
    disk.put("notes.txt", b"drive");
    exchange.put("notes.txt", b"inbox");
    fs::create_dir(home.0.join(".ssh")).unwrap();
    home.put(".ssh/secret", b"private");
    let mut shared = exchange.grant(READ | CREATE | WRITEBACK | RECYCLE);
    let edit = Arc::get_mut(&mut shared).unwrap();
    assert_eq!(edit.mount("@home", Path::new("../")), Err(Error::Invalid));
    assert_eq!(edit.mount("C:", &disk.0), Err(Error::Invalid));
    edit.mount("@home", &home.0).unwrap();
    edit.mount("@disk-D", &disk.0).unwrap();
    assert!(edit.mount("@home", &disk.0).is_err());
    let mut listed = vec![];
    shared
        .list("", true, |path, _, _| {
            listed.push(path.to_string());
            true
        })
        .unwrap();
    assert_eq!(listed, ["notes.txt"]);
    listed.clear();
    shared
        .list("@home", false, |path, _, _| {
            listed.push(path.to_string());
            true
        })
        .unwrap();
    assert_eq!(listed, ["@home/notes.txt"]);
    assert_eq!(
        shared.list("@disk-D", true, |_, _, _| true),
        Err(Error::Denied)
    );
    for path in [
        "@home",
        "@disk-X/x",
        "@disk-d/x",
        "@home/../x",
        "@home/.SSH/key",
        "@home/AppData/q",
        "@disk-D/Windows/system",
        "@disk-D/Users/a/.ssh/secret",
        "@disk-D/ProgramData/test",
        "@home/NTUSER.DAT",
    ] {
        assert!(ZpTransfer::send(shared.clone(), path).is_err(), "{path}");
        assert!(
            ZpTransfer::receive(shared.clone(), path, 0, digest(b""), None).is_err(),
            "{path}"
        );
        assert!(shared.create_folder(path).is_err(), "{path}");
        assert!(
            recycle::Receipt::prepare(shared.clone(), path).is_err(),
            "{path}"
        );
    }
    let tx = ZpTransfer::send(shared.clone(), "@home/notes.txt").unwrap();
    assert_eq!(tx.hash, digest(b"personal"));
    shared.create_folder("@disk-D/projects").unwrap();
    let data = b"first";
    let mut rx = ZpTransfer::receive(
        shared.clone(),
        "@disk-D/projects/file.txt",
        5,
        digest(data),
        None,
    )
    .unwrap();
    rx.write(0, data, digest(data)).unwrap();
    rx.finish().unwrap();
    assert_eq!(disk.file("projects/file.txt"), data);
    assert!(!exchange.0.join("@disk-D").exists());
    assert_eq!(exchange.file("notes.txt"), b"inbox");
    assert_eq!(home.file(".ssh/secret"), b"private");
    shared.revoke();
    assert!(ZpTransfer::send(shared.clone(), "@home/notes.txt").is_err());
    assert!(shared.create_folder("@disk-D/projects/next").is_err());
    let mut read_only = exchange.grant(READ);
    assert_eq!(
        Arc::get_mut(&mut read_only)
            .unwrap()
            .mount("@home", &home.0),
        Err(Error::Denied)
    );
}

#[test]
fn new_folder_requires_an_unused_leaf_and_never_creates_missing_parents() {
    let dir = Sandbox::new();
    let grant = dir.grant(CREATE);
    assert_eq!(dir.grant(READ).create_folder("Test"), Err(Error::Denied));
    assert_eq!(grant.create_folder("missing/leaf"), Err(Error::Missing));
    assert!(!dir.0.join("missing").exists());
    grant.create_folder("Test").unwrap();
    grant.create_folder("Test/项目").unwrap();
    dir.put("Test/项目/data", b"keep");
    assert_eq!(grant.create_folder("test"), Err(Error::Busy));
    assert_eq!(grant.create_folder("Test/项目"), Err(Error::Busy));
    assert_eq!(grant.create_folder("Test/项目/data"), Err(Error::Busy));
    assert_eq!(dir.file("Test/项目/data"), b"keep");
    grant.revoke();
    assert_eq!(grant.create_folder("after"), Err(Error::Denied));
}

#[test]
fn recycle_is_scoped_to_one_identity_and_never_replaces_an_existing_file() {
    use super::recycle::Receipt;
    let dir = Sandbox::new();
    fs::create_dir(dir.0.join("项目")).unwrap();
    let rel = "项目/notes.txt";
    dir.put(rel, b"first draft");
    for rights in [READ, CREATE, READ | CREATE | WRITEBACK] {
        assert_eq!(
            Receipt::prepare(dir.grant(rights), rel).err(),
            Some(Error::Denied)
        );
    }
    let grant = dir.grant(READ | CREATE | RECYCLE);
    assert!(Receipt::prepare(grant.clone(), "项目").is_err());
    assert!(Receipt::prepare(grant.clone(), "../notes.txt").is_err());
    let mut receipt = Receipt::prepare(grant.clone(), rel).unwrap();
    assert_eq!(receipt.apply(true), Err(Error::State));
    assert_eq!(dir.file(rel), b"first draft");
    receipt.apply(false).unwrap();
    assert_eq!(receipt.apply(false), Err(Error::State));
    assert!(!dir.0.join(rel).exists());
    let saved = format!(
        "项目/.zephpane-bin-{}-notes.txt",
        &receipt.key.to_str().unwrap()[..32]
    );
    assert_eq!(dir.file(&saved), b"first draft");
    assert!(ZpTransfer::send(grant.clone(), &saved).is_err());
    grant
        .list("项目", true, |_, _, _| panic!("private file listed"))
        .unwrap();
    dir.put(rel, b"replacement");
    assert!(receipt.apply(true).is_err());
    assert_eq!(dir.file(&saved), b"first draft");
    assert_eq!(dir.file(rel), b"replacement");
    fs::rename(dir.0.join(rel), dir.0.join("kept.txt")).unwrap();
    receipt.apply(true).unwrap();
    assert_eq!(receipt.apply(true), Err(Error::State));
    assert_eq!(receipt.apply(false), Err(Error::State));
    assert_eq!(dir.file(rel), b"first draft");
    let mut stale = Receipt::prepare(grant.clone(), rel).unwrap();
    fs::rename(dir.0.join(rel), dir.0.join("old.txt")).unwrap();
    dir.put(rel, b"first draft");
    assert_eq!(stale.apply(false), Err(Error::Changed));
    let mut plan = Receipt::prepare(grant.clone(), rel).unwrap();
    dir.put(rel, b"newer draft");
    assert_eq!(plan.apply(false), Err(Error::Changed));
    let mut late = Receipt::prepare(grant.clone(), rel).unwrap();
    grant.revoke();
    assert_eq!(late.apply(false), Err(Error::Denied));
    assert_eq!(dir.file(rel), b"newer draft");
}

#[test]
fn recycle_copy_keeps_current_file_and_other_copies() {
    let dir = Sandbox::new();
    fs::create_dir(dir.0.join("工作")).unwrap();
    let grant = dir.grant(READ | CREATE | RECYCLE);
    let path = "工作/记录.txt";
    dir.put(path, b"old");
    let mut receipt = recycle::Receipt::prepare(grant, path).unwrap();
    assert_eq!(receipt.recover_copy(), Err(Error::State));
    receipt.apply(false).unwrap();
    dir.put(path, b"current");
    dir.put("工作/记录 (copy 1).txt", b"other");
    receipt.recover_copy().unwrap();
    let actual = receipt.restored_copy.as_ref().unwrap().to_str().unwrap();
    assert_eq!(actual, "工作/记录 (copy 2).txt");
    assert_eq!(dir.file(actual), b"old");
    assert_eq!(dir.file(path), b"current");
    assert_eq!(dir.file("工作/记录 (copy 1).txt"), b"other");
    assert_eq!(receipt.recover_copy(), Err(Error::State));
}

#[test]
fn recycle_rejects_locked_and_linked_files_and_keeps_recovery_after_revoke() {
    use super::recycle::Receipt;
    let dir = Sandbox::new();
    let grant = dir.grant(READ | CREATE | RECYCLE);
    dir.put("note", b"demo");
    let mut plan = Receipt::prepare(grant.clone(), "note").unwrap();
    let locked = File::open(dir.0.join("note")).unwrap();
    locked.try_lock().unwrap();
    assert!(plan.apply(false).is_err());
    drop(locked);
    fs::hard_link(dir.0.join("note"), dir.0.join("link")).unwrap();
    assert!(plan.apply(false).is_err());
    assert!(Receipt::prepare(grant.clone(), "link").is_err());
    fs::remove_file(dir.0.join("link")).unwrap();
    let mut plan = Receipt::prepare(grant.clone(), "note").unwrap();
    plan.apply(false).unwrap();
    let name = format!(".zephpane-bin-{}-note", &plan.key.to_str().unwrap()[..32]);
    dir.put(&name, b"changed");
    assert_eq!(plan.apply(true), Err(Error::Changed));
    grant.revoke();
    assert_eq!(plan.apply(true), Err(Error::Denied));
    drop(plan);
    assert_eq!(dir.file(&name), b"changed");
    assert!(!dir.0.join("note").exists());
}

impl Drop for Sandbox {
    fn drop(&mut self) {
        fs::remove_dir_all(&self.0).unwrap();
    }
}

fn incoming(g: &Arc<Grant>, path: &str, data: &[u8], base: Option<Hash>) -> ZpTransfer {
    ZpTransfer::receive(g.clone(), path, data.len() as u64, digest(data), base).unwrap()
}

fn write_all(task: &mut ZpTransfer, bytes: &[u8]) {
    for chunk in bytes.chunks(CHUNK) {
        task.write(task.offset, chunk, digest(chunk)).unwrap();
    }
}

fn pump(tx: &mut ZpTransfer, rx: &mut ZpTransfer, stop: u64) {
    let mut buffer = vec![0; CHUNK];
    while rx.offset < stop {
        let offset = rx.offset;
        let cap = (stop - offset).min(CHUNK as u64) as usize;
        let (n, hash) = tx.read(offset, &mut buffer[..cap]).unwrap();
        assert_ne!(n, 0);
        rx.write(offset, &buffer[..n], hash).unwrap();
        assert_eq!(rx.offset, tx.offset);
    }
}

#[test]
fn nested_files_empty_directories_and_reverse_direction() {
    let (one, two) = (Sandbox::new(), Sandbox::new());
    let data: Vec<_> = (0..2 * CHUNK + 11).map(|i| (i % 251) as u8).collect();
    one.put("input", &data);
    for (source, receiver, from, to) in [
        (&one, &two, "input", "项目/资料/示例.bin"),
        (&two, &one, "项目/资料/示例.bin", "reverse/result"),
    ] {
        let mut tx = ZpTransfer::send(source.grant(READ), from).unwrap();
        let mut rx = incoming(&receiver.grant(CREATE), to, &data, None);
        assert_eq!(tx.hash, rx.hash);
        assert_eq!(tx.size, rx.size);
        pump(&mut tx, &mut rx, data.len() as u64);
        assert!(!receiver.0.join(to).exists());
        assert_eq!(tx.read(tx.size, &mut [0; 7]).unwrap().0, 0);
        tx.finish().unwrap();
        rx.finish().unwrap();
        assert_eq!(receiver.file(to), data);
        assert!(!rx.conflict);
        assert_eq!(rx.finish(), Err(Error::State));
    }
    let grant = two.grant(READ | CREATE);
    grant.directory("项目/空目录", true).unwrap();
    incoming(&grant, "项目/空文件", b"", None).finish().unwrap();
    let mut rows = Vec::new();
    grant
        .list("项目", true, |path, dir, size| {
            rows.push((path.to_owned(), dir, size));
            true
        })
        .unwrap();
    assert_eq!(rows.len(), 4);
    assert!(rows.contains(&("项目/空目录".into(), true, 0)));
    assert!(rows.contains(&("项目/空文件".into(), false, 0)));
    assert_eq!(
        rows.last().unwrap(),
        &("项目/资料/示例.bin".into(), false, data.len() as u64)
    );
    assert_eq!(grant.list("", false, |_, _, _| false), Err(Error::Stopped));
    let mut count = 0;
    grant
        .list("", false, |_, _, _| {
            count += 1;
            true
        })
        .unwrap();
    assert_eq!(count, 1);
}

#[test]
fn invalid_paths_and_wrong_rights_never_start_io() {
    let dir = Sandbox::new();
    let grant = dir.grant(READ | CREATE);
    for path in [
        "",
        ".",
        "..",
        "./f",
        "../x",
        "/abs",
        "a//b",
        "a/",
        "a/./b",
        "a/../b",
        "a\\b",
        "C:/x",
        "//server/a",
        "file:stream",
        "x.",
        "name ",
        "prn",
        "a/NUL.ext",
        "COM1.log",
        "lpt².exe",
        "cOn .txt",
        "conout$",
        "aux",
        "x\0y",
        "x\ny",
        ".Zephpane-data",
        "file\u{202e}exe.txt",
        "hidden\u{2067}.jpg",
        "a/?",
    ] {
        assert!(ZpTransfer::send(grant.clone(), path).is_err(), "{path}");
        assert!(
            ZpTransfer::receive(grant.clone(), path, 0, digest(b""), None).is_err(),
            "{path}"
        );
    }
    assert_eq!(validate(&"x/".repeat(64)), Err(Error::Limit));
    assert!(Grant::new(Path::new("relative"), READ).is_err());
    assert!(Grant::new(&dir.0, 0).is_err());
    assert!(Grant::new(&dir.0, 8).is_err());
    assert!(matches!(
        ZpTransfer::send(dir.grant(CREATE), "x"),
        Err(Error::Denied)
    ));
    assert!(matches!(
        ZpTransfer::receive(dir.grant(READ), "x", 0, digest(b""), None),
        Err(Error::Denied)
    ));
    assert!(matches!(
        ZpTransfer::receive(grant, "x", 0, digest(b""), Some(digest(b""))),
        Err(Error::Denied)
    ));
    assert_eq!(
        dir.grant(CREATE).list("", true, |_, _, _| true),
        Err(Error::Denied)
    );
    assert!(dir.grant(READ).directory("new", true).is_err());
    assert_eq!(fs::read_dir(&dir.0).unwrap().count(), 0);
}

#[test]
fn bad_chunks_and_short_or_tampered_final_file_are_never_published() {
    let dir = Sandbox::new();
    let grant = dir.grant(READ | CREATE);
    let mut rx = incoming(&grant, "one", b"abcdef", None);
    assert_eq!(rx.write(0, b"", digest(b"")), Err(Error::Invalid));
    assert_eq!(
        rx.write(0, &vec![0; CHUNK + 1], [0; 32]),
        Err(Error::Invalid)
    );
    assert_eq!(rx.write(0, b"abc", [0; 32]), Err(Error::Integrity));
    assert_eq!(
        rx.write(u64::MAX, b"abc", digest(b"abc")),
        Err(Error::Offset)
    );
    assert_eq!(
        rx.write(0, b"abcdefg", digest(b"abcdefg")),
        Err(Error::Offset)
    );
    assert_eq!(rx.offset, 0);
    write_all(&mut rx, b"abc");
    assert_eq!(rx.write(0, b"abc", digest(b"abc")), Err(Error::Offset));
    assert_eq!(rx.finish(), Err(Error::Offset));
    write_all(&mut rx, b"xyz");
    assert_eq!(rx.finish(), Err(Error::Integrity));
    assert!(!dir.0.join("one").exists());
    grant
        .list("", true, |_, _, _| panic!("private file leaked"))
        .unwrap();
    rx.cancel().unwrap();
    assert_eq!(rx.finish(), Err(Error::State));
    assert_eq!(fs::read_dir(&dir.0).unwrap().count(), 0);
}

#[test]
fn verified_resume_trims_only_uncommitted_suffix_and_rejects_a_changed_prefix() {
    let dir = Sandbox::new();
    let data = b"abcdefghijk";
    let grant = dir.grant(CREATE);
    let mut rx = incoming(&grant, "one", data, None);
    write_all(&mut rx, &data[..4]);
    write_all(&mut rx, &data[4..6]);
    drop(rx);
    let (part, blocks) = dir.stages();
    File::options()
        .append(true)
        .open(&part)
        .unwrap()
        .write_all(b"xx")
        .unwrap();
    File::options()
        .append(true)
        .open(&blocks)
        .unwrap()
        .write_all(b"short")
        .unwrap();
    let rx = incoming(&grant, "one", data, None);
    assert_eq!(rx.offset, 6);
    drop(rx);
    fs::write(&part, b"badbad").unwrap();
    assert!(matches!(
        ZpTransfer::receive(grant.clone(), "one", data.len() as u64, digest(data), None),
        Err(Error::Integrity)
    ));
    assert_eq!(fs::read(&part).unwrap(), b"badbad");
    fs::write(part, &data[..6]).unwrap();
    let mut rx = incoming(&grant, "one", data, None);
    write_all(&mut rx, &data[6..]);
    rx.finish().unwrap();
    assert_eq!(dir.file("one"), data);
    assert_eq!(fs::read_dir(&dir.0).unwrap().count(), 1);
}

#[test]
fn revoke_stops_new_calls_active_tasks_and_old_callbacks() {
    let dir = Sandbox::new();
    dir.put("src", b"four");
    let grant = dir.grant(READ | CREATE);
    let mut tx = ZpTransfer::send(grant.clone(), "src").unwrap();
    let mut rx = incoming(&grant, "dst", b"four", None);
    pump(&mut tx, &mut rx, 2);
    assert_eq!(tx.finish(), Err(Error::Offset));
    assert_eq!(
        grant.list("", false, |_, _, _| {
            grant.revoke();
            true
        }),
        Err(Error::Denied)
    );
    assert_eq!(tx.read(2, &mut [0; 2]), Err(Error::Denied));
    assert_eq!(rx.write(2, b"ur", digest(b"ur")), Err(Error::Denied));
    assert_eq!(rx.cancel(), Err(Error::Denied));
    assert_eq!(rx.finish(), Err(Error::Denied));
    assert!(ZpTransfer::send(grant, "src").is_err());
    drop(rx);
    let mut resumed = incoming(&dir.grant(CREATE), "dst", b"four", None);
    assert_eq!(resumed.offset, 2);
    write_all(&mut resumed, b"ur");
    resumed.finish().unwrap();
    assert_eq!(dir.file("dst"), b"four");
}

#[test]
fn conflict_preserves_both_and_explicit_writeback_allows_backup_restore() {
    let dir = Sandbox::new();
    let grant = dir.grant(CREATE | WRITEBACK);
    let new = b"remote edits";
    let old = b"original";
    dir.put("file.txt", old);
    let mut copy = incoming(&grant, "file.txt", new, None);
    write_all(&mut copy, new);
    copy.finish().unwrap();
    assert!(copy.conflict);
    assert_eq!(dir.file(copy.path.to_str().unwrap()), new);
    assert_eq!(dir.file("file.txt"), old);
    let mut edit = incoming(&grant, "file.txt", new, Some(digest(old)));
    write_all(&mut edit, new);
    edit.finish().unwrap();
    assert!(!edit.conflict);
    let backup = edit.backup.to_str().unwrap();
    assert_eq!(dir.file(backup), old);
    assert_eq!(dir.file("file.txt"), new);
    let mut restore = incoming(&grant, "file.txt", &dir.file(backup), Some(digest(new)));
    write_all(&mut restore, &dir.file(backup));
    restore.finish().unwrap();
    assert_eq!(dir.file("file.txt"), old);
    assert_eq!(dir.file(restore.backup.to_str().unwrap()), new);
    assert_eq!(dir.file(backup), old);
}

#[test]
fn stale_original_including_across_pause_gets_a_separate_copy() {
    for scenario in [
        "wrong base",
        "changed",
        "missing",
        "replaced on pause",
        "locked",
    ] {
        let dir = Sandbox::new();
        dir.put("document", b"base");
        let grant = dir.grant(CREATE | WRITEBACK);
        let base = Some(digest(if scenario == "wrong base" {
            b"stale"
        } else {
            b"base"
        }));
        let mut task = incoming(&grant, "document", b"incoming", base);
        write_all(&mut task, b"inc");
        let mut lock = None;
        match scenario {
            "changed" => dir.put("document", b"local"),
            "missing" => fs::remove_file(dir.0.join("document")).unwrap(),
            "replaced on pause" => {
                drop(task);
                fs::rename(dir.0.join("document"), dir.0.join("old")).unwrap();
                dir.put("document", b"base");
                task = incoming(&grant, "document", b"incoming", base);
                assert_eq!(task.offset, 3);
            }
            "locked" => {
                let f = File::open(dir.0.join("document")).unwrap();
                f.try_lock().unwrap();
                lock = Some(f);
            }
            _ => (),
        }
        write_all(&mut task, b"oming");
        task.finish().unwrap();
        drop(lock);
        assert!(task.conflict, "{scenario}");
        assert_eq!(dir.file(task.path.to_str().unwrap()), b"incoming");
        match scenario {
            "missing" => assert!(!dir.0.join("document").exists()),
            "changed" => assert_eq!(dir.file("document"), b"local"),
            _ => assert_eq!(dir.file("document"), b"base"),
        }
    }
}

#[test]
fn simultaneous_same_target_tasks_keep_all_versions_and_exclude_duplicate_writers() {
    let dir = Sandbox::new();
    let grant = dir.grant(CREATE);
    let mut one = incoming(&grant, "out", b"one", None);
    assert!(ZpTransfer::receive(dir.grant(CREATE), "out", 3, digest(b"one"), None).is_err());
    let mut two = incoming(&dir.grant(CREATE), "out", b"two", None);
    write_all(&mut one, b"one");
    write_all(&mut two, b"two");
    let sync = std::sync::Barrier::new(2);
    thread::scope(|s| {
        s.spawn(|| {
            sync.wait();
            one.finish().unwrap();
        });
        sync.wait();
        two.finish().unwrap();
    });
    assert_ne!(one.path, two.path);
    assert_ne!(one.conflict, two.conflict);
    assert_eq!(dir.file(one.path.to_str().unwrap()), b"one");
    assert_eq!(dir.file(two.path.to_str().unwrap()), b"two");
}

#[cfg(windows)]
#[test]
fn windows_exclusive_handles_keep_the_original_and_a_separate_writeback_copy() {
    use std::os::windows::fs::OpenOptionsExt;
    for timing in [
        "before",
        "before_then_release",
        "during",
        "resuming",
        "deny_delete",
    ] {
        let dir = Sandbox::new();
        let name = "报告.txt";
        let grant = dir.grant(READ | CREATE | WRITEBACK);
        dir.put(name, b"local");
        let open = |mode| {
            File::options()
                .read(true)
                .share_mode(mode)
                .open(dir.0.join(name))
                .unwrap()
        };
        let receive = || incoming(&grant, name, b"received", Some(digest(b"local")));
        let mut held = None;
        if timing.starts_with("before") {
            held = Some(open(0));
            assert!(matches!(
                ZpTransfer::send(grant.clone(), name),
                Err(Error::Busy)
            ));
        }
        let mut task = receive();
        write_all(&mut task, b"rece");
        match timing {
            "before_then_release" => held = None,
            "during" => held = Some(open(0)),
            "resuming" => {
                drop(task);
                held = Some(open(0));
                task = receive();
                assert_eq!(task.offset, 4);
            }
            "deny_delete" => held = Some(open(1)), // FILE_SHARE_READ only
            _ => (),
        }
        write_all(&mut task, b"ived");
        task.finish().unwrap();
        drop(held);
        assert!(task.conflict, "{timing}");
        assert!(task.backup.is_empty());
        assert_ne!(task.path.to_str().unwrap(), name);
        assert_eq!(dir.file(name), b"local");
        assert_eq!(dir.file(task.path.to_str().unwrap()), b"received");
        assert_eq!(fs::read_dir(&dir.0).unwrap().count(), 2);
    }
}

#[test]
fn changed_source_is_not_approved_for_commit() {
    let dir = Sandbox::new();
    dir.put("source", b"abcdef");
    let mut task = ZpTransfer::send(dir.grant(READ), "source").unwrap();
    assert_eq!(task.finish(), Err(Error::Offset));
    assert_eq!(task.read(0, &mut [0; 4]).unwrap().0, 4);
    assert_eq!(task.read(1, &mut [0; 2]), Err(Error::Offset));
    assert_eq!(task.read(4, &mut [0; 2]).unwrap().0, 2);
    // Windows may reject the competing write while our handle is open.
    if fs::write(dir.0.join("source"), b"xxxxxx").is_ok() {
        assert_eq!(task.finish(), Err(Error::Changed));
    } else {
        assert_eq!(dir.file("source"), b"abcdef");
    }
}

#[test]
fn ffi_rejects_invalid_hash_and_revoked_reads_leave_buffers_untouched() {
    use super::ffi::*;
    let dir = Sandbox::new();
    dir.put("in", b"abc");
    let path = CString::new(dir.0.to_str().unwrap()).unwrap();
    let grant = unsafe { zp_files_new(path.as_ptr(), READ | CREATE) }.unwrap();
    let mut raw = std::ptr::null_mut();
    assert_eq!(
        unsafe {
            zp_file_receive(
                Some(&grant),
                c"out".as_ptr(),
                3,
                c"bad".as_ptr(),
                std::ptr::null(),
                &mut raw,
            )
        },
        Error::Invalid as i32
    );
    assert!(raw.is_null());
    assert_eq!(
        unsafe { zp_file_send(Some(&grant), c"in".as_ptr(), &mut raw) },
        0
    );
    let mut task = unsafe { Box::from_raw(raw) };
    let mut bytes = [0xab; 3];
    let mut hash = [0x30; 65];
    let mut read = |task: &mut ZpTransfer| unsafe {
        zp_file_read(Some(task), 0, bytes.as_mut_ptr(), 3, hash.as_mut_ptr())
    };
    zp_files_free(Some(grant));
    assert_eq!(read(&mut task), Error::Denied as i32);
    assert_eq!(bytes, [0xab; 3]);
    assert_eq!(hash, [0x30; 65]);
    zp_file_free(Some(task));
}

#[test]
fn full_checkpoint_after_disconnect_requires_sender_eof() {
    let (sender, receiver) = (Sandbox::new(), Sandbox::new());
    sender.put("source", b"text");
    let mut first = incoming(&receiver.grant(CREATE), "copy", b"text", None);
    write_all(&mut first, b"text");
    drop(first);
    let mut tx = ZpTransfer::send(sender.grant(READ), "source").unwrap();
    let mut rx = incoming(&receiver.grant(CREATE), "copy", b"text", None);
    assert_eq!(rx.offset, tx.size);
    assert_eq!(tx.read(rx.offset, &mut [0; 1]).unwrap().0, 0);
    tx.finish().unwrap();
    rx.finish().unwrap();
    assert_eq!(receiver.file("copy"), b"text");
}

#[test]
fn hard_links_and_preplanted_checkpoint_files_are_refused() {
    let dir = Sandbox::new();
    let other = Sandbox::new();
    other.put("private", b"must survive");
    fs::hard_link(other.0.join("private"), dir.0.join("alias")).unwrap();
    let grant = dir.grant(READ | CREATE | WRITEBACK);
    assert!(ZpTransfer::send(grant.clone(), "alias").is_err());
    assert!(ZpTransfer::receive(grant.clone(), "alias", 0, digest(b""), None).is_err());
    let mut rx = incoming(&grant, "out", b"x", None);
    let (part, blocks) = dir.stages();
    rx.cancel().unwrap();
    fs::hard_link(other.0.join("private"), &part).unwrap();
    fs::write(blocks, [0; 104]).unwrap();
    assert!(ZpTransfer::receive(grant, "out", 1, digest(b"x"), None).is_err());
    assert_eq!(other.file("private"), b"must survive");
}

#[cfg(unix)]
#[test]
fn symlinks_fifos_and_directory_replacement_never_redirect_io() {
    use std::os::unix::ffi::OsStrExt;
    use std::os::unix::fs::symlink;
    let dir = Sandbox::new();
    let other = Sandbox::new();
    other.put("secret", b"untouched");
    let grant = dir.grant(READ | CREATE | WRITEBACK);
    symlink(&other.0, dir.0.join("link")).unwrap();
    symlink(other.0.join("secret"), dir.0.join("leaf")).unwrap();
    let fifo = CString::new(dir.0.join("pipe").as_os_str().as_bytes()).unwrap();
    assert_eq!(unsafe { libc::mkfifo(fifo.as_ptr(), 0o600) }, 0);
    assert!(Grant::new(&dir.0.join("link"), READ).is_err());
    for path in ["link/secret", "leaf", "pipe"] {
        assert!(ZpTransfer::send(grant.clone(), path).is_err());
        assert!(ZpTransfer::receive(grant.clone(), path, 1, digest(b"x"), None).is_err());
    }
    grant
        .list("", true, |_, _, _| panic!("link or FIFO in list"))
        .unwrap();
    let mut task = incoming(&grant, "work/file", b"hi", None);
    write_all(&mut task, b"h");
    fs::rename(dir.0.join("work"), dir.0.join("moved")).unwrap();
    symlink(&other.0, dir.0.join("work")).unwrap();
    assert!(task.write(1, b"i", digest(b"i")).is_err());
    assert!(task.cancel().is_err());
    assert!(!other.0.join("file").exists());
    assert_eq!(other.file("secret"), b"untouched");
}

#[cfg(unix)]
#[test]
fn substituting_link_at_commit_or_cancel_preserves_foreign_data() {
    use std::os::unix::fs::symlink;
    let dir = Sandbox::new();
    let other = Sandbox::new();
    other.put("secret", b"untouched");
    let mut rx = incoming(&dir.grant(CREATE), "file", b"x", None);
    write_all(&mut rx, b"x");
    symlink(other.0.join("secret"), dir.0.join("file")).unwrap();
    assert!(rx.finish().is_err());
    let (part, _) = dir.stages();
    fs::rename(&part, dir.0.join("moved")).unwrap();
    symlink(other.0.join("secret"), &part).unwrap();
    assert!(rx.cancel().is_err());
    assert!(part.is_symlink());
    assert_eq!(other.file("secret"), b"untouched");
}

#[test]
fn full_disk_in_data_or_journal_restarts_at_last_acknowledged_byte() {
    struct Quota(File, usize, io::ErrorKind);
    impl Write for Quota {
        fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
            if self.1 == 0 {
                return Err(self.2.into());
            }
            let n = self.0.write(&bytes[..self.1.min(bytes.len())])?;
            self.1 -= n;
            Ok(n)
        }
        fn flush(&mut self) -> io::Result<()> {
            self.0.flush()
        }
    }

    // Every possible short write, including no progress and a journal
    // missing only its final byte. Never fill the host filesystem.
    for (data_limit, record_limit) in (0..5).map(|n| (n, 40)).chain((0..40).map(|n| (5, n))) {
        let dir = Sandbox::new();
        dir.put("file", b"original");
        let grant = dir.grant(CREATE);
        let mut first = incoming(&grant, "file", b"new data", None);
        write_all(&mut first, b"new");
        drop(first);
        let (part, log) = dir.stages();
        let mut body = Quota(
            File::options().append(true).open(part).unwrap(),
            data_limit,
            io::ErrorKind::StorageFull,
        );
        let mut records = Quota(
            File::options().append(true).open(log).unwrap(),
            record_limit,
            io::ErrorKind::QuotaExceeded,
        );
        assert_eq!(
            receive::append_record(&mut body, &mut records, b" data", &[0; 40]),
            Err(Error::Full)
        );
        assert_eq!(dir.file("file"), b"original");
        drop((body, records));
        let mut resumed = incoming(&grant, "file", b"new data", None);
        assert_eq!(resumed.offset, 3);
        write_all(&mut resumed, b" data");
        resumed.finish().unwrap();
        assert_eq!(dir.file("file"), b"original");
        assert_eq!(dir.file(resumed.path.to_str().unwrap()), b"new data");
    }
}

#[test]
fn case_mismatch_and_readonly_files_are_not_replaced() {
    let dir = Sandbox::new();
    let grant = dir.grant(CREATE | WRITEBACK);
    dir.put("Data.txt", b"local");
    let mut task = incoming(&grant, "data.txt", b"edit", Some(digest(b"local")));
    write_all(&mut task, b"edit");
    task.finish().unwrap();
    assert!(task.conflict);
    assert_eq!(dir.file("Data.txt"), b"local");
    assert_eq!(dir.file(task.path.to_str().unwrap()), b"edit");
    let path = dir.0.join("Data.txt");
    let saved = fs::metadata(&path).unwrap().permissions();
    let mut readonly = saved.clone();
    readonly.set_readonly(true);
    fs::set_permissions(&path, readonly).unwrap();
    let mut task = incoming(&grant, "Data.txt", b"second", Some(digest(b"local")));
    write_all(&mut task, b"second");
    task.finish().unwrap();
    fs::set_permissions(path, saved).unwrap();
    assert!(task.conflict);
    assert_eq!(dir.file("Data.txt"), b"local");
    assert_eq!(dir.file(task.path.to_str().unwrap()), b"second");
}

#[test]
fn revocation_from_another_thread_prevents_further_writes_and_publication() {
    let dir = Sandbox::new();
    let grant = dir.grant(CREATE);
    let mut task = incoming(&grant, "file", b"abc", None);
    write_all(&mut task, b"ab");
    let barrier = std::sync::Barrier::new(2);
    thread::scope(|s| {
        s.spawn(|| {
            barrier.wait();
            assert_eq!(task.write(2, b"c", digest(b"c")), Err(Error::Denied));
            assert_eq!(task.finish(), Err(Error::Denied));
        });
        grant.revoke();
        barrier.wait();
    });
    assert!(!dir.0.join("file").exists());
    drop(task);
    assert_eq!(incoming(&dir.grant(CREATE), "file", b"abc", None).offset, 2);
}

#[cfg(unix)]
#[test]
fn replacing_the_grant_root_invalidates_nested_handles() {
    let dir = Sandbox::new();
    let root = dir.0.join("authorized");
    fs::create_dir(&root).unwrap();
    let grant = Grant::new(&root, CREATE).unwrap();
    let mut task = incoming(&grant, "child/file", b"content", None);
    write_all(&mut task, b"content");
    let moved = dir.0.join("moved");
    fs::rename(&root, &moved).unwrap();
    fs::create_dir(&root).unwrap();
    fs::rename(moved.join("child"), root.join("child")).unwrap();
    assert_eq!(task.finish(), Err(Error::Changed));
    assert!(task.cancel().is_err());
    assert!(!root.join("child/file").exists());
}

#[cfg(windows)]
#[test]
fn junctions_cannot_extend_a_windows_grant() {
    use std::os::windows::process::CommandExt;
    let sandbox = Sandbox::new();
    let root = sandbox.0.join("authorized");
    fs::create_dir(&root).unwrap();
    fs::create_dir(sandbox.0.join("outside")).unwrap();
    sandbox.put("outside/file", b"private");
    // Local NTFS junctions need no symlink privilege. All components are
    // literal test names under this test's random temporary directory.
    let result = std::process::Command::new("cmd.exe")
        .creation_flags(0x0800_0000)
        .current_dir(&sandbox.0)
        .args(["/d", "/c", "mklink", "/J", "authorized\\link", "outside"])
        .output()
        .unwrap();
    assert!(
        result.status.success(),
        "fixture creation failed: {result:?}"
    );
    let grant = Grant::new(&root, READ | CREATE).unwrap();
    assert!(Grant::new(&root.join("link"), READ).is_err());
    assert!(ZpTransfer::send(grant.clone(), "link/file").is_err());
    assert!(ZpTransfer::receive(grant.clone(), "link/new", 1, digest(b"x"), None).is_err());
    grant
        .list("", true, |_, _, _| panic!("junction leaked"))
        .unwrap();
    assert_eq!(sandbox.file("outside/file"), b"private");
    assert!(!sandbox.0.join("outside/new").exists());
    fs::remove_dir(root.join("link")).unwrap();
}

#[test]
#[ignore = "explicit 1 GiB transfer exercise, requires 2 GiB of scratch space"]
fn gibibyte_resume() {
    let start = Instant::now();
    let (sender, receiver) = (Sandbox::new(), Sandbox::new());
    const TOTAL: u64 = 1 << 30;
    const STOP: u64 = 397 * 1024 * 1024 + 123;
    let mut src = File::create(sender.0.join("sample.bin")).unwrap();
    let mut seed = 0x6570_685a_u32;
    let mut block = vec![0; CHUNK];
    let mut reference = Sha256::new();
    for index in 0..TOTAL / CHUNK as u64 {
        for item in block.as_chunks_mut::<4>().0 {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            item.copy_from_slice(&seed.to_le_bytes());
        }
        block[..8].copy_from_slice(&index.to_le_bytes());
        src.write_all(&block).unwrap();
        reference.update(&block);
    }
    src.sync_all().unwrap();
    drop(src);
    let expected: Hash = reference.finalize().into();
    // Independent C++ fixture generator piped through shasum -a 256.
    assert_eq!(
        hex(&expected),
        "3cf98b7116fb7e80ae9440953378bea34ab7af64712274683d8328aec831f063"
    );
    let prepared = Instant::now();
    for stop in [STOP, TOTAL] {
        let mut tx = ZpTransfer::send(sender.grant(READ), "sample.bin").unwrap();
        assert_eq!(tx.size, TOTAL);
        assert_eq!(tx.hash, expected);
        let mut rx =
            ZpTransfer::receive(receiver.grant(CREATE), "sample.bin", tx.size, tx.hash, None)
                .unwrap();
        assert_eq!(rx.offset, if stop == STOP { 0 } else { STOP });
        pump(&mut tx, &mut rx, stop);
        assert!(!receiver.0.join("sample.bin").exists());
        if stop == STOP {
            assert_eq!(rx.finish(), Err(Error::Offset));
            tx.grant.revoke();
            rx.grant.revoke();
        } else {
            tx.finish().unwrap();
            rx.finish().unwrap();
        }
    }
    let committed = Instant::now();
    let mut observed = Sha256::new();
    assert_eq!(
        io::copy(
            &mut File::open(receiver.0.join("sample.bin")).unwrap(),
            &mut observed
        )
        .unwrap(),
        TOTAL
    );
    assert_eq!(&observed.finalize()[..], &expected);
    assert_eq!(fs::read_dir(&receiver.0).unwrap().count(), 1);
    drop((sender, receiver));
    eprintln!(
        "bytes={TOTAL} resume={STOP} sha256={} prepare={:?} transfer={:?} verify_and_cleanup={:?} total={:?}",
        hex(&expected),
        prepared.duration_since(start),
        committed.duration_since(prepared),
        committed.elapsed(),
        start.elapsed()
    );
}
