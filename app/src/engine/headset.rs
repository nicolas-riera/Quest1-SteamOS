//! A headset that runs SteamOS, over the USB cable (docs/pc-access.md): ssh with a key of the app's own, its files as a disk of the PC,
//! a terminal, updates. Nothing of it runs on the headset while the app does not use it.
use super::web::Channel;
use super::{Fault, Res, Stop, Tell, other};
use crate::sys;
use serde_json::Value;
use std::io::{BufRead, BufReader, Write};
use std::net::TcpStream;
use std::path::PathBuf;
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Duration;

const HOST: &str = "192.168.77.1";
const PAIR: u16 = 8078;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Link {
    /// No cable, a headset asleep, or switched off.
    #[default]
    Nothing,
    /// Its rescue shell answers, SteamOS does not yet.
    Starting,
    On,
}

fn open(port: u16) -> bool {
    TcpStream::connect_timeout(&format!("{HOST}:{port}").parse().unwrap(), Duration::from_millis(400)).is_ok()
}

pub fn link() -> Link {
    #[cfg(test)]
    if true {
        return super::fake::link();
    }
    if open(22) {
        Link::On
    } else if open(23) {
        Link::Starting
    } else {
        Link::Nothing
    }
}

fn dir() -> PathBuf {
    let d = sys::config_dir().join("headset");
    let _ = std::fs::create_dir_all(&d);
    d
}

/// Windows' own, not another one of the PATH (Git's reads its options another way).
fn openssh(name: &str) -> PathBuf {
    let own = std::env::var_os("SystemRoot").map(|r| PathBuf::from(r).join(r"System32\OpenSSH").join(format!("{name}.exe")));
    own.filter(|p| cfg!(windows) && p.exists()).unwrap_or_else(|| name.into())
}

/// Windows, Linux and macOS all have OpenSSH. The headset's keys are looked up in a file of the app's own, under a name of ours: the user's
/// ~/.ssh is neither read nor written.
fn ssh(more: &[&str]) -> Command {
    let mut c = Command::new(openssh("ssh"));
    let known = dir().join("known_hosts").to_string_lossy().replace('\\', "/");
    c.args(["-F", "none", "-i"]).arg(dir().join("id_ed25519"));
    for o in [
        "IdentitiesOnly=yes",
        "HostKeyAlias=quest1",
        &format!("UserKnownHostsFile \"{known}\""),
        "GlobalKnownHostsFile=none",
        "StrictHostKeyChecking=yes",
        "UpdateHostKeys=no",
        "ConnectTimeout=5",
        "ServerAliveInterval=5",
        "ServerAliveCountMax=3",
    ] {
        c.args(["-o", o]);
    }
    c.args(more).arg(format!("root@{HOST}"));
    c
}

/// This PC's key given to the headset, the headset's learnt. Whoever holds the cable is its owner.
pub fn pair() -> Res<Value> {
    let key = dir().join("id_ed25519");
    if !key.exists() {
        let o = sys::quiet(openssh("ssh-keygen")).args(["-q", "-t", "ed25519", "-N", "", "-C", "quest1-app", "-f"]).arg(&key).output().map_err(other)?;
        if !o.status.success() {
            return Err(Fault::Other(String::from_utf8_lossy(&o.stderr).trim().into()));
        }
    }
    let public = std::fs::read_to_string(key.with_extension("pub"))?;
    let mut s = TcpStream::connect_timeout(&format!("{HOST}:{PAIR}").parse().unwrap(), Duration::from_secs(4))?;
    s.set_read_timeout(Some(Duration::from_secs(12)))?;
    s.write_all(format!("{}\n", public.trim()).as_bytes())?;
    let mut l = String::new();
    BufReader::new(s).read_line(&mut l)?;
    let v: Value = serde_json::from_str(&l).map_err(other)?;
    if let Some(e) = v["error"].as_str() {
        return Err(Fault::Other(e.into()));
    }
    let file = dir().join("known_hosts");
    let new = v["hostkeys"].as_array().into_iter().flatten().filter_map(Value::as_str).map(|k| format!("quest1 {k}"));
    std::fs::write(&file, hosts(new.collect(), &std::fs::read_to_string(&file).unwrap_or_default()))?;
    Ok(v)
}

/// The keys of the headsets this PC was plugged into, the last one's first: going from one to another asks for no new pairing.
fn hosts(mut lines: Vec<String>, old: &str) -> String {
    for l in old.lines() {
        if lines.len() < 60 && !lines.iter().any(|n| n == l) {
            lines.push(l.into());
        }
    }
    lines.iter().map(|l| format!("{l}\n")).collect()
}

