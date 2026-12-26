//! Meta's last update on a headset that does not have it, before SteamOS: it brings the controllers and the sensors the firmware that
//! Meta's tracking, which SteamOS uses, expects (docs/meta-update.md). Meta's own updater, in the headset, installs Meta's own signed
//! package; this side only hands it over (`adb sideload`), waits, and then waits for Android to update the controllers. Nothing of the
//! boot chain or of a firmware is ever written from here.
use super::work::{MIN_BATTERY, Work};
use super::{Event, Fault, Res, agent, scan, tools, web};
use crate::sys;
use std::path::PathBuf;
use std::time::{Duration, Instant};

/// Meta's last system for the Oculus Quest (installer/sources.json, meta_ota).
pub const LAST: &str = "oculus/vr_monterey/monterey:10/QQ3A.200805.001/49845030443200410:user/release-keys";
const URL: &str = "https://files.cocaine.trade/firmware/meta/Quest/q1_49845030443200410.zip";
const SHA256: &str = "7c1f75ecd807b59d5215a67ff69e8e8c6da4b966eb08464d48e00d2d5a8b6aaa";
pub const SIZE: u64 = 834_407_251;
/// What people call it.
pub const NAME: &str = "v50";
/// The first build of v50 that is known (its post-timestamp). All of them carry the same firmware for the sensors and the controllers.
const V50: u64 = 1_676_565_816;
/// The controllers' firmware in v50's lcon_archive.bin, and what its libsyncboss wants.
pub const PADS: [u32; 3] = [1, 17, 2];

/// The steps, in seconds. Only the download's speed is known from elsewhere: no headset with an old system was there to measure
/// (2026-12-24).
pub const STEPS: &[(&str, f64)] = &[("ota", 90.0), ("updater", 45.0), ("send", 300.0), ("android", 240.0)];

/// Which version each branch of builds is, from the versionName of VrShell in Meta's packages (docs/meta-update.md).
const BRANCHES: &[(u32, &str)] = &[
    (256550, "v3"),
    (333700, "v7"),
    (358570, "v8"),
    (377480, "v9"),
    (396520, "v10"),
    (415630, "v11"),
    (434260, "v12"),
    (456680, "v13"),
    (507240, "v14"),
    (555180, "v15"),
    (602380, "v16"),
    (655140, "v17"),
    (738660, "v18"),
    (821490, "v19"),
    (904120, "v20"),
    (1201830, "v23"),
    (1396940, "v25"),
    (1584980, "v28"),
    (1647680, "v29"),
    (1700710, "v30"),
    (1769250, "v31"),
    (1837180, "v32"),
    (1913010, "v33"),
    (2016990, "v34"),
    (2198531, "v35"),
    (2231010, "v37"),
    (2846750, "v40"),
    (3731440, "v43"),
    (4742170, "v46"),
    (4906816, "v47"),
    (4971339, "v49"),
    (4984503, "v50"),
];

/// The build's own number in a fingerprint: "256550.6810.0", or in one piece since Android 10.
fn number(fingerprint: &str) -> &str {
    fingerprint.split('/').nth(4).and_then(|s| s.split(':').next()).unwrap_or("").trim()
}

/// The branch, its first part: in one piece, what comes before the last ten digits.
fn branch(fingerprint: &str) -> Option<u32> {
    let n = number(fingerprint);
    let first = n.split_once('.').map(|(b, _)| b).or_else(|| n.get(..n.len().checked_sub(10)?))?;
    first.parse().ok()
}

