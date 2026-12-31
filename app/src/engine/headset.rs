//! A headset that runs SteamOS, over the USB cable (docs/pc-access.md): ssh with a key of the app's own, its files as a disk of the PC,
//! a terminal, updates. Nothing of it runs on the headset while the app does not use it.
use super::web::Channel;
use super::{Fault, Res, Stop, Tell, other};
use crate::lang::t;
use crate::sys;
use serde_json::Value;
use std::io::{BufRead, BufReader, Read, Write};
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

/// The headset answers there, and not something else with its address: a router, a virtual machine or a proxy of the PC's network. Its ssh was
/// taken for SteamOS, so a headset still on Horizon OS was shown as installed, and nothing worked (a tester's log, 2026-12-27).
pub fn open(port: u16) -> bool {
    if cfg!(test) {
        panic!("a test reaches for the headset of this PC");
    }
    let Ok(s) = TcpStream::connect_timeout(&format!("{HOST}:{port}").parse().unwrap(), Duration::from_millis(400)) else { return false };
    let Ok(own) = s.local_addr() else { return false };
    if !by_cable(own.ip()) {
        static SAID: AtomicBool = AtomicBool::new(false);
        if !SAID.swap(true, Ordering::Relaxed) {
            crate::logs::line(&format!("{HOST} answers, but it is not the headset: something else on this PC's network has that address"));
        }
        return false;
    }
    true
}

/// Is `own`, this PC's end of a connection to HOST, on the headset's cable? The headset gives the PC one address and no other, in SteamOS as in
/// the installer (device/native-setup.sh, initrd/init, installer/micro-init).
fn by_cable(own: std::net::IpAddr) -> bool {
    own == std::net::Ipv4Addr::new(192, 168, 77, 2)
}

/// Another network of this PC has the headset's addresses (issue #276): two networks then lead to HOST, and the system may send what is meant for
/// the headset to the other one. True while the headset has none itself, before an installation, when there is time to say it.
pub fn addresses_taken() -> bool {
    if cfg!(test) {
        return false; // (this PC's own networks are no test's)
    }
    // the address this PC would have on its way there, by its routes: nothing is sent
    let own = std::net::UdpSocket::bind("0.0.0.0:0").and_then(|s| s.connect((HOST, 9)).and_then(|_| s.local_addr()));
    own.is_ok_and(|a| taken(a.ip()))
}

