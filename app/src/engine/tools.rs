//! Google's adb and fastboot, inside the program (build.sh fetches them, they are never committed). The user's own are never used.
use super::{Fault, Res, other};
use crate::sys;
use std::io::{Read, Write};
use std::net::TcpStream;
use std::path::PathBuf;
use std::sync::OnceLock;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

include!(concat!(env!("OUT_DIR"), "/tools.rs"));

pub struct Tools {
    adb: PathBuf,
    fastboot: PathBuf,
}

static STARTED: AtomicBool = AtomicBool::new(false);
const EXE: &str = if cfg!(windows) { ".exe" } else { "" };

/// The two programs, unpacked in the cache the first time.
pub fn tools() -> &'static Tools {
    static T: OnceLock<Tools> = OnceLock::new();
    T.get_or_init(|| {
        let dir = sys::cache_dir().join("platform-tools");
        let _ = std::fs::create_dir_all(&dir);
        for (name, size, data) in FILES {
            let p = dir.join(name);
            if std::fs::metadata(&p).is_ok_and(|m| m.len() == *size as u64) {
                continue;
            }
            let new = dir.join(format!("{name}.new"));
            let Ok(data) = zstd::decode_all(*data) else { continue };
            let _ = std::fs::write(&new, data);
            #[cfg(unix)]
            {
                use std::os::unix::fs::PermissionsExt;
                let _ = std::fs::set_permissions(&new, std::fs::Permissions::from_mode(0o755));
            }
            let _ = std::fs::rename(&new, &p);
        }
        // a build without them (development): those of the PATH
        let at = |n: &str| if FILES.is_empty() { PathBuf::from(n) } else { dir.join(format!("{n}{EXE}")) };
        Tools { adb: at("adb"), fastboot: at("fastboot") }
    })
}

/// Runs a program to its end, at most `secs` seconds; its output, both streams.
fn run(bin: &PathBuf, args: &[&str], secs: u64) -> Result<String, String> {
    #[cfg(test)]
    if true {
        // (never the PC's own: a test must not reach a headset that is plugged in)
        return super::fake::tool(bin.file_stem().is_some_and(|s| s == "adb"), args); // (adb.exe in a build that holds it)
    }
    use std::process::Stdio;
    let mut c = sys::quiet(bin);
    let mut child = c.args(args).stdout(Stdio::piped()).stderr(Stdio::piped()).spawn().map_err(|e| format!("{}: {}", bin.display(), super::plain(&e)))?;
    let (mut o, mut e) = (child.stdout.take().unwrap(), child.stderr.take().unwrap());
    let (tx, rx) = std::sync::mpsc::channel();
    let tx2 = tx.clone();
    std::thread::spawn(move || {
        let mut s = Vec::new();
        let _ = o.read_to_end(&mut s);
        let _ = tx.send((0, s));
    });
    std::thread::spawn(move || {
        let mut s = Vec::new();
        let _ = e.read_to_end(&mut s);
        let _ = tx2.send((1, s));
    });
    let end = Instant::now() + Duration::from_secs(secs);
    let status = loop {
        match child.try_wait() {
            Ok(Some(s)) => break s,
            Ok(None) if Instant::now() < end => std::thread::sleep(Duration::from_millis(15)),
            _ => {
                let _ = child.kill();
                let _ = child.wait();
                return Err(format!("no answer after {secs} s"));
            }
        }
    };
    // (adb's server, started by this very command, may keep the pipes: what was said is there already)
    let mut both = [Vec::new(), Vec::new()];
    for _ in 0..2 {
        if let Ok((i, s)) = rx.recv_timeout(Duration::from_secs(2)) {
            both[i] = s;
        }
    }
    let text = both.iter().map(|b| String::from_utf8_lossy(b).replace('\r', "")).collect::<String>().trim().to_string();
    if status.success() { Ok(text) } else { Err(text) }
}

pub fn adb(serial: &str, args: &[&str], secs: u64) -> Result<String, String> {
    run(&tools().adb, &[&["-s", serial], args].concat(), secs)
}

pub fn fastboot(serial: &str, args: &[&str], secs: u64) -> Result<String, String> {
    run(&tools().fastboot, &[&["-s", serial], args].concat(), secs)
}

