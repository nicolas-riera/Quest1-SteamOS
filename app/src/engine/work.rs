//! The long works on a headset: installing SteamOS, repairing it, going back a version. The headset does the work itself
//! (installer/update.py in its micro Linux); this side starts it, lends it the internet, follows it, and flashes the boot image.
use super::agent::{Agent, Tunnels};
use super::web::{self, Channel};
use super::{Event, Fault, Res, Stop, Tell, headset, other, scan, tools};
use crate::lang::{t, tf};
use crate::sys;
use serde_json::{Value, json};
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

pub const MIN_BATTERY: u32 = 30;
/// Room needed on the PC: the installer's image (35 MB) and the boot image (21 MB), with a margin.
pub const ROOM: u64 = 300_000_000;
/// What an installation downloads.
pub const DOWNLOAD: u64 = 2_900_000_000;

/// The steps of an installation: name, seconds measured on the headset (2026-12-23). Their widths on the bar.
pub const INSTALL: &[(&str, f64)] = &[
    ("files", 5.0),
    ("boot", 45.0),
    ("holo", 21.0),
    ("pkgs", 120.0),
    ("frame", 80.0),
    ("steam", 36.0),
    ("meta", 19.0),
    ("hands", 6.0),
    ("ours", 26.0),
    ("finish", 4.0),
    ("flash", 70.0),
    ("first", 48.0),
];
/// Measured on the headset, 2026-12-23.
pub const REPAIR: &[(&str, f64)] = &[
    ("files", 10.0),
    ("boot", 20.0),
    ("prep", 19.0),
    ("pkgs", 47.0),
    ("frame", 50.0),
    ("meta", 11.0),
    ("hands", 7.0),
    ("ours", 21.0),
    ("finish", 4.0),
    ("flash", 12.0),
    ("first", 30.0),
];
/// Back to the version before, on a headset that does not start.
pub const ROLLBACK: &[(&str, f64)] = &[("files", 10.0), ("boot", 20.0), ("sysfiles", 5.0), ("flash", 10.0), ("first", 30.0)];

/// Where the boot image goes: a new system's (Android's is erased, half a minute a slot), both slots, or the one in use.
#[derive(Clone, Copy, PartialEq)]
enum Flash {
    New,
    Both,
    Slot,
}

/// Where a work is: what the bars show. Fed with the events, it knows nothing of a window.
#[derive(Debug, Clone)]
pub struct Course {
    pub steps: Vec<(String, f64)>,
    pub at: usize,
    pub part: f64,
    pub done: u64,
    pub total: u64,
    pub ended: bool,
}

impl Course {
    pub fn new(steps: &[(&str, f64)]) -> Course {
        Course { steps: steps.iter().map(|(n, w)| (n.to_string(), *w)).collect(), at: 0, part: 0.0, done: 0, total: 0, ended: false }
    }

    pub fn event(&mut self, e: &Event) {
        match e {
            Event::Start(n) => {
                if let Some(i) = self.steps.iter().position(|(s, _)| s == n) {
                    (self.at, self.part, self.done, self.total) = (i, 0.0, 0, 0);
                } else {
                    // one that is not always there (the battery's charge): it takes its place before the next one
                    let at = if self.part >= 1.0 { self.at + 1 } else { self.at };
                    self.steps.insert(at, (n.clone(), 20.0));
                    (self.at, self.part, self.done, self.total) = (at, 0.0, 0, 0);
                }
            }
            Event::Progress(n, done, total) if *total > 0 => {
                if self.steps.get(self.at).is_some_and(|(s, _)| s == n) {
                    // a bar never goes back within a step
                    self.part = self.part.max((*done as f64 / *total as f64).min(1.0));
                    (self.done, self.total) = (*done, *total);
                }
            }
            Event::Done(n) => {
                if let Some(i) = self.steps.iter().position(|(s, _)| s == n) {
                    (self.at, self.part) = (i, 1.0);
                }
            }
            _ => {}
        }
    }

    pub fn end(&mut self) {
        (self.at, self.part, self.ended) = (self.steps.len() - 1, 1.0, true);
    }

    fn sum(&self) -> f64 {
        self.steps.iter().map(|s| s.1).sum()
    }

    pub fn value(&self) -> f64 {
        let before: f64 = self.steps[..self.at].iter().map(|s| s.1).sum();
        (before + self.steps[self.at].1 * self.part) / self.sum()
    }

    pub fn fill(&self, i: usize) -> f64 {
        if i < self.at || self.ended {
            1.0
        } else if i == self.at {
            self.part
        } else {
            0.0
        }
    }

    pub fn step(&self) -> &str {
        &self.steps[self.at].0
    }

    /// Seconds left: the steps' own times, stretched by how this very work went so far.
    pub fn left(&self, spent: f64) -> f64 {
        let (v, sum) = (self.value(), self.sum());
        let expected = sum * (1.0 - v);
        // the first moments say little: they weigh in little by little
        let pace = if v > 0.02 { spent / (sum * v) } else { 1.0 };
        let trust = (v * 4.0).min(1.0);
        expected * (1.0 + (pace.clamp(0.3, 6.0) - 1.0) * trust)
    }
}

#[derive(Clone)]
pub struct Work {
    pub serial: String,
    pub channel: Channel,
    pub logs: bool,
    pub tell: Tell,
    pub stop: Stop,
}

pub fn now() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0)
}

/// An installer that runs on the headset, with its way out to the internet.
pub struct Installer {
    /// (it knows which headset this is: Agent::who)
    pub agent: Agent,
    /// A whole version built on this PC, for the headset to take (web::pack).
    files: Option<super::serve::Server>,
    _tunnels: Tunnels,
    _led: Led,
}