/// What people call a build: "v7", else its number, "" when it says none.
pub fn name(fingerprint: &str) -> String {
    let known = branch(fingerprint).and_then(|b| BRANCHES.iter().find(|x| x.0 == b)).map(|x| x.1);
    known.unwrap_or(number(fingerprint)).into()
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Side {
    Left,
    Right,
}

/// A controller, as Android's service says it. One that is no Touch of the Quest (another kind, a word nobody knows) is not listed.
#[derive(Debug, Clone, PartialEq)]
pub struct Pad {
    pub side: Side,
    /// None: it did not say it (asleep since the headset started).
    pub firmware: Option<[u32; 3]>,
}

impl Pad {
    /// As libsyncboss compares: a later patch of the same version is taken too.
    pub fn fits(&self) -> bool {
        self.firmware.is_some_and(|f| f[..2] == PADS[..2] && f[2] >= PADS[2])
    }
    pub fn old(&self) -> bool {
        self.firmware.is_some() && !self.fits()
    }
    pub fn version(&self) -> String {
        self.firmware.map_or(String::new(), |[a, b, c]| format!("{a}.{b}.{c}"))
    }
}

/// `dumpsys OVRRemoteService`, a line for each: "Paired device: ID, Type:  Left, [Calibration: v1,] Firmware: 1.17.2, [ImuModel: X,]
/// Battery:  60%, Status: ...". Its fields came and went over the versions, so they are taken by name, wherever they stand.
pub fn pads(dump: &str) -> Vec<Pad> {
    let pad = |l: &str| {
        let l = l.to_lowercase();
        let l = &l[l.find("paired device")?..];
        let field = |name: &str| l.split(',').filter_map(|f| f.split_once(':')).find(|(k, _)| k.trim() == name).map(|(_, v)| v.trim().to_string());
        let side = match field("type")?.as_str() {
            "left" => Side::Left,
            "right" => Side::Right,
            _ => return None,
        };
        let numbers = |v: String| v.split('.').map(|n| n.parse().ok()).collect::<Option<Vec<u32>>>();
        let firmware = field("firmware").and_then(numbers).and_then(|v| v.try_into().ok()).filter(|f| *f != [0, 0, 0]);
        Some(Pad { side, firmware })
    };
    dump.lines().filter_map(pad).collect()
}

/// What runs on a headset under Android.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct Versions {
    pub build: String,
    /// When that build was made.
    pub made: Option<u64>,
    pub name: String,
    pub pads: Vec<Pad>,
}

/// What a headset needs before SteamOS.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Need {
    Nothing,
    /// Meta's last system is there, a controller still has an older firmware.
    Pads,
    System,
}

impl Versions {
    /// None while Android does not answer.
    pub fn read(serial: &str) -> Option<Versions> {
        let build = tools::getprop(serial, "ro.build.fingerprint").trim().to_string();
        if !build.contains('/') {
            return None;
        }
        let mut name = name(&build);
        if !name.starts_with('v') {
            // a build that no list has: its own shell says its version
            let shell = tools::adb(serial, &["shell", "dumpsys", "package", "com.oculus.vrshell"], 10).unwrap_or_default();
            name = shell_version(&shell).unwrap_or(name);
        }
        Some(Versions { made: made(&tools::getprop(serial, "ro.build.date.utc")), name, pads: look(serial), build })
    }

    /// As the installer read them in the headset's own system ("horizon" of its /info), where Android could not be asked. None: not there.
    pub fn told(build: &str, date: &str) -> Option<Versions> {
        build.contains('/').then(|| Versions { made: made(date), name: name(build), pads: Vec::new(), build: build.into() })
    }

    /// Older than v50? None: it cannot be told.
    fn old(&self) -> Option<bool> {
        if !self.build.contains("/vr_monterey/") {
            return None;
        }
        if self.build == LAST {
            return Some(false);
        }
        // (by the dates, which every build has: a build that no list has is told too)
        self.made.map(|t| t < V50).or_else(|| branch(&self.build).filter(|b| BRANCHES.iter().any(|x| x.0 == *b)).map(|b| b < BRANCHES[BRANCHES.len() - 1].0))
    }

    /// A headset whose version cannot be read is not held up: SteamOS installs on it as it did before anything looked.
    pub fn need(&self) -> Need {
        match self.old() {
            Some(true) => Need::System,
            Some(false) if self.pads.iter().any(Pad::old) => Need::Pads,
            _ => Need::Nothing,
        }
    }
}

fn made(s: &str) -> Option<u64> {
    // (the first Quest is of 2019; what is not a date tells nothing)
    s.trim().parse().ok().filter(|t| (1_500_000_000..10_000_000_000).contains(t))
}

fn shell_version(dump: &str) -> Option<String> {
    let v = dump.lines().find_map(|l| l.trim().strip_prefix("versionName="))?;
    v.split('.').next().filter(|m| m.parse::<u32>().is_ok()).map(|m| format!("v{m}"))
}