/// `command`, for the headset `who` alone ("": any): they all have the same address, and what is asked of one must not be done to another
/// that was plugged in instead. One whose bootloader does not tell its number is taken at its word.
fn only(who: &str, command: &str) -> String {
    let who: String = who.chars().filter(char::is_ascii_alphanumeric).collect();
    if who.is_empty() {
        return command.into();
    }
    format!("s=$({SERIAL}); [ -z \"$s\" ] || [ \"$s\" = {who} ] || exit {OTHER}; {command}")
}
const SERIAL: &str = r"sed -n 's/.*androidboot\.serialno=\([^ ]*\).*/\1/p' /proc/cmdline";
const OTHER: i32 = 78;

/// One command in the headset `who`. A PC it does not know yet is paired first.
pub fn run(who: &str, command: &str) -> Res<String> {
    let command = only(who, command);
    let once = || -> Res<String> {
        #[cfg(test)]
        if true {
            return super::fake::ssh(&command).map_err(|(code, e)| failed(who, code, &e));
        }
        let mut c = ssh(&["-T", "-o", "BatchMode=yes"]);
        sys::hide(&mut c);
        let o = c.arg(&command).stdin(Stdio::null()).output().map_err(other)?;
        if o.status.success() {
            Ok(String::from_utf8_lossy(&o.stdout).into_owned())
        } else {
            Err(failed(who, o.status.code().unwrap_or(-1), String::from_utf8_lossy(&o.stderr).trim()))
        }
    };
    match once() {
        // 255: ssh itself failed (no key there, another headset, keys made again by a new installation)
        Err(Fault::Other(e)) if e.starts_with("255 ") => {
            pair()?;
            once()
        }
        r => r,
    }
}

fn failed(who: &str, code: i32, said: &str) -> Fault {
    if code == OTHER { Fault::Told("other-headset", vec![who.into()]) } else { Fault::Other(format!("{code} {said}")) }
}

#[derive(Debug, Clone, Default, PartialEq)]
pub struct State {
    /// The headset's own number, "" when it does not tell it.
    pub serial: String,
    pub battery: u32,
    pub charging: bool,
    pub used: u64,
    pub size: u64,
    pub version: String,
    /// The release this version was, "" for one that is none.
    pub release: String,
    pub previous: String,
    pub previous_release: String,
    pub asleep: bool,
    /// A version that was tried and not kept.
    pub failed: String,
    pub next: String,
}

/// How long what is known of it holds. A headset that sleeps is woken up because the page says so: the page must see it then, not up to
/// a quarter of a minute later (the owner changed the page and came back for that, 2026-12-23).
pub fn look_again(known: Option<&State>) -> Duration {
    Duration::from_secs(if known.is_some_and(|k| k.asleep) { 2 } else { 15 })
}

/// Of whichever headset answers: it says which one it is.
pub fn state() -> Res<State> {
    read_state(&run("", &format!("quest1-pc state && {SERIAL}"))?)
}

fn read_state(s: &str) -> Res<State> {
    let (s, serial) = s.trim().split_once('\n').unwrap_or((s, ""));
    let v: Value = serde_json::from_str(s).map_err(other)?;
    let t = |k: &str| v[k].as_str().unwrap_or("").to_string();
    let n = |k: &str| v[k].as_u64().unwrap_or(0);
    Ok(State {
        serial: serial.trim().into(),
        battery: n("battery") as u32,
        charging: v["charging"] == true,
        used: n("used"),
        size: n("size"),
        version: t("version"),
        release: t("release"),
        previous: t("previous"),
        previous_release: t("previous_release"),
        asleep: v["asleep"] == true,
        failed: t("failed"),
        next: t("next"),
    })
}

/// Its files as a disk of the PC, opened in the file explorer.
pub fn open_files(who: &str) -> Res<()> {
    let v: Value = serde_json::from_str(&run(who, "quest1-pc share open")?).map_err(other)?;
    let s = |k: &str| v[k].as_str().unwrap_or("").to_string();
    let at = mount(&s("share"), &s("user"), &s("password")).map_err(|e| Fault::Told("err-disk", vec![e]))?;
    sys::open(at);
    watch_files();
    Ok(())
}

fn mounted() -> PathBuf {
    dir().join("mounted")
}