/// Is `own` on a network of the headset's addresses that is not a headset's cable (another one may be plugged in)? Without such a network the
/// way there is the one to the internet.
fn taken(own: std::net::IpAddr) -> bool {
    !by_cable(own) && matches!(own, std::net::IpAddr::V4(v) if v.octets()[..3] == [192, 168, 77])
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
    if cfg!(test) {
        panic!("a test reaches for the headset of this PC");
    }
    let mut c = Command::new(openssh("ssh"));
    sys::own_env(&mut c);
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
    #[cfg(test)]
    if true {
        // (a made-up headset that is pulled as it is asked leads here, and the real one on this PC would get the test's key, 2026-12-24)
        return Err(Fault::Other("a test pairs with nobody".into()));
    }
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

/// A command that is given `input` and whose output `output` reads, both as they are, however large.
pub fn pipe(who: &str, command: &str, input: Option<&mut dyn Read>, output: &mut dyn FnMut(&mut dyn Read) -> Res<()>) -> Res<()> {
    run(who, "true")?; // (paired, and the right one: its input is not read twice)
    let command = only(who, command);
    #[cfg(test)]
    if true {
        let mut given = Vec::new();
        if let Some(i) = input {
            i.read_to_end(&mut given)?;
        }
        let out = super::fake::pipe(&command, &given).map_err(|(code, e)| failed(who, code, &e))?;
        return output(&mut out.as_slice());
    }
    let mut c = ssh(&["-T", "-o", "BatchMode=yes"]);
    sys::hide(&mut c);
    let mut child = c.arg(&command).stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::piped()).spawn().map_err(other)?;
    let (mut to, mut from) = (child.stdin.take().unwrap(), child.stdout.take().unwrap());
    let given = match input {
        Some(i) => std::io::copy(i, &mut to).map(|_| ()).map_err(Fault::from),
        None => Ok(()),
    };
    drop(to);
    let r = given.and_then(|_| output(&mut from));
    drop(from);
    if r == Err(Fault::Cancelled) {
        let _ = child.kill();
    }
    let o = child.wait_with_output().map_err(other)?;
    // (what the headset says of it is the reason, not the pipe that broke because of it. SIGPIPE: we stopped reading)
    match o.status.code() {
        _ if r == Err(Fault::Cancelled) => r,
        Some(0) => r,
        _ if matches!(r, Err(Fault::Told(..))) => r,
        code => Err(failed(who, code.unwrap_or(-1), String::from_utf8_lossy(&o.stderr).trim())),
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
    /// Its swap file, which is part of what is used.
    pub swap: u64,
    pub version: String,
    /// The release this version was, "" for one that is none.
    pub release: String,
    pub previous: String,
    pub previous_release: String,
    pub asleep: bool,
    /// Its controllers that do nothing because of their old firmware: the hand and the version of each.
    pub old_pads: Vec<(String, String)>,
    /// A version that was tried and not kept.
    pub failed: String,
    pub next: String,
    /// "whole" (SteamOS only), "file" (SteamOS beside Horizon OS), "unknown" on an older system.
    pub layout: String,
}

/// How long what is known of it holds. A headset that sleeps is woken up because the page says so: the page must see it then, not up to
/// a quarter of a minute later (the owner changed the page and came back for that, 2026-12-23).
pub fn look_again(known: Option<&State>) -> Duration {
    Duration::from_secs(if known.is_some_and(|k| k.asleep) { 2 } else { 15 })
}

impl State {
    /// What there is to say of its controllers, "" when they are all up to date.
    pub fn pads_message(&self) -> String {
        let one = |(hand, version): &(String, String)| format!("{} ({version})", t(if hand == "left" { "pad-left" } else { "pad-right" }));
        let pads: Vec<_> = self.old_pads.iter().map(one).collect();
        if pads.is_empty() { String::new() } else { format!("{}. {}", pads.join(", "), t("pads-skip-text")) }
    }
}

/// Of whichever headset answers: it says which one it is.
pub fn state() -> Res<State> {
    read_state(&run("", &format!("quest1-pc state && {SERIAL}; stat -c 'swap %s' /var/swap/swapfile 2>/dev/null || true"))?)
}

fn read_state(s: &str) -> Res<State> {
    let mut lines = s.trim().lines();
    let v: Value = serde_json::from_str(lines.next().unwrap_or("")).map_err(other)?;
    // (one whose bootloader does not tell its number has no line for it)
    let (mut serial, mut swap) = ("", 0);
    for l in lines {
        match l.strip_prefix("swap ") {
            Some(n) => swap = n.trim().parse().unwrap_or(0),
            None => serial = l,
        }
    }
    let t = |k: &str| v[k].as_str().unwrap_or("").to_string();
    let n = |k: &str| v[k].as_u64().unwrap_or(0);
    Ok(State {
        serial: serial.trim().into(),
        battery: n("battery") as u32,
        charging: v["charging"] == true,
        used: n("used"),
        size: n("size"),
        swap,
        version: t("version"),
        release: t("release"),
        previous: t("previous"),
        previous_release: t("previous_release"),
        asleep: v["asleep"] == true,
        // (a headset with an older SteamOS does not say it)
        old_pads: serde_json::from_value(v["old_pads"].clone()).unwrap_or_default(),
        failed: t("failed"),
        next: t("next"),
        layout: t("layout"),
    })
}

/// Its files as a disk of the PC, opened in the file explorer.
pub fn open_files(who: &str) -> Res<()> {
    let v: Value = serde_json::from_str(&run(who, "quest1-pc share open")?).map_err(other)?;
    let s = |k: &str| v[k].as_str().unwrap_or("").to_string();
    let at = mount(&s("share"), &s("user"), &s("password"))?;
    sys::open(at);
    watch_files();
    Ok(())
}

/// The share's address. Never with its password: it shows in lists of processes, title bars and recent files.
#[cfg(any(test, not(windows)))]
fn share_url(user: Option<&str>, share: &str) -> String {
    format!("smb://{}{HOST}/{}", user.map_or(String::new(), |u| format!("{u}@")), share.replace(' ', "%20"))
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
fn mount(share: &str, user: &str, password: &str) -> Res<String> {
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
                e => return Err(disk(super::plain(&std::io::Error::from_raw_os_error(e as i32)))),
            }
        }
    }
    Err(disk("no free drive letter".into()))
}

#[cfg(windows)]
fn unmount(at: &str, gone: bool) -> bool {
    use windows_sys::Win32::NetworkManagement::WNet::WNetCancelConnection2W;
    // forced only without a headset: 2401 is a file that is open on it, 2250 a drive that is gone already
    matches!(unsafe { WNetCancelConnection2W(sys::wide(at.trim_end_matches('\\')).as_ptr(), 0, gone as i32) }, 0 | 2250)
}