/// The controllers now.
fn look(serial: &str) -> Vec<Pad> {
    pads(&tools::adb(serial, &["shell", "dumpsys", "OVRRemoteService"], 10).unwrap_or_default())
}

/// Seconds, a thousand times shorter in a test.
fn secs(n: u64) -> Duration {
    if cfg!(test) { Duration::from_millis(n * 2) } else { Duration::from_secs(n) }
}

/// Where the package is kept until the headset has it.
fn package_path() -> PathBuf {
    sys::cache_dir().join("meta-update.zip")
}

/// Is it on this PC, whole or in part? How many bytes.
pub fn package_there() -> u64 {
    let of = |p: PathBuf| std::fs::metadata(p).map_or(0, |m| m.len());
    of(package_path()).max(of(package_path().with_extension("part")))
}

impl Work {
    fn say(&self, s: impl Into<String>) {
        (self.tell)(Event::Log(s.into()));
    }

    /// Meta's last system on the headset, by Meta's updater. Wherever the headset is: a work that was cut is started again, and what is
    /// done already is not done twice. The updater writes the slot that is not in use, so a headset that is cut keeps the system it has.
    pub fn update_meta(&self) -> Res<Versions> {
        // (one that has it already is not asked to restart)
        if tools::adb_state(&self.serial) == "device"
            && let Some(v) = Versions::read(&self.serial)
            && v.need() != Need::System
        {
            return Ok(v);
        }
        let package = self.package()?;
        self.charged()?;
        for last in [false, true] {
            let sent = self.hand_over(&package)?;
            let v = self.starts_again(sent.is_err())?;
            match v {
                Some(v) if v.need() != Need::System => {
                    self.say(format!("Meta's update is there: {}", v.name));
                    let _ = std::fs::remove_file(&package);
                    return Ok(v);
                }
                // all of it was taken, and the old system is back: the headset said no
                Some(_) if sent.is_ok() => return Err(Fault::Told("meta-refused", Vec::new())),
                _ if last => return Err(Fault::Told("meta-cut", Vec::new())),
                _ => self.say("the update was cut: it is started again"),
            }
        }
        unreachable!()
    }

    fn package(&self) -> Res<PathBuf> {
        let out = package_path();
        (self.tell)(Event::Start("ota".into()));
        if cfg!(test) {
            std::fs::write(&out, "x")?;
        } else {
            let there = package_there().min(SIZE);
            let need = SIZE - there + (64 << 20);
            if let Some(free) = sys::free_space(&sys::cache_dir())
                && free < need
            {
                return Err(Fault::Room(need - free));
            }
            web::resume(URL, &out, SHA256, SIZE, &self.stop, |n| (self.tell)(Event::Progress("ota".into(), n, SIZE)))?;
        }
        (self.tell)(Event::Done("ota".into()));
        Ok(out)
    }

    /// Meta's updater refuses a battery that is nearly empty, and it charges on the cable. (Only Android and the installer tell it.)
    fn charged(&self) -> Res<()> {
        let mut said = false;
        while let Some(b) = self.level().filter(|b| *b < MIN_BATTERY) {
            if !said {
                (self.tell)(Event::Start("charge".into()));
                said = true;
            }
            (self.tell)(Event::Progress("charge".into(), b as u64, MIN_BATTERY as u64));
            self.stop.sleep(20_000)?;
        }
        if said {
            (self.tell)(Event::Done("charge".into()));
        }
        Ok(())
    }

    fn level(&self) -> Option<u32> {
        if tools::adb_state(&self.serial) == "device" {
            let d = scan::Device { serial: self.serial.clone(), mode: scan::Mode::Android, product: String::new(), name: String::new(), storage: 0 };
            return super::work::battery(&d);
        }
        let a = agent::Agent::of(&self.serial);
        let here = agent::answers() && a.ours();
        here.then(|| a.get("/info").ok()?["battery"].as_u64()).flatten().map(|b| b as u32)
    }