/// Reads the LED several times a second as long as it lives.
struct Led(Arc<AtomicBool>);

impl Led {
    fn watch(agent: Agent, tell: Tell) -> Led {
        let end = Arc::new(AtomicBool::new(false));
        let mine = end.clone();
        std::thread::spawn(move || {
            while !mine.load(Ordering::Relaxed) {
                match agent.get("/led") {
                    Ok(v) => {
                        let c: Vec<u8> = v["rgb"].as_array().into_iter().flatten().filter_map(|x| x.as_u64()).map(|x| x.min(255) as u8).collect();
                        tell(Event::Led(<[u8; 3]>::try_from(c).ok()));
                        std::thread::sleep(Duration::from_millis(80));
                    }
                    Err(_) => {
                        tell(Event::Led(None));
                        std::thread::sleep(Duration::from_millis(1500));
                    }
                }
            }
            tell(Event::Led(None));
        });
        Led(end)
    }
}

impl Installer {
    /// Where the headset takes the system from, added to what is asked of it.
    fn from(&self, channel: Channel, mut body: Value) -> Value {
        body["channel"] = json!(channel.name());
        if let Some(f) = &self.files {
            body["base"] = json!(f.base());
        }
        body
    }
}

impl Drop for Led {
    fn drop(&mut self) {
        self.0.store(true, Ordering::Relaxed);
    }
}

impl Work {
    fn log(&self, s: impl Into<String>) {
        (self.tell)(Event::Log(s.into()));
    }

    /// The installer's image, then the headset into it: a small Linux in its memory, nothing is written. One that runs
    /// there already is taken as it is.
    pub fn installer(&self) -> Res<Installer> {
        let mut agent = Agent::of(&self.serial);
        let tell = &self.tell;
        let there = agent.serial();
        if there.as_ref().is_some_and(|s| !super::same(&self.serial, s)) {
            return Err(Fault::Told("other-headset", vec![self.serial.clone()]));
        }
        if there.is_none() {
            tell(Event::Start("files".into()));
            let own = if self.channel == Channel::Local { web::local().map(|l| l.0) } else { None };
            let img = own.clone().unwrap_or_else(|| sys::cache_dir().join("installer.img"));
            if own.is_none() {
                let man = web::manifest(self.channel)?;
                let f = &man["files"]["installer.img"];
                let (size, sum) = (f["size"].as_u64().unwrap_or(0), f["sha256"].as_str().unwrap_or("").to_string());
                web::download(&(self.channel.base() + "installer.img"), &img, &sum, &self.stop, |n| tell(Event::Progress("files".into(), n, size)))?;
            }
            let size = std::fs::metadata(&img)?.len();
            tell(Event::Done("files".into()));

            tell(Event::Start("boot".into()));
            let there = others(&self.serial);
            let serial = self.bootloader(&self.serial, if headset::link() == headset::Link::Nothing { Vec::new() } else { there })?;
            super::agent::CABLE.out.fetch_add(size, Ordering::Relaxed);
            tools::refill_starts(&serial);
            tools::must_fastboot(&serial, &["boot", &img.to_string_lossy()], 60)?;
            let start = Instant::now();
            agent = Agent::of(&serial);
            while !agent.ours() {
                let s = start.elapsed().as_secs();
                if s > 150 {
                    return Err(Fault::Told("err-installer", Vec::new()));
                }
                tell(Event::Progress("boot".into(), s.min(19), 20));
                self.stop.sleep(800)?;
            }
            tell(Event::Done("boot".into()));
        }
        // from here on this very one, also when nobody knew its number until now
        if agent.who().is_empty()
            && let Some(s) = agent.serial().filter(|s| !s.is_empty())
        {
            agent = Agent::of(&s);
        }
        if !agent.who().is_empty() {
            tell(Event::Headset(agent.who().into()));
        }
        let files = if self.channel == Channel::Local { web::pack().map(|p| p.serve()).transpose()? } else { None };
        let installer = Installer { files, _tunnels: Tunnels::lend(&agent, 4), _led: Led::watch(agent.clone(), tell.clone()), agent };
        (self.tell)(Event::Done("boot".into())); // (it may have run already)
        self.log("the installer runs on the headset");
        Ok(installer)
    }

    /// The headset in its bootloader, wherever it is now: Android, SteamOS, there already, or on its way to one of them. Its serial
    /// number: one that runs SteamOS only tells it there.
    fn bootloader(&self, serial: &str, others: Vec<String>) -> Res<String> {
        let mine = |s: &String| mine(serial, &others, s, |s| tools::getvar(s, "product"));
        let end = Instant::now() + Duration::from_secs(180);
        let mut asked: Option<Instant> = None;
        while Instant::now() < end {
            // never another device: only the one that was chosen, or what calls itself an Oculus Quest
            if let Some(s) = tools::fastboot_devices().into_iter().find(mine) {
                return Ok(s);
            }
            // asked again when it is still there after a while
            if asked.is_none_or(|a| a.elapsed() > Duration::from_secs(40)) {
                if !serial.is_empty() && tools::adb_devices().iter().any(|(s, st)| s == serial && st == "device") {
                    let _ = tools::adb(serial, &["reboot", "bootloader"], 20);
                    asked = Some(Instant::now());
                } else if super::agent::answers() && Agent::of(serial).ours() {
                    // the cable was out as the installer was told to restart
                    let _ = Agent::default().post("/reboot", &json!({"target": "bootloader"}));
                    asked = Some(Instant::now());
                } else if headset::link() != headset::Link::Nothing {
                    headset::to_bootloader(serial);
                    asked = Some(Instant::now());
                }
            }
            self.stop.sleep(700)?;
        }
        Err(Fault::Told("err-fastboot", Vec::new()))
    }