/// The disk goes with the headset: the cable is out, it sleeps or it is off. Left there, each look at it holds the file explorer up
/// for as long as Windows tries (the user, 2026-12-23). A disk that an app of before left behind goes the same way.
pub fn watch_files() {
    static WATCHES: AtomicBool = AtomicBool::new(false);
    if !mounted().exists() || WATCHES.swap(true, Ordering::Relaxed) {
        return;
    }
    std::thread::spawn(|| {
        let mut missed = 0;
        while let Ok(at) = std::fs::read_to_string(mounted()) {
            // (three in a row: a busy headset may be late once)
            missed = if link() == Link::On { 0 } else { missed + 1 };
            if missed >= 3 && unmount(at.trim(), true) {
                let _ = std::fs::remove_file(mounted());
                crate::logs::line("the headset is gone: its disk too");
            }
            std::thread::sleep(Duration::from_secs(1));
        }
        WATCHES.store(false, Ordering::Relaxed);
    });
}

/// The disk goes, and the headset's port is closed. Nothing is left there.
pub fn close_files() {
    let Ok(at) = std::fs::read_to_string(mounted()) else { return };
    if unmount(at.trim(), link() != Link::On) {
        let _ = std::fs::remove_file(mounted());
        let _ = run("", "quest1-pc share close");
    }
}

#[cfg(windows)]
fn mount(share: &str, user: &str, password: &str) -> Result<String, String> {
    use windows_sys::Win32::NetworkManagement::WNet::{CONNECT_TEMPORARY, NETRESOURCEW, RESOURCETYPE_DISK, WNetAddConnection2W, WNetGetConnectionW};
    use windows_sys::Win32::Storage::FileSystem::GetLogicalDrives;
    let remote = format!(r"\\{HOST}\{share}");
    // open already, by us or by the user's own hand: that one
    for c in 'D'..='Z' {
        let (mut name, mut n) = ([0u16; 260], 260u32);
        let known = unsafe { WNetGetConnectionW(sys::wide(format!("{c}:")).as_ptr(), name.as_mut_ptr(), &mut n) } == 0;
        let name = String::from_utf16_lossy(&name);
        if known && name.trim_end_matches('\0').eq_ignore_ascii_case(&remote) && std::path::Path::new(&format!("{c}:\\")).exists() {
            return Ok(format!("{c}:\\"));
        }
    }
    let used = unsafe { GetLogicalDrives() };
    for c in "QRSTUVWXYZPONMLKJIHGFE".chars() {
        if used >> (c as u32 - 'A' as u32) & 1 == 1 {
            continue;
        }
        let (mut local, mut to) = (sys::wide(format!("{c}:")), sys::wide(&remote));
        let mut r: NETRESOURCEW = unsafe { std::mem::zeroed() };
        (r.dwType, r.lpLocalName, r.lpRemoteName) = (RESOURCETYPE_DISK, local.as_mut_ptr(), to.as_mut_ptr());
        let (p, u) = (sys::wide(password), sys::wide(user));
        for tries in 0.. {
            // for this session only: Windows keeps neither the drive nor the password
            match unsafe { WNetAddConnection2W(&r, p.as_ptr(), u.as_ptr(), CONNECT_TEMPORARY) } {
                0 => {
                    let at = format!("{c}:\\");
                    let _ = std::fs::write(mounted(), &at);
                    return Ok(at);
                }
                85 | 1202 => break, // the letter is taken after all (a remembered drive)
                // for some 20 s after the cable was out, Windows still thinks that nobody is there
                53 | 64 | 1203 if tries < 12 => std::thread::sleep(Duration::from_secs(2)),
                e => return Err(super::plain(&std::io::Error::from_raw_os_error(e as i32))),
            }
        }
    }
    Err("no free drive letter".into())
}

#[cfg(windows)]
fn unmount(at: &str, gone: bool) -> bool {
    use windows_sys::Win32::NetworkManagement::WNet::WNetCancelConnection2W;
    // forced only without a headset: 2401 is a file that is open on it, 2250 a drive that is gone already
    matches!(unsafe { WNetCancelConnection2W(sys::wide(at.trim_end_matches('\\')).as_ptr(), 0, gone as i32) }, 0 | 2250)
}

#[cfg(target_os = "macos")]
fn mount(share: &str, user: &str, password: &str) -> Result<String, String> {
    let at = sys::mount_share(&format!("smb://{HOST}/{}", share.replace(' ', "%20")), user, password)?;
    let _ = std::fs::write(mounted(), &at);
    Ok(at)
}