#[cfg(target_os = "macos")]
fn mount(share: &str, user: &str, password: &str) -> Res<String> {
    let at = sys::mount_share(&share_url(None, share), user, password).map_err(disk)?;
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

/// By GVfs, which GNOME, Xfce, Cinnamon, MATE and others bring, and most KDE desktops have too. It shows the share as a folder, which any
/// file manager opens without a question. KDE's own way (kio-extras) is not used: it asks for the password, and there is no way to tell
/// it that neither shows it in the list of processes nor opens KDE's wallet first (both tried, 2026-12-24).
#[cfg(not(any(windows, target_os = "macos")))]
fn mount(share: &str, user: &str, password: &str) -> Res<String> {
    let url = share_url(Some(user), share);
    let missing = || Fault::Told("err-no-smb", vec![smb_package(&std::fs::read_to_string("/etc/os-release").unwrap_or_default()).into()]);
    let ready = |e: String| if no_smb(&e) { missing() } else { disk(e) };
    let mut at = None;
    if gio_mount(&url, password).map_err(ready)? {
        at = gio_local(&url);
        if at.is_none() {
            // mounted before the headset restarted: a dead one, whose password is the old one's
            unmount(&url, true);
            gio_mount(&url, password).map_err(ready)?;
        }
    }
    let _ = std::fs::write(mounted(), &url);
    let at = at.or_else(|| gio_local(&url)).unwrap_or_default();
    if !at.is_empty() {
        return Ok(at);
    }
    // without that folder, only the file managers that know GVfs open the address
    if std::env::var("XDG_CURRENT_DESKTOP").unwrap_or_default().split(':').any(|d| d == "KDE") {
        close_files();
        return Err(missing());
    }
    Ok(url)
}

/// True: it was mounted already.
#[cfg(not(any(windows, target_os = "macos")))]
fn gio_mount(url: &str, password: &str) -> Result<bool, String> {
    let mut c = sys::quiet("gio")
        .args(["mount", url])
        .env("LC_ALL", "C.UTF-8")
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| if e.kind() == std::io::ErrorKind::NotFound { NO_GIO.into() } else { format!("gio: {}", super::plain(&e)) })?;
    // it asks for the domain, then the password
    let _ = c.stdin.take().unwrap().write_all(format!("WORKGROUP\n{password}\n").as_bytes());
    let o = c.wait_with_output().map_err(|e| super::plain(&e))?;
    let said = gio_said(&String::from_utf8_lossy(&o.stderr));
    let again = said.contains("already mounted");
    if o.status.success() || again { Ok(again) } else { Err(said) }
}

/// The folder where GVfs shows a mounted share to every program, "" without its FUSE part. None: the share does not answer.
#[cfg(not(any(windows, target_os = "macos")))]
fn gio_local(url: &str) -> Option<String> {
    let ask = |what: &str| sys::quiet("gio").args([what, url]).env("LC_ALL", "C.UTF-8").output().ok().filter(|o| o.status.success());
    ask("list")?; // (what it says of the share itself may be what it remembers)
    let info = ask("info")?;
    let Some(path) = String::from_utf8_lossy(&info.stdout).lines().find_map(|l| l.strip_prefix("local path: ").map(str::to_string)) else {
        return Some(String::new());
    };
    // (the folder comes a moment after the share)
    for _ in 0..10 {
        if std::fs::read_dir(&path).is_ok() {
            return Some(path);
        }
        std::thread::sleep(Duration::from_millis(200));
    }
    Some(String::new())
}

/// Its own words, without the warnings of what runs behind it ("monitor says it's not supported").
#[cfg(any(test, not(any(windows, target_os = "macos"))))]
fn gio_said(stderr: &str) -> String {
    stderr.lines().filter(|l| l.starts_with("gio: ")).collect::<Vec<_>>().join(" ")
}

#[cfg(any(test, not(any(windows, target_os = "macos"))))]
const NO_GIO: &str = "gio: not installed";

/// Is that GIO's way to say that nothing here opens an address like smb://? (A share that does not answer is something else.)
#[cfg(any(test, not(any(windows, target_os = "macos"))))]
fn no_smb(said: &str) -> bool {
    said == NO_GIO || ["not supported", "not mountable", "implement mount"].iter().any(|w| said.contains(w))
}