    /// Once the installer said it goes back there.
    fn back_in_bootloader(&self, agent: &Agent) -> Res<String> {
        let others = others(agent.who());
        // the headset answers, then restarts
        let _ = agent.post("/reboot", &json!({"target": "bootloader"}));
        self.stop.sleep(2000)?;
        self.bootloader(agent.who(), others)
    }

    /// The headset as it was when the backup was made: its data, and the very system they were made with.
    pub fn restore(&self, path: &std::path::Path) -> Res<()> {
        let i = self.installer()?;
        self.charge(&i.agent)?;
        let copy = super::backup::Copy { agent: &i.agent, tell: self.tell.clone(), stop: self.stop.clone() };
        let head = copy.restore(path)?;
        (self.tell)(Event::Start("restart".into()));
        let serial = self.back_in_bootloader(&i.agent)?;
        let slot = if head.slot == "b" { "b" } else { "a" };
        tools::must_fastboot(&serial, &["set_active", slot], 30)?;
        tools::must_fastboot(&serial, &["reboot"], 30)?;
        (self.tell)(Event::Done("restart".into()));
        Ok(())
    }

    /// Horizon OS as new: the headset takes Meta's last system from Meta's own server.
    pub fn stock(&self) -> Res<()> {
        let i = self.installer()?;
        self.charge(&i.agent)?;
        self.job(&i.agent, "/stock", json!({"wipe": true}))?;
        (self.tell)(Event::Start("restart".into()));
        let serial = self.back_in_bootloader(&i.agent)?;
        tools::must_fastboot(&serial, &["set_active", "a"], 30)?;
        tools::must_fastboot(&serial, &["reboot"], 30)?;
        (self.tell)(Event::Done("restart".into()));
        Ok(())
    }

    /// The headset must not run out of battery while its storage is written. It charges on the cable.
    fn charge(&self, agent: &Agent) -> Res<()> {
        let mut said = false;
        while let Some(b) = agent.get("/info").ok().and_then(|i| i["battery"].as_u64()) {
            if b >= MIN_BATTERY as u64 {
                break;
            }
            if !said {
                (self.tell)(Event::Start("charge".into()));
                said = true;
            }
            (self.tell)(Event::Progress("charge".into(), b, MIN_BATTERY as u64));
            self.stop.sleep(20_000)?;
        }
        if said {
            (self.tell)(Event::Done("charge".into()));
        }
        Ok(())
    }

    /// The headset's factory calibration, kept on this PC before anything is written there: nothing touches it, but nobody could make it
    /// again either. Once per headset, 32 MB.
    fn keep_calibration(&self, agent: &Agent) {
        let keep = || -> Res<()> {
            let id = agent.get("/parts")?["id"].as_str().unwrap_or("headset").to_string();
            let out = sys::config_dir().join(format!("calibration-{id}.img"));
            if out.exists() {
                return Ok(());
            }
            let mut image = Vec::new();
            for n in 0..64 {
                // (a piece: which blocks hold something, which are zeros, then the first ones' data. Neither: behind the end)
                let p = agent.bytes(&format!("/chunk?part=persist&n={n}"))?;
                if p.len() < 256 {
                    return Err(Fault::Other("a piece is too short".into()));
                }
                let (maps, mut data) = p.split_at(256);
                if maps.iter().all(|b| *b == 0) {
                    break;
                }
                for k in 0..1024 {
                    let bit = |m: &[u8]| m[k / 8] >> (k % 8) & 1 == 1;
                    if bit(&maps[..128]) {
                        let (b, rest) = data.split_at(4096.min(data.len()));
                        image.extend_from_slice(b);
                        data = rest;
                    } else if bit(&maps[128..]) {
                        image.resize(image.len() + 4096, 0);
                    }
                }
            }
            let _ = agent.post("/copied", &json!({}));
            // (under another name until it is whole: a half of it would never be made again)
            let new = out.with_extension("part");
            std::fs::write(&new, image)?;
            Ok(std::fs::rename(new, out)?)
        };
        match keep() {
            Ok(()) => self.log("the headset's calibration is kept on this PC"),
            Err(e) => self.log(format!("no copy of the calibration: {e}")),
        }
    }

    /// The whole of an installation, once the user accepted that the headset is erased. One that was interrupted goes on; one that had
    /// ended there, seen by nobody (the first start took too long, the PC went off), is never made again over what the user did since.
    pub fn install(&self) -> Res<()> {
        let begun = crate::settings::running().is_some_and(|r| r.begun);
        if begun && runs(&self.serial) {
            return self.first_start(&self.serial);
        }
        let i = self.installer()?;
        self.charge(&i.agent)?;
        if made(begun, &i.agent.get("/info")?) {
            self.log("SteamOS is on the headset already: its boot image only");
            self.job(&i.agent, "/boot", json!({}))?;
        } else {
            self.keep_calibration(&i.agent);
            let logs = if self.logs { "on" } else { "off" };
            self.job_then(&i.agent, "/install", i.from(self.channel, json!({"wipe": true, "logs": logs})), crate::settings::begun)?;
        }
        self.flash(&i.agent, Flash::New)?;
        let who = i.agent.who().to_string();
        drop(i);
        self.first_start(&who)
    }

    /// The version in use made again on the headset (its files taken anew, the user's own kept), its boot image written.
    pub fn repair(&self) -> Res<()> {
        let i = self.installer()?;
        self.charge(&i.agent)?;
        self.job(&i.agent, "/repair", i.from(self.channel, json!({})))?;
        self.flash(&i.agent, Flash::Both)?;
        let who = i.agent.who().to_string();
        drop(i);
        self.first_start(&who)
    }