#[cfg(target_os = "macos")]
fn unmount(at: &str, gone: bool) -> bool {
    sys::unmount_share(at, gone)
}

#[cfg(target_os = "macos")]
pub fn open_shell(who: &str) -> Res<()> {
    run(who, "true")?;
    sys::terminal(&ssh(&["-t"])).map_err(other)
}

#[cfg(not(any(windows, target_os = "macos")))]
fn mount(share: &str, user: &str, password: &str) -> Result<String, String> {
    let url = format!("smb://{user}@{HOST}/{}", share.replace(' ', "%20"));
    let mut c = Command::new("gio")
        .args(["mount", &url])
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| format!("gio: {}", super::plain(&e)))?;
    // it asks for the domain, then the password
    let _ = c.stdin.take().unwrap().write_all(format!("WORKGROUP\n{password}\n").as_bytes());
    let o = c.wait_with_output().map_err(|e| super::plain(&e))?;
    let said = String::from_utf8_lossy(&o.stderr).trim().to_string();
    if !o.status.success() && !said.contains("already mounted") {
        return Err(said);
    }
    let _ = std::fs::write(mounted(), &url);
    Ok(url)
}

#[cfg(not(any(windows, target_os = "macos")))]
fn unmount(at: &str, gone: bool) -> bool {
    sys::quiet("gio").args(["mount", if gone { "-uf" } else { "-u" }, at]).output().is_ok_and(|o| o.status.success())
}

/// A terminal of the PC, in the headset.
#[cfg(windows)]
pub fn open_shell(who: &str) -> Res<()> {
    use std::os::windows::process::CommandExt;
    run(who, "true")?; // paired, and it answers: the terminal would only show a line and go
    ssh(&["-t"]).creation_flags(0x10).spawn().map_err(other)?; // CREATE_NEW_CONSOLE: in the terminal the user chose
    Ok(())
}

#[cfg(not(any(windows, target_os = "macos")))]
pub fn open_shell(who: &str) -> Res<()> {
    run(who, "true")?;
    let c = ssh(&["-t"]);
    const TERMINALS: &[&[&str]] = &[
        &["xdg-terminal-exec"],
        &["konsole", "-e"],
        &["gnome-terminal", "--"],
        &["kgx", "--"],
        &["ptyxis", "--"],
        &["xfce4-terminal", "-x"],
        &["x-terminal-emulator", "-e"],
        &["xterm", "-e"],
    ];
    for t in TERMINALS {
        if Command::new(t[0])
            .args(&t[1..])
            .arg(c.get_program())
            .args(c.get_args())
            .stdin(Stdio::null())
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn()
            .is_ok()
        {
            return Ok(());
        }
    }
    Err(Fault::Other("no terminal found".into()))
}

/// The same in the terminal the app itself runs in, or one command there: its exit status.
pub fn shell_here(who: &str, command: &[String]) -> Res<i32> {
    run(who, "true")?;
    let mut c = ssh(if command.is_empty() { &["-t"] } else { &["-T"] });
    if !command.is_empty() {
        c.arg(command.join(" "));
    }
    Ok(c.status().map_err(other)?.code().unwrap_or(1))
}

/// The new version made beside the one in use, while the headset goes on being used. It starts at the next restart.
pub fn update(who: &str, channel: Channel, tell: Tell, stop: Stop) -> Res<()> {
    if channel == Channel::Local {
        let pack = super::web::pack().ok_or(Fault::Other("no version built on this PC".into()))?;
        let files = pack.serve()?;
        // through this very connection, and the headset's channel stays as it is. (--again: also over the same commit)
        return follow(who, &format!("quest1-update install --again --base {}", files.base()), Some(files.port), tell, stop);
    }
    follow(who, &format!("quest1-update channel {} >/dev/null && quest1-update install", channel.name()), None, tell, stop)
}

pub fn rollback(who: &str) -> Res<()> {
    run(who, "quest1-update rollback")?;
    restart(who)
}

/// To its bootloader. A system that has no `quest1-pc` (installed before 2026-12-23), or whose ssh does not start, takes it from the
/// rescue shell of the cable (telnet, root).
pub fn to_bootloader(who: &str) {
    const COMMAND: &str = "systemctl --no-block reboot --reboot-argument=bootloader";
    if !matches!(run(who, COMMAND), Err(Fault::Other(_))) {
        return; // it goes there, or it is another one
    }
    let command = only(who, COMMAND);
    if let Ok(mut s) = TcpStream::connect_timeout(&format!("{HOST}:23").parse().unwrap(), Duration::from_secs(3)) {
        std::thread::sleep(Duration::from_millis(500)); // its greeting first: what comes before the shell is lost
        let _ = s.write_all(format!("{command}\n").as_bytes());
        std::thread::sleep(Duration::from_secs(2));
    }
}