/// What to install for it, by its name in the distribution.
#[cfg(any(test, not(any(windows, target_os = "macos"))))]
fn smb_package(os_release: &str) -> &'static str {
    let ids: Vec<&str> = os_release.lines().filter_map(|l| l.strip_prefix("ID=").or(l.strip_prefix("ID_LIKE="))).flat_map(|v| v.trim_matches('"').split(' ')).collect();
    let is = |names: &[&str]| ids.iter().any(|i| names.contains(i) || names.iter().any(|n| i.starts_with(&format!("{n}-"))));
    match () {
        _ if is(&["debian", "ubuntu"]) => "gvfs-backends, gvfs-fuse, libglib2.0-bin",
        _ if is(&["suse", "opensuse"]) => "gvfs-backend-samba, gvfs-fuse",
        _ if is(&["fedora", "rhel"]) => "gvfs-smb, gvfs-fuse",
        _ => "gvfs-smb",
    }
}

#[cfg(not(any(windows, target_os = "macos")))]
fn unmount(at: &str, gone: bool) -> bool {
    sys::quiet("gio").args(["mount", if gone { "-uf" } else { "-u" }, at]).output().is_ok_and(|o| o.status.success())
}

fn disk(why: String) -> Fault {
    Fault::Told("err-disk", vec![why])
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
    for t in terminals(std::env::var("TERMINAL").ok().as_deref()) {
        let mut window = sys::quiet(&t[0]);
        window.args(&t[1..]).arg(c.get_program()).args(c.get_args()).stdout(Stdio::null()).stderr(Stdio::null());
        let Ok(mut child) = window.spawn() else { continue };
        // one that cannot open its window says so at once: the next one. (Some give the command to a window that is there, and end well)
        let mut end = None;
        for _ in 0..15 {
            end = child.try_wait().ok().flatten();
            if end.is_some() {
                break;
            }
            std::thread::sleep(Duration::from_millis(100));
        }
        if end.is_some_and(|s| !s.success()) {
            continue;
        }
        std::thread::spawn(move || child.wait());
        return Ok(());
    }
    Err(Fault::Told("err-no-terminal", Vec::new()))
}