    /// A headset that does not start, back to the version before (one that starts does it itself: headset.rs).
    pub fn rollback(&self) -> Res<()> {
        let i = self.installer()?;
        (self.tell)(Event::Start("sysfiles".into()));
        self.job(&i.agent, "/rollback", json!({}))?;
        (self.tell)(Event::Done("sysfiles".into()));
        self.flash(&i.agent, Flash::Slot)?;
        let who = i.agent.who().to_string();
        drop(i);
        self.first_start(&who)
    }

    /// Starts a job on the headset, or takes the one that runs, and follows it to its end. The work goes on there whatever happens
    /// to the cable, so a headset that does not answer is waited for as long as it takes.
    pub fn job(&self, agent: &Agent, path: &str, body: Value) -> Res<Value> {
        self.job_then(agent, path, body, || {})
    }

    /// `taken`: called once the headset has accepted the job.
    fn job_then(&self, agent: &Agent, path: &str, mut body: Value, taken: impl FnOnce()) -> Res<Value> {
        body["time"] = json!(now());
        let name = &path[1..];
        let ev = agent.get("/events?from=0")?;
        let mut n = 0;
        // one that is done is not done twice: the headset restarts at the end of a work, so its boot image was not written yet (a
        // second rollback went back to the version that does not start)
        if ev["job"] != name || ev["state"] != "running" && ev["state"] != "done" {
            if ev["state"] == "copying" {
                // a backup that was given up: the headset waits half a minute for its next piece, and refuses everything meanwhile
                agent.post("/copied", &json!({}))?;
            }
            n = ev["total"].as_u64().unwrap_or(0);
            agent.post(path, &body)?;
        }
        taken();
        let (mut lost, mut misses) = (false, 0);
        loop {
            self.stop.check()?;
            let ev = match agent.get(&format!("/events?from={n}")) {
                // (one that did not answer for a moment may be another one now)
                Ok(v) if misses == 0 || agent.ours() => v,
                _ => {
                    misses += 1;
                    // a busy headset answers late: only a longer silence is a cable that was pulled
                    if misses > 3 && !lost {
                        lost = true;
                        (self.tell)(Event::Lost(true));
                    }
                    // it restarted (its battery ran out, someone held its button): the installer is started on it again
                    if lost && tools::fastboot_devices().iter().any(|s| super::same(agent.who(), s)) {
                        (self.tell)(Event::Lost(false));
                        return Err(Fault::Told("err-installer", Vec::new()));
                    }
                    self.stop.sleep(1000)?;
                    continue;
                }
            };
            misses = 0;
            if lost {
                lost = false;
                (self.tell)(Event::Lost(false));
            }
            let lines: Vec<&str> = ev["lines"].as_array().into_iter().flatten().filter_map(Value::as_str).collect();
            for l in &lines {
                if let Some(e) = parse(l) {
                    (self.tell)(e);
                }
            }
            n = ev["next"].as_u64().unwrap_or(n);
            if lines.is_empty() {
                match ev["state"].as_str() {
                    Some("done") => return Ok(ev["result"].clone()),
                    Some("failed") => {
                        let why = ev["error"]["message"].as_str().unwrap_or("").to_string();
                        // (asked now: the headset's own words for it are those of a dozen different servers)
                        return Err(if !web::online() { Fault::Net(why) } else { Fault::Other(why) });
                    }
                    _ => self.stop.sleep(700)?,
                }
            }
        }
    }

    /// The boot image of the version the headset made, taken from it. First: both slots, and Meta's system goes. Otherwise the slot
    /// in use alone: the other one keeps the image that works.
    fn flash(&self, agent: &Agent, what: Flash) -> Res<()> {
        let tell = &self.tell;
        tell(Event::Start("flash".into()));
        let info = agent.get("/info")?;
        let slot = info["result"]["slot"].as_str().unwrap_or("").to_string();
        let mut todo: Vec<Vec<String>> = Vec::new();
        let boot = sys::cache_dir().join("boot.img");
        if info["result"]["boot"].is_string() {
            std::fs::write(&boot, agent.bytes("/boot.img")?)?;
            let b = boot.to_string_lossy().into_owned();
            let c = |a: &[&str]| a.iter().map(|s| s.to_string()).collect::<Vec<_>>();
            if what != Flash::Slot {
                todo = vec![c(&["flash", "boot_a", &b]), c(&["flash", "boot_b", &b])];
                if what == Flash::New {
                    todo.extend([c(&["erase", "system_a"]), c(&["erase", "system_b"])]);
                }
                todo.push(c(&["set_active", "a"]));
            } else if slot == "a" || slot == "b" {
                todo = vec![c(&["flash", &format!("boot_{slot}"), &b])];
            }
        } else if what != Flash::Slot {
            return Err(Fault::Other("the headset made no boot image".into()));
        }
        let n = todo.len() as u64 + 2;
        tell(Event::Progress("flash".into(), 1, n));
        let serial = self.back_in_bootloader(agent)?;
        for (i, a) in todo.iter().enumerate() {
            let a: Vec<&str> = a.iter().map(String::as_str).collect();
            self.log(format!("fastboot {} {}", a[0], a[1]));
            tools::must_fastboot(&serial, &a, 180)?;
            tell(Event::Progress("flash".into(), i as u64 + 2, n));
        }
        tools::must_fastboot(&serial, &["reboot"], 30)?;
        tell(Event::Done("flash".into()));
        let _ = std::fs::remove_file(&boot);
        Ok(())
    }