pub fn restart(who: &str) -> Res<()> {
    match run(who, "systemctl --no-block reboot") {
        Err(e @ Fault::Told(..)) => Err(e),
        _ => Ok(()), // (the answer may not come: it is restarting)
    }
}

/// `port`: one of this PC that the headset reaches as its own while the command runs.
fn follow(who: &str, command: &str, port: Option<u16>, tell: Tell, stop: Stop) -> Res<()> {
    run(who, "true")?;
    let lent = port.map(|p| format!("127.0.0.1:{p}:127.0.0.1:{p}"));
    let mut more = vec!["-T", "-o", "BatchMode=yes"];
    if let Some(l) = &lent {
        more.extend(["-o", "ExitOnForwardFailure=yes", "-R", l]);
    }
    let mut c = ssh(&more);
    sys::hide(&mut c);
    let mut child = c.arg(only(who, command)).stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::null()).spawn().map_err(other)?;
    let mut why = String::new();
    for l in BufReader::new(child.stdout.take().unwrap()).lines().map_while(Result::ok) {
        if stop.check().is_err() {
            let _ = child.kill();
            let _ = child.wait();
            return Err(Fault::Cancelled);
        }
        if let Some(j) = l.strip_prefix("@error ") {
            why = serde_json::from_str::<Value>(j).ok().and_then(|v| v["message"].as_str().map(str::to_string)).unwrap_or_default();
        }
        if let Some(e) = super::work::parse(&l) {
            tell(e);
        }
    }
    let s = child.wait().map_err(other)?;
    // 7: it is up to date already
    if s.success() || s.code() == Some(7) { Ok(()) } else { Err(Fault::Other(if why.is_empty() { format!("{s}") } else { why })) }
}

/// The headset's logs, without personal data (quest1-log report), in a file of `folder`.
pub fn logs(who: &str, folder: &std::path::Path) -> Res<PathBuf> {
    run(who, "true")?;
    let mut c = ssh(&["-T", "-o", "BatchMode=yes"]);
    sys::hide(&mut c);
    let o = c.arg("quest1-log report -").stdin(Stdio::null()).output().map_err(other)?;
    if !o.status.success() || o.stdout.is_empty() {
        return Err(Fault::Other(String::from_utf8_lossy(&o.stderr).trim().into()));
    }
    std::fs::create_dir_all(folder)?;
    let p = folder.join(format!("quest1-logs-{}.tar.gz", sys::local_stamp(crate::engine::work::now()).replace([' ', ':'], "-")));
    std::fs::write(&p, o.stdout)?;
    Ok(p)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_right_headset_or_none() {
        assert_eq!(only("", "x"), "x");
        assert!(only("A1; rm -rf /", "x").contains("= A1rmrf ]"), "nothing of a number is a command");
        assert_eq!(failed("A1", 78, ""), Fault::Told("other-headset", vec!["A1".into()]));
        // the keys of both stay
        let one = hosts(vec!["quest1 a".into(), "quest1 b".into()], "");
        assert_eq!(hosts(vec!["quest1 c".into()], &one), "quest1 c\nquest1 a\nquest1 b\n");
        assert_eq!(hosts(vec!["quest1 a".into(), "quest1 b".into()], &one), one);
        assert_eq!(read_state("{\"battery\": 5}\n1PABC\n").unwrap().serial, "1PABC");
    }

    #[test]
    fn its_state() {
        let s = read_state(
            r#"{"battery": 82, "charging": true, "used": 41000000000, "size": 56000000000, "version": "2-abc", "release": "1.0.0", "asleep": false}"#,
        )
        .unwrap();
        assert_eq!((s.battery, s.charging, s.release.as_str(), s.previous.as_str()), (82, true, "1.0.0", ""));
        assert!(read_state("bash: quest1-pc: command not found").is_err());
        let asleep = State { asleep: true, ..s.clone() };
        assert!(look_again(Some(&asleep)).as_secs() <= 3 && look_again(Some(&s)) > look_again(Some(&asleep)) && look_again(None) == look_again(Some(&s)));
    }
}