    /// The headset in Meta's updater, then the package through the cable. What adb says of the end is no verdict (the updater hangs up as
    /// it restarts): the system that starts next is.
    fn hand_over(&self, package: &std::path::Path) -> Res<Result<(), String>> {
        (self.tell)(Event::Start("updater".into()));
        let end = Instant::now() + secs(300);
        let mut asked: Option<Instant> = None;
        while tools::adb_state(&self.serial) != "sideload" {
            if Instant::now() > end {
                return Err(Fault::Told("err-updater", Vec::new()));
            }
            // (it is on its way there, or its menu was used by hand)
            if asked.is_none_or(|a| a.elapsed() > secs(120)) {
                let serial = self.bootloader(&self.serial, Vec::new())?;
                // the same as "Sideload update" in its boot menu: every bootloader since the first one knows it
                if let Err(e) = tools::fastboot(&serial, &["oem", "reboot-sideload"], 30) {
                    self.say(format!("fastboot oem reboot-sideload: {e}"));
                    return Err(Fault::Told("err-updater", Vec::new()));
                }
                asked = Some(Instant::now());
            }
            self.stop.sleep(1000)?;
        }
        (self.tell)(Event::Done("updater".into()));
        (self.tell)(Event::Start("send".into()));
        let r = tools::sideload(&self.serial, package, &self.stop, |p| (self.tell)(Event::Progress("send".into(), p, 100)));
        self.stop.check()?;
        match &r {
            Ok(()) => (self.tell)(Event::Done("send".into())),
            Err(e) => self.say(format!("adb sideload: {e}")),
        }
        Ok(r)
    }

    /// Android, once it has started whole. None: the updater still waits for a package. `cut`: the package did not go through, so a
    /// headset that is not seen any more is one whose cable was pulled.
    fn starts_again(&self, cut: bool) -> Res<Option<Versions>> {
        let tell = &self.tell;
        tell(Event::Start("android".into()));
        let mut start = Instant::now();
        let (mut lost, mut asks, mut updater) = (false, false, 0);
        loop {
            let s = tools::adb_state(&self.serial);
            updater = if s == "sideload" { updater + 1 } else { 0 };
            if asks != (s == "unauthorized") {
                asks = !asks;
                tell(Event::Asks(asks));
            }
            if lost && !s.is_empty() {
                lost = false;
                start = Instant::now();
                tell(Event::Lost(false));
            }
            if s == "device" && tools::getprop(&self.serial, "sys.boot_completed").trim() == "1" {
                if let Some(v) = Versions::read(&self.serial) {
                    tell(Event::Done("android".into()));
                    return Ok(Some(v));
                }
            } else if updater > 20 {
                // (it is seen there for a moment more as it restarts)
                return Ok(None);
            } else if s.is_empty() && tools::fastboot_devices().contains(&self.serial) {
                // someone held its buttons, or it does not start by itself
                let _ = tools::fastboot(&self.serial, &["reboot"], 30);
                self.stop.sleep(5000)?;
            } else if s.is_empty() && cut && !lost && start.elapsed() > secs(90) {
                lost = true;
                tell(Event::Lost(true));
            }
            // the first start of a new Android prepares every app: minutes
            if !lost && start.elapsed() > secs(1500) {
                return Err(Fault::Told("err-meta-start", Vec::new()));
            }
            tell(Event::Progress("android".into(), start.elapsed().as_secs().min(230), 240));
            self.stop.sleep(2000)?;
        }
    }

    /// Waits until Android has updated the controllers: it does so by itself, when they are awake and near, and their battery is over 10 %.
    /// It ends once both are there with the firmware SteamOS takes, or the only one that is paired; `Stop` is the person who does not want
    /// to wait. The headset is kept awake meanwhile, as if it were worn.
    pub fn wait_for_pads(&self) -> Res<Vec<Pad>> {
        let r = self.follow_pads();
        if tools::adb_state(&self.serial) == "device" {
            awake(&self.serial, false);
        }
        r
    }

