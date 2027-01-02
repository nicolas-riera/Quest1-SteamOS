//! The long works on a headset: installing SteamOS, repairing it, going back a version. The headset does the work itself
//! (installer/update.py in its micro Linux); this side starts it, lends it the internet, follows it, and flashes the boot image.
use super::agent::{Agent, Tunnels};
use super::backup::{Copy, System};
use super::web::{self, Channel};
use super::meta::{self, Need, Versions};
use super::scan::{Place, Stay, place};
use super::{Event, Fault, Res, Stop, Tell, cable, headset, other, scan, tools};
use crate::lang::{t, tf};
use crate::sys;
use serde_json::{Value, json};
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

pub const MIN_BATTERY: u32 = 30;
/// Room needed on the PC: the installer's image (35 MB) and the boot image (21 MB), with a margin.
pub const ROOM: u64 = 300_000_000;
/// What an installation downloads.
pub const DOWNLOAD: u64 = 2_900_000_000;

/// The steps of an installation: name, seconds measured on the headset (2026-12-23, three installations in the app's log). Their
/// widths on the bar, and how fast it creeps in one that says nothing (Course::tick).
pub const INSTALL: &[(&str, f64)] = &[
    ("files", 5.0),
    ("boot", 40.0),
    ("prep", 9.0),
    ("holo", 21.0),
    ("pkgs", 127.0),
    ("frame", 45.0), // (41, 38, and 130 once: Valve's server)
    ("steam", 36.0),
    ("meta", 19.0),
    ("hands", 9.0),
    ("ours", 27.0),
    ("finish", 3.0),
    ("flash", 70.0),
    ("first", 46.0),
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
    ("steamos", 30.0),
];
/// Back to the version before, on a headset that does not start.
pub const ROLLBACK: &[(&str, f64)] = &[("files", 10.0), ("boot", 20.0), ("sysfiles", 5.0), ("flash", 10.0), ("steamos", 30.0)];

/// Where the boot image goes: a new system's (Android's is erased, half a minute a slot), a dual-boot image's
/// (both slots, keeping Horizon OS), both slots, or the one in use.
#[derive(Clone, Copy, PartialEq)]
enum Flash {
    New,
    Dual,
    Both,
    Slot,
}

/// How SteamOS is installed.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
pub enum InstallType {
    /// The whole device: SteamOS owns userdata (and Horizon OS's data is erased).
    #[default]
    Whole,
    /// In a file inside Horizon OS's userdata, keeping Horizon OS.
    Beside,
}

/// Where a work is: what the bars show. Fed with the events and with the time that goes by, it knows nothing of a window.
///
/// A bar that stands still looks like a headset that hangs: pacman unpacked for 80 s without a word to the app, and the bar then
/// jumped by a tenth (2026-12-23, the user took it for stuck). So a step that says nothing creeps by itself (tick), fast at first
/// and ever slower, never to its end. What the headset says is then spread over what is left of the step: the bar neither goes
/// back nor waits for the real figure to catch up. It is done here, on the PC, so that a headset with an older installer has it too.
#[derive(Debug, Clone)]
pub struct Course {
    pub steps: Vec<(String, f64)>,
    pub at: usize,
    /// What is shown of the step, 0..1.
    pub part: f64,
    pub done: u64,
    pub total: u64,
    pub ended: bool,
    /// Seconds that one unit of the steps' weights usually takes: 1 where the weights are seconds.
    pub scale: f64,
    /// What the step last said of itself, 0..1, and the seconds since it said something new.
    real: f64,
    quiet: f64,
    /// What is shown of the next step, between the end of one and the start of the other.
    lead: f64,
    /// The bar never goes back, even when a step that was not planned takes its place (the battery's charge).
    floor: f64,
}

/// A step that goes on never shows its end.
const NOT_YET: f64 = 0.97;
/// A step's own words come at most twice a second: after this much without new ones it creeps.
const QUIET: f64 = 1.5;
/// After this much, the window says that it takes a while: samba, the last of the packages, is half a minute of it.
const LONG: f64 = 10.0;

impl Course {
    pub fn new(steps: &[(&str, f64)]) -> Course {
        let steps = steps.iter().map(|(n, w)| (n.to_string(), *w)).collect();
        Course { steps, at: 0, part: 0.0, done: 0, total: 0, ended: false, scale: 1.0, real: 0.0, quiet: 0.0, lead: 0.0, floor: 0.0 }
    }

    /// Nothing new came of this step for a while.
    pub fn long(&self) -> bool {
        self.quiet > LONG && !self.ended
    }

    /// Other steps, known only once the work has begun: what is shown stays.
    pub fn replan(&mut self, steps: Vec<(String, f64)>, scale: f64) {
        let shown = self.value();
        (self.steps, self.scale) = (steps, scale);
        (self.at, self.real, self.quiet, self.lead, self.floor) = (0, 0.0, 0.0, 0.0, 0.0);
        self.part = (shown * self.sum() / self.steps[0].1).min(NOT_YET);
    }

    /// `dt` more seconds went by while the work goes on (not while the headset is away, nor once it failed).
    pub fn tick(&mut self, dt: f64) {
        if self.ended || self.steps.is_empty() {
            return;
        }
        self.quiet += dt;
        // (how long it has been creeping)
        let creeps = self.quiet - QUIET;
        if creeps <= 0.0 {
            return;
        }
        let dt = dt.min(creeps);
        // between two steps (the headset formats its storage, it restarts), the next one's beginning
        let (at, part, end) = match self.part >= 1.0 {
            true if self.at + 1 < self.steps.len() => (self.at + 1, &mut self.lead, 0.2),
            true => return,
            false => (self.at, &mut self.part, NOT_YET),
        };
        // what is left to `end` goes as tau / (tau + time): three quarters of the step in the time it usually takes
        let tau = (self.steps[at].1 * self.scale / 3.0).max(5.0);
        *part += (end - *part).max(0.0) * dt / (tau + creeps);
    }

    pub fn event(&mut self, e: &Event) {
        match e {
            Event::Start(n) => {
                self.floor = self.value();
                let next = self.at + 1;
                (self.real, self.quiet) = (0.0, 0.0);
                if let Some(i) = self.place(n) {
                    // (crept into before it started, or said to start twice)
                    let lead = if i == next {
                        self.lead
                    } else if i == self.at && self.part < 1.0 {
                        self.part
                    } else {
                        0.0
                    };
                    (self.at, self.part, self.done, self.total) = (i, lead, 0, 0);
                } else {
                    // one that is not always there (the battery's charge): it takes its place before the next one
                    let at = if self.part >= 1.0 { self.at + 1 } else { self.at };
                    self.steps.insert(at, (n.clone(), 20.0));
                    (self.at, self.part, self.done, self.total) = (at, 0.0, 0, 0);
                }
                self.lead = 0.0;
            }
            Event::Progress(n, done, total) if *total > 0 => {
                if self.steps.get(self.at).is_some_and(|(s, _)| s == n) {
                    let real = (*done as f64 / *total as f64).min(1.0);
                    if real > self.real {
                        // what is left of the bar for what was left of the work: it may have crept ahead of the step's words
                        let part = self.part + (1.0 - self.part) * (real - self.real) / (1.0 - self.real);
                        self.part = self.part.max(part.min(NOT_YET));
                        (self.real, self.quiet) = (real, 0.0);
                    }
                    (self.done, self.total) = (*done, *total);
                }
            }
            Event::Done(n) => {
                if let Some(i) = self.steps.iter().skip(self.at).position(|(s, _)| s == n).map(|i| i + self.at).or_else(|| self.place(n)) {
                    (self.at, self.part, self.quiet, self.lead) = (i, 1.0, 0.0, 0.0);
                }
            }
            _ => {}
        }
    }