    /// The headset said it itself: SteamOS runs.
    fn first_start(&self, who: &str) -> Res<()> {
        (self.tell)(Event::Start("first".into()));
        let start = Instant::now();
        loop {
            if runs(who) {
                (self.tell)(Event::Done("first".into()));
                return Ok(());
            }
            let s = start.elapsed().as_secs();
            if s > 420 {
                return Err(Fault::Told("err-first-start", Vec::new()));
            }
            (self.tell)(Event::Progress("first".into(), s.min(85), 88));
            self.stop.sleep(1500)?;
        }
    }
}

/// SteamOS runs on this headset, and not only on another one that is plugged in too.
fn runs(who: &str) -> bool {
    headset::link() == headset::Link::On && (who.is_empty() || !matches!(headset::run(who, "true"), Err(Fault::Told("other-headset", _))))
}

/// The headsets that are in their bootloader while this one is known to be somewhere else, when its number is not known: none of
/// them is it, and one of them would be written in its place.
fn others(serial: &str) -> Vec<String> {
    if serial.is_empty() { tools::fastboot_devices() } else { Vec::new() }
}

/// Is `s`, a device in its bootloader, the headset to work on? The one that was chosen, or without a number what calls itself an
/// Oculus Quest and was not there before.
fn mine(serial: &str, others: &[String], s: &String, product: impl Fn(&str) -> Option<String>) -> bool {
    if serial.is_empty() { !others.contains(s) && product(s).as_deref() == Some(scan::PRODUCT) } else { s == serial }
}

/// Is the SteamOS on the headset the one that this installation made? One that is being installed again still says "steamos" until it
/// is erased (`begun`), and while the new one is made.
fn made(begun: bool, info: &Value) -> bool {
    begun && info["system"] == "steamos" && info["state"] != "running"
}

/// A line of the headset's work, as an event. What only its own log needs is left out.
pub fn parse(l: &str) -> Option<Event> {
    let Some((kind, js)) = l.split_once(' ').filter(|(k, _)| k.starts_with('@')) else {
        // pacman's advice on hundreds of packages is not for this log
        let chatter = l.starts_with("    ") || l.starts_with("Optional dependencies for ") || l.starts_with("warning: dependency cycle");
        return (!l.trim().is_empty() && !chatter).then(|| Event::Log(l.chars().take(300).collect()));
    };
    let v: Value = serde_json::from_str(js).ok()?;
    // (its "copy" is the new version, made from the one in use: not the copy of a backup)
    let step = v["step"].as_str().map_or("", |s| if s == "copy" { "prep" } else { s }).to_string();
    match kind {
        "@step" if v["status"] == "start" => Some(Event::Start(step)),
        "@step" => Some(Event::Done(step)),
        "@progress" => Some(Event::Progress(step, v["done"].as_u64()?, v["total"].as_u64()?)),
        "@plan" => Some(Event::Plan(v["steps"].as_object()?.iter().map(|(k, v)| (k.clone(), v.as_f64().unwrap_or(0.0))).collect())),
        "@error" => Some(Event::Log(v["message"].as_str()?.to_string())),
        _ => None,
    }
}

/// One line of the checks page.
#[derive(Debug, Clone, PartialEq)]
pub struct Check {
    pub id: &'static str,
    pub value: String,
    pub help: String,
    /// None: being looked at.
    pub ok: Option<bool>,
}

fn check(id: &'static str, ok: bool, value: String, help: String) -> Check {
    Check { id, value, help: if ok { String::new() } else { help }, ok: Some(ok) }
}

/// A headset that waits in the installer for nothing goes back to where it was.
pub fn leave(who: &str) {
    let agent = Agent::of(who);
    if super::agent::answers() && agent.ours() {
        let _ = agent.post("/reboot", &json!({"target": ""}));
    }
}

/// The same for one found there, that no work of this app is waiting for. One that is half installed or half restored stays: what it
/// would start is not whole. True for such a one, that its owner has to decide about.
pub fn leave_idle() -> bool {
    static ONE: AtomicBool = AtomicBool::new(false);
    if ONE.swap(true, Ordering::Relaxed) {
        return false;
    }
    let agent = Agent::default();
    let info = agent.get("/info").unwrap_or_default();
    if idle(&info) {
        crate::logs::line("a headset waits in the installer for nothing: it restarts");
        let _ = agent.post("/reboot", &json!({"target": ""}));
    }
    ONE.store(false, Ordering::Relaxed);
    unfinished(&info)
}

/// (a copy that another program makes says "copying")
fn idle(info: &Value) -> bool {
    info["agent"].is_number() && info["system"] != "partial" && (info["job"].is_null() || info["job"] == "backup" && info["state"] == "done")
}

fn unfinished(info: &Value) -> bool {
    info["agent"].is_number() && !idle(info) && info["job"] != "backup"
}

/// What the checks need of the headset. The bootloader's part is read once: it takes a restart.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct Facts {
    pub storage: u32,
    pub battery: Option<u32>,
    pub unlocked: Option<bool>,
    /// What the panels take, in Hz; empty: not known.
    pub rates: &'static [u32],
    /// Meta's last system or a later one is on it; None: not known.
    pub meta: Option<bool>,
}

/// Meta's last system for the Oculus Quest (installer/sources.json, meta_ota), and the time it was made (its own post-timestamp).
const META: &str = "oculus/vr_monterey/monterey:10/QQ3A.200805.001/49845030443200410:user/release-keys";
const META_MADE: u64 = 1_722_416_542;

/// Is Meta's software on the headset the last one? Its update is what brings the controllers and the sensors the firmware that Meta's
/// tracking, which SteamOS uses, expects: with an older one the controllers are dead (docs/controllers-native.md), and SteamOS never
/// writes any. Only told while Android runs.
pub fn meta(d: &scan::Device) -> Option<bool> {
    let get = |name| tools::getprop(&d.serial, name);
    if d.mode == scan::Mode::Android { meta_of(&get("ro.build.fingerprint"), &get("ro.build.date.utc")) } else { None }
}

