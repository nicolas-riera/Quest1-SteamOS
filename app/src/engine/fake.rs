//! Headsets that are not there, for the tests: what adb, fastboot, the installer and ssh say of them, and what was done to each.
//! Nothing of the PC's own is ever run by a test (tools.rs, agent.rs, headset.rs lead here).
use super::agent;
use super::headset::Link;
use serde_json::json;
use std::net::SocketAddr;
use std::sync::{Mutex, MutexGuard, OnceLock};

#[derive(Debug, Clone, Copy, PartialEq)]
pub enum At {
    Android,
    Bootloader,
    /// Android, which waits for the user's yes to this PC.
    Asking,
    /// Meta's updater, which waits for a package.
    Updater,
    /// The installer's micro Linux.
    Installer,
    SteamOS,
    /// Not on this PC.
    Out,
}

#[derive(Debug, Clone)]
pub struct Quest {
    pub serial: String,
    pub at: At,
    /// Whether what it starts by itself is SteamOS.
    pub steamos: bool,
    /// What changed it, or made it restart.
    pub done: Vec<String>,
    /// Whether its installer says its serial number.
    pub tells: bool,
    /// What was written to its partitions, in their order: (partition, whose data).
    pub wrote: Vec<(String, String)>,
    /// The installer's last job, and its state.
    pub job: (String, &'static str),
    /// Android's build and when it was made, "" when it does not say it.
    pub build: (String, String),
    /// The controllers, as dumpsys writes them.
    pub pads: String,
    /// The slot in use.
    pub slot: &'static str,
    pub updater: Updater,
    /// What was installed on Android, its storage (path: contents and time), and the saves that Encore has ("PACKAGE/data/files/x").
    pub packages: Vec<&'static str>,
    pub sdcard: Files,
    pub encore: Files,
    /// Its small partitions, as its installer names them (critical.rs); None: it does not read. Empty: an installer that names none.
    pub kept: Vec<(&'static str, Option<Vec<u8>>)>,
    /// The pieces of them that were asked for.
    pub asked: Vec<String>,
    /// Its SteamOS is from before the games' saves.
    pub old: bool,
    /// How often adb was asked where it is: a test's clock.
    pub seen: usize,
    /// So many starts of the installer end in the system that is there: the cable was out, or its button was held.
    pub strays: usize,
    /// Install layout: "whole", "file" beside Horizon OS, or "horizon".
    pub layout: &'static str,
}

pub type Files = std::collections::BTreeMap<String, (Vec<u8>, u64)>;

/// What Meta's updater does with a package.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Updater {
    /// Takes it: the other slot, Meta's last system.
    Takes,
    /// Takes it, and adb says that it failed all the same.
    HangsUp,
    Refuses,
    /// Cut in the middle, that many times: back in the old system, or out of sight as long as `Out` is not changed.
    Cut(u32),
    Pulled,
    /// The bootloader does not open it.
    Closed,
}

type Script = Box<dyn FnMut(&mut Vec<Quest>, usize) + Send>;

/// The headsets in their order: of two with the same address, the first one answers.
#[derive(Default)]
struct World {
    quests: Vec<Quest>,
    /// Called at each request to the installer, with its number, before it is answered.
    script: Option<Script>,
    /// What was typed in the rescue shell.
    telnets: Vec<String>,
    asked: usize,
}

static WORLD: Mutex<Option<World>> = Mutex::new(None);

/// The headsets of one test. The others wait.
pub struct Fake(#[allow(dead_code)] MutexGuard<'static, ()>);

impl Drop for Fake {
    fn drop(&mut self) {
        *WORLD.lock().unwrap() = None;
        crate::settings::set_running(None);
    }
}

pub fn plug(list: &[(&str, At)]) -> Fake {
    static ONE: Mutex<()> = Mutex::new(());
    let one = ONE.lock().unwrap_or_else(|e| e.into_inner());
    let quests = list.iter().map(|(s, at)| Quest {
        serial: s.to_string(),
        at: *at,
        steamos: *at == At::SteamOS,
        done: Vec::new(),
        wrote: Vec::new(),
        tells: true,
        job: (String::new(), "idle"),
        build: Default::default(),
        pads: String::new(),
        slot: "a",
        updater: Updater::Takes,
        packages: Vec::new(),
        sdcard: Files::new(),
        encore: Files::new(),
        kept: Vec::new(),
        asked: Vec::new(),
        old: false,
        seen: 0,
        strays: 0,
        layout: if *at == At::SteamOS { "whole" } else { "horizon" },
    });
    *WORLD.lock().unwrap() = Some(World { quests: quests.collect(), ..Default::default() });
    Fake(one)
}

impl Fake {
    pub fn change(&self, f: impl FnOnce(&mut Vec<Quest>)) {
        f(&mut WORLD.lock().unwrap().as_mut().unwrap().quests);
    }
    pub fn script(&self, f: impl FnMut(&mut Vec<Quest>, usize) + Send + 'static) {
        WORLD.lock().unwrap().as_mut().unwrap().script = Some(Box::new(f));
    }
    /// What was done to this one.
    pub fn done(&self, serial: &str) -> Vec<String> {
        let w = WORLD.lock().unwrap();
        w.as_ref().unwrap().quests.iter().find(|q| q.serial == serial).unwrap().done.clone()
    }
    pub fn at(&self, serial: &str) -> At {
        let w = WORLD.lock().unwrap();
        w.as_ref().unwrap().quests.iter().find(|q| q.serial == serial).unwrap().at
    }
}

fn world<R>(none: R, f: impl FnOnce(&mut World) -> R) -> R {
    WORLD.lock().unwrap().as_mut().map_or(none, f)
}

fn first(at: At) -> Option<Quest> {
    world(None, |w| w.quests.iter().find(|q| q.at == at).cloned())
}

pub fn installer() -> Option<Quest> {
    first(At::Installer)
}

pub fn link() -> Link {
    if first(At::SteamOS).is_some() { Link::On } else { Link::Nothing }
}

fn starts(q: &mut Quest) {
    q.at = if q.steamos { At::SteamOS } else { At::Android };
}

pub fn tool(adb: bool, args: &[&str]) -> Result<String, String> {
    let mode = if adb { At::Android } else { At::Bootloader };
    world(Err("nothing is plugged in".into()), |w| {
        if args == ["devices"] {
            if adb && let Some(mut s) = w.script.take() {
                w.quests.iter_mut().for_each(|q| q.seen += 1);
                s(&mut w.quests, 0);
                w.script = Some(s);
            }
            let there = |q: &&Quest| q.at == mode;
            let updaters: String = w.quests.iter().filter(|q| adb && q.at == At::Updater).map(|q| format!("{}\tsideload\n", q.serial)).collect();
            let asking: String = w.quests.iter().filter(|q| adb && q.at == At::Asking).map(|q| format!("{}\tunauthorized\n", q.serial)).collect();
            let l = w.quests.iter().filter(there).map(|q| format!("{}\t{}\n", q.serial, if adb { "device" } else { "fastboot" }));
            return Ok(updaters + &asking + &l.collect::<String>());
        }
        let ["-s", serial, args @ ..] = args else { return Err(format!("{args:?}")) };
        let q = w.quests.iter_mut().find(|q| q.serial == *serial && q.at == mode).ok_or("no such device")?;
        match args {
            ["shell", "getprop", "ro.product.device"] | ["getvar", "product"] => return Ok(if adb { "monterey" } else { "product: monterey" }.into()),
            ["getvar", "unlocked"] => return Ok("unlocked: yes".into()),
            ["getvar", "current-slot"] => return Ok(format!("current-slot: {}", q.slot)),
            ["shell", "getprop", "ro.build.fingerprint"] => return Ok(q.build.0.clone()),
            ["shell", "getprop", "ro.build.date.utc"] => return Ok(q.build.1.clone()),
            ["shell", "getprop", "sys.boot_completed"] => return Ok("1".into()),
            ["shell", c] if c.contains("sys.boot_completed") => return Ok("ready".into()),
            ["shell", "pm list packages -3"] => return Ok(q.packages.iter().map(|p| format!("package:{p}\n")).collect()),
            ["shell", c] if c.contains("find ") => return Ok(find(&q.sdcard, c)),
            ["shell", c] if c.starts_with("sha256sum ") => return Ok(sums(&q.sdcard, c)),
            ["shell", c] if c.starts_with("rm -f ") => {
                words(c).iter().for_each(|f| _ = q.sdcard.remove(f));
                q.done.push(c.to_string());
                return Ok(String::new());
            }
            ["shell", c] if c.starts_with("am force-stop") => return Ok(String::new()),
            ["push", from, to] => {
                let time = std::fs::metadata(from).unwrap().modified().unwrap().duration_since(std::time::UNIX_EPOCH).unwrap().as_secs();
                q.sdcard.insert(to.to_string(), (std::fs::read(from).unwrap(), time));
                q.done.push(format!("push {to}"));
                return Ok(String::new());
            }
            ["shell", "dumpsys", "OVRRemoteService"] => return Ok(q.pads.clone()),
            ["oem", "reboot-sideload"] if q.updater == Updater::Closed => return Err("FAILED (remote: 'unknown command')".into()),
            ["oem", "reboot-sideload"] => q.at = At::Updater,
            ["set_active", s] => q.slot = if *s == "b" { "b" } else { "a" },
            ["shell", "am", ..] => {}
            ["getvar", ..] | ["shell", ..] => return Ok(String::new()),
            ["reboot", "bootloader"] => q.at = At::Bootloader,
            ["reboot"] => starts(q),
            ["boot", _] if q.strays > 0 => {
                q.strays -= 1;
                starts(q);
            }
            ["boot", _] => {
                q.at = At::Installer;
                if q.job.0 == "restore" {
                    q.job = (String::new(), "idle"); // (it runs anew)
                }
            }
            _ => {}
        }
        q.done.push(format!("{} {}", args[0], args.get(1).filter(|_| args[0] != "boot").unwrap_or(&"")).trim().to_string());
        Ok(String::new())
    })
}

/// The words between quotes of a shell's command.
fn words(c: &str) -> Vec<String> {
    let (mut all, mut word, mut inside, mut chars) = (Vec::new(), None::<String>, false, c.chars());
    while let Some(x) = chars.next() {
        match x {
            '\'' => {
                inside = !inside;
                word.get_or_insert_default();
            }
            '\\' if !inside => word.get_or_insert_default().extend(chars.next()),
            ' ' if !inside => all.extend(word.take()),
            x if inside => word.get_or_insert_default().push(x),
            _ => {}
        }
    }
    all.extend(word);
    all
}

fn find(files: &Files, c: &str) -> String {
    let at = c.split(' ').nth(1).unwrap();
    let names = words(c.split(" -type").next().unwrap());
    let of = |n: &String| files.iter().filter_map(|(p, (d, t))| p.strip_prefix(&format!("{at}/{n}/")).map(|r| format!("{} {t} {n}/{r}\n", d.len()))).collect::<String>();
    names.iter().map(of).collect()
}

fn sums(files: &Files, c: &str) -> String {
    use sha2::{Digest, Sha256};
    let hex = |d: &[u8]| Sha256::digest(d).iter().map(|b| format!("{b:02x}")).collect::<String>();
    words(c).iter().filter_map(|f| Some(format!("{}  {f}\n", hex(&files.get(f)?.0)))).collect()
}

/// adb exec-out.
pub fn adb_bytes(serial: &str, command: &str) -> Result<Vec<u8>, String> {
    world(Err("nothing is plugged in".into()), |w| {
        let q = w.quests.iter_mut().find(|q| q.serial == serial && q.at == At::Android).ok_or("no such device")?;
        assert!(command.starts_with("cat "), "{command}");
        Ok(words(command).iter().filter_map(|f| q.sdcard.get(f)).flat_map(|f| f.0.clone()).collect())
    })
}

/// ssh with something to read: quest1-saves, as device/quest1-saves.py answers.
pub fn pipe(command: &str, given: &[u8]) -> Result<Vec<u8>, (i32, String)> {
    world(Err((255, "nobody".into())), |w| {
        let q = w.quests.iter_mut().find(|q| q.at == At::SteamOS).ok_or((255, "nobody".to_string()))?;
        if q.old {
            return Err((79, String::new()));
        }
        q.done.push(command.rsplit("; ").next().unwrap().into());
        if command.ends_with("quest1-saves put") {
            let mut tar = tar::Archive::new(given);
            let mut games = std::collections::BTreeSet::new();
            for e in tar.entries().unwrap() {
                let mut e = e.unwrap();
                let name = String::from_utf8(e.path_bytes().into_owned()).unwrap();
                games.insert(name.split('/').next().unwrap().to_string());
                let (mut data, time) = (Vec::new(), e.header().mtime().unwrap());
                std::io::Read::read_to_end(&mut e, &mut data).unwrap();
                q.encore.insert(name, (data, time));
            }
            return Ok(json!({"games": games.len()}).to_string().into_bytes());
        }
        let mut tar = tar::Builder::new(Vec::new());
        for (name, (data, time)) in &q.encore {
            let mut h = tar::Header::new_gnu();
            h.set_size(data.len() as u64);
            h.set_mtime(*time);
            tar.append_data(&mut h, name, data.as_slice()).unwrap();
        }
        Ok(tar.into_inner().unwrap())
    })
}

/// adb sideload.
pub fn sideload(serial: &str, told: impl Fn(u64)) -> Result<(), String> {
    told(12);
    world(Err("nobody".into()), |w| {
        let q = w.quests.iter_mut().find(|q| q.serial == serial && q.at == At::Updater).ok_or("no such device")?;
        q.done.push("sideload".into());
        q.at = At::Android;
        let new = |q: &mut Quest| {
            q.build = (super::meta::LAST.into(), "1722416542".into());
            q.slot = if q.slot == "a" { "b" } else { "a" };
        };
        match q.updater {
            Updater::Takes => new(q),
            Updater::HangsUp => {
                new(q);
                return Err("adb: failed to read command: Success".into());
            }
            Updater::Refuses | Updater::Closed => {}
            Updater::Cut(n) => {
                q.updater = if n > 1 { Updater::Cut(n - 1) } else { Updater::Takes };
                return Err("adb: failed to read command: No error".into());
            }
            Updater::Pulled => {
                (q.at, q.updater, q.seen) = (At::Out, Updater::Takes, 0);
                return Err("adb: failed to read command: No error".into());
            }
        }
        Ok(())
    })
}

/// (as headset.rs asks: a shell's words, in front of them the number of the headset that is meant)
pub fn ssh(command: &str) -> Result<String, (i32, String)> {
    world(Err((255, "nobody".into())), |w| {
        let q = w.quests.iter_mut().find(|q| q.at == At::SteamOS).ok_or((255, "nobody".to_string()))?;
        let meant = command.split_once("[ \"$s\" = ").and_then(|(_, r)| r.split_once(' ')).map(|(s, _)| s);
        if meant.is_some_and(|m| m != q.serial) {
            return Err((78, String::new()));
        }
        let command = command.rsplit("|| exit 78; ").next().unwrap();
        if command.starts_with("quest1-pc state") {
            return Ok(format!("{{\"battery\": 80, \"used\": 20000000000, \"size\": 56000000000, \"version\": \"1-abcdef0\", \"layout\": \"{}\"}}\n{}\nswap 4294967296\n", q.layout, q.serial));
        }
        if command.ends_with("quest1-saves list") {
            if q.old {
                return Err((79, String::new()));
            }
            let mut games = std::collections::BTreeMap::<_, (usize, usize)>::new();
            for (name, (data, _)) in &q.encore {
                let g = games.entry(name.split('/').next().unwrap()).or_default();
                *g = (g.0 + 1, g.1 + data.len());
            }
            let games: Vec<_> = games.iter().map(|(p, (n, b))| json!({"package": p, "files": n, "bytes": b})).collect();
            return Ok(json!({ "games": games }).to_string());
        }
        if command != "true" {
            q.done.push(command.into());
        }
        if command.contains("argument=bootloader") {
            q.at = At::Bootloader;
        }
        Ok(String::new())
    })
}

pub fn telnet(command: &str) {
    world((), |w| w.telnets.push(command.into()));
}

pub fn telnets() -> Vec<String> {
    world(Vec::new(), |w| w.telnets.clone())
}

/// The installer of whichever headset is first there, at one address as on the cable.
pub fn address() -> SocketAddr {
    static AT: OnceLock<SocketAddr> = OnceLock::new();
    *AT.get_or_init(|| agent::fake(answer).address())
}

fn answer(what: &str, body: &[u8]) -> (u16, Vec<u8>) {
    let gone = (0, Vec::new());
    if what == "GET /led" || what == "GET /tunnel" {
        return gone; // (those come by themselves, all the time: they would count in a script)
    }
    world(gone.clone(), |w| {
        w.asked += 1;
        if let Some(mut s) = w.script.take() {
            s(&mut w.quests, w.asked);
            w.script = Some(s);
        }
        let Some(q) = w.quests.iter_mut().find(|q| q.at == At::Installer) else { return gone };
        let parts: Vec<_> = super::backup::PARTS.iter().map(|n| json!({"name": n, "size": 1000, "used": 1000})).collect();
        let info = |q: &Quest| {
            let system = if q.steamos { json!("steamos") } else if q.job.0 == "restore" { json!("partial") } else { json!(null) };
            let serial = if q.tells { q.serial.as_str() } else { "" };
            json!({"agent": 2, "serial": serial, "battery": 90, "system": system, "layout": q.layout, "version": "3-abcdef0", "commit": "abcdef0123", "release": "v1.0.0",
                "job": q.job.0, "state": q.job.1, "total": 0, "next": 0, "lines": [],
                "result": {"boot": "x/boot.img", "slot": q.slot}})
        };
        let said = match what {
            "GET /parts" => {
                let mut v = json!({"id": super::backup::ident(&q.serial), "slot": q.slot, "chunk": 1000, "parts": parts, "mark": "m"});
                if !q.kept.is_empty() {
                    v["kept"] = q.kept.iter().map(|(n, d)| json!({"name": n, "size": d.as_ref().map_or(4096, Vec::len)})).collect();
                }
                v
            }
            w if w.starts_with("GET /chunk") && kept(q, w).is_some() => {
                q.asked.push(w[w.find('=').unwrap() + 1..].into());
                let said = kept(q, w).unwrap();
                q.job = ("backup".into(), "copying");
                return said.map_or((400, b"{\"error\": \"it does not read\"}".to_vec()), |d| (200, d));
            }
            // (SteamOS' pieces also say where they are from)
            w if w.starts_with("GET /chunk") => {
                let part = w.split(['=', '&']).nth(1).unwrap_or("");
                return (200, if q.steamos { format!("{} {part}\n", q.serial).repeat(100) } else { q.serial.repeat(200) }.into_bytes());
            }
            "GET /boot.img" => return (200, b"ANDROID!".to_vec()),
            w if w.starts_with("GET") => info(q),
            "POST /reboot" => {
                if String::from_utf8_lossy(body).contains("bootloader") { q.at = At::Bootloader } else { starts(q) }
                json!({})
            }
            w => {
                let (method, path) = w.split_once(' ').unwrap();
                if method == "PUT" {
                    let first = String::from_utf8_lossy(body).lines().next().unwrap_or("").to_string();
                    q.steamos |= first.contains(' ');
                    q.wrote.push((path.split(['=', '&']).nth(1).unwrap_or("").into(), first));
                }
                q.done.push(if method == "PUT" { format!("put {}", String::from_utf8_lossy(&body[..body.len().min(q.serial.len())])) } else { path.into() });
                match path {
                    "/install" | "/repair" | "/rollback" | "/stock" | "/boot" => {
                        let beside = path == "/install" && String::from_utf8_lossy(body).contains("beside");
                        q.steamos = path != "/stock";
                        q.layout = if beside { "file" } else if path == "/stock" { "horizon" } else if path == "/boot" { q.layout } else { "whole" };
                        q.job = (path[1..].into(), "done");
                    }
                    "/restore" => (q.steamos, q.job) = (false, ("restore".into(), "copying")),
                    "/copied" if q.job.0 == "restore" || q.job.0 == "backup" => q.job.1 = "done",
                    _ => {}
                }
                json!({"ok": true})
            }
        };
        (200, said.to_string().into_bytes())
    })
}

/// A piece of one of the small partitions, as installer/blocks.py sends it.
fn kept(q: &Quest, what: &str) -> Option<Option<Vec<u8>>> {
    let words: Vec<_> = what.split(['=', '&']).collect();
    let (name, n) = (words[1], words[3].parse::<usize>().unwrap());
    let d = &q.kept.iter().find(|k| k.0 == name)?.1;
    Some(d.as_ref().map(|d| {
        let (mut maps, mut data) = (vec![0; 256], Vec::new());
        for (k, b) in d.chunks(4 << 20).nth(n).unwrap_or(&[]).chunks(4096).enumerate() {
            let nul = b == [0; 4096];
            maps[k / 8 + if nul { 128 } else { 0 }] |= 1 << (k % 8);
            data.extend_from_slice(if nul { &[] } else { b });
        }
        maps.append(&mut data);
        maps
    }))
}

/// An image for the installer, so that nothing is downloaded: Channel::Local.
pub fn image() {
    static ONCE: std::sync::Once = std::sync::Once::new();
    ONCE.call_once(|| {
        let p = crate::sys::cache_dir().join("fake-installer.img");
        std::fs::write(&p, "x").unwrap();
        // (read by web::local alone, which no other test calls)
        unsafe { std::env::set_var("Q1_INSTALLER", p) };
    });
}
