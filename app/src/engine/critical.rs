//! The headset's small partitions that nobody could make again, copied to this PC before an installation writes anything.
//!
//! What: `KEPT` of installer/blocks.py, which says what each one holds: the factory calibration (`persist`, `private`), Meta's maps
//! (`vision`), the modem's settings, the bootloader's state, the secure world's, and the small images of the boot chain. An installation
//! writes none of them, and the headset refuses to have them written (`PARTS` there). But if one is lost, by a fault of ours, of the storage or of
//! somebody's own fastboot, the headset has no other copy of it. They are read only, and the app has nothing that puts them back.
//!
//! Where: in the settings' folder (sys::config_dir), `partitions-ID/NAME.img`, with `NAME.img.sha256` beside it as sha256sum writes it.
//! ID is a hash of the serial number. Each is a plain image, byte for byte what the partition holds; its zeros take no room on
//! the disk (a sparse file). Until 2026-12-25 `persist` alone was kept, as `calibration-ID.img`: a plain image too, which stays the copy of it.
//!
//! They hold keys and identifiers of this one headset, so they never leave this folder: no log and no report names them. A copy is made once
//! per headset. It never holds an installation up: what fails is left out, without a word, for the next one.
use super::agent::Agent;
use super::web::hex;
use super::work::{ROOM, Work};
use super::{Fault, Res, backup, other};
use crate::sys;
use serde_json::json;
use sha2::{Digest, Sha256};
use std::fs::File;
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

const PIECE: u64 = 4 << 20;
const BLOCK: usize = 4096;
/// A piece's two maps (installer/blocks.py): which blocks hold something, which are zeros.
const MAP: usize = 128;
/// The largest partition that is looked at, and how much of one may be anything but zeros: `vision` has 512 MB, and how full it is depends on
/// the headset. 64 MB are two seconds of the cable.
const BIGGEST: u64 = 512 << 20;
const MOST: u64 = 64 << 20;
/// All of them together: a slow cable must not make the installation wait.
const PATIENCE: Duration = Duration::from_secs(45);

impl Work {
    /// Before anything is written on the headset. What is there already is not made again.
    pub fn keep_critical(&self, agent: &Agent) {
        // (it fails only before it asked for anything)
        if self.keep_missing(agent).unwrap_or(false) {
            let _ = agent.post("/copied", &json!({}));
        }
    }

    /// Whether the headset was asked for a piece: it then waits to be told that there is no more.
    fn keep_missing(&self, agent: &Agent) -> Res<bool> {
        let info = agent.get("/info")?;
        // A copy takes the place of the last job in what the installer says of itself. One that runs refuses it, and the end of an
        // installation must not be forgotten: without its boot image the headset would be sent back to a system that is gone.
        if info["state"] == "running" || info["state"] == "done" && (info["job"] == "install" || info["job"] == "boot") {
            return Ok(false);
        }
        let said = agent.get("/parts")?;
        let id = backup::ident(agent.who()).or_else(|| said["id"].as_str().map(str::to_string)).filter(|i| plain(i)).ok_or_else(|| other("no headset"))?;
        // (an installer from before 2026-12-25 names none, and gives this one)
        let list: Vec<(String, Option<u64>)> = match said["kept"].as_array() {
            Some(l) => l.iter().filter_map(|p| Some((p["name"].as_str()?.to_string(), Some(p["size"].as_u64()?)))).collect(),
            None => vec![("persist".into(), None)],
        };
        let dir = folder(&id)?;
        let (until, mut asked) = (Instant::now() + PATIENCE, false);
        for (name, size) in list {
            if !plain(&name) || size.is_some_and(|n| n == 0 || n > BIGGEST) || there(&dir, &id, &name, size) {
                continue;
            }
            // (what the installation itself needs of the disk comes first)
            if sys::free_space(&dir).is_some_and(|n| n < ROOM + size.unwrap_or(MOST).min(MOST)) {
                continue;
            }
            asked = true;
            let new = dir.join(format!("{name}.img.part"));
            if self.fetch(agent, &dir, &name, size, until).is_err() {
                let _ = std::fs::remove_file(new);
                if self.stop.check().is_err() || Instant::now() > until || !agent.ours() {
                    break;
                }
            }
        }
        Ok(asked)
    }