fn meta_of(fingerprint: &str, made: &str) -> Option<bool> {
    if fingerprint.trim() == META {
        return Some(true);
    }
    // (the builds' own numbers do not count up: their dates do. The first Quest is of 2019)
    let made = made.trim().parse::<u64>().ok().filter(|t| (1_500_000_000..10_000_000_000).contains(t))?;
    fingerprint.contains("/vr_monterey/").then_some(made >= META_MADE)
}

pub fn battery(d: &scan::Device) -> Option<u32> {
    match d.mode {
        scan::Mode::Android => battery_level(&tools::adb(&d.serial, &["shell", "dumpsys", "battery"], 8).ok()?),
        // (the bootloader only tells its voltage: 3.7 V is about 30 %. The installer reads the real one before it writes)
        scan::Mode::Bootloader => tools::getvar(&d.serial, "battery-voltage").and_then(|v| v.trim_end_matches("mV").trim().parse::<u32>().ok()).map(volts),
        scan::Mode::Asking | scan::Mode::Denied => None,
    }
}

fn battery_level(dump: &str) -> Option<u32> {
    dump.lines().find_map(|l| l.trim().strip_prefix("level:")).and_then(|v| v.trim().parse().ok())
}

/// A rough charge of a lithium cell at rest, from its voltage (mV, or uV).
fn volts(v: u32) -> u32 {
    let mv = if v > 100_000 { v / 1000 } else { v };
    const T: &[(u32, u32)] = &[(3300, 0), (3600, 10), (3700, 25), (3750, 40), (3850, 60), (4000, 80), (4200, 100)];
    T.windows(2).find(|w| mv < w[1].0).map_or(100, |w| if mv <= w[0].0 { w[0].1 } else { w[0].1 + (mv - w[0].0) * (w[1].1 - w[0].1) / (w[1].0 - w[0].0) })
}

/// What the panels take, in Hz, told while Android runs; empty: not known. Samsung's take 80, 90 and 104 Hz too (docs/direct-scanout.md).
pub fn rates(d: &scan::Device) -> &'static [u32] {
    if d.mode == scan::Mode::Android { rates_of(&tools::getprop(&d.serial, "ro.boot.panel_type")) } else { &[] }
}

/// Meta's own init.monterey.rc says which is which: "SDC panels" and "AUO panels".
fn rates_of(panel: &str) -> &'static [u32] {
    match panel.trim() {
        "1TJ350" => &[72, 80, 90, 104],
        "1HC350" => &[72],
        _ => &[],
    }
}

/// Is the bootloader unlocked? Android does not say it for sure: the headset goes to its bootloader for a moment, and back.
pub fn unlocked(d: &scan::Device, stop: &Stop) -> Res<bool> {
    if d.mode == scan::Mode::Android {
        tools::adb(&d.serial, &["reboot", "bootloader"], 20).map_err(other)?;
        tools::wait_fastboot(&d.serial, 90, stop)?;
    }
    let u = tools::getvar(&d.serial, "unlocked").ok_or_else(|| Fault::Told("bootloader-lost", Vec::new()))? == "yes";
    if d.mode == scan::Mode::Android {
        tools::must_fastboot(&d.serial, &["reboot"], 30)?;
    }
    Ok(u)
}