    /// Where a step that starts is: two can have the same name (a backup is checked once it is made, and another before it is put back).
    fn place(&self, n: &str) -> Option<usize> {
        let from = self.at + (self.part >= 1.0) as usize;
        let next = self.steps.iter().skip(from).position(|(s, _)| s == n).map(|i| i + from);
        next.or_else(|| self.steps.iter().position(|(s, _)| s == n))
    }

    pub fn end(&mut self) {
        (self.at, self.part, self.ended) = (self.steps.len() - 1, 1.0, true);
    }

    fn sum(&self) -> f64 {
        self.steps.iter().map(|s| s.1).sum()
    }

    pub fn value(&self) -> f64 {
        let before: f64 = self.steps[..self.at].iter().map(|s| s.1).sum();
        let next = self.steps.get(self.at + 1).map_or(0.0, |s| s.1 * self.lead);
        ((before + self.steps[self.at].1 * self.part + next) / self.sum()).max(self.floor)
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

/// What the installer says of its LED before it has written it: white, while the LED still has the colour of the charge, orange
/// (2026-12-26, seen for the minutes in which the PC reads a backup again before the headset is asked for anything).
const LED_UNTOUCHED: [u8; 3] = [70, 70, 70];

/// The LED's colour, once it is known to be that: the first one that is not the white above.
fn lit(seen: &mut bool, c: Option<[u8; 3]>) -> Option<[u8; 3]> {
    *seen |= c.is_some_and(|c| c != LED_UNTOUCHED);
    c.filter(|_| *seen)
}

/// Reads the LED several times a second as long as it lives.
struct Led(Arc<AtomicBool>);

impl Led {
    fn watch(agent: Agent, tell: Tell) -> Led {
        let end = Arc::new(AtomicBool::new(false));
        let mine = end.clone();
        std::thread::spawn(move || {
            let mut seen = false;
            while !mine.load(Ordering::Relaxed) {
                match agent.get("/led") {
                    Ok(v) => {
                        let c: Vec<u8> = v["rgb"].as_array().into_iter().flatten().filter_map(|x| x.as_u64()).map(|x| x.min(255) as u8).collect();
                        tell(Event::Led(lit(&mut seen, <[u8; 3]>::try_from(c).ok())));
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
                web::installer(self.channel, &img, &self.stop, |n, size| tell(Event::Progress("files".into(), n, size)))?;
            }
            let size = std::fs::metadata(&img)?.len();
            tell(Event::Done("files".into()));

            tell(Event::Start("boot".into()));
            let there = others(&self.serial);
            let mut serial = self.bootloader(&self.serial, if headset::link() == headset::Link::Nothing { Vec::new() } else { there })?;
            let mut tries = 0;
            agent = loop {
                super::agent::CABLE.out.fetch_add(size, Ordering::Relaxed);
                tools::refill_starts(&serial);
                let sent = tools::must_fastboot(&serial, &["boot", &img.to_string_lossy()], 60);
                if sent.is_ok()
                    && let Some(a) = self.installer_starts(&serial)?
                {
                    break a;
                }
                // the cable was out, or its button was held, and it is somewhere else: until 2026-12-26 the app went on waiting for the
                // installer, with the headset in front of it
                tries += 1;
                if tries == 3 {
                    return Err(sent.err().unwrap_or(Fault::Told("err-installer", Vec::new())));
                }
                self.log("the installer did not start on the headset: once more");
                serial = self.bootloader(&serial, Vec::new())?;
            };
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

    /// The installer that this headset was just sent. None: the headset is there, and it runs something else.
    fn installer_starts(&self, serial: &str) -> Res<Option<Agent>> {
        let agent = Agent::of(serial);
        let (mut unseen, mut stay) = (Unseen::new(&self.tell, UNSEEN, 300), Stay::default());
        loop {
            let ours = agent.ours();
            if ours || stay.at(serial).is_some_and(|p| p != Place::Installer) {
                unseen.back();
                return Ok(ours.then_some(agent));
            }
            // it is there, and not unplugged: what is missing is its network on this PC, which the message names (issue #313)
            if unseen.start.elapsed() >= unseen.after && super::cable::stranded() {
                crate::logs::line("the headset is on USB, and this PC took no address on its network");
                return Err(Fault::Told("err-installer", Vec::new()));
            }
            if unseen.over() {
                return Err(Fault::Told("err-installer", Vec::new()));
            }
            self.stop.sleep(800)?;
        }
    }

    /// The headset in its bootloader, wherever it is now: Android, SteamOS, there already, or on its way to one of them. Its serial
    /// number: one that runs SteamOS only tells it there.
    pub(super) fn bootloader(&self, serial: &str, others: Vec<String>) -> Res<String> {
        let mine = |s: &String| mine(serial, &others, s, |s| tools::getvar(s, "product"));
        let mut asked: Option<Instant> = None;
        let mut unseen = Unseen::new(&self.tell, UNSEEN, 600);
        loop {
            // never another device: only the one that was chosen, or what calls itself an Oculus Quest
            if let Some(s) = tools::fastboot_devices().into_iter().find(mine) {
                unseen.asks(false);
                unseen.back();
                return Ok(s);
            }
            let adb = if serial.is_empty() { String::new() } else { tools::adb_state(serial) };
            unseen.asks(adb == "unauthorized");
            if unseen.over() {
                return Err(Fault::Told("err-fastboot", Vec::new()));
            }
            // asked again when it is still there after a while
            if asked.is_none_or(|a| a.elapsed() > Duration::from_secs(40)) {
                if ["device", "recovery", "sideload"].contains(&adb.as_str()) {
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
    }

    /// Once the installer said it goes back there.
    fn back_in_bootloader(&self, agent: &Agent) -> Res<String> {
        let others = others(agent.who());
        // the headset answers, then restarts
        let _ = agent.post("/reboot", &json!({"target": "bootloader"}));
        self.stop.sleep(2000)?;
        self.bootloader(agent.who(), others)
    }

    fn copy<'a>(&self, agent: &'a Agent) -> Copy<'a> {
        Copy { agent, tell: self.tell.clone(), stop: self.stop.clone() }
    }

    /// The SteamOS that is there, in a file of `folder`.
    fn keep(&self, agent: &Agent, folder: &Path) -> Res<PathBuf> {
        if agent.get("/info")?["system"] != "steamos" {
            return Err(Fault::Told("horizon-help", Vec::new()));
        }
        let p = self.copy(agent).save(folder, &Versions::default())?;
        (self.tell)(Event::Kept(p.clone()));
        Ok(p)
    }

    /// The same before something that erases it, when the user wants it: if it fails, nothing is erased and SteamOS starts again. After a
    /// restore that was cut there is none to keep, and what is there must not be started.
    fn keep_first(&self, agent: &Agent, folder: Option<&Path>) -> Res<()> {
        let Some(folder) = folder else { return Ok(()) };
        let there = agent.get("/info")?["system"].clone();
        if there == "partial" {
            self.log("there is no whole SteamOS to keep");
            return Ok(());
        }
        let kept = self.keep(agent, folder).map(|_| ());
        if kept.is_err() && there == "steamos" {
            let _ = agent.post("/reboot", &json!({"target": ""}));
        }
        kept
    }

    /// A backup of SteamOS, which starts again afterwards, whatever came of it.
    pub fn back_up(&self, folder: &Path) -> Res<PathBuf> {
        let i = self.installer()?;
        let kept = self.keep(&i.agent, folder);
        let who = i.agent.who().to_string();
        let _ = i.agent.post("/reboot", &json!({"target": ""}));
        drop(i);
        let p = kept?;
        // (the backup is there, also when this takes longer than it should)
        if let Err(e) = self.in_steamos(&who) {
            self.log(e.english());
        }
        Ok(p)
    }

    /// The headset as it was when the backup was made: its data, and the very system they were made with. `keep`: where to back up the
    /// SteamOS that is there first.
    pub fn restore(&self, path: &Path, system: System, keep: Option<&Path>) -> Res<()> {
        // (what the file can tell by itself, before the headset restarts for it)
        super::backup::of(path, &self.serial, system)?;
        let i = self.installer()?;
        self.keep_first(&i.agent, keep)?;
        self.charge(&i.agent)?;
        let head = self.copy(&i.agent).restore(path, system)?;
        (self.tell)(Event::Start("restart".into()));
        let serial = self.back_in_bootloader(&i.agent)?;
        // Horizon OS goes back to the slot of its own boot chain. SteamOS takes the one in use (active), where backup.rs put its image
        let slot = if system == System::SteamOS { self.active(&serial)? } else { if head.slot == "b" { "b" } else { "a" }.into() };
        tools::must_fastboot(&serial, &["set_active", &slot], 30)?;
        tools::must_fastboot(&serial, &["reboot"], 30)?;
        (self.tell)(Event::Done("restart".into()));
        let who = i.agent.who().to_string();
        drop(i);
        if system == System::SteamOS { self.in_steamos(&who) } else { Ok(()) }
    }

    /// Horizon OS as new: the headset takes Meta's last system from Meta's own server. `keep`: as above.
    pub fn stock(&self, keep: Option<&Path>) -> Res<()> {
        let i = self.installer()?;
        self.keep_first(&i.agent, keep)?;
        self.charge(&i.agent)?;
        self.job(&i.agent, "/stock", json!({"wipe": true}))?;
        (self.tell)(Event::Start("restart".into()));
        let serial = self.back_in_bootloader(&i.agent)?;
        tools::must_fastboot(&serial, &["set_active", &self.active(&serial)?], 30)?;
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

    /// The whole of an installation, once the user accepted that the headset is erased. One that was interrupted goes on; one that had
    /// ended there, seen by nobody (the first start took too long, the PC went off), is never made again over what the user did since.
    pub fn install(&self) -> Res<()> {
        self.install_as(InstallType::Whole, 24.0, false)
    }

    /// Install as `kind`: whole-device, or file-backed beside Horizon OS with `size` GiB. `replace`: a deliberate
    /// whole-device install over a dual-boot headset (formats Horizon OS's userdata).
    pub fn install_as(&self, kind: InstallType, size: f64, replace: bool) -> Res<()> {
        let begun = crate::settings::running().is_some_and(|r| r.begun);
        if begun && runs(&self.serial) {
            return self.first_start(&self.serial);
        }
        let i = self.installer()?;
        self.charge(&i.agent)?;
        self.keep_critical(&i.agent);
        // (given up meanwhile: nothing is written yet)
        self.stop.check()?;
        let info = i.agent.get("/info")?;
        let layout = info["layout"].as_str().unwrap_or("");
        // A resume that lost its install kind must not fall back to Whole on a headset whose layout says
        // beside: the flash at the end (Flash::New erases system_a/b) would do the damage the agent's
        // guards were meant to prevent. Only a resume is corrected — a fresh, deliberate Whole pick on a
        // dual headset (the layout-change page, or replace from the CLI) is the user's confirmed choice
        // and passes as it is. The headset's own layout is the truth that outlives the PC.
        let kind = if kind == InstallType::Whole && !replace && begun && (layout == "file" || info["system"] == "both" || info["system"] == "both-partial") {
            self.log("the headset holds a beside install: going on beside Horizon OS");
            InstallType::Beside
        } else {
            kind
        };
        if kind == InstallType::Beside && !matches!(layout, "file" | "horizon" | "") {
            return Err(Fault::Told(if layout == "whole" { "err-beside-whole" } else { "err-beside-layout" }, Vec::new()));
        }
        let already = match kind {
            InstallType::Whole => made(begun, &info),
            InstallType::Beside => begun && info["system"] == "both" && info["state"] != "running",
        };
        if already {
            self.log("SteamOS is on the headset already: its boot image only");
            self.job(&i.agent, "/boot", json!({}))?;
        } else {
            // A dual-boot headset must not run Meta's updater before the selector is installed: its updater
            // writes the other slot's boot image (Meta's stock one), which would replace the selector.
            if layout != "file" {
                old_horizon(&info)?;
            }
            let logs = if self.logs { "on" } else { "off" };
            let body = match kind {
                InstallType::Beside => json!({"mode": "beside", "size": size, "logs": logs}),
                InstallType::Whole => {
                    // A whole-device install on a dual-boot headset is the deliberate layout change: it is
                    // only sent as replace when the user chose it (the layout-change page sets replace, as
                    // does a CLI --replace). A resume that lost its kind must not grow one here: the agent
                    // refuses a bare wipe of a dual headset (409), and that refusal is the safety net.
                    if replace {
                        json!({"wipe": true, "replace": true, "logs": logs})
                    } else {
                        json!({"wipe": true, "logs": logs})
                    }
                }
            };
            self.job_then(&i.agent, "/install", i.from(self.channel, body), crate::settings::begun)?;
        }
        self.flash(&i.agent, if kind == InstallType::Beside { Flash::Dual } else { Flash::New })?;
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
        self.in_steamos(&who)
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
        self.in_steamos(&who)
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
                    if lost && place(agent.who()).is_some_and(|p| p != Place::Installer) {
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
        // On a beside install the version's own image may lack the selector while a boot slot holds
        // it: result() then announces no boot path, and the agent's /boot.img serves that slot's
        // selector (agent.py). Asking for /boot.img here instead of gating on result.boot lets the
        // install finish with the right image; a 404 is still "the headset made no boot image".
        if let Ok(img) = agent.bytes("/boot.img") {
            std::fs::write(&boot, img)?;
            let b = boot.to_string_lossy().into_owned();
            let c = |a: &[&str]| a.iter().map(|s| s.to_string()).collect::<Vec<_>>();
            if what != Flash::Slot {
                todo = vec![c(&["flash", "boot_a", &b]), c(&["flash", "boot_b", &b])];
                if what == Flash::New {
                    todo.extend([c(&["erase", "system_a"]), c(&["erase", "system_b"])]);
                }
            } else if slot == "a" || slot == "b" {
                todo = vec![c(&["flash", &format!("boot_{slot}"), &b])];
            }
        } else if what != Flash::Slot {
            return Err(Fault::Other("the headset made no boot image".into()));
        }
        let n = todo.len() as u64 + if what == Flash::Slot { 2 } else { 3 };
        tell(Event::Progress("flash".into(), 1, n));
        let serial = self.back_in_bootloader(agent)?;
        if what == Flash::Dual {
            // A dual install overwrites both boot slots: whatever Meta had in them is gone from the
            // headset, and a dual headset refuses /stock (it would erase Horizon OS's userdata) — so
            // the way back to Horizon OS would be gone with them. The headset is in the bootloader now:
            // fetch both slots to the PC first, keyed by serial and refreshed each time (two headsets,
            // or a Meta OTA that rewrote a slot, must not leave stale images — docs/dual-boot.md).
            // A slot that already holds our selector is not stock: say what was actually fetched.
            for s in ["a", "b"] {
                let p = sys::cache_dir().join(format!("stock-boot-{}-{s}.img", serial));
                match tools::must_fastboot(&serial, &["fetch", &format!("boot_{s}"), &p.to_string_lossy()], 180) {
                    Ok(_) => self.log(format!("boot_{s} of this headset kept on the PC: {}", p.display())),
                    Err(e) => self.log(format!("boot_{s} could not be read for keeping: {e}")),
                }
            }
        }
        if what != Flash::Slot {
            // (which also fills up the count of its starts)
            todo.push(vec!["set_active".into(), self.active(&serial)?]);
        }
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

    /// The slot that SteamOS, or Meta's system as new, starts from: the one in use, not always "a". Each slot has a boot chain of its own, and
    /// Meta's updater writes one of them at a time: on a headset that it just updated, the other one's is still the old one's, or half of
    /// one. So never a guess when the bootloader does not say it.
    fn active(&self, serial: &str) -> Res<String> {
        for n in 0..5 {
            if n > 0 {
                self.stop.sleep(1000)?;
            }
            if let Some(s) = tools::slot(serial) {
                return Ok(s);
            }
        }
        Err(Fault::Told("bootloader-lost", Vec::new()))
    }

    /// The headset said it itself: SteamOS runs.
    fn first_start(&self, who: &str) -> Res<()> {
        self.starts(who, "first")
    }

    /// The same for a SteamOS that ran before: it was backed up, put back, repaired.
    fn in_steamos(&self, who: &str) -> Res<()> {
        self.starts(who, "steamos")
    }

    fn starts(&self, who: &str, step: &str) -> Res<()> {
        (self.tell)(Event::Start(step.into()));
        let (start, mut stay) = (Instant::now(), Stay::default());
        loop {
            if runs(who) {
                (self.tell)(Event::Done(step.into()));
                return Ok(());
            }
            let at = stay.onward(who);
            if start.elapsed().as_secs() > 420 || at == Some(Place::Android) {
                return Err(Fault::Told("err-first-start", Vec::new()));
            }
            self.stop.sleep(1500)?;
        }
    }
}

/// SteamOS runs on this headset, and not only on another one that is plugged in too.
fn runs(who: &str) -> bool {
    headset::link() == headset::Link::On && (who.is_empty() || !matches!(headset::run(who, "true"), Err(Fault::Told("other-headset", _))))
}

/// How long a headset that restarts may stay away before the user is told to take the cable out and in: it is on its new screen
/// long before, and what is late is its USB (#215, a tester's boot menu that Windows never saw).
const UNSEEN: u64 = 60;

/// A headset that must come back on USB after a restart.
struct Unseen<'a> {
    tell: &'a Tell,
    start: Instant,
    after: Duration,
    end: Duration,
    said: bool,
    asks: bool,
}

impl<'a> Unseen<'a> {
    fn new(tell: &'a Tell, after: u64, end: u64) -> Self {
        Self { tell, start: Instant::now(), after: Duration::from_secs(after), end: Duration::from_secs(end), said: false, asks: false }
    }

    /// It is there, in Android, which waits for the user's yes to this PC: that is what is said then, and there is time for it.
    fn asks(&mut self, asks: bool) {
        if asks {
            self.back();
            self.start = Instant::now();
        }
        if self.asks != asks {
            self.asks = asks;
            (self.tell)(Event::Asks(asks));
        }
    }

    /// Asked at each look that did not find it: is it time to give up?
    fn over(&mut self) -> bool {
        if !self.said && self.start.elapsed() >= self.after {
            self.said = true;
            crate::logs::line(&format!("the headset is not on USB after {} s; the PC has: {}", self.after.as_secs(), crate::sys::usb()));
            (self.tell)(Event::Lost(true));
        }
        let over = self.start.elapsed() >= self.end;
        if over {
            crate::logs::line(&format!("given up after {} s; the PC has: {}", self.end.as_secs(), crate::sys::usb()));
            self.back();
        }
        over
    }

    fn back(&mut self) {
        if std::mem::take(&mut self.said) {
            (self.tell)(Event::Lost(false));
        }
    }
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

/// An old Horizon OS that nobody was asked about, on a headset that came from its boot menu: SteamOS would have no tracking at all there, for
/// good, as the sensors' firmware comes with Horizon OS alone (issue #261). Looked at before anything is erased.
fn old_horizon(info: &Value) -> Res<()> {
    if matches!(info["layout"].as_str(), Some("file")) || matches!(info["system"].as_str(), Some("both" | "both-partial")) {
        return Ok(());
    }
    let of = |k: &str| info["horizon"][k].as_str().unwrap_or("").to_string();
    match Versions::told(&of("build"), &of("date")) {
        Some(v) if v.need() == Need::System && !crate::settings::running().is_some_and(|r| r.version_known) => {
            Err(Fault::Told("meta-old", vec![v.name, v.build, of("date")]))
        }
        _ => Ok(()),
    }
}

/// Is the SteamOS on the headset the one that this installation made? One that is being installed again still says "steamos" until it
/// is erased (`begun`), and while the new one is made.
fn made(begun: bool, info: &Value) -> bool {
    begun && info["system"] == "steamos" && info["state"] != "running"
}

/// What pacman is at, from its line: the package's name, or nothing once it is through with them. None: the line does not say.
pub fn task(l: &str) -> Option<&str> {
    let name = ["installing ", "upgrading ", "reinstalling ", "downgrading "].iter().find_map(|v| l.strip_prefix(v)).and_then(|l| l.strip_suffix("..."));
    name.filter(|n| !n.contains(' ')).or_else(|| l.starts_with(":: Running post-transaction hooks").then_some(""))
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

/// The app closes. `copying`: the headset it was backing up, which can be left in the middle, and goes on another time.
pub fn closing(copying: Option<&str>) {
    match copying {
        Some(who) => leave(who),
        None => _ = leave_idle(),
    }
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
    /// Meta's system and the controllers' firmware; None: not known.
    pub meta: Option<Versions>,
    /// The other networks of this PC.
    pub others: cable::Others,
    /// "file" beside Horizon OS, "whole" alone, "" unknown.
    pub layout: String,
}

impl Facts {
    /// What Meta's updater has to do before SteamOS.
    pub fn need(&self) -> Need {
        self.meta.as_ref().map_or(Need::Nothing, Versions::need)
    }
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

/// What the panels take, in Hz, told while Android runs; empty: not known. 60 and 72 Hz, and 80, 90 and 104 on Samsung's (docs/direct-scanout.md).
pub fn rates(d: &scan::Device) -> &'static [u32] {
    if d.mode == scan::Mode::Android { rates_of(&tools::getprop(&d.serial, "ro.boot.panel_type")) } else { &[] }
}

/// Meta's own init.monterey.rc says which is which: "SDC panels" and "AUO panels".
fn rates_of(panel: &str) -> &'static [u32] {
    match panel.trim() {
        "1TJ350" => &[60, 72, 80, 90, 104],
        "1HC350" => &[60, 72],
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

/// On a headset running Horizon OS, is SteamOS installed beside it in /data/steamos? (read-only adb look)
pub fn android_layout(serial: &str) -> String {
    let out = tools::adb(serial, &["shell", "test -f /data/steamos/layout.json && test -f /data/steamos/holo.img && echo file || echo none"], 8).unwrap_or_default();
    if out.trim() == "file" { "file".into() } else { String::new() }
}

pub fn checks(f: &Facts, free: Option<u64>, net: Option<bool>) -> Vec<Check> {
    use crate::lang::bytes;
    let busy = |id| Check { id, value: String::new(), help: String::new(), ok: None };
    let model = if f.storage > 0 { format!("Oculus Quest, {} {}", f.storage, t("unit-gb")) } else { "Oculus Quest".into() };
    // Meta's package, on top of what the installation takes
    let more = if f.need() == Need::System { meta::SIZE } else { 0 };
    let room = ROOM + more.saturating_sub(meta::package_there());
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
            Some(n) if n < room => {
                let disk = sys::cache_dir().ancestors().last().map(|p| p.to_string_lossy().trim_end_matches('\\').to_string()).unwrap_or_default();
                check("room", false, tf("room-low", &[&bytes(n), &bytes(room)]), tf("room-help", &[&disk]))
            }
            _ => check("room", true, tf("room-ok", &[&bytes(room)]), String::new()),
        },
        match net {
            None => busy("net"),
            Some(true) => check("net", true, tf("net-ok", &[&bytes(DOWNLOAD + more)]), String::new()),
            Some(false) => check("net", false, t("net-none"), t("net-help")),
        },
    ];
    if !f.layout.is_empty() {
        let value = if f.layout == "file" { t("layout-file") } else { t("layout-whole") };
        l.push(Check { id: "layout", value, help: String::new(), ok: Some(true) });
    }
    // (where the headset is reached all the same, it is said and holds nothing up)
    if f.others != cable::Others::Elsewhere {
        l.push(Check { help: t("lan-help"), ..check("lan", f.others == cable::Others::Same, "192.168.77.x".into(), String::new()) });
    }
    // (an old one is no fault: the app brings the last one, after the backup)
    if let Some(v) = &f.meta {
        let value = match v.need() {
            Need::Nothing => v.name.clone(),
            Need::Pads => tf("meta-old-pads", &[&v.name]),
            Need::System => tf("meta-old", &[&v.name]),
        };
        l.insert(1, check("meta", true, value, String::new()));
    }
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
    fn installing_beside_or_switching_to_steamos_only() {
        // Beside Horizon OS: the beside job is started with its size; the boot image goes to the selector.
        let f = plug(&[("A1", At::Android)]);
        work("A1").install_as(InstallType::Beside, 32.0, false).unwrap();
        let done = f.done("A1");
        assert!(done.iter().any(|c| c == "/install"), "{done:?}");
        assert!(done.iter().any(|c| c.starts_with("flash boot_a")), "{done:?}");
        assert_eq!(f.at("A1"), At::SteamOS);
        drop(f);
        // A whole-device install over an existing dual-boot layout is deliberate (replace); the fake accepts it.
        let f = plug(&[("A1", At::Installer)]);
        // the real state of a begun beside install: layout=file, system=both (the image is still installing),
        // not steamos+file, which no real agent ever reports (fake.rs's q.steamos would say so)
        f.change(|q| { q[0].layout = "file"; });
        work("A1").install_as(InstallType::Whole, 24.0, true).unwrap();
        let done = f.done("A1");
        assert!(done.iter().any(|c| c == "/install"), "{done:?}");
        drop(f);
        // Beside is refused when SteamOS owns the whole device.
        let f = plug(&[("A1", At::Android)]);
        f.change(|q| q[0].layout = "whole");
        assert_eq!(work("A1").install_as(InstallType::Beside, 24.0, false), Err(Fault::Told("err-beside-whole", Vec::new())));
        assert!(!f.done("A1").iter().any(|c| c == "/install" || c.starts_with("flash")), "{:?}", f.done("A1"));
        drop(f);
    }


    #[test]
    fn a_begun_beside_resume_never_erases_the_dual_headset() {
        // Regression (B1): the app died mid-beside-install; its Running says beside. A resume must go on
        // beside (Flash::Dual, the selector), never as a whole-device install, which erases system_a/b.
        let f = plug(&[("A1", At::Installer)]);
        // the real state of a begun beside install: layout=file, system=both (the image is still installing),
        // not steamos+file, which no real agent ever reports (fake.rs's q.steamos would say so)
        f.change(|q| { q[0].layout = "file"; });
        crate::settings::set_running(Some(&crate::settings::Running {
            serial: "A1".into(), test: false, dev: false, step: "files".into(), percent: 40,
            backup: None, saves: None, begun: true, version_known: false, beside: true, size: 32.0, replace: false,
        }));
        work("A1").install_as(InstallType::Whole, 24.0, false).unwrap_or_else(|e| panic!("{e:?}"));
        let done = f.done("A1");
        // the kind became Beside from the headset's own layout: no wipe/replace order, no system_a/b
        // erase (Flash::New would erase them), and the boot image went to the selector (Flash::Dual)
        assert!(!done.iter().any(|c| c.contains("erase")), "system_a/b must never be erased on a beside resume: {done:?}");
        assert!(!done.iter().any(|c| c.contains("replace")), "a beside resume must not send replace: {done:?}");
        assert!(!done.iter().any(|c| c.contains("erase system")), "no system partition is touched: {done:?}");
        drop(f);
    }

    #[test]
    fn the_headsets_lines() {
        assert_eq!(parse(r#"@step {"step": "ours", "status": "start"}"#), Some(Event::Start("ours".into())));
        assert_eq!(parse(r#"@progress {"step": "ours", "done": 1, "total": 2}"#), Some(Event::Progress("ours".into(), 1, 2)));
        assert_eq!(parse("a line"), Some(Event::Log("a line".into())));
        assert_eq!((task("installing samba..."), task("upgrading gtk-update-icon-cache...")), (Some("samba"), Some("gtk-update-icon-cache")));
        assert_eq!((task(":: Running post-transaction hooks..."), task("installing the boot image...")), (Some(""), None));
        assert_eq!((task("checking keyring..."), task("( 5/22) Creating temporary files...")), (None, None));
        assert_eq!(parse(r#"@tunnel {"to": "x"}"#), None);
        assert_eq!(parse("Optional dependencies for vlc"), None);
        assert_eq!(parse(&"x".repeat(9000)), Some(Event::Log("x".repeat(300))));
    }

    /// #215: the boot menu was on the headset and never on the PC's USB; the app waited 3 min without a word, then said it did not go there.
    #[test]
    fn a_headset_that_does_not_come_back_on_usb_is_told_then_waited_for() {
        let said = Arc::new(std::sync::Mutex::new(Vec::new()));
        let to = said.clone();
        let tell: Tell = Arc::new(move |e| to.lock().unwrap().push(e));
        let mut u = Unseen::new(&tell, 60, 600);
        assert!(!u.over() && said.lock().unwrap().is_empty(), "a restart takes a while");
        u.back();
        assert!(said.lock().unwrap().is_empty(), "nothing to take back");
        u.after = Duration::ZERO;
        assert!(!u.over() && !u.over());
        assert_eq!(*said.lock().unwrap(), [Event::Lost(true)]);
        u.back();
        assert_eq!(*said.lock().unwrap(), [Event::Lost(true), Event::Lost(false)]);
        u.end = Duration::ZERO;
        assert!(u.over());
        assert_eq!(said.lock().unwrap().last(), Some(&Event::Lost(false)), "the error has its own page");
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

    /// A headset that came from its boot menu never said its version: v28 was installed on, and its sensors never worked (issue #261).
    #[test]
    fn an_old_horizon_os_is_told_before_anything_is_erased() {
        let _one = plug(&[]); // (the running installation is one file for all the tests: another one's end took it away, 2026-12-28)
        let v28 = "oculus/vr_monterey/monterey:7.1.1/NGI77B/1584980.1.0:user/release-keys";
        let of = |build: &str, date: &str, known: bool| {
            crate::settings::set_running(Some(&crate::settings::Running { serial: "A1".into(), version_known: known, ..Default::default() }));
            let h = json!({"build": build, "date": date});
            let r = old_horizon(&json!({"system": null, "horizon": h}));
            crate::settings::set_running(None);
            r
        };
        assert_eq!(of(v28, "1620000000", false), Err(Fault::Told("meta-old", vec!["v28".into(), v28.into(), "1620000000".into()])));
        assert_eq!(of(v28, "1620000000", true), Ok(()), "the user saw it, and goes on without");
        assert_eq!(of("oculus/vr_monterey/monterey:10/QQ3A.200805.001/49845030443200410:user/release-keys", "1722416542", false), Ok(()));
        assert_eq!((of("", "", false), old_horizon(&json!({"system": "partial"}))), (Ok(()), Ok(())), "nothing of Meta's there");
    }

    type Do = fn(&Work) -> Res<()>;
    const ALL: [(&str, Do); 4] = [("install", Work::install), ("repair", Work::repair), ("rollback", Work::rollback), ("stock", |w| w.stock(None))];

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

    /// A folder for backups, empty.
    fn folder(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("q1app-work-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    #[test]
    fn steamos_kept_then_horizon_os_then_steamos_again() {
        let d = folder("there-and-back");
        let f = plug(&[("A1", At::SteamOS)]);
        let kept = Arc::new(std::sync::Mutex::new(Vec::new()));
        let said = kept.clone();
        let tell: Tell = Arc::new(move |e| {
            if let Event::Kept(p) = e {
                said.lock().unwrap().push(p)
            }
        });
        let w = Work { tell, ..work("A1") };
        // by itself: SteamOS starts again, and nothing was written
        let p = w.back_up(&d).unwrap();
        assert_eq!((f.at("A1"), kept.lock().unwrap().as_slice()), (At::SteamOS, std::slice::from_ref(&p)));
        assert!(!f.done("A1").iter().any(|c| c.starts_with("put") || c == "/restore"));
        // before Horizon OS, in one go
        w.stock(Some(&d)).unwrap();
        assert_eq!((f.at("A1"), kept.lock().unwrap().len()), (At::Android, 2));
        let done = f.done("A1");
        let at = |c: &str| done.iter().rposition(|x| x == c).unwrap();
        assert!(at("/copied") < at("/stock"));
        // Meta's updater ran since: the other slot is in use, with a newer boot chain. SteamOS starts from it, with the image it ran from
        f.change(|q| {
            q[0].slot = "b";
            q[0].done.clear();
        });
        w.restore(&p, System::SteamOS, None).unwrap();
        assert_eq!(f.at("A1"), At::SteamOS);
        assert!(f.done("A1").contains(&"set_active b".to_string()));
        let mut wrote = Vec::new();
        f.change(|q| wrote = std::mem::take(&mut q[0].wrote));
        wrote.sort();
        let own = |to: &str, from: &str| (to.to_string(), format!("A1 {from}"));
        assert_eq!(wrote, [own("boot_a", "boot_b"), own("boot_b", "boot_a"), own("userdata", "userdata")], "nothing else is ever written");
        // a backup of the other system, or of another headset: the headset does not even restart
        f.change(|q| q[0].done.clear());
        assert_eq!(w.restore(&p, System::Horizon, None), Err(Fault::Told("backup-of-system", vec!["SteamOS 1.0.0".into()])));
        assert_eq!(work("B1").restore(&p, System::SteamOS, None), Err(Fault::Told("backup-of-headset", vec!["A1".into()])));
        assert!(f.done("A1").is_empty() && f.at("A1") == At::SteamOS);
        // the slot did not change: each its own
        f.change(|q| q[0].slot = "a");
        w.restore(&p, System::SteamOS, None).unwrap();
        f.change(|q| wrote = std::mem::take(&mut q[0].wrote));
        wrote.sort();
        assert_eq!(wrote, [own("boot_a", "boot_a"), own("boot_b", "boot_b"), own("userdata", "userdata")]);
        drop(f);
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn a_restore_that_was_cut_is_made_again() {
        let d = folder("cut-restore");
        let f = plug(&[("A1", At::SteamOS)]);
        let w = work("A1");
        let p = w.back_up(&d).unwrap();
        // cut in the middle: nothing whole is there. "Keep SteamOS first" is still ticked
        let cut = |q: &mut Vec<crate::engine::fake::Quest>| {
            (q[0].at, q[0].steamos, q[0].job) = (At::Installer, false, ("restore".into(), "done"));
            q[0].done.clear();
        };
        f.change(cut);
        // the app closes: the headset does not start what is half there
        closing(None);
        assert_eq!(f.at("A1"), At::Installer);
        assert_eq!(w.restore(&p, System::SteamOS, Some(&d)), Ok(()));
        assert_eq!(f.at("A1"), At::SteamOS);
        // a backup that the app was making is left, though
        f.change(|q| (q[0].at, q[0].job) = (At::Installer, ("backup".into(), "copying")));
        closing(None);
        assert_eq!(f.at("A1"), At::Installer, "another program's, for all it knows");
        closing(Some("A1"));
        assert_eq!(f.at("A1"), At::SteamOS);
        drop(f);
        std::fs::remove_dir_all(d).unwrap();
    }

    /// The cable was out as the installer started, and the headset came back in Horizon OS: "plug it back in" stayed for good (2026-12-26).
    #[test]
    fn a_headset_that_started_its_own_system_gets_the_installer_again() {
        for at in [At::Android, At::SteamOS] {
            let f = plug(&[("A1", at)]);
            f.change(|q| q[0].strays = 2);
            assert!(work("A1").installer().is_ok(), "{at:?}");
            assert_eq!((f.at("A1"), f.done("A1").iter().filter(|c| *c == "boot").count()), (At::Installer, 3), "{at:?}");
            // one that never holds is said, not tried for ever
            f.change(|q| (q[0].strays, q[0].at) = (99, at));
            assert_eq!(work("A1").installer().map(|_| ()), Err(Fault::Told("err-installer", Vec::new())), "{at:?}");
        }
    }

    #[test]
    fn a_headset_is_found_wherever_it_is() {
        let all = [(At::Android, Place::Android), (At::Asking, Place::Asking), (At::Updater, Place::Updater), (At::Bootloader, Place::Bootloader), (At::Installer, Place::Installer), (At::SteamOS, Place::SteamOS)];
        for (at, is) in all {
            let _f = plug(&[("A1", at)]);
            assert_eq!((place("A1"), place("B1")), (Some(is), None), "{at:?}");
        }
        let _f = plug(&[("A1", At::Out)]);
        assert_eq!(place("A1"), None);
    }

    /// In the middle of a job, its button was held: it is somewhere else, and the page must not go on asking for its cable.
    #[test]
    fn a_headset_that_restarts_during_a_job_is_seen_everywhere() {
        for to in [At::Android, At::Asking, At::Bootloader, At::SteamOS] {
            let f = plug(&[("A1", At::Installer)]);
            f.change(|q| q[0].job = ("repair".into(), "running"));
            f.script(move |q, n| {
                if n == 5 {
                    q[0].at = to;
                }
            });
            let r = work("A1").job(&Agent::of("A1"), "/repair", json!({}));
            assert_eq!(r, Err(Fault::Told("err-installer", Vec::new())), "{to:?}");
        }
    }

    /// The restart that was asked for did not reach it: it is sent on, from the bootloader and from the installer.
    #[test]
    fn a_headset_that_does_not_start_its_system_is_sent_on() {
        for at in [At::Bootloader, At::Installer] {
            let f = plug(&[("A1", at)]);
            f.change(|q| q[0].steamos = true);
            work("A1").in_steamos("A1").unwrap();
            assert_eq!(f.at("A1"), At::SteamOS, "{at:?}");
        }
        let _f = plug(&[("A1", At::Android)]);
        assert_eq!(work("A1").in_steamos("A1"), Err(Fault::Told("err-first-start", Vec::new())), "Meta's system: nothing more will come");
    }

    #[test]
    fn a_headset_that_waits_for_a_yes_is_not_said_to_be_unplugged() {
        let f = plug(&[("A1", At::Asking)]);
        f.script(|q, _| {
            if q[0].at == At::Asking && q[0].seen > 5 {
                q[0].at = At::Android;
            }
        });
        let said = Arc::new(std::sync::Mutex::new(Vec::new()));
        let to = said.clone();
        let w = Work { tell: Arc::new(move |e| to.lock().unwrap().push(e)), ..work("A1") };
        assert_eq!(w.bootloader("A1", Vec::new()).unwrap(), "A1");
        assert_eq!(*said.lock().unwrap(), [Event::Asks(true), Event::Asks(false)]);
    }

    #[test]
    fn a_slot_that_is_not_known_is_never_guessed() {
        for (name, run) in [ALL[0], ALL[3]] {
            let f = plug(&[("A1", At::Android)]);
            f.change(|q| q[0].slot = "");
            assert_eq!(run(&work("A1")), Err(Fault::Told("bootloader-lost", Vec::new())), "{name}");
            let done = f.done("A1");
            assert!(!done.iter().any(|c| c.starts_with("set_active") || c.starts_with("flash")), "{name}: {done:?}");
        }
    }

    #[test]
    fn nothing_is_erased_when_steamos_could_not_be_kept_first() {
        let d = folder("not-kept");
        // (a file where the folder should be)
        let no = d.join("file");
        std::fs::write(&no, "x").unwrap();
        let f = plug(&[("A1", At::SteamOS)]);
        assert!(work("A1").stock(Some(&no)).is_err());
        assert!(!f.done("A1").contains(&"/stock".to_string()));
        assert_eq!(f.at("A1"), At::SteamOS, "it starts again");
        assert!(work("A1").back_up(&no).is_err() && f.at("A1") == At::SteamOS);
        drop(f);
        // Horizon OS is there: that is no backup of SteamOS
        let f = plug(&[("A1", At::Android)]);
        assert_eq!(work("A1").back_up(&d), Err(Fault::Told("horizon-help", Vec::new())));
        assert_eq!((f.at("A1"), std::fs::read_dir(&d).unwrap().count()), (At::Android, 1));
        drop(f);
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn the_cable_pulled_during_a_backup_and_a_restore_of_steamos() {
        let d = folder("pulled");
        let f = plug(&[("A1", At::Installer)]);
        f.change(|q| q[0].steamos = true);
        let lost = Arc::new(std::sync::Mutex::new(Vec::new()));
        // out for a while, once in each work: until the work has said so (a slow computer took longer than any fixed time to
        // see it, and it was back before; GitHub's Mac, 2026-12-25)
        // (at the work's own nth question: counted from the test's start it depended on how often a slow computer had asked before)
        let pull = |nth: usize| {
            let (mut out, mut asked) = (None::<Instant>, 0);
            let seen = lost.clone();
            move |q: &mut Vec<crate::engine::fake::Quest>, n: usize| {
                asked += usize::from(n > 0);
                if n > 0 && q[0].at == At::Installer && out.is_none() && asked >= nth {
                    out = Some(Instant::now());
                    q[0].at = At::Out;
                } else if q[0].at == At::Out && out.is_some_and(|o| {
                    let away = o.elapsed();
                    away > Duration::from_millis(400) && (seen.lock().unwrap().last() == Some(&true) || away > Duration::from_secs(30))
                }) {
                    q[0].at = At::Installer;
                }
            }
        };
        let said = lost.clone();
        let tell: Tell = Arc::new(move |e| {
            if let Event::Lost(l) = e {
                said.lock().unwrap().push(l)
            }
        });
        let agent = Agent::of("A1");
        let w = Work { tell, ..work("A1") };
        f.script(pull(3));
        let p = w.keep(&agent, &d).unwrap();
        assert_eq!(*lost.lock().unwrap(), [true, false]);
        f.script(pull(3));
        w.copy(&agent).restore(&p, System::SteamOS).unwrap();
        assert_eq!(*lost.lock().unwrap(), [true, false, true, false]);
        // the same at the first questions, of what there is and to erase it
        for nth in 1..5 {
            f.script(pull(nth));
            w.copy(&agent).save(&d, &Versions::default()).unwrap();
            f.script(pull(nth));
            w.copy(&agent).restore(&p, System::SteamOS).unwrap();
        }
        let mut wrote = Vec::new();
        f.change(|q| wrote = q[0].wrote.clone());
        wrote.sort();
        wrote.dedup();
        assert_eq!(wrote.len(), 3);
        drop(f);
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn two_steps_of_one_name() {
        let mut c = Course::new(&[("copy", 1.0), ("check", 1.0), ("check", 1.0), ("erase", 1.0)]);
        let mut at = Vec::new();
        for e in [Event::Start("copy".into()), Event::Done("copy".into()), Event::Start("check".into()), Event::Done("check".into()), Event::Start("check".into()), Event::Done("check".into()), Event::Start("erase".into())] {
            c.event(&e);
            at.push(c.at);
        }
        assert_eq!(at, [0, 0, 1, 1, 2, 2, 3]);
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

    /// The window ticks five times a second (gui.rs, State::creep).
    fn wait(c: &mut Course, seconds: f64, mut see: impl FnMut(&Course)) {
        for _ in 0..(seconds * 5.0).round() as usize {
            c.tick(0.2);
            see(c);
        }
    }

    #[test]
    fn a_silent_step_is_never_still() {
        let mut c = Course::new(INSTALL);
        c.event(&Event::Done("holo".into()));
        c.event(&Event::Start("pkgs".into()));
        let mut seen = vec![c.value()];
        wait(&mut c, 180.0, |c| {
            assert!(c.part < 1.0 && c.fill(c.at) < 1.0);
            seen.push(c.value());
        });
        assert!(seen.windows(2).all(|w| w[1] >= w[0]), "it never goes back");
        // every two seconds (ten ticks) it moved, to the very end of three minutes
        assert!(seen.windows(11).all(|w| w[10] > w[0]));
        // fast at first and ever slower: each half minute brings less than the one before
        let gains: Vec<f64> = (0..6).map(|i| seen[(i + 1) * 150] - seen[i * 150]).collect();
        assert!(gains.windows(2).all(|w| w[1] < w[0]), "{gains:?}");
        assert!(c.part > 0.7 && c.part < NOT_YET, "{}", c.part);
    }

    #[test]
    fn what_a_step_says_is_spread_over_what_is_left_of_it() {
        let mut c = Course::new(INSTALL);
        c.event(&Event::Start("pkgs".into()));
        c.event(&Event::Progress("pkgs".into(), 1, 10));
        assert!((c.part - 0.1).abs() < 1e-9, "with nothing crept, the headset's own figure: {}", c.part);
        wait(&mut c, 60.0, |_| {});
        let crept = c.part;
        assert!(crept > 0.4);
        // real figures that are behind what is shown: it goes on from there at once, without a jump
        c.event(&Event::Progress("pkgs".into(), 2, 10));
        assert!(c.part > crept && c.part < crept + 0.1, "{}", c.part);
        // as long as they come, nothing else moves the bar
        let held = c.part;
        wait(&mut c, 1.0, |c| assert_eq!(c.part, held));
        // all of the bytes, and the step goes on (pacman's hooks): not its end
        c.event(&Event::Progress("pkgs".into(), 10, 10));
        wait(&mut c, 180.0, |c| assert!(c.part < 1.0));
        c.event(&Event::Done("pkgs".into()));
        assert_eq!(c.part, 1.0);
    }

    #[test]
    fn the_led_is_believed_once_it_moves() {
        let mut seen = false;
        assert_eq!((lit(&mut seen, Some([70, 70, 70])), lit(&mut seen, None)), (None, None), "orange, for whoever looks at the headset");
        assert_eq!(lit(&mut seen, Some([60, 63, 70])), Some([60, 63, 70]));
        assert_eq!(lit(&mut seen, Some([70, 70, 70])), Some([70, 70, 70]), "the fade's own white");
    }

    #[test]
    fn it_ends_only_when_the_work_ends() {
        let mut c = Course::new(INSTALL);
        for (n, _) in INSTALL {
            c.event(&Event::Start(n.to_string()));
            wait(&mut c, 180.0, |c| assert!(c.value() < 1.0, "{n}"));
            if *n != "first" {
                c.event(&Event::Done(n.to_string()));
                // between two steps too: the next one's beginning, and no further
                let before = c.value();
                wait(&mut c, 30.0, |c| assert!(c.value() < 1.0));
                assert!(c.value() > before, "{n}");
                assert!(c.value() < before + INSTALL.iter().map(|s| s.1).fold(0.0, f64::max) / 400.0);
            }
        }
        assert!(c.left(3000.0) >= 0.0 && c.left(3000.0) < 200.0, "{}", c.left(3000.0));
        c.end();
        assert_eq!(c.value(), 1.0);
        wait(&mut c, 10.0, |c| assert_eq!(c.value(), 1.0));
    }

    #[test]
    fn steps_that_were_not_planned_do_not_take_it_back() {
        let mut c = Course::new(&[("prep", 1.0), ("pkgs", 19.0)]);
        c.scale = 30.0;
        wait(&mut c, 40.0, |_| {});
        let before = c.value();
        assert!(before > 0.02 && before < 0.05, "{before}");
        // the update's plan, its weights in bytes
        c.replan(vec![("prep".into(), 1e8), ("pkgs".into(), 1e9), ("finish".into(), 1e8)], 150.0 / 1.2e9);
        assert!((c.value() - before).abs() < 1e-9);
        c.event(&Event::Start("prep".into()));
        assert!((c.value() - before).abs() < 1e-9);
        wait(&mut c, 30.0, |_| {});
        assert!(c.value() > before);
        let mut c = Course::new(INSTALL);
        c.event(&Event::Done("boot".into()));
        let before = c.value();
        c.event(&Event::Start("charge".into()));
        assert!(c.value() >= before);
    }

    #[test]
    fn an_unexpected_step_takes_its_place() {
        let mut c = Course::new(INSTALL);
        c.event(&Event::Done("boot".into()));
        c.event(&Event::Start("charge".into()));
        assert_eq!((c.step(), c.steps[3].0.as_str()), ("charge", "prep"));
    }

    #[test]
    fn a_battery() {
        assert_eq!(battery_level("Current Battery Service state:\n  AC powered: false\n  level: 82\n  scale: 100"), Some(82));
        assert_eq!((volts(3000), volts(3700), volts(4_100_000), volts(4300)), (0, 25, 90, 100));
    }

    #[test]
    fn the_panels_rates() {
        let line = |panel| checks(&Facts { rates: rates_of(panel), ..Default::default() }, None, None).into_iter().find(|c| c.id == "rates");
        assert_eq!(line("1TJ350\n").unwrap().value, "60, 72, 80, 90, 104 Hz");
        assert_eq!(line("1HC350").unwrap().value, "60, 72 Hz");
        assert_eq!(line(""), None); // not known: nothing is said
    }

    #[test]
    fn checks_say_what_to_do() {
        let ok = Facts { storage: 64, battery: Some(82), unlocked: Some(true), rates: &[60, 72], meta: None, others: cable::Others::Elsewhere, layout: String::new() };
        assert!(checks(&ok, Some(1 << 40), Some(true)).iter().all(|c| c.ok == Some(true) && c.help.is_empty()));
        // another network with the headset's addresses is said, and holds nothing up
        let c = checks(&Facts { others: cable::Others::Same, ..ok.clone() }, Some(1 << 40), Some(true));
        assert!(c.iter().all(|c| c.ok == Some(true)));
        assert_eq!(c.iter().filter(|c| !c.help.is_empty()).map(|c| c.id).collect::<Vec<_>>(), ["lan"]);
        // where it keeps the headset from being reached, nothing is erased
        let c = checks(&Facts { others: cable::Others::Taken, ..ok.clone() }, Some(1 << 40), Some(true));
        assert_eq!(c.iter().filter(|c| c.ok == Some(false) && !c.help.is_empty()).map(|c| c.id).collect::<Vec<_>>(), ["lan"]);
        let bad = Facts { battery: Some(18), ..ok };
        let c = checks(&bad, Some(120_000_000), Some(false));
        assert_eq!(c.iter().filter(|c| c.ok == Some(false) && !c.help.is_empty()).map(|c| c.id).collect::<Vec<_>>(), ["battery", "room", "net"]);
    }
}