    /// One partition, under another name until it is whole and on the disk.
    fn fetch(&self, agent: &Agent, dir: &Path, name: &str, size: Option<u64>, until: Instant) -> Res<()> {
        let (new, image) = (dir.join(format!("{name}.img.part")), dir.join(format!("{name}.img")));
        let mut f = private_file(&new)?;
        sparse(&f);
        let (mut at, mut full, mut sha) = (0u64, 0u64, Sha256::new());
        while size.is_none_or(|s| at < s) {
            self.stop.check()?;
            if Instant::now() > until {
                return Err(other("too slow"));
            }
            let path = format!("/chunk?part={name}&n={}", at / PIECE);
            let ask = || agent.bytes_within(&path, Duration::from_secs(20)); // (it takes a tenth of a second)
            let p = match ask() {
                // (once more, from this same headset)
                Err(_) if agent.ours() => ask()?,
                p => p?,
            };
            full += p.len().saturating_sub(2 * MAP) as u64;
            let d = piece(&p)?;
            let whole = size.map_or(d.len() as u64, |s| PIECE.min(s - at));
            if d.len() as u64 != whole || full > MOST || at + whole > BIGGEST {
                return Err(other("not the size it should have"));
            }
            sha.update(&d);
            // (the zeros are left out of the file: they are read as zeros all the same)
            for b in d.chunks(1 << 16) {
                if b.iter().any(|x| *x != 0) {
                    f.seek(SeekFrom::Start(at))?;
                    f.write_all(b)?;
                }
                at += b.len() as u64;
            }
            if whole < PIECE {
                break;
            }
        }
        if at == 0 {
            return Err(other("it is empty"));
        }
        f.set_len(at)?;
        f.sync_all()?;
        drop(f);
        let mut s = private_file(&beside(&image))?;
        writeln!(s, "{} *{name}.img", hex(&sha.finalize()))?;
        s.sync_all()?;
        Ok(std::fs::rename(new, image)?)
    }
}

/// A name that is one word, so that no answer of a headset leads out of the folder.
fn plain(name: &str) -> bool {
    !name.is_empty() && name.len() < 40 && name.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_')
}

fn beside(image: &Path) -> PathBuf {
    image.with_extension("img.sha256")
}

/// Is a whole copy of this partition there? One that was damaged since does not have its sum any more.
fn there(dir: &Path, id: &str, name: &str, size: Option<u64>) -> bool {
    let long = |p: &Path| std::fs::metadata(p).is_ok_and(|m| size.map_or(m.len() > 0, |s| s == m.len()));
    let old = sys::config_dir().join(format!("calibration-{id}.img"));
    if name == "persist" && long(&old) {
        only_mine(&old, 0o600);
        return true;
    }
    let image = dir.join(format!("{name}.img"));
    let sum = || -> std::io::Result<String> {
        let (mut f, mut sha, mut b) = (File::open(&image)?, Sha256::new(), vec![0; 1 << 20]);
        while let n @ 1.. = f.read(&mut b)? {
            sha.update(&b[..n]);
        }
        Ok(hex(&sha.finalize()))
    };
    long(&image) && std::fs::read_to_string(beside(&image)).is_ok_and(|s| sum().is_ok_and(|h| s.split(' ').next() == Some(&h)))
}

/// The bytes of a piece as it travels. Every block is told as one or the other; behind the partition's end, as neither.
fn piece(p: &[u8]) -> Res<Vec<u8>> {
    let wrong = || Fault::Other("a piece is not whole".into());
    let (maps, mut data) = p.split_at_checked(2 * MAP).ok_or_else(wrong)?;
    let bit = |m: &[u8], k: usize| m[k / 8] >> (k % 8) & 1 == 1;
    let kind = |k: usize| (bit(&maps[..MAP], k), bit(&maps[MAP..], k));
    let blocks = (0..8 * MAP).take_while(|k| kind(*k) != (false, false)).count();
    let mut out = Vec::with_capacity(blocks * BLOCK);
    for k in 0..blocks {
        if kind(k).0 {
            // (the last one of a partition may be shorter)
            let (b, rest) = data.split_at(BLOCK.min(data.len()));
            if b.is_empty() || b.len() < BLOCK && k + 1 < blocks {
                return Err(wrong());
            }
            out.extend_from_slice(b);
            data = rest;
        } else {
            out.resize(out.len() + BLOCK, 0);
        }
    }
    if !data.is_empty() || (blocks..8 * MAP).any(|k| kind(k) != (false, false)) { Err(wrong()) } else { Ok(out) }
}