    fn follow_pads(&self) -> Res<Vec<Pad>> {
        let (mut before, mut same, mut misses, mut stay, mut asks) = (None, 0, 0, scan::Stay::default(), false);
        loop {
            self.stop.check()?;
            let s = tools::adb_state(&self.serial);
            if asks != (s == "unauthorized") {
                asks = !asks;
                (self.tell)(Event::Asks(asks));
                if asks && misses >= 4 {
                    (self.tell)(Event::Lost(false)); // (it is there)
                    misses = 1;
                }
            }
            if s != "device" {
                if !asks {
                    misses += 1;
                    stay.onward(&self.serial);
                }
                if misses == 4 {
                    (self.tell)(Event::Lost(true));
                }
                self.stop.sleep(1500)?;
                continue;
            }
            if misses >= 4 {
                (self.tell)(Event::Lost(false));
            }
            if misses > 0 || before.is_none() {
                awake(&self.serial, true); // (a headset that restarted has forgotten it)
            }
            misses = 0;
            let now = look(&self.serial);
            same = if before.as_ref() == Some(&now) { same + 1 } else { 0 };
            if same == 0 {
                self.say(format!("controllers: {}", now.iter().map(|p| format!("{:?} {}", p.side, p.version())).collect::<Vec<_>>().join(", ")));
                (self.tell)(Event::Pads(now.clone()));
            }
            let has = |s| now.iter().any(|p| p.side == s);
            // the list fills up after a start: a single one has to stay the only one for a while
            if !now.is_empty() && now.iter().all(Pad::fits) && (has(Side::Left) && has(Side::Right) || same >= 15) {
                return Ok(now);
            }
            before = Some(now);
            self.stop.sleep(2000)?;
        }
    }

}

/// Awake as if it were worn, or as its sensor says again (its power service listens for both, oculus.internal.VrPowerManagerService).
pub fn awake(serial: &str, on: bool) {
    let what = if on { "com.oculus.vrpowermanager.prox_close" } else { "com.oculus.vrpowermanager.automation_disable" };
    let _ = tools::adb(serial, &["shell", "am", "broadcast", "-a", what], 10);
}