pub fn checks(f: &Facts, free: Option<u64>, net: Option<bool>) -> Vec<Check> {
    use crate::lang::bytes;
    let busy = |id| Check { id, value: String::new(), help: String::new(), ok: None };
    let model = if f.storage > 0 { format!("Oculus Quest, {} {}", f.storage, t("unit-gb")) } else { "Oculus Quest".into() };
    let mut l = vec![
        check("model", true, model, String::new()),
        match f.unlocked {
            None => Check { value: t("bootloader-look"), ..busy("bootloader") },
            Some(u) => check("bootloader", u, t(if u { "unlocked" } else { "is-locked" }), String::new()),
        },
        match f.battery {
            None => busy("battery"),
            Some(b) => check("battery", b >= MIN_BATTERY, tf("battery-ok", &[&b.to_string(), &MIN_BATTERY.to_string()]), t("battery-help")),
        },
        match free {
            Some(n) if n < ROOM => {
                let disk = sys::cache_dir().ancestors().last().map(|p| p.to_string_lossy().trim_end_matches('\\').to_string()).unwrap_or_default();
                check("room", false, tf("room-low", &[&bytes(n), &bytes(ROOM)]), tf("room-help", &[&disk]))
            }
            _ => check("room", true, tf("room-ok", &[&bytes(ROOM)]), String::new()),
        },
        match net {
            None => busy("net"),
            Some(true) => check("net", true, tf("net-ok", &[&bytes(DOWNLOAD)]), String::new()),
            Some(false) => check("net", false, t("net-none"), t("net-help")),
        },
    ];
    if !f.rates.is_empty() {
        let hz: Vec<_> = f.rates.iter().map(u32::to_string).collect();
        l.insert(1, check("rates", true, format!("{} Hz", hz.join(", ")), String::new()));
    }
    l
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::engine::fake::{At, plug};

    #[test]
    fn the_headsets_lines() {
        assert_eq!(parse(r#"@step {"step": "ours", "status": "start"}"#), Some(Event::Start("ours".into())));
        assert_eq!(parse(r#"@progress {"step": "ours", "done": 1, "total": 2}"#), Some(Event::Progress("ours".into(), 1, 2)));
        assert_eq!(parse("a line"), Some(Event::Log("a line".into())));
        assert_eq!(parse(r#"@tunnel {"to": "x"}"#), None);
        assert_eq!(parse("Optional dependencies for vlc"), None);
        assert_eq!(parse(&"x".repeat(9000)), Some(Event::Log("x".repeat(300))));
    }

    /// A headset's installer whose last job was `job`, now `state`: what it was asked with POST comes back.
    fn agent(job: &str, state: &str) -> (Agent, Arc<std::sync::Mutex<Vec<String>>>) {
        let asked = Arc::new(std::sync::Mutex::new(Vec::new()));
        let (log, mut now) = (asked.clone(), (job.to_string(), state.to_string()));
        let agent = crate::engine::agent::fake(move |what, _| {
            let mut code = 200;
            if let Some(path) = what.strip_prefix("POST ") {
                log.lock().unwrap().push(path.to_string());
                match path {
                    "/copied" => now.1 = "done".into(),
                    _ if now.1 == "copying" => code = 409,
                    _ => now = (path[1..].into(), "done".into()),
                }
            }
            (code, json!({"job": now.0, "state": now.1, "total": 0, "next": 0, "lines": [], "result": {"by": now.0}}).to_string().into_bytes())
        });
        (agent, asked)
    }

    fn work(serial: &str) -> Work {
        crate::engine::fake::image();
        Work { serial: serial.into(), channel: Channel::Local, logs: true, tell: Arc::new(|_| {}), stop: Stop::default() }
    }

    type Do = fn(&Work) -> Res<()>;
    const ALL: [(&str, Do); 4] = [("install", Work::install), ("repair", Work::repair), ("rollback", Work::rollback), ("stock", Work::stock)];

    #[test]
    fn a_work_only_touches_the_headset_it_is_for() {
        for (name, run) in ALL {
            for a in [At::Android, At::Bootloader, At::Installer, At::SteamOS] {
                // (without its number: one that runs SteamOS or the installer, whose number the page has not read yet)
                for known in [true, false] {
                    for b in [At::Android, At::Bootloader] {
                        if !known && matches!(a, At::Android | At::Bootloader) {
                            continue;
                        }
                        let f = plug(&[("B1", b), ("A1", a)]);
                        f.change(|q| q[1].steamos = name != "install");
                        let r = run(&work(if known { "A1" } else { "" }));
                        let what = format!("{name}, A {a:?} ({known}), B {b:?}");
                        assert_eq!(r, Ok(()), "{what}");
                        assert_eq!((f.done("B1"), f.at("B1")), (vec![], b), "{what}");
                        let done = f.done("A1");
                        assert!(done.contains(&format!("/{name}")) && done.last().unwrap() == "reboot", "{what}: {done:?}");
                        assert_eq!(f.at("A1"), if name == "stock" { At::Android } else { At::SteamOS }, "{what}");
                    }
                }
            }
        }
    }

    #[test]
    fn of_two_with_the_same_address_never_the_wrong_one() {
        // B answers at the address they share: A's work does not start, and B is left alone
        for (name, run) in ALL {
            let f = plug(&[("B1", At::Installer), ("A1", At::Android)]);
            assert_eq!(run(&work("A1")), Err(Fault::Told("other-headset", vec!["A1".into()])), "{name}");
            assert!(f.done("B1").is_empty() && f.done("A1").is_empty());
        }
        for command in [headset::restart, headset::rollback, headset::open_shell, headset::open_files] {
            let f = plug(&[("B1", At::SteamOS), ("A1", At::SteamOS)]);
            assert_eq!(command("A1"), Err(Fault::Told("other-headset", vec!["A1".into()])));
            headset::to_bootloader("A1");
            assert!(f.done("B1").is_empty() && f.done("A1").is_empty());
        }
        // SteamOS on B is not the end of A's first start
        let f = plug(&[("B1", At::SteamOS), ("A1", At::Out)]);
        assert!(!runs("A1") && runs("B1") && runs(""));
        drop(f);
    }

    #[test]
    fn another_headset_plugged_in_during_a_job() {
        let f = plug(&[("A1", At::Installer), ("B1", At::Out)]);
        f.change(|q| q[0].job = ("repair".into(), "running"));
        // A is pulled, B is there with an installer that has done nothing, then with one that has done the same; A comes back
        f.script(|q, n| match n {
            5 => q[0].at = At::Out,
            8 => q[1].at = At::Installer,
            14 => q[1].job = ("repair".into(), "done"),
            22 => q[1].at = At::Out,
            25 => {
                q[0].at = At::Installer;
                q[0].job.1 = "done";
            }
            _ => {}
        });
        let lost = Arc::new(std::sync::Mutex::new(Vec::new()));
        let said = lost.clone();
        let tell: Tell = Arc::new(move |e| {
            if let Event::Lost(l) = e {
                said.lock().unwrap().push(l)
            }
        });
        Work { tell, ..work("A1") }.job(&Agent::of("A1"), "/repair", json!({})).unwrap();
        assert_eq!(*lost.lock().unwrap(), [true, false]);
        assert!(f.done("B1").is_empty() && f.done("A1").is_empty());
    }

    #[test]
    fn a_job_is_asked_for_once() {
        let w = Work { serial: String::new(), channel: Channel::Stable, logs: true, tell: Arc::new(|_| {}), stop: Stop::default() };
        let ask = |job, state| {
            let (a, asked) = agent(job, state);
            assert_eq!(w.job(&a, "/rollback", json!({})).unwrap()["by"], "rollback");
            asked.lock().unwrap().clone()
        };
        assert!(ask("rollback", "done").is_empty(), "its boot image is what is missing");
        assert_eq!(ask("rollback", "failed"), ["/rollback"]);
        assert_eq!(ask("repair", "done"), ["/rollback"]);
        assert_eq!(ask("backup", "copying"), ["/copied", "/rollback"]);
    }

    #[test]
    fn never_another_headset() {
        let quest = |_: &str| Some(scan::PRODUCT.to_string());
        let (a, b) = ("A".to_string(), "B".to_string());
        assert!(mine("A", &[], &a, quest) && !mine("A", &[], &b, quest));
        let others = [b.clone()];
        assert!(mine("", &others, &a, quest) && !mine("", &others, &b, quest), "B waited in its bootloader before A came there");
        assert!(!mine("", &[], &a, |_| Some("hollywood".into())) && !mine("", &[], &a, |_| None));
    }

    #[test]
    fn a_headset_left_in_the_installer() {
        let of = |system: Option<&str>, job: Option<&str>, state: &str| json!({"agent": 2, "system": system, "job": job, "state": state});
        let info = |system: Option<&str>, job: Option<&str>, state: &str| idle(&of(system, job, state));
        assert!(unfinished(&of(Some("partial"), None, "idle")) && unfinished(&of(None, Some("restore"), "copying")));
        assert!(!unfinished(&of(None, Some("backup"), "copying")) && !unfinished(&of(None, None, "idle")));
        assert!(!unfinished(&Value::Null) && !idle(&Value::Null), "it did not answer");
        assert!(info(None, None, "idle") && info(None, Some("backup"), "done") && info(Some("steamos"), None, "idle"));
        assert!(!info(None, Some("backup"), "copying"), "the command line makes one");
        assert!(!info(Some("partial"), None, "idle") && !info(None, Some("restore"), "done") && !info(None, Some("stock"), "failed"));
    }

    #[test]
    fn an_installation_that_had_ended_is_not_made_again() {
        let info = |system: Option<&str>, state: &str| json!({"system": system, "state": state});
        assert!(made(true, &info(Some("steamos"), "idle")) && made(true, &info(Some("steamos"), "done")));
        assert!(!made(false, &info(Some("steamos"), "idle")), "installed again: the old one goes");
        assert!(!made(true, &info(Some("partial"), "failed")) && !made(true, &info(None, "idle")));
        assert!(!made(true, &info(Some("steamos"), "running")), "the old one, being replaced: it is followed");
    }

    #[test]
    fn a_course_only_goes_forward() {
        let mut c = Course::new(INSTALL);
        let mut last = 0.0;
        for (n, _) in INSTALL {
            for e in [Event::Start(n.to_string()), Event::Progress(n.to_string(), 5, 10), Event::Progress(n.to_string(), 2, 10), Event::Done(n.to_string())] {
                c.event(&e);
                assert!(c.value() >= last, "{n}");
                last = c.value();
            }
        }
        assert!((last - 1.0).abs() < 1e-9);
        assert!(c.left(500.0) < 1.0);
    }

    #[test]
    fn an_unexpected_step_takes_its_place() {
        let mut c = Course::new(INSTALL);
        c.event(&Event::Done("boot".into()));
        c.event(&Event::Start("charge".into()));
        assert_eq!((c.step(), c.steps[3].0.as_str()), ("charge", "holo"));
    }

    #[test]
    fn a_battery() {
        assert_eq!(battery_level("Current Battery Service state:\n  AC powered: false\n  level: 82\n  scale: 100"), Some(82));
        assert_eq!((volts(3000), volts(3700), volts(4_100_000), volts(4300)), (0, 25, 90, 100));
    }

    #[test]
    fn metas_software_on_the_headset() {
        // the last one, as the installer knows it
        let sources = concat!(env!("CARGO_MANIFEST_DIR"), "/../installer/sources.json");
        let v: Value = serde_json::from_slice(&std::fs::read(sources).unwrap()).unwrap();
        assert_eq!(v["meta_ota"]["post_build"], META);
        let (last, before) = (META_MADE.to_string(), (META_MADE - 1).to_string());
        assert_eq!(meta_of(&format!("{META}\n"), ""), Some(true), "the same, whatever its date");
        let old = "oculus/vr_monterey/monterey:7.1.1/NGI77B/256550.6810.0:user/release-keys";
        assert_eq!((meta_of(old, "1572000000\n"), meta_of(old, &before)), (Some(false), Some(false)));
        assert_eq!(meta_of("oculus/vr_monterey/monterey:10/QQ3A.200805.001/59845030443200410:user/release-keys", &last), Some(true), "a later one");
        for (f, d) in [("", ""), (old, ""), (old, "x"), (old, "0"), (old, "99999999999"), ("garbage", &last), ("oculus/hollywood/hollywood:10/x/1:user/release-keys", "1600000000")] {
            assert_eq!(meta_of(f, d), None, "{f} {d}");
        }
    }

    #[test]
    fn the_panels_rates() {
        let line = |panel| checks(&Facts { rates: rates_of(panel), ..Default::default() }, None, None).into_iter().find(|c| c.id == "rates");
        assert_eq!(line("1TJ350\n").unwrap().value, "72, 80, 90, 104 Hz");
        assert_eq!(line("1HC350").unwrap().value, "72 Hz");
        assert_eq!(line(""), None); // not known: nothing is said
    }

    #[test]
    fn checks_say_what_to_do() {
        let ok = Facts { storage: 64, battery: Some(82), unlocked: Some(true), rates: &[72], meta: Some(true) };
        assert!(checks(&ok, Some(1 << 40), Some(true)).iter().all(|c| c.ok == Some(true) && c.help.is_empty()));
        let bad = Facts { battery: Some(18), ..ok };
        let c = checks(&bad, Some(120_000_000), Some(false));
        assert_eq!(c.iter().filter(|c| c.ok == Some(false) && !c.help.is_empty()).map(|c| c.id).collect::<Vec<_>>(), ["battery", "room", "net"]);
    }
}