/// This headset's folder, for the PC's user alone. (On Windows the settings' folder is in their profile, closed to the others.)
fn folder(id: &str) -> Res<PathBuf> {
    let d = sys::config_dir().join(format!("partitions-{id}"));
    std::fs::create_dir_all(&d)?;
    only_mine(&d, 0o700);
    Ok(d)
}

fn private_file(p: &Path) -> std::io::Result<File> {
    let mut o = File::options();
    o.write(true).create(true).truncate(true);
    #[cfg(unix)]
    std::os::unix::fs::OpenOptionsExt::mode(&mut o, 0o600);
    let f = o.open(p)?;
    only_mine(p, 0o600);
    Ok(f)
}

#[cfg(unix)]
fn only_mine(p: &Path, mode: u32) {
    use std::os::unix::fs::PermissionsExt;
    let _ = std::fs::set_permissions(p, std::fs::Permissions::from_mode(mode));
}

#[cfg(not(unix))]
fn only_mine(_: &Path, _: u32) {}

/// Windows keeps room for what a file skips, unless it is told not to. The others do not.
#[cfg(windows)]
fn sparse(f: &File) {
    use std::os::windows::io::AsRawHandle;
    const FSCTL_SET_SPARSE: u32 = 0x900C4;
    let (none, mut n) = (std::ptr::null(), 0);
    unsafe {
        windows_sys::Win32::System::IO::DeviceIoControl(f.as_raw_handle(), FSCTL_SET_SPARSE, none, 0, std::ptr::null_mut(), 0, &mut n, std::ptr::null_mut())
    };
}