/// What is on a headset; None: it does not say it (in its bootloader already, or it runs SteamOS).
pub fn versions(d: &scan::Device) -> Option<Versions> {
    if d.mode == scan::Mode::Android { Versions::read(&d.serial) } else { None }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::engine::Stop;
    use crate::engine::fake::{At, Fake, Quest, Updater, plug};
    use crate::engine::web::Channel;
    use crate::engine::work::{Facts, checks};
    use std::sync::{Arc, Mutex};

    const V7: &str = "oculus/vr_monterey/monterey:7.1.1/NGI77B/333700.3780.0:user/release-keys";

    fn line(side: &str, firmware: &str) -> String {
        format!("  Paired device: 0000000000000001, Type: {side:>6}, Firmware: {firmware}, Battery:  60%, Status: CONNECTED, ExternalStatus: X, TrackingStatus: POSITION, BrightnessLevel: GOOD\n")
    }

    fn both(left: &str, right: &str) -> String {
        line("Left", left) + &line("Right", right)
    }

    #[test]
    fn the_package_is_the_installers() {
        let sources = concat!(env!("CARGO_MANIFEST_DIR"), "/../installer/sources.json");
        let v: serde_json::Value = serde_json::from_slice(&std::fs::read(sources).unwrap()).unwrap();
        let ota = &v["meta_ota"];
        assert_eq!((ota["url"].as_str(), ota["sha256"].as_str(), ota["size"].as_u64(), ota["post_build"].as_str()), (Some(URL), Some(SHA256), Some(SIZE), Some(LAST)));
        assert_eq!(name(LAST), NAME);
    }

    #[test]
    fn what_people_call_a_build() {
        assert_eq!(name(V7), "v7");
        assert_eq!(name("oculus/vr_monterey/monterey:7.1.1/NGI77B/1201830.9360.0:user/release-keys"), "v23");
        assert_eq!(name("oculus/vr_monterey/monterey:10/QQ3A.200805.001/15849800145900000:user/release-keys"), "v28");
        assert_eq!(name("oculus/vr_monterey/monterey:7.1.1/NGI77B/999999.1.0:user/release-keys"), "999999.1.0", "one that nobody listed");
        assert_eq!((name(""), name("build"), name("a/b/c/d/12:x")), (String::new(), String::new(), "12".into()));
        assert_eq!(shell_version("Packages:\n    versionCode=1 minSdk=25\n    versionName=21.0.0.1.2\n").as_deref(), Some("v21"));
        assert_eq!(shell_version("Unable to find package"), None);
        assert!(BRANCHES.windows(2).all(|w| w[0].0 < w[1].0));
    }

    #[test]
    fn the_controllers_of_every_android() {
        let pad = |side, f| Pad { side, firmware: f };
        // Android 10's trackingservice; v8's libtracker-devices; the Quest 2's, seen on Meta's forum
        assert_eq!(pads(&both("1.17.2", "1.14.2")), [pad(Side::Left, Some([1, 17, 2])), pad(Side::Right, Some([1, 14, 2]))]);
        let v8 = "OVRRemoteService\n  Paired device: a1, Type:   Left, Calibration: v1, Firmware: 1.12.1, Battery:  90%, Status: CONNECTED_ACTIVE, Streaming: true\n    SEARCHING:  1 times\n";
        assert_eq!(pads(v8), [pad(Side::Left, Some([1, 12, 1]))]);
        let q2 = "Paired device: x, Type: Right, Firmware: 1.9.0, ImuModel: ICM42686, Battery: 60%, Status: Disabled,\n";
        assert_eq!(pads(q2), [pad(Side::Right, Some([1, 9, 0]))]);
        // what is not known breaks nothing
        for f in ["", "unknown", "1.17", "1.17.2.9", "0.0.0", "99999999999.1.1"] {
            assert_eq!(pads(&line("Left", f)), [pad(Side::Left, None)], "{f}");
        }
        for text in ["", "Can't find service: OVRRemoteService", "Paired device", "Paired device: a, Firmware: 1.1.1", "Paired device: a, Type: Gamepad, Firmware: 1.1.1", "{\"paired\": [1, 2]}"] {
            assert!(pads(text).is_empty(), "{text}");
        }
        let fits = |a, b, c| pad(Side::Left, Some([a, b, c])).fits();
        assert!(fits(1, 17, 2) && fits(1, 17, 3) && !fits(1, 17, 1) && !fits(1, 16, 9) && !fits(1, 18, 0));
        assert!(!pad(Side::Left, None).fits() && !pad(Side::Left, None).old());
    }

    #[test]
    fn what_a_headset_needs() {
        let of = |build: &str, date: &str, dump: &str| Versions { build: build.into(), made: made(date), name: String::new(), pads: pads(dump) }.need();
        let good = both("1.17.2", "1.17.2");
        assert_eq!(of(LAST, "", &good), Need::Nothing, "the last one, whatever its date");
        assert_eq!(of(V7, "1564600671", &good), Need::System);
        assert_eq!(of(V7, "", ""), Need::System, "its number tells when its date does not");
        let v50 = "oculus/vr_monterey/monterey:10/QQ3A.200805.001/49845030180500400:user/release-keys";
        assert_eq!(of(v50, "1676565816", &good), Need::Nothing, "the first v50 has the same firmware");
        assert_eq!(of("oculus/vr_monterey/monterey:10/QQ3A.200805.001/49713390192800400:user/release-keys", "1674477860", &good), Need::System, "v49");
        assert_eq!(of("oculus/vr_monterey/monterey:10/QQ3A.200805.001/59845030443200410:user/release-keys", "1822416542", &good), Need::Nothing, "a later one");
        assert_eq!(of(LAST, "", &both("1.17.2", "1.14.2")), Need::Pads);
        // as the installer tells it, from the system's own file
        assert_eq!(Versions::told(V7, "1564600671").map(|v| (v.need(), v.name)), Some((Need::System, "v7".into())));
        assert!(Versions::told("", "1564600671").is_none(), "SteamOS is there, or nothing");
        assert_eq!(of(LAST, "", &both("1.17.2", "?")), Need::Nothing, "one that says nothing holds nobody up");
        // nothing readable: nothing asked
        for (b, d) in [("oculus/vr_monterey/monterey:10/x/1.2.3:user/k", ""), ("oculus/vr_monterey/monterey:10/x/1.2.3:user/k", "0"), ("a/b", "1564600671"), ("", "")] {
            assert_eq!(of(b, d, &both("1.1.1", "1.1.1")), Need::Nothing, "{b} {d}");
        }
    }

    #[test]
    fn an_old_system_is_no_failed_check() {
        let line = |build: &str| {
            let v = Versions { build: build.into(), name: name(build), ..Default::default() };
            let l = checks(&Facts { meta: Some(v), ..Default::default() }, Some(ROOMY), Some(true));
            let get = |id| l.iter().find(|c| c.id == id).cloned().unwrap();
            (get("meta"), get("room"), get("net").value)
        };
        const ROOMY: u64 = 700_000_000;
        let (new, old) = (line(LAST), line(V7));
        assert_eq!((new.0.ok, new.0.value.as_str(), new.1.ok), (Some(true), "v50", Some(true)));
        assert_eq!((old.0.ok, old.0.value.contains("v7")), (Some(true), true));
        assert_eq!(old.1.ok, Some(false), "the package needs room of its own");
        assert_ne!(new.2, old.2);
        assert!(!checks(&Facts::default(), None, None).iter().any(|c| c.id == "meta"), "not known: nothing is said");
    }

    /// One headset on v7, and what is told while something is done to it.
    fn old(updater: Updater) -> (Fake, Work, Arc<Mutex<Vec<Event>>>) {
        let f = plug(&[("A1", At::Android), ("B1", At::Android)]);
        f.change(|q| {
            for q in q.iter_mut() {
                (q.build, q.pads, q.updater) = ((V7.into(), "1564600671".into()), both("1.12.1", "1.12.1"), updater);
            }
        });
        let said = Arc::new(Mutex::new(Vec::new()));
        let log = said.clone();
        let work = Work { serial: "A1".into(), channel: Channel::Local, logs: true, tell: Arc::new(move |e| log.lock().unwrap().push(e)), stop: Stop::default() };
        (f, work, said)
    }

    /// (only what goes to Meta's own updater, and never a partition written from here)
    fn harmless(done: &[String]) -> bool {
        done.iter().all(|d| matches!(d.as_str(), "reboot bootloader" | "oem reboot-sideload" | "sideload" | "reboot" | "/reboot" | "shell am"))
    }

    #[test]
    fn an_old_headset_is_updated_by_metas_updater() {
        for from in [At::Android, At::Bootloader, At::Installer, At::Updater] {
            for updater in [Updater::Takes, Updater::HangsUp] {
                let (f, work, said) = old(updater);
                f.change(|q| q[0].at = from);
                let v = work.update_meta().unwrap();
                assert_eq!((v.name.as_str(), f.at("A1")), ("v50", At::Android), "{from:?}");
                assert!(harmless(&f.done("A1")), "{:?}", f.done("A1"));
                assert_eq!(f.done("A1").iter().filter(|d| *d == "sideload").count(), 1);
                assert!(f.done("B1").is_empty(), "the other one is left alone");
                let steps: Vec<_> = said.lock().unwrap().iter().filter_map(|e| if let Event::Start(n) = e { Some(n.clone()) } else { None }).collect();
                assert_eq!(steps, STEPS.iter().map(|s| s.0).collect::<Vec<_>>());
                assert!(!package_path().exists(), "800 MB are not left behind");
                // asked again: it is there already
                assert_eq!(work.update_meta().unwrap().name, "v50");
                assert_eq!(f.done("A1").iter().filter(|d| *d == "sideload").count(), 1);
            }
        }
    }

    #[test]
    fn one_that_is_up_to_date_is_not_touched() {
        let (f, work, said) = old(Updater::Takes);
        f.change(|q| q[0].build = (LAST.into(), "1722416542".into()));
        assert_eq!(work.update_meta().unwrap().name, "v50");
        assert!(f.done("A1").is_empty() && said.lock().unwrap().is_empty());
    }

    #[test]
    fn an_update_that_does_not_go_through() {
        let run = |updater| {
            let (f, work, _) = old(updater);
            let r = work.update_meta().map(|v| v.name);
            assert!(harmless(&f.done("A1")));
            (r, f.done("A1").iter().filter(|d| *d == "sideload").count(), f.at("A1"))
        };
        let told = |k: &'static str| Err(Fault::Told(k, Vec::new()));
        assert_eq!(run(Updater::Refuses), (told("meta-refused"), 1, At::Android), "it is not asked twice");
        assert_eq!(run(Updater::Cut(1)), (Ok("v50".into()), 2, At::Android), "cut once, it starts again by itself");
        assert_eq!(run(Updater::Cut(5)), (told("meta-cut"), 2, At::Android));
        assert_eq!(run(Updater::Closed), (told("err-updater"), 0, At::Bootloader));
    }

    #[test]
    fn a_cable_pulled_in_the_middle_is_waited_for() {
        let (f, work, said) = old(Updater::Pulled);
        f.script(|q: &mut Vec<Quest>, _| {
            if q[0].at == At::Out && q[0].seen > 60 {
                q[0].at = At::Android; // plugged in again, in the system it had
            }
        });
        assert_eq!(work.update_meta().unwrap().name, "v50");
        let lost: Vec<_> = said.lock().unwrap().iter().filter_map(|e| if let Event::Lost(l) = e { Some(*l) } else { None }).collect();
        assert_eq!(lost, [true, false]);
    }

    fn wait(before: (&str, &str), after: &'static str, stop_at: Option<usize>) -> (Res<Vec<Pad>>, Vec<Event>, Vec<String>) {
        let (f, work, said) = old(Updater::Takes);
        let dump = if before.1.is_empty() { line("Left", before.0) } else { both(before.0, before.1) };
        f.change(|q| q[0].pads = dump);
        let stop = work.stop.clone();
        f.script(move |q: &mut Vec<Quest>, _| {
            if q[0].seen == 6 && !after.is_empty() {
                q[0].pads = both(after, after);
            }
            if stop_at.is_some_and(|n| q[0].seen >= n) {
                stop.stop();
            }
        });
        let r = work.wait_for_pads();
        let done = f.done("A1");
        let said = said.lock().unwrap().clone();
        (r, said, done)
    }

    #[test]
    fn the_controllers_are_waited_for() {
        let (r, said, done) = wait(("1.12.1", "?"), "1.17.2", None);
        assert!(r.unwrap().iter().all(Pad::fits));
        let seen: Vec<_> = said.iter().filter_map(|e| if let Event::Pads(p) = e { Some(p.iter().map(Pad::version).collect::<Vec<_>>()) } else { None }).collect();
        assert_eq!(seen, [["1.12.1", ""], ["1.17.2", "1.17.2"]]);
        assert_eq!(done, ["shell am", "shell am"], "kept awake, then as it was");
    }

    #[test]
    fn controllers_that_never_come() {
        // two that stay as they are; one of them; none at all: the person says when it is enough
        for before in [("1.12.1", "1.12.1"), ("1.17.2", "1.12.1"), ("1.12.1", "")] {
            let (r, said, done) = wait(before, "", Some(12));
            assert_eq!(r, Err(Fault::Cancelled), "{before:?}");
            assert_eq!(said.iter().filter(|e| matches!(e, Event::Pads(_))).count(), 1, "said once, as long as nothing changes");
            assert_eq!(done.last().unwrap(), "shell am");
        }
        let (f, work, _) = old(Updater::Takes);
        f.change(|q| q[0].pads.clear());
        let stop = work.stop.clone();
        f.script(move |q: &mut Vec<Quest>, _| {
            if q[0].seen > 25 {
                stop.stop();
            }
        });
        assert_eq!(work.wait_for_pads(), Err(Fault::Cancelled), "an empty list is never the end");
    }

    #[test]
    fn a_single_controller_is_enough_when_no_other_is_paired() {
        let (r, _, _) = wait(("1.17.2", ""), "", None);
        assert_eq!(r.unwrap().len(), 1);
    }

    #[test]
    fn steamos_goes_where_metas_updater_wrote() {
        // the slot it was on keeps the old boot chain: neither SteamOS nor Meta's system as new starts from there
        crate::engine::fake::image();
        for stock in [false, true] {
            let (f, work, _) = old(Updater::Takes);
            work.update_meta().unwrap();
            let r = if stock { work.stock(None) } else { work.install() };
            assert_eq!(r, Ok(()));
            let done = f.done("A1");
            assert!(done.contains(&"set_active b".into()) && !done.contains(&"set_active a".into()), "{done:?}");
        }
    }
}