/// (serial, state) of what adb sees: "device", "unauthorized", "offline"... Asked of its server, without a new process each time.
pub fn adb_devices() -> Vec<(String, String)> {
    let ask = || -> std::io::Result<String> {
        #[cfg(test)]
        if true {
            return Ok(format!("OKAY0000{}", super::fake::tool(true, &["devices"]).unwrap_or_default()));
        }
        let mut s = TcpStream::connect_timeout(&([127, 0, 0, 1], 5037).into(), Duration::from_millis(400))?;
        s.set_read_timeout(Some(Duration::from_secs(3)))?;
        s.write_all(b"000chost:devices")?;
        let mut t = String::new();
        s.read_to_string(&mut t)?;
        Ok(t)
    };
    let answer = ask().or_else(|e| {
        STARTED.store(true, Ordering::Relaxed);
        run(&tools().adb, &["start-server"], 15).map_err(|_| e)?;
        ask()
    });
    parse_devices(answer.unwrap_or_default().get(8..).unwrap_or(""))
}

fn parse_devices(s: &str) -> Vec<(String, String)> {
    s.lines().filter_map(|l| l.split_once('\t')).map(|(a, b)| (a.to_string(), b.trim().to_string())).collect()
}

pub fn fastboot_devices() -> Vec<String> {
    parse_fastboot(&run(&tools().fastboot, &["devices"], 10).unwrap_or_default())
}

fn parse_fastboot(s: &str) -> Vec<String> {
    s.lines().filter_map(|l| l.split_once(char::is_whitespace)).filter(|(_, k)| k.trim() == "fastboot").map(|(s, _)| s.to_string()).collect()
}

/// adb's server is ours when we started it: it ends with the app.
pub fn end() {
    if STARTED.load(Ordering::Relaxed) {
        let _ = run(&tools().adb, &["kill-server"], 5);
    }
}

pub fn getprop(serial: &str, name: &str) -> String {
    adb(serial, &["shell", "getprop", name], 8).unwrap_or_default()
}

/// A bootloader variable: "unlocked", "product", "partition-size:userdata"...
pub fn getvar(serial: &str, name: &str) -> Option<String> {
    parse_getvar(&fastboot(serial, &["getvar", name], 10).ok()?, name)
}

fn parse_getvar(out: &str, name: &str) -> Option<String> {
    out.lines().find_map(|l| l.strip_prefix(name)?.strip_prefix(':')).map(|v| v.trim().to_string())
}

/// The bootloader counts down the starts of a slot whose system never said that it runs well: 7, then it takes the other slot, and
/// at the end nothing starts any more, not even an image from memory ("Load Error", 2026-12-23). The count is filled up again, for the
/// same slot, when it is about to run out.
pub fn refill_starts(serial: &str) {
    let Some(slot) = getvar(serial, "current-slot").map(|s| s.trim_start_matches('_').to_string()).filter(|s| s == "a" || s == "b") else { return };
    let var = |n: &str| getvar(serial, &format!("{n}:{slot}")).unwrap_or_default();
    if runs_out(&var("slot-successful"), &var("slot-retry-count"), &var("slot-unbootable")) {
        crate::logs::line(&format!("slot {slot} has no starts left: set_active {slot}"));
        let _ = fastboot(serial, &["set_active", &slot], 20);
    }
}

fn runs_out(successful: &str, left: &str, unbootable: &str) -> bool {
    unbootable == "yes" || successful == "no" && left.parse().is_ok_and(|n: u32| n < 3)
}

pub fn wait_fastboot(serial: &str, secs: u64, stop: &super::Stop) -> Res<()> {
    let end = Instant::now() + Duration::from_secs(secs);
    while Instant::now() < end {
        if fastboot_devices().iter().any(|s| s == serial) {
            return Ok(());
        }
        stop.sleep(700)?;
    }
    Err(Fault::Told("err-fastboot", Vec::new()))
}

pub fn must_fastboot(serial: &str, args: &[&str], secs: u64) -> Res<String> {
    fastboot(serial, args, secs).map_err(|e| other(format!("fastboot {}: {e}", args.join(" "))))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn what_the_tools_say() {
        assert_eq!(parse_devices("1P\tdevice\n2Q\tunauthorized\n"), [("1P".into(), "device".into()), ("2Q".into(), "unauthorized".into())]);
        assert_eq!(parse_fastboot("1P\t fastboot\n2Q\tfastbootd\n"), ["1P"]);
        assert_eq!(parse_getvar("unlocked: yes\nFinished. Total time: 0.001s", "unlocked").as_deref(), Some("yes"));
        assert_eq!(parse_getvar("partition-size:userdata:  0xD15C00000\n", "partition-size:userdata").as_deref(), Some("0xD15C00000"));
        assert_eq!(parse_getvar("getvar:unlocked FAILED", "unlocked"), None);
    }

    #[test]
    fn a_slot_without_starts_left() {
        assert!(runs_out("no", "0", "no") && runs_out("no", "2", "no") && runs_out("no", "0", "yes"));
        assert!(!runs_out("no", "7", "no") && !runs_out("yes", "0", "no") && !runs_out("", "", ""), "Android's, a full one, one that does not say");
    }
}