#[cfg(not(windows))]
fn sparse(_: &File) {}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::engine::fake::{At, Fake, Quest, image, plug};
    use crate::engine::meta::Versions;
    use crate::engine::web::Channel;
    use crate::engine::{Event, Stop};
    use crate::settings::{self, Running};
    use std::sync::{Arc, Mutex};

    /// Something of its own at both ends and across two pieces, zeros in between.
    fn data(size: usize, seed: u8) -> Vec<u8> {
        let mut d = vec![0; size];
        let own = |i: usize| (i as u8).wrapping_mul(31) ^ seed | 1;
        for at in [0, (4 << 20) - 5000, size.saturating_sub(6000)] {
            d.iter_mut().enumerate().skip(at).take(6000).for_each(|(i, b)| *b = own(i));
        }
        d
    }

    fn small() -> Vec<(&'static str, Option<Vec<u8>>)> {
        vec![
            ("persist", Some(data(9 << 20, 1))),
            ("private", Some(data((5 << 20) + 4096, 2))),
            ("vision", Some(vec![0; 6 << 20])),
            ("devinfo", Some(data(4096, 3))),
        ]
    }

    /// A headset that is in Android, with nothing of it on the PC yet.
    fn quest(serial: &str) -> (Fake, Work, Arc<Mutex<String>>) {
        image();
        let f = plug(&[(serial, At::Android)]);
        f.change(|q| q[0].kept = small());
        let _ = std::fs::remove_dir_all(place(serial));
        let _ = std::fs::remove_file(old(serial));
        let said = Arc::new(Mutex::new(String::new()));
        let log = said.clone();
        let tell = Arc::new(move |e: Event| *log.lock().unwrap() += &format!("{e:?}\n"));
        (f, Work { serial: serial.into(), channel: Channel::Local, logs: true, tell, stop: Stop::default() }, said)
    }

    fn place(serial: &str) -> PathBuf {
        sys::config_dir().join(format!("partitions-{}", backup::ident(serial).unwrap()))
    }

    fn old(serial: &str) -> PathBuf {
        sys::config_dir().join(format!("calibration-{}.img", backup::ident(serial).unwrap()))
    }

    fn names(serial: &str) -> Vec<String> {
        let mut l: Vec<_> = std::fs::read_dir(place(serial)).into_iter().flatten().map(|f| f.unwrap().file_name().into_string().unwrap()).collect();
        l.sort();
        l
    }

    fn asked(f: &Fake) -> Vec<String> {
        let mut l = Vec::new();
        f.change(|q| l = std::mem::take(&mut q[0].asked));
        l
    }

    fn all_there(serial: &str) {
        for (n, d) in small() {
            assert!(std::fs::read(place(serial).join(format!("{n}.img"))).unwrap() == d.unwrap(), "{n}: byte for byte");
        }
        assert_eq!(names(serial).len(), 8, "{:?}", names(serial));
    }

    #[test]
    fn an_installation_without_a_backup_keeps_them_once() {
        let (f, w, said) = quest("K1");
        // (what is asked of the headset before it takes the order to erase itself)
        let before = Arc::new(Mutex::new(None));
        let seen = before.clone();
        f.script(move |q: &mut Vec<Quest>, _| {
            if q[0].done.contains(&"/install".to_string()) {
                seen.lock().unwrap().get_or_insert(q[0].asked.len());
            }
        });
        w.install().unwrap();
        all_there("K1");
        assert_eq!(asked(&f).len(), before.lock().unwrap().unwrap(), "all of it before the first write");
        let done = f.done("K1");
        assert!(done.iter().position(|c| c == "/copied") < done.iter().position(|c| c == "/install"));
        assert!(!done.iter().any(|c| c.starts_with("put")));
        let sum = std::fs::read_to_string(place("K1").join("devinfo.img.sha256")).unwrap();
        let mut h = Sha256::new();
        h.update(data(4096, 3));
        assert_eq!(sum, format!("{} *devinfo.img\n", hex(&h.finalize())));
        // nothing of it is told, neither in the window nor in what someone sends us
        let sent = crate::logs::report(&said.lock().unwrap()).to_lowercase();
        for word in ["persist", "private", "devinfo", "partitions-", "calibration", &backup::ident("K1").unwrap()] {
            assert!(!sent.contains(word), "{word}: {sent}");
        }
        assert!(!place("K1").starts_with(crate::logs::folder()) && !place("K1").starts_with(sys::cache_dir()));

        // installed again: nothing is read again, but one that was damaged and one that is not there
        f.change(|q| (q[0].at, q[0].job) = (At::Android, (String::new(), "idle")));
        w.install().unwrap();
        assert!(asked(&f).is_empty());
        let mut d = std::fs::read(place("K1").join("private.img")).unwrap();
        d[3 << 20] ^= 1;
        std::fs::write(place("K1").join("private.img"), d).unwrap();
        std::fs::remove_file(place("K1").join("vision.img")).unwrap();
        f.change(|q| (q[0].at, q[0].job) = (At::Android, (String::new(), "idle")));
        w.install().unwrap();
        assert_eq!(asked(&f), ["private&n=0", "private&n=1", "vision&n=0", "vision&n=1"]);
        all_there("K1");
    }

    #[test]
    fn the_backups_folder_has_nothing_to_do_with_it() {
        let (f, w, _) = quest("K2");
        let d = std::env::temp_dir().join(format!("q1app-critical-elsewhere-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        // as the window and the command line make a backup, then install
        let i = w.installer().unwrap();
        w.keep_critical(&i.agent);
        backup::Copy { agent: &i.agent, tell: w.tell.clone(), stop: w.stop.clone() }.save(&d, &Versions::default()).unwrap();
        drop(i);
        all_there("K2");
        assert!(!asked(&f).is_empty());
        w.install().unwrap();
        assert!(asked(&f).is_empty());
        assert_eq!(std::fs::read_dir(&d).unwrap().count(), 1, "the backup alone");
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn one_that_does_not_read_or_is_not_there_does_not_matter() {
        let (f, w, _) = quest("K3");
        f.change(|q| {
            q[0].kept[1].1 = None;
            q[0].kept.remove(3);
            q[0].kept.push(("../out", Some(data(4096, 9))));
            q[0].kept.push(("fsg", Some(vec![7; 65 << 20]))); // (more than is kept of one)
            q[0].kept.push(("misc", Some(data(8192, 4))));
        });
        w.install().unwrap();
        assert_eq!(f.at("K3"), At::SteamOS);
        let l = names("K3");
        assert_eq!(l.iter().filter(|n| n.ends_with(".img")).collect::<Vec<_>>(), ["misc.img", "persist.img", "vision.img"]);
        assert!(l.iter().all(|n| !n.ends_with(".part")) && !sys::config_dir().join("out.img").exists());
        // an installer from before, that gives nothing whole
        drop(f);
        let (f, w, _) = quest("K3");
        f.change(|q| q[0].kept.clear());
        w.install().unwrap();
        assert!(f.at("K3") == At::SteamOS && names("K3").is_empty());
    }

    #[test]
    fn an_older_installer_gives_the_calibration() {
        // (it names nothing, and says the end of a partition with an empty piece)
        let d = data(8 << 20, 1);
        let mine = d.clone();
        let agent = crate::engine::agent::fake(move |what, _| {
            let end = || [vec![0u8; 256], Vec::new()].concat();
            match what {
                "GET /parts" => (200, json!({"id": "0123456789abcdef"}).to_string().into_bytes()),
                "GET /chunk?part=persist&n=2" => (200, end()),
                w if w.starts_with("GET /chunk?part=persist&n=") => {
                    let n: usize = w[w.len() - 1..].parse().unwrap();
                    (200, [vec![0xff; 128], vec![0; 128], mine[n * PIECE as usize..][..PIECE as usize].to_vec()].concat())
                }
                _ => (200, b"{}".to_vec()),
            }
        });
        let (_f, w, _) = quest("K0");
        let dir = sys::config_dir().join("partitions-0123456789abcdef");
        let _ = std::fs::remove_dir_all(&dir);
        w.keep_critical(&agent);
        assert!(std::fs::read(dir.join("persist.img")).unwrap() == d);
    }

    #[test]
    fn a_copy_that_was_cut_is_never_taken_for_a_whole_one() {
        let (f, w, _) = quest("K4");
        // the cable is pulled in the middle of the second one, for longer than it is asked twice
        let left = Arc::new(Mutex::new(Vec::new()));
        let seen = left.clone();
        f.script(move |q: &mut Vec<Quest>, _| {
            if q[0].asked.len() == 4 && q[0].at == At::Installer {
                q[0].at = At::Out;
                *seen.lock().unwrap() = names("K4");
            }
        });
        let i = w.installer().unwrap();
        w.keep_critical(&i.agent);
        assert!(left.lock().unwrap().contains(&"private.img.part".to_string()), "it was at work: {left:?}");
        assert_eq!(names("K4"), ["persist.img", "persist.img.sha256"]);
        // (the app itself was killed there)
        std::fs::write(place("K4").join("private.img.part"), "half").unwrap();
        std::fs::write(place("K4").join("devinfo.img"), data(4096, 3)).unwrap(); // (no sum: not one of ours)
        f.script(|_, _| {});
        f.change(|q| {
            q[0].at = At::Installer;
            q[0].asked.clear();
        });
        drop(i);
        w.install().unwrap();
        assert!(asked(&f).iter().all(|a| !a.starts_with("persist")));
        all_there("K4");
        // the user gives up meanwhile: nothing is written
        drop(f);
        let (f, w, _) = quest("K4");
        let stop = w.stop.clone();
        f.script(move |q: &mut Vec<Quest>, _| {
            if q[0].asked.len() == 1 {
                stop.stop();
            }
        });
        assert_eq!(w.install(), Err(Fault::Cancelled));
        assert!(!f.done("K4").contains(&"/install".to_string()) && names("K4").is_empty());
    }

    #[test]
    fn the_calibration_of_an_earlier_version_stays_the_one() {
        let (f, w, _) = quest("K5");
        let before = data(9 << 20, 8);
        std::fs::write(old("K5"), &before).unwrap();
        w.install().unwrap();
        assert!(asked(&f).iter().all(|a| !a.starts_with("persist")));
        assert!(std::fs::read(old("K5")).unwrap() == before && !names("K5").contains(&"persist.img".to_string()));
        assert!(names("K5").contains(&"private.img".to_string()));
        // one that is not as long as the partition is no copy of it: a whole one beside it
        drop(f);
        let (f, w, _) = quest("K5");
        std::fs::write(old("K5"), &before[..5000]).unwrap();
        w.install().unwrap();
        all_there("K5");
        assert_eq!(std::fs::read(old("K5")).unwrap().len(), 5000);
        drop(f);
    }

    #[test]
    fn an_installation_that_goes_on() {
        let going = |f: &Fake, w: &Work| {
            settings::set_running(Some(&Running { serial: w.serial.clone(), begun: true, ..Default::default() }));
            w.install().unwrap();
            let done = f.done(&w.serial);
            (asked(f).len(), done.contains(&"/boot".to_string()), done.contains(&"/install".to_string()))
        };
        // cut in the middle, then the headset started again
        let (f, w, _) = quest("K6");
        f.change(|q| q[0].at = At::Installer);
        assert_eq!(going(&f, &w), (8, false, true));
        all_there("K6");
        // the system is whole, its boot image is not written
        drop(f);
        let (f, w, _) = quest("K6");
        f.change(|q| (q[0].at, q[0].steamos) = (At::Installer, true));
        assert_eq!(going(&f, &w), (8, true, false));
        all_there("K6");
        // the same, the installer still there: what it says of its work stays, it is what keeps the headset from being sent back
        drop(f);
        for (job, state) in [("install", "done"), ("boot", "done")] {
            let (f, w, _) = quest("K6");
            f.change(|q| (q[0].at, q[0].steamos, q[0].job) = (At::Installer, true, (job.into(), state)));
            settings::set_running(Some(&Running { serial: w.serial.clone(), begun: true, ..Default::default() }));
            w.install().unwrap();
            assert!(asked(&f).is_empty() && names("K6").is_empty(), "{job}");
        }
    }

    #[test]
    fn nothing_of_it_is_ever_written_back() {
        // (installer/blocks.py's own list: what may be written has none of these)
        let text = include_str!("../../../installer/blocks.py");
        let list = text.split_once("\nKEPT = (").unwrap().1.split_once("\n)\n").unwrap().0;
        let kept: Vec<_> = list.split('"').skip(1).step_by(2).collect();
        assert!(["persist", "private", "vision", "devinfo", "modemst1", "xbl"].iter().all(|n| kept.contains(n)), "{kept:?}");
        assert!(backup::PARTS.iter().all(|p| !kept.contains(p) && !kept.contains(&p.trim_end_matches("_a").trim_end_matches("_b"))));
    }

    #[test]
    fn pieces() {
        let of = |full: &[u8], zero: &[u8], data: &[u8]| {
            let mut p = vec![0; 256];
            p[..full.len()].copy_from_slice(full);
            p[128..128 + zero.len()].copy_from_slice(zero);
            piece(&[&p, data].concat()).ok().map(|d| d.len())
        };
        assert_eq!(of(&[0b101], &[0b010], &[1; 8192]), Some(12288));
        assert_eq!(of(&[0b101], &[0b010], &[1; 5000]), Some(8192 + 904), "the end of a partition");
        assert_eq!(of(&[], &[], &[]), Some(0));
        assert_eq!((of(&[0b1], &[], &[]), of(&[0b11], &[], &[1; 5000 - 4096]), of(&[0b1], &[], &[1; 5000])), (None, None, None));
        assert_eq!(of(&[0b101], &[], &[1; 8192]), None, "a block that is told as neither is missing");
    }

    #[cfg(unix)]
    #[test]
    fn for_the_user_alone() {
        use std::os::unix::fs::PermissionsExt;
        let (_f, w, _) = quest("K7");
        w.install().unwrap();
        let mode = |p: &Path| std::fs::metadata(p).unwrap().permissions().mode() & 0o777;
        assert_eq!(mode(&place("K7")), 0o700);
        assert!(names("K7").iter().all(|n| mode(&place("K7").join(n)) == 0o600));
    }
}