/// The terminals there may be, each with what goes before a command and its arguments: the desktop's choice, the user's ($TERMINAL), then
/// the usual ones.
#[cfg(any(test, not(any(windows, target_os = "macos"))))]
fn terminals(own: Option<&str>) -> Vec<Vec<String>> {
    const ALL: &[(&str, &[&str])] = &[
        ("xdg-terminal-exec", &[]),
        ("konsole", &["-e"]),
        ("gnome-terminal", &["--"]),
        ("ptyxis", &["--"]),
        ("kgx", &["--"]),
        ("xfce4-terminal", &["-x"]),
        ("mate-terminal", &["-x"]),
        ("alacritty", &["-e"]),
        ("kitty", &[]),
        ("foot", &[]),
        ("wezterm", &["start", "--"]),
        ("x-terminal-emulator", &["-e"]),
        ("xterm", &["-e"]),
    ];
    let line = |program: &str, before: &[&str]| std::iter::once(program).chain(before.iter().copied()).map(str::to_string).collect::<Vec<_>>();
    let mut all: Vec<_> = ALL.iter().map(|(p, b)| line(p, b)).collect();
    if let Some(program) = own.and_then(|t| t.split_whitespace().next()) {
        let name = program.rsplit('/').next().unwrap_or(program);
        // (one that is not known: most take xterm's way)
        all.insert(1, line(program, ALL.iter().find(|(p, _)| *p == name).map_or(&["-e"], |(_, b)| b)));
    }
    all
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
    #[cfg(test)]
    if true {
        // (the real headset's rescue shell would take it: it restarts to its bootloader)
        return super::fake::telnet(&command);
    }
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
    fn each_terminal_has_its_way_to_take_a_command() {
        let of = |own: Option<&str>| terminals(own).into_iter().map(|t| t.join(" ")).collect::<Vec<_>>();
        let all = of(None);
        assert_eq!((all[0].as_str(), all.last().unwrap().as_str()), ("xdg-terminal-exec", "xterm -e"));
        for t in ["konsole -e", "gnome-terminal --", "ptyxis --", "kgx --", "xfce4-terminal -x", "alacritty -e", "kitty", "foot"] {
            assert!(all.iter().any(|a| a == t), "{t}");
        }
        assert_eq!(of(Some("/opt/kitty/bin/kitty"))[1], "/opt/kitty/bin/kitty");
        assert_eq!((of(Some("wezterm"))[1].as_str(), of(Some("st -f x"))[1].as_str()), ("wezterm start --", "st -e"));
        assert_eq!((of(Some("")), of(Some(" "))), (all.clone(), all));
    }

    #[test]
    fn something_else_with_the_headsets_address_is_not_the_headset() {
        let by = |a: &str| by_cable(a.parse().unwrap());
        assert!(by("192.168.77.2"));
        // a virtual network whose host is this very PC, a router's, one behind the router, a proxy that takes every connection
        for a in ["192.168.77.1", "192.168.77.100", "192.168.1.20", "198.18.0.1"] {
            assert!(!by(a), "{a}");
        }
        // of these, the ones that say before an installation that the addresses are taken
        let taken = |a: &str| taken(a.parse().unwrap());
        assert!(taken("192.168.77.1") && taken("192.168.77.100"));
        assert!(!taken("192.168.77.2") && !taken("192.168.1.20") && !taken("198.18.0.1") && !taken("::1"));
        // what the headset gives, in each of the systems that give it
        for (file, line) in [
            (include_str!("../../../initrd/init"), "\nend 192.168.77.2\n"),
            (include_str!("../../../installer/micro-init"), "\nend 192.168.77.2\n"),
            (include_str!("../../../device/native-setup.sh"), "\nPoolOffset=2\nPoolSize=1\n"),
        ] {
            assert!(file.replace('\r', "").contains(line), "{line}");
        }
    }

    #[test]
    fn a_shares_address() {
        assert_eq!(share_url(Some("steamos"), "Oculus Quest"), "smb://steamos@192.168.77.1/Oculus%20Quest");
        assert_eq!(share_url(None, "Oculus Quest"), "smb://192.168.77.1/Oculus%20Quest");
    }

    #[test]
    fn a_pc_that_opens_no_share_says_what_to_install() {
        assert!(no_smb("gio: smb://x: The specified location is not supported") && no_smb("gio: smb://x/: volume doesn’t implement mount"));
        assert!(no_smb("gio: smb://x/: Location is not mountable") && no_smb(NO_GIO));
        let said = "\n(process:780): GVFS-WARNING **: monitor says it's not supported\ngio: smb://x: Connection timed out\n";
        assert_eq!((gio_said(said).as_str(), no_smb(&gio_said(said))), ("gio: smb://x: Connection timed out", false));
        assert!(!no_smb("gio: smb://x: Failed to mount Windows share: Connection timed out") && !no_smb(""));
        let of = smb_package;
        assert_eq!(of("ID=linuxmint\nID_LIKE=\"ubuntu debian\"\n"), "gvfs-backends, gvfs-fuse, libglib2.0-bin");
        assert_eq!((of("ID=fedora\n"), of("ID=arch")), ("gvfs-smb, gvfs-fuse", "gvfs-smb"));
        assert_eq!(of("ID=\"opensuse-tumbleweed\"\nID_LIKE=\"opensuse suse\"\n"), "gvfs-backend-samba, gvfs-fuse");
    }

    #[test]
    fn a_test_never_reaches_the_headset_of_this_pc() {
        use crate::engine::fake::{At, plug, telnets};
        // pulled between the look and the question: ssh says 255, and what comes next is the pairing, then the rescue shell
        let _f = plug(&[("A1", At::Out)]);
        assert_eq!(state(), Err(Fault::Other("a test pairs with nobody".into())));
        to_bootloader("A1");
        assert_eq!(telnets(), [only("A1", "systemctl --no-block reboot --reboot-argument=bootloader")]);
        assert!(!dir().join("id_ed25519").exists(), "no key was made for it");
    }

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
        let both = |s: &str| read_state(s).map(|k| (k.serial, k.swap)).unwrap();
        assert_eq!(both("{\"battery\": 5}\n1PABC\nswap 4294967296\n"), ("1PABC".into(), 4 << 30));
        assert_eq!((both("{}\nswap 4294967296\n"), both("{}\n")), ((String::new(), 4 << 30), (String::new(), 0)));
    }

    #[test]
    fn its_state() {
        let s = read_state(
            r#"{"battery": 82, "charging": true, "used": 41000000000, "size": 56000000000, "version": "2-abc", "release": "1.0.0", "asleep": false}"#,
        )
        .unwrap();
        assert_eq!((s.battery, s.charging, s.release.as_str(), s.previous.as_str()), (82, true, "1.0.0", ""));
        assert!(read_state("bash: quest1-pc: command not found").is_err());
        assert_eq!((s.old_pads.len(), s.pads_message().as_str()), (0, ""));
        let old = read_state(r#"{"battery": 82, "old_pads": [["left", "1.14.2"], ["right", "1.14.2"]]}"#).unwrap();
        assert_eq!(old.pads_message(), format!("{} (1.14.2), {} (1.14.2). {}", t("pad-left"), t("pad-right"), t("pads-skip-text")));
        let asleep = State { asleep: true, ..s.clone() };
        assert!(look_again(Some(&asleep)).as_secs() <= 3 && look_again(Some(&s)) > look_again(Some(&asleep)) && look_again(None) == look_again(Some(&s)));
    }
}
