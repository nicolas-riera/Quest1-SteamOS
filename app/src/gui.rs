//! The graphical app: takes what the engine says to the pages, and what the pages ask to the engine. Everything here runs on the
//! window's thread; the works run on their own and come back through `post`.
use crate::engine::backup::System;
use crate::engine::meta::{self, Need, Versions};
use crate::engine::saves::{self, Back, Sum};
use crate::engine::work::{self, Course, Facts, Work};
use crate::engine::{self, Event, Fault, Stop, Tell, backup, cable, headset, scan, web};
use crate::lang::{self, bytes, en, t, tf};
use crate::settings::{self, Known, Running, Settings, Updating};
use crate::ui::{App, CheckLine, Choice, Device, Headset, Known as Row, Look, Main, Pad, Page, Part, Stop as StopKind, T, Theme};
pub use crate::words::{back_text, capital, meta_minutes, name, shown, step_key, step_name};
use crate::{covers, film, flow, logs, sound, sys, tips, words};
use slint::winit_030::WinitWindowAccessor;
use slint::{ComponentHandle, Image, Model, ModelRc, SharedString, VecModel, Weak};
use std::cell::RefCell;
use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

/// What runs on the headset at the moment.
#[derive(Debug, Clone, Copy, PartialEq)]
enum Job {
    Install,
    Backup,
    /// Meta's last system, by Meta's updater.
    Meta,
    /// Android updates the controllers: this only looks on.
    Pads,
    Repair,
    Rollback,
    /// Back to Horizon OS, from a backup or as new.
    Horizon,
    /// A backup of SteamOS.
    Keep,
    /// SteamOS from one.
    Restore,
    /// The games' saves, kept in a file, or put back from one.
    SavesKeep,
    SavesPut,
}

/// What comes with the saves before an installation, or without them: a backup, one that is there already, or none.
#[derive(Debug, Clone, PartialEq)]
enum With {
    Copy,
    Found(PathBuf),
    Nothing,
}

struct State {
    ui: Weak<Main>,
    settings: Settings,
    dev: bool, // the version built on this PC is the one to install
    page: Page,
    // the two views that take turns (ui/main.slint)
    place: f32,
    risen: f32,
    front_b: bool,

    seen: scan::Seen,
    pick: Option<scan::Device>,
    listed: Vec<scan::Device>,
    facts: Facts,
    free: Option<u64>,
    net: Option<bool>,
    looking: bool,
    back_by: Option<Instant>, // its bootloader is being read: it leaves, and is not expected before this
    estimate: Option<backup::Size>,
    backup: Option<PathBuf>,
    again: bool, // SteamOS is on the headset, and installed again from the page Help
    /// 0 whole device, 1 beside Horizon OS; and the beside image's size in GiB.
    install_type: i32,
    beside_size: f64,
    /// The layout the confirmation was opened for: 0 whole, 1 beside; None when unknown.
    change_from: Option<i32>,

    job: Option<(Job, Stop)>,
    course: Course,
    since: Instant,
    /// Moves the bars while their works say nothing (Course::tick).
    creep: slint::Timer,
    crept: Instant,
    /// The job's cable is out, or it waits for the headset to come back: nothing creeps then.
    away: bool,
    /// The bar of the page Update, while an update is made.
    updating: Option<Arc<Mutex<Course>>>,
    log: Vec<String>,
    parts: Rc<VecModel<Part>>,
    meter: (u64, u64, Instant, f64, f64),
    /// The cable's dots, to the headset and back: when they leave and arrive, and what the page shows of them.
    dots: [(flow::Flow, Rc<VecModel<i64>>); 2],
    dots_next: slint::Timer,
    opened: Instant,
    unplugged: bool,
    wall: Stop,
    tips: tips::Deck,
    tip_next: slint::Timer,

    /// Of the headset that is shown, while it runs SteamOS on this PC.
    known: Option<headset::State>,
    /// The number of the one that runs SteamOS there, whichever is shown; None: not asked yet, "": it does not say it.
    at: Option<String>,
    /// How many times in a row SteamOS did not answer.
    missed: u32,
    /// Taken off the list while they were plugged in: they come back to it once they are plugged in again.
    forgotten: Vec<String>,
    /// The last backup of each headset of the list, by its day and what it holds.
    backup_days: HashMap<String, String>,
    /// How many backups of its SteamOS each headset has, and how many files of games' saves there are: what "Restore" will list.
    backup_counts: HashMap<String, usize>,
    /// When the last backup of this headset's SteamOS was made, for the page that erases it.
    steamos_made: String,
    saves_count: Option<usize>,
    /// The headset the job is about, "" until it says its number.
    job_who: String,
    /// The kind the last install was started as, so installed() records the layout it just made.
    installed_kind: Option<work::InstallType>,
    restarting: Option<Instant>, // the app restarted it
    asked: Option<Instant>,      // when the headset's state was last asked for
    asking: bool,                // ... and it has not answered yet
    release: Option<web::Release>,
    release_for: Option<Asked>,
    /// Development: the version built on this PC (web::pack), and whether the page Update shows that one.
    built: Option<String>,
    of_built: bool,
    /// One of this headset that the PC has already.
    found: Option<PathBuf>,
    log_due: bool,
    /// The package that the headset installs just now.
    task: String,
    picked_backup: Option<PathBuf>,
    /// The system it brings back.
    picked_title: String,
    /// Help was opened from an installation that stopped: the way back to it.
    aside: Option<Aside>,
    /// The backups of SteamOS that the page Restore offers, the last one first.
    steamos: Vec<(backup::Head, PathBuf)>,
    /// The page that Restore was opened from: in the middle of an installation, it is about the headset that is installed.
    restore_from: Page,
    /// The backup that was just made.
    kept: Option<PathBuf>,
    /// The games' saves that were kept for this installation, what the backup of before comes with, and the looks at what there is.
    saves: Option<PathBuf>,
    with: With,
    saves_look: Stop,
    saves_sum: Option<Sum>,
    /// The files of saves that the page Saves offers, the last one first.
    saves_files: Vec<(saves::Head, PathBuf)>,
    pads_asked: bool,
    /// The storage in use that the size of a backup was last told for.
    shown_used: std::cell::Cell<Option<u64>>,
}

thread_local! {
    static STATE: RefCell<Option<State>> = const { RefCell::new(None) };
}

/// Runs `f` with the state, on the window's thread, now.
fn with<R>(f: impl FnOnce(&mut State) -> R) -> Option<R> {
    STATE.with(|s| s.try_borrow_mut().ok().and_then(|mut s| s.as_mut().map(f)))
}

/// Runs `f` with the state, on the window's thread, soon. From any thread.
fn post(f: impl FnOnce(&mut State) + Send + 'static) {
    let _ = slint::invoke_from_event_loop(move || {
        with(f);
    });
}

fn model<X: Clone + 'static>(v: Vec<X>) -> ModelRc<X> {
    ModelRc::new(VecModel::from(v))
}

pub fn languages() -> Vec<SharedString> {
    std::iter::once(t("language-system")).chain(lang::all().into_iter().map(|l| l.1)).map(Into::into).collect()
}

/// Chinese, Japanese and Korean share their characters but draw many differently, and Slint does not tell the system which
/// of them is shown: the system's font for the chosen one is put first, the others after it for the names in the language menu.
/// Every other script comes from the system's own fallback.
fn fonts(code: &str) {
    use slint::fontique_012::{fontique, shared_collection};
    // (language, Windows' font, macOS', the usual one on Linux, the scripts it speaks for)
    const EAST: [(&str, [&str; 3], &[&str]); 4] = [
        ("ja", ["Yu Gothic UI", "Hiragino Sans", "Noto Sans CJK JP"], &["Hani", "Hira", "Kana"]),
        ("zh-CN", ["Microsoft YaHei UI", "PingFang SC", "Noto Sans CJK SC"], &["Hani", "Bopo"]),
        ("zh-TW", ["Microsoft JhengHei UI", "PingFang TC", "Noto Sans CJK TC"], &["Hani", "Bopo"]),
        ("ko", ["Malgun Gothic", "Apple SD Gothic Neo", "Noto Sans CJK KR"], &["Hani", "Hang"]),
    ];
    let Some(own) = EAST.iter().find(|e| e.0 == code) else { return };
    let mut all = shared_collection();
    let families: Vec<_> = std::iter::once(own).chain(&EAST).flat_map(|e| e.1).filter_map(|n| all.family_id(n)).collect();
    if families.is_empty() {
        return;
    }
    for script in own.2 {
        let script = fontique::Script::from_bytes(script.as_bytes().try_into().unwrap());
        all.set_fallbacks(fontique::FallbackKey::new(script, None), families.iter().copied());
    }
}

/// Every string of the pages, in the language chosen.
pub fn speak(ui: &Main) {
    fonts(lang::code());
    lang::fill(&ui.global::<T>(), t);
    ui.global::<App>().set_tips(model(lang::tips().into_iter().map(SharedString::from).collect()));
    ui.global::<App>().set_languages(model(languages()));
}

/// The system asks for less motion: nothing moves by itself then. Slint knows of it on Windows only, so it is told.
pub fn still(ui: &Main, on: bool) {
    STILL.store(on, Ordering::Relaxed);
    ui.global::<Theme>().set_still(on);
    use i_slint_core::{MotionPreference, with_existing_context};
    let _ = with_existing_context(|c| c.set_motion_preference(if on { MotionPreference::Reduced } else { MotionPreference::NoPreference }));
}
static STILL: AtomicBool = AtomicBool::new(false);

pub fn look(ui: &Main, n: i32) {
    ui.global::<Theme>().set_look(match n {
        1 => Look::Dark,
        2 => Look::Light,
        _ => Look::System,
    });
}

/// What an installation that stopped goes on with: State's own four, as they were when Help was opened.
struct Aside {
    pick: Option<scan::Device>,
    backup: Option<PathBuf>,
    saves: Option<PathBuf>,
    again: bool,
}

/// Where a page stands on the way through an installation: (part, how far in it), (0, 0) outside of it.
fn stage(p: Page, value: f32) -> (i32, f32) {
    match p {
        Page::Driver | Page::Connect => (1, 0.1),
        Page::Choose | Page::Wrong => (1, 0.35),
        Page::Checks => (1, 0.7),
        Page::Locked => (1, 0.8),
        Page::Backup => (2, 0.1),
        Page::BackingUp | Page::BackupStopped => (2, 0.1 + value * 0.9),
        Page::MetaOffer => (3, 0.05),
        Page::MetaUpdating | Page::MetaStopped => (3, 0.05 + value * 0.35),
        Page::Pads => (3, 0.45),
        Page::Confirm => (3, 0.6),
        Page::Installing | Page::Stopped => (4, value),
        Page::Done => (4, 1.0),
        _ => (0, 0.0),
    }
}

/// The parts of a bar.
pub fn parts(c: &Course, works: bool) -> Vec<Part> {
    let sum: f64 = c.steps.iter().map(|s| s.1).sum();
    let mut start = 0.0;
    let part = |(i, s): (usize, &(String, f64))| {
        let p = Part { start: start as f32, weight: (s.1 / sum) as f32, working: works && !c.ended && i == c.at };
        start += s.1 / sum;
        p
    };
    c.steps.iter().enumerate().map(part).collect()
}

fn percent(v: f64) -> String {
    format!("{} %", (v * 100.0) as u32)
}

fn remains(seconds: f64) -> String {
    let m = (seconds / 60.0).round() as u32;
    if m > 1 { tf("remains", &[&m.to_string()]) } else { t("remains-one") }
}

/// On the way to an installation, before a headset is taken for it: a headset that runs SteamOS ends it as soon as it is plugged in.
fn free_setup(p: Page, working: bool) -> bool {
    !working && matches!(p, Page::Welcome | Page::Driver | Page::Connect | Page::Choose | Page::Wrong)
}

const HOUR: Duration = Duration::from_secs(3600);

/// When GitHub was asked what is out, for which channel, and what the headset ran then ("": not known yet).
struct Asked {
    channel: web::Channel,
    at: Instant,
    version: String,
}

/// Is that answer too old to offer anything? After an hour, and as soon as the headset runs something else: updated by itself, it would be
/// offered the version before its own (2026-12-26, #260). A headset that says its version for the first time changed nothing.
fn old(asked: &mut Option<Asked>, channel: web::Channel, version: &str, now: Instant) -> bool {
    let Some(a) = asked.as_mut() else { return true };
    if a.version.is_empty() {
        a.version = version.into();
    }
    a.channel != channel || now.saturating_duration_since(a.at) > HOUR || (!version.is_empty() && a.version != version)
}

/// A headset that runs SteamOS said who it is: it is in the list from now on. True when its page opens by itself: it is new, and the app
/// is in its setup. `plugged`: the numbers of all that are there.
fn joins(set: &mut Settings, k: Known, plugged: &[String], page: Page, working: bool) -> bool {
    let shown = plugged.contains(&set.chosen) && set.lists(&set.chosen);
    let serial = k.serial.clone();
    let opens = set.saw(k) && free_setup(page, working);
    // (never away from one that is there, nor under a work)
    if set.chosen.is_empty() || opens || !working && !shown && !set.lists(&set.chosen) {
        set.chosen = serial;
    }
    opens
}

impl State {
    fn ui(&self) -> Main {
        self.ui.upgrade().expect("the window lives as long as its thread")
    }

    /// The versions an installed headset is offered.
    fn channel(&self) -> web::Channel {
        if self.settings.test_versions { web::Channel::Test } else { web::Channel::Stable }
    }

    /// The version an installation takes.
    fn installs(&self) -> web::Channel {
        if self.dev { web::Channel::Local } else { self.channel() }
    }

    fn show_channel(&self) {
        let ui = self.ui();
        let a = ui.global::<App>();
        a.set_channel(self.settings.test_versions as i32);
        a.set_installs(if self.dev { 2 } else { self.settings.test_versions as i32 });
        self.show_installs();
    }

    fn show_installs(&self) {
        let ui = self.ui();
        let a = ui.global::<App>();
        // A dual-boot headset can only be installed as beside (its userdata holds Horizon OS); a
        // whole-device headset can switch to beside only by starting over from Horizon OS.
        let layout_whole = self.facts.layout == "whole" || self.known.as_ref().is_some_and(|k| k.layout == "whole");
        let layout_dual = self.facts.layout == "file" || self.known.as_ref().is_some_and(|k| k.layout == "file");
        let can_beside = !layout_whole && self.known.as_ref().is_none_or(|k| k.layout != "whole");
        a.set_can_beside(can_beside);
        // An existing dual layout has no valid Whole choice on the Confirm page: the agent 409s any
        // non-replace whole install there. The deliberate replace goes through change_type instead.
        a.set_only_beside(can_beside && layout_dual && self.change_from.is_none());
        if !can_beside && self.install_type == 1 {
            a.set_install_type(0);
        }
        let sizes = [16u32, 20, 24, 28, 32, 40, 46, 48, 56, 64];
        a.set_beside_sizes(model(sizes.iter().map(|n| format!("{n} {}", t("unit-gb")).into()).collect()));
        a.set_beside_size(sizes.iter().position(|n| (*n as f64 - self.beside_size).abs() < 0.5).unwrap_or(2) as i32);
    }

    fn chosen_size(&self) -> f64 {
        const SIZES: [f64; 10] = [16.0, 20.0, 24.0, 28.0, 32.0, 40.0, 46.0, 48.0, 56.0, 64.0];
        SIZES[self.ui().global::<App>().get_beside_size().clamp(0, 9) as usize]
    }

    // --- pages ---------------------------------------------------------------------------------------------------------------

    /// way: 1 forward, -1 back, 0 something nobody asked for (it fades in where the page was).
    fn film_plays(&self) {
        let plays = self.page == Page::Welcome && !INTRO.load(Ordering::Relaxed) && !STILL.load(Ordering::Relaxed);
        WELCOME.store(plays, Ordering::Relaxed);
        if plays {
            welcome_film(&self.ui());
        }
    }

    /// Something runs, or waits for an answer, that another page would hide.
    fn at_work(&self) -> bool {
        self.job.is_some() || matches!(self.page, Page::AppUpdate | Page::Stopped | Page::Installing | Page::MetaStopped)
    }

    fn turn(&mut self, to: Page, way: i32) {
        if to == self.page {
            return;
        }
        self.page = to;
        if to != Page::Confirm && to != Page::Installing {
            self.change_from = None;
            let ui = self.ui();
            let a = ui.global::<App>();
            a.set_replacing_dual(false);
            if to != Page::Installing {
                a.set_install_type(0);
                self.install_type = 0;
            }
        }
        if matches!(to, Page::BackingUp | Page::Operation) {
            self.ui().global::<App>().set_cable(self.by_cable()); // (as it comes, and kept while it leaves: nothing jumps)
        }
        if matches!(to, Page::BackingUp | Page::Operation | Page::Installing) {
            self.ui().global::<App>().set_cable_reads(matches!(self.job, Some((Job::Backup | Job::Keep, _))));
        }
        let looks = [Page::Help, Page::Dead, Page::Horizon, Page::Restore, Page::Headset, Page::Update, Page::Keep, Page::Saves];
        if !looks.contains(&to) {
            self.aside = None; // (something else began, or it is back)
        }
        let ui = self.ui();
        self.front_b = !self.front_b;
        if way == 0 {
            self.risen += 1.0;
        } else {
            self.place += way as f32;
        }
        let (slot, born) = (self.place, self.risen);
        if self.front_b {
            ui.set_page_b(to);
            ui.set_slot_b(slot);
            ui.set_born_b(born);
        } else {
            ui.set_page_a(to);
            ui.set_slot_a(slot);
            ui.set_born_a(born);
        }
        if way == 0 {
            // the page that was there goes at once: nothing slides
            if self.front_b { ui.set_page_a(Page::None) } else { ui.set_page_b(Page::None) }
        }
        ui.set_front_b(self.front_b);
        ui.set_place(self.place);
        ui.set_risen(self.risen);
        // the one that left is forgotten once it is out of sight
        slint::Timer::single_shot(Duration::from_millis(450), move || {
            with(|s| {
                if s.page == to {
                    let ui = s.ui();
                    if s.front_b { ui.set_page_a(Page::None) } else { ui.set_page_b(Page::None) }
                }
            });
        });
        logs::line(&format!("page {to:?}"));
        self.bars();
        self.walls();
        self.tips();
        if matches!(to, Page::Confirm | Page::Backup | Page::Checks) {
            self.show_installs();
            // A dual headset's userdata holds Horizon OS: only a beside install can succeed there (the
            // agent refuses a whole one with a 409). Default to what can work.
            let dual = self.facts.layout == "file" || self.known.as_ref().is_some_and(|k| k.layout == "file");
            if dual && self.install_type == 0 && self.ui().global::<App>().get_can_beside() {
                self.install_type = 1;
                self.ui().global::<App>().set_install_type(1);
            }
        }
        if matches!(to, Page::Headset | Page::Update | Page::Help) {
            self.asked = None;
            self.headset();
        }
        if to == Page::Backup {
            self.look_for_room();
            let there = self.pick.clone().filter(|d| d.mode == scan::Mode::Android);
            self.look_for_saves(there.map(|d| (d.serial, System::Horizon)));
        }
        if to == Page::Headset {
            self.look_at_backups();
        }
    }

    /// The four parts at the top.
    fn bars(&self) {
        let ui = self.ui();
        let a = ui.global::<App>();
        let at = if self.page == Page::Restore && self.in_setup() { Page::Confirm } else { self.page };
        let (step, value) = stage(at, self.course.value() as f32);
        a.set_step(step);
        a.set_step_value(value);
        a.set_step_works(matches!(self.page, Page::BackingUp | Page::Installing | Page::MetaUpdating | Page::Pads));
        a.set_step_failed(
            matches!(self.page, Page::Wrong | Page::Locked | Page::BackupStopped | Page::Stopped | Page::MetaStopped) || (self.page == Page::Checks && self.failing()),
        );
        a.set_at_work(self.at_work());
        a.set_aside(self.aside.is_some());
        a.set_locked_open(self.job.as_ref().is_some_and(|(j, _)| !matches!(j, Job::Backup | Job::Pads | Job::Keep)));
    }

    /// The covers show behind a backup and an installation, never elsewhere.
    fn walls(&self) {
        let on = matches!(self.page, Page::BackingUp | Page::Installing);
        self.ui().global::<App>().set_wall_opacity(if on { 0.3 } else { 0.0 });
    }

    /// The installing page's tips take their turns. Nothing runs for them on any other page.
    fn tips(&mut self) {
        if self.page != Page::Installing {
            self.tip_next.stop();
            return;
        }
        let ui = self.ui();
        let a = ui.global::<App>();
        let all = a.get_tips();
        let n = self.tips.next(all.row_count());
        a.set_tip(n as i32);
        let stays = tips::duration(&all.row_data(n).unwrap_or_default());
        // (and the time of the fade, ui/setup.slint: Tips)
        self.tip_next.start(slint::TimerMode::SingleShot, stays + Duration::from_millis(600), || {
            with(|s| s.tips());
        });
    }

    fn cover(&mut self, get: impl FnOnce(&Stop) -> Vec<covers::Picture> + Send + 'static) {
        self.wall.stop();
        self.wall = Stop::default();
        let stop = self.wall.clone();
        self.ui().global::<App>().set_wall(model(Vec::new()));
        std::thread::spawn(move || {
            let w = get(&stop);
            if stop.check().is_ok() && !w.is_empty() {
                post(move |s| {
                    let v: Vec<Image> = w.into_iter().map(Image::from_rgba8).collect();
                    s.ui().global::<App>().set_wall(model(v));
                });
            }
        });
    }

    fn flash(&self, text: String) {
        let ui = self.ui();
        ui.global::<App>().set_flash(text.clone().into());
        let weak = self.ui.clone();
        slint::Timer::single_shot(Duration::from_millis(3500), move || {
            if let Some(ui) = weak.upgrade()
                && ui.global::<App>().get_flash() == text.as_str()
            {
                ui.global::<App>().set_flash("".into());
            }
        });
    }

    // --- what is plugged in -----------------------------------------------------------------------------------------------------

    fn saw(&mut self, seen: scan::Seen) {
        let ui = self.ui();
        let a = ui.global::<App>();
        if self.page == Page::Confirm {
            let chosen = a.get_install_type();
            if chosen != self.install_type {
                self.install_type = chosen;
                if chosen == 1 {
                    self.beside_size = self.chosen_size();
                }
            } else if self.install_type == 1 {
                self.beside_size = self.chosen_size();
            }
        }
        let there = |s: &scan::Seen| (s.steamos == headset::Link::On, s.devices.iter().any(|d| d.is_quest() && d.mode == scan::Mode::Bootloader));
        let news = there(&self.seen) != there(&seen);
        let before = self.plugged();
        if self.seen.steamos != headset::Link::On {
            self.asked = None; // what it is once it answers again is not what it was: asked at once
        }
        self.seen = seen;
        self.missed = if self.seen.steamos == headset::Link::On { 0 } else { self.missed + 1 };
        if self.missed > 0 {
            self.at = None;
        }
        if self.missed >= 3 {
            // (a busy headset may be late once)
            let now = self.plugged();
            self.forgotten.retain(|s| now.contains(s));
        }
        self.follow(&before);
        if self.at.is_none() && self.job.is_none() {
            self.ask();
        }
        if self.arrives() {
            return self.arrive();
        }
        match self.page {
            Page::Connect | Page::Choose | Page::Wrong | Page::Driver => self.connect(),
            Page::Checks => self.check(),
            Page::BackupStopped if self.unplugged && self.job.is_none() && self.here() => self.back_up(),
            Page::Stopped if self.left_over() => self.start_afresh(),
            Page::Stopped if self.unplugged && self.job.is_none() && (self.here() || self.seen.installer) => self.install(),
            // (it was updated by hand, in the headset)
            Page::MetaOffer | Page::MetaStopped if self.job.is_none() => self.look_at_versions(),
            Page::Headset | Page::Update | Page::Help => self.headset(),
            // (only when that changes: the page can be read with a headset that runs)
            Page::Dead if news && (self.on() || self.quest().is_some_and(|d| d.mode == scan::Mode::Bootloader)) => {
                let to = if self.on() && self.aside.is_none() { Page::Headset } else { Page::Help };
                self.turn(to, 0);
            }
            Page::Keep | Page::Horizon | Page::Saves => self.headset(),
            Page::Restore if !self.in_setup() => self.headset(),
            _ => {}
        }
    }

    /// The page offers to go on with an installation of another day, and its headset runs Horizon OS with this PC allowed in: somebody set it
    /// up again since, or nothing of it was ever erased. Until 2026-12-26 each start of the app came back to that page all the same.
    fn left_over(&self) -> bool {
        let of = self.pick.as_ref().map_or("", |p| &p.serial);
        self.job.is_none()
            && !of.is_empty()
            && self.ui().global::<App>().get_stop() == StopKind::Crashed
            && self.seen.devices.iter().any(|d| d.serial == of && d.mode == scan::Mode::Android)
    }

    fn start_afresh(&mut self) {
        logs::line("an installation of another day is dropped: its headset runs Horizon OS");
        settings::set_running(None);
        (self.pick, self.backup, self.saves) = (None, None, None);
        self.turn(if self.settings.headsets.is_empty() { Page::Welcome } else { Page::Headset }, 0);
    }

    /// The headset in hand is plugged in.
    fn here(&self) -> bool {
        self.pick.as_ref().is_some_and(|p| self.seen.devices.iter().any(|d| d.serial == p.serial))
    }

    /// The numbers of all the headsets that are plugged in.
    fn plugged(&self) -> Vec<String> {
        self.seen.plugged(self.at.as_deref().unwrap_or(""))
    }

    /// The headset's page goes to the one that was just plugged in, when the one it shows is not there.
    fn follow(&mut self, before: &[String]) {
        if self.page == Page::Headset
            && self.job.is_none()
            && let Some(s) = self.settings.follows(before, &self.plugged())
        {
            self.choose(s);
        }
    }

    /// The headset that is shown, in Android or in its bootloader.
    fn quest(&self) -> Option<&scan::Device> {
        self.seen.quests().find(|d| self.settings.chosen.is_empty() || d.serial == self.settings.chosen)
    }

    /// The headset that is shown runs SteamOS on this PC.
    fn on(&self) -> bool {
        self.seen.steamos == headset::Link::On && engine::same(&self.settings.chosen, self.at.as_deref().unwrap_or(""))
    }

    fn in_installer(&self) -> bool {
        self.seen.installer && engine::same(&self.settings.chosen, &self.seen.installer_serial)
    }

    /// The headset that everything acts on, by its number: "" when it does not say it.
    fn who(&self) -> String {
        self.seen.serial(&self.settings.chosen, self.at.as_deref().unwrap_or(""))
    }

    /// Another one is shown from now on.
    fn choose(&mut self, serial: String) {
        self.steamos.clear();
        let ui = self.ui();
        let a = ui.global::<App>();
        // (an update goes on for the one before: its page has to stay)
        if serial == self.settings.chosen || self.at_work() || a.get_update_state() == 1 {
            return;
        }
        logs::line("another headset is shown");
        self.settings.chosen = serial;
        settings::save(&self.settings);
        (self.known, self.asked, self.restarting, self.picked_backup) = (None, None, None, None);
        a.set_update_state(0);
        self.show_headset();
    }

    fn choose_tab(&mut self, i: usize) {
        let Some((serial, _)) = self.all().into_iter().nth(i) else { return };
        self.choose(serial.clone());
        if self.settings.chosen == serial {
            self.turn(Page::Headset, -1);
        }
    }

    fn arrives(&self) -> bool {
        // (one that was just taken off the list, still plugged in, does not come back to it by itself)
        let known = self.at.as_ref().map_or(self.forgotten.is_empty(), |s| !self.forgotten.contains(s));
        self.seen.steamos == headset::Link::On
            && known
            && self.settings.headsets.is_empty()
            && free_setup(self.page, self.job.is_some())
    }

    /// Its page, from anywhere in the setup. The next start opens on it too.
    fn arrive(&mut self) {
        SKIP.store(true, Ordering::Relaxed);
        self.ui().global::<App>().set_intro(0.0);
        self.settings.installed = true;
        settings::save(&self.settings);
        self.turn(Page::Headset, 1);
    }

    fn connect(&mut self) {
        if self.arrives() {
            return self.arrive();
        }
        let ready: Vec<_> = self.seen.devices.iter().filter(|d| d.is_quest()).cloned().collect();
        let others: Vec<_> = self.seen.devices.iter().filter(|d| !d.product.is_empty() && !d.is_quest()).cloned().collect();
        let asking = self.seen.devices.iter().any(|d| d.mode == scan::Mode::Asking);
        self.ui().global::<App>().set_usb_denied(self.seen.devices.iter().any(|d| d.mode == scan::Mode::Denied));
        match ready.len() {
            0 if others.is_empty() || asking => {
                if self.seen.installer && self.job.is_none() {
                    // a backup that was cancelled as the headset started, or whose app ended: nothing else brings it back
                    std::thread::spawn(|| {
                        if work::leave_idle() {
                            // half an installation or a restore, which this PC knows nothing of: the headset's page has what can be done
                            post(|s| {
                                if s.page == Page::Connect && s.job.is_none() {
                                    s.turn(Page::Headset, 1);
                                }
                            });
                        }
                    });
                }
                let lost = !sys::has_driver() && self.seen.devices.is_empty();
                if self.page != Page::Driver && !(lost && self.page == Page::Connect) {
                    self.turn(Page::Connect, 0);
                }
                if lost && self.page == Page::Connect {
                    self.driver();
                }
            }
            0 => {
                let names: Vec<_> = others.iter().map(scan::title).collect();
                self.ui().global::<App>().set_wrong_name(tf("wrong-text", &[&names.join(", ")]).into());
                self.turn(Page::Wrong, 0);
            }
            1 if self.page != Page::Choose => self.take(ready[0].clone()),
            _ => {
                let mut all = ready;
                all.extend(others);
                if self.listed != all {
                    let ui = self.ui();
                    let a = ui.global::<App>();
                    let old = self.listed.get(a.get_device_index().max(0) as usize).map(|d| d.serial.clone());
                    let at = all.iter().position(|d| Some(&d.serial) == old.as_ref() && d.is_quest()).or(all.iter().position(|d| d.is_quest()));
                    a.set_devices(model(all.iter().map(row).collect()));
                    a.set_device_index(at.map_or(-1, |i| i as i32));
                    self.listed = all;
                }
                self.turn(Page::Choose, 0);
            }
        }
    }

    fn take(&mut self, d: scan::Device) {
        let new = self.pick.as_ref().is_none_or(|p| p.serial != d.serial);
        if new {
            self.saves = None;
            self.show_saves();
            self.facts = Facts::default();
            self.estimate = None;
            self.install_type = 0;
        }
        self.facts.storage = d.storage.max(self.facts.storage);
        logs::line(&format!("headset {} GB, {:?}", d.storage, d.mode));
        self.pick = Some(d);
        if new {
            self.look_back();
        }
        self.net = None;
        self.listed.clear();
        self.show_checks();
        self.turn(Page::Checks, 1);
        self.check();
    }

    // --- the checks ----------------------------------------------------------------------------------------------------------------

    fn list(&self) -> Vec<work::Check> {
        work::checks(&self.facts, self.free, self.net)
    }

    fn failing(&self) -> bool {
        self.list().iter().any(|c| c.ok == Some(false))
    }

    fn show_checks(&self) {
        let ui = self.ui();
        let a = ui.global::<App>();
        let l = self.list();
        let rows = l.iter().map(|c| CheckLine {
            name: t(&format!("check-{}", c.id)).into(),
            value: c.value.clone().into(),
            help: c.help.clone().into(),
            ok: c.ok == Some(true),
            busy: c.ok.is_none(),
        });
        a.set_checks(model(rows.collect()));
        a.set_checks_ok(l.iter().all(|c| c.ok == Some(true)));
        a.set_checks_busy(l.iter().any(|c| c.ok.is_none()) && !self.failing());
        self.bars();
    }

    /// Looks again at everything, all the time: what gets fixed turns green by itself.
    fn check(&mut self) {
        if self.looking {
            return;
        }
        let Some(d) = self.pick.clone().and_then(|p| self.seen.devices.iter().find(|d| d.serial == p.serial).cloned()) else {
            if self.back_by.is_none_or(|t| t < Instant::now()) {
                self.turn(Page::Connect, -1);
            }
            return;
        };
        self.pick = Some(d.clone());
        self.looking = true;
        let (peek, need, old) = (self.facts.unlocked.is_none(), self.estimate.is_none(), self.facts.meta.is_none() || self.facts.need() != Need::Nothing);
        if peek {
            self.back_by = Some(Instant::now() + Duration::from_secs(180));
        }
        let stop = Stop::default();
        std::thread::spawn(move || {
            let of = d.serial.clone();
            // (another one may have been taken meanwhile: what this one says is not its own)
            let same = move |s: &State| s.pick.as_ref().is_some_and(|p| p.serial == of);
            let still = same.clone();
            let online = std::thread::spawn(web::online);
            let free = sys::free_space(&sys::cache_dir());
            let battery = work::battery(&d);
            let size = if need { backup::estimate(&d) } else { None };
            // (asked again as long as it is old: someone may be updating it by hand)
            let meta = if peek || old { meta::versions(&d) } else { None };
            let rates = if peek { work::rates(&d) } else { &[] };
            let others = cable::others();
            let layout = if d.mode == scan::Mode::Android { work::android_layout(&d.serial) } else { String::new() };
            let net = online.join().ok();
            post(move |s| {
                s.free = free;
                s.net = net;
                if !same(s) {
                    return;
                }
                s.facts.battery = battery.or(s.facts.battery);
                s.facts.others = others;
                if !layout.is_empty() {
                    s.facts.layout = layout;
                }
                // (read before an update that ran meanwhile, it would bring the old versions back)
                if meta.is_some() && s.job.is_none() && s.page != Page::Confirm {
                    s.facts.meta = meta;
                }
                if !rates.is_empty() {
                    s.facts.rates = rates;
                }
                s.estimate = size.or(s.estimate);
                if s.page == Page::Checks {
                    s.show_checks();
                }
            });
            // last, for the headset leaves for a while
            let unlocked = if peek { work::unlocked(&d, &stop).ok() } else { None };
            post(move |s| {
                s.looking = false;
                if !still(s) {
                    return;
                }
                s.facts.unlocked = unlocked.or(s.facts.unlocked);
                if s.page != Page::Checks {
                    return;
                }
                s.show_checks();
                if s.facts.unlocked == Some(false) {
                    s.turn(Page::Locked, 0);
                }
            });
        });
    }

    fn driver(&mut self) {
        let ui = self.ui();
        let a = ui.global::<App>();
        a.set_job_state(t("driver-none").into());
        a.set_job_detail("".into());
        a.set_job_value(0.0);
        a.set_job_works(false);
        a.set_job_done(false);
        self.turn(Page::Driver, 0);
    }

    // --- the backup ----------------------------------------------------------------------------------------------------------------

    fn show_backup(&self) {
        let ui = self.ui();
        let a = ui.global::<App>();
        let size = self.estimate;
        a.set_backup_size(size.map_or("…".into(), |n| tf("at-most", &[&bytes(n.file)])).into());
        // (measured on the cable: see docs/app.md)
        a.set_backup_time(size.map_or("…".into(), |n| tf("minutes", &[&(n.seconds() / 60 + 1).to_string()])).into());
        a.set_backup_dir(short(&self.settings.backups).into());
        a.set_backup_made(self.backup.is_some());
        a.set_again(self.again);
        // which one, as soon as there is another
        let who = self.pick.as_ref().map(|d| d.serial.clone()).filter(|s| !s.is_empty());
        let others = |s: &String| self.seen.quests().any(|d| d.serial != *s) || self.settings.headsets.iter().any(|k| k.serial != *s);
        a.set_target(who.filter(others).map_or(String::new(), |s| tf("serial-number", &[&s])).into());
    }

    // --- backups of SteamOS --------------------------------------------------------------------------------------------------------

    fn in_setup(&self) -> bool {
        self.restore_from == Page::Confirm
    }

    /// The headset that a backup of SteamOS is put back on.
    fn restores(&self) -> String {
        let picked = self.pick.as_ref().filter(|_| self.in_setup()).map(|d| d.serial.clone());
        picked.unwrap_or_else(|| self.who())
    }

    /// What a backup of the SteamOS that is shown will be, by what is known of its storage.
    fn steamos_size(&self) -> Option<backup::Size> {
        self.settings.known().filter(|k| k.used > 0).map(|k| backup::Size::of_steamos(k.used, k.storage as u64 * 1_000_000_000, k.swap))
    }

    /// Its size and time, on its page and on the one of Horizon OS.
    fn show_keep(&self) {
        let ui = self.ui();
        let a = ui.global::<App>();
        let size = self.steamos_size();
        let seconds: f64 = backup::keep_steps(size).iter().map(|s| s.1).sum();
        let time = size.map(|_| tf("minutes", &[&((seconds / 60.0).ceil() as u32).to_string()]));
        let file = size.map(|s| tf("at-most", &[&bytes(s.file)]));
        let more = file.iter().chain(&time).cloned().collect::<Vec<_>>().join(", ");
        let first = if more.is_empty() { t("keep-first") } else { format!("{} ({more})", t("keep-first")) };
        let last = Some(&self.steamos_made).filter(|m| !m.is_empty()).map(|m| tf("last-backup", &[m]));
        a.set_keep_first_text([Some(first), last].into_iter().flatten().collect::<Vec<_>>().join(" · ").into());
        a.set_steamos_size(file.unwrap_or("…".into()).into());
        a.set_steamos_time(time.unwrap_or("…".into()).into());
        a.set_backup_dir(short(&self.settings.backups).into());
        a.set_steamos_room("".into());
        let (Some(size), folder) = (size, self.settings.backups.clone()) else { return };
        std::thread::spawn(move || {
            let Some(no) = backup::no_room(&folder, size.file) else { return };
            post(move |s| {
                if s.settings.backups == folder && s.steamos_size() == Some(size) {
                    let ui = s.ui();
                    let a = ui.global::<App>();
                    a.set_steamos_room(no.to_string().into());
                    a.set_keep_first(false); // (it would only stop there: the way back stays one click)
                }
            });
        });
    }

    /// Was its SteamOS backed up just now? The page that erases it says when, and does not ask for another one after a recent one.
    fn look_for_kept(&mut self) {
        self.steamos_made.clear();
        let serial = self.who();
        if serial.is_empty() {
            return;
        }
        let (folder, last) = (self.settings.backups.clone(), self.settings.backups_of(&serial));
        std::thread::spawn(move || {
            let Some((h, _)) = backup::latest(serial.clone(), folder, last, Some(System::SteamOS)) else { return };
            post(move |s| {
                if s.page != Page::Horizon || s.who() != serial {
                    return;
                }
                if h.made >= sys::local_stamp(work::now().saturating_sub(RECENT)) {
                    s.ui().global::<App>().set_keep_first(false);
                }
                s.steamos_made = h.made;
                s.show_keep();
            });
        });
    }

    /// The backups of SteamOS of this headset, for the page Restore and the one before an installation.
    fn look_for_steamos(&mut self, serial: String) {
        let ui = self.ui();
        let a = ui.global::<App>();
        a.set_steamos_ready(false);
        self.steamos.clear();
        self.show_steamos();
        let (folder, last) = (self.settings.backups.clone(), self.settings.backups_of(&serial));
        std::thread::spawn(move || {
            let all = backup::all(serial.clone(), folder, last, Some(System::SteamOS));
            post(move |s| {
                // (another headset was taken meanwhile, or one was picked by hand)
                let still = s.pick.as_ref().is_some_and(|d| d.serial == serial) || s.who() == serial;
                s.ui().global::<App>().set_steamos_ready(true);
                if still && s.steamos.is_empty() {
                    s.steamos = all;
                    s.show_steamos();
                }
            });
        });
    }

    fn show_steamos(&self) {
        let ui = self.ui();
        let a = ui.global::<App>();
        let line = |(h, p): &(backup::Head, PathBuf)| {
            let size = std::fs::metadata(p).map_or(0, |m| m.len());
            Choice { name: h.title().into(), detail: format!("{}, {}", h.made, bytes(size)).into() }
        };
        let all: Vec<_> = self.steamos.iter().map(line).collect();
        a.set_steamos_found(all.first().map_or(String::new(), |c| format!("{}, {}", c.name, c.detail)).into());
        a.set_steamos_choices(model(all));
        a.set_steamos_index(0);
    }

    /// Is there room for it in its folder? Its page says so, before the headset has to restart to find out.
    fn look_for_room(&self) {
        self.ui().global::<App>().set_backup_room("".into());
        let (Some(size), folder) = (self.estimate, self.settings.backups.clone()) else { return };
        // (a network drive takes its time to answer)
        std::thread::spawn(move || {
            let Some(no) = backup::no_room(&folder, size.file) else { return };
            post(move |s| {
                if s.settings.backups == folder && s.estimate == Some(size) {
                    s.ui().global::<App>().set_backup_room(no.to_string().into());
                }
            });
        });
    }

    /// Is there a backup of this headset already? Its page says so.
    fn look_back(&mut self) {
        self.look_for_room();
        self.found = None;
        self.ui().global::<App>().set_backup_found("".into());
        let serial = self.pick.as_ref().map(|d| d.serial.clone()).unwrap_or_default();
        let (folder, last) = (self.settings.backups.clone(), self.settings.backups_of(&serial));
        self.look_for_steamos(serial.clone());
        std::thread::spawn(move || {
            let Some((p, h)) = backup::found(&serial, &folder, &last) else { return };
            post(move |s| {
                if s.pick.as_ref().is_some_and(|d| d.serial == serial) {
                    s.ui().global::<App>().set_backup_found(told(&p, &h.title()).into());
                    s.found = Some(p);
                }
            });
        });
    }

    // --- the games' saves ------------------------------------------------------------------------------------------------------------

    /// What a page with their box says: what is on the headset, once it said it.
    fn look_for_saves(&mut self, of: Option<(String, System)>) {
        self.saves_look.stop();
        self.saves_look = Stop::default();
        self.saves_sum = None;
        let ui = self.ui();
        let a = ui.global::<App>();
        let Some((serial, system)) = of.filter(|_| self.saves.is_none()) else { return a.set_saves_text("".into()) };
        // (before an installation it is asked while the headset starts: the box is there meanwhile)
        a.set_saves_text(if system == System::Horizon { tf("saves-keep", &["…"]) } else { String::new() }.into());
        a.set_keep_saves(true);
        let stop = self.saves_look.clone();
        std::thread::spawn(move || {
            let r = saves::look(&serial, system, &stop);
            post(move |s| {
                if !s.saves_look.is(&stop) || stop.check().is_err() {
                    return;
                }
                if let Err(e) = &r {
                    logs::line(&format!("saves: {}", e.english()));
                }
                s.saves_sum = r.ok().filter(|r| r.games > 0);
                s.ui().global::<App>().set_saves_text(s.saves_sum.map_or(String::new(), |n| tf("saves-keep", &[&n.text()])).into());
            });
        });
    }

    /// Are the saves to be kept first? Those of this installation are kept once.
    fn wants_saves(&self) -> bool {
        let ui = self.ui();
        let a = ui.global::<App>();
        self.saves.is_none() && a.get_keep_saves() && !a.get_saves_text().is_empty()
    }

    fn show_saves(&self) {
        let made = self.saves.as_deref().and_then(saves::first_line).map_or(String::new(), |h| h.told());
        self.ui().global::<App>().set_saves_made(made.into());
    }

    fn look_for_saves_files(&mut self) {
        let ui = self.ui();
        ui.global::<App>().set_saves_ready(false);
        self.saves_files.clear();
        self.show_saves_files();
        let folder = self.settings.backups.clone();
        std::thread::spawn(move || {
            let all = saves::all(&folder);
            post(move |s| {
                s.ui().global::<App>().set_saves_ready(true);
                let picked = std::mem::take(&mut s.saves_files); // (by hand, meanwhile)
                s.saves_files = picked.iter().cloned().chain(all.into_iter().filter(|a| picked.iter().all(|p| p.1 != a.1))).collect();
                s.show_saves_files();
            });
        });
    }

    fn show_saves_files(&self) {
        let ui = self.ui();
        let a = ui.global::<App>();
        let line = |(h, _): &(saves::Head, PathBuf)| Choice { name: format!("{}, {}", h.title(), h.made).into(), detail: Sum::of(h).text().into() };
        a.set_saves_choices(model(self.saves_files.iter().map(line).collect()));
        a.set_saves_index(0);
    }

    /// The system that the headset shown runs, whose saves can be reached: SteamOS, or Horizon OS that lets this PC in.
    fn runs_games(&self) -> Option<System> {
        if self.on() {
            return (!self.known.as_ref().is_some_and(|k| k.asleep)).then_some(System::SteamOS);
        }
        self.quest().filter(|d| d.mode == scan::Mode::Android).map(|_| System::Horizon)
    }

    /// Before an installation: the saves, the backup, or both, as the page was answered.
    fn back_up(&mut self) {
        if self.job.is_some() {
            return;
        }
        let first = self.wants_saves();
        let copies = self.with == With::Copy;
        self.ui().global::<App>().set_saves_only(!copies);
        // (none was picked when one that runs SteamOS is installed again: it says who it is in its bootloader)
        let any = scan::Device { serial: String::new(), mode: scan::Mode::Bootloader, product: scan::PRODUCT.into(), name: String::new(), storage: 0 };
        let d = self.pick.clone().unwrap_or(any);
        let mut steps = if first { vec![("saves", self.saves_sum.map_or(30.0, |s| s.seconds()))] } else { Vec::new() };
        if copies {
            steps.extend([("files", 10.0), ("boot", 20.0), ("copy", self.estimate.map_or(500, |n| n.seconds()) as f64), ("check", 40.0)]);
        }
        self.start(Job::Backup, &steps);
        self.ui().global::<App>().set_wall(model(Vec::new()));
        self.turn(Page::BackingUp, 1);
        let (folder, meta) = (self.settings.backups.clone(), self.facts.meta.clone().unwrap_or_default());
        let in_android = d.mode == scan::Mode::Android;
        let work = self.work(d.serial.clone());
        let mine = work.stop.clone();
        std::thread::spawn(move || {
            let _awake = sys::keep_awake();
            // the headset's own games, asked for while Android still runs on it
            if in_android && copies {
                let w = covers::meta(&d.serial, &work.stop);
                post(move |s| {
                    if !w.is_empty() {
                        s.ui().global::<App>().set_wall(model(w.into_iter().map(Image::from_rgba8).collect::<Vec<_>>()));
                    }
                });
            }
            let kept = if first { some(work.keep_saves(System::Horizon, &meta.name, &folder)) } else { Ok(None) };
            let copy = || {
                let i = work.installer()?;
                work.keep_critical(&i.agent); // (now: Meta's updater may write before the installation does)
                backup::Copy { agent: &i.agent, tell: work.tell.clone(), stop: work.stop.clone() }.save(&folder, &meta)
            };
            let r = kept.and_then(|_| if copies { copy().map(Some) } else { Ok(None) });
            // (one that was given up for an installation ends seconds later: it is nobody's any more)
            post(move |s| {
                if s.job.as_ref().is_some_and(|j| j.1.is(&mine)) {
                    s.backed_up(r);
                }
            });
        });
    }

    fn backed_up(&mut self, r: engine::Res<Option<PathBuf>>) {
        self.job = None;
        match r {
            Ok(None) => self.go_on_with(match &self.with {
                With::Found(p) => Some(p.clone()),
                _ => None,
            }),
            Ok(Some(p)) => {
                logs::line("backup made and checked");
                self.settings.backed_up(&self.job_who.clone(), p.clone());
                settings::save(&self.settings);
                self.backup = Some(p);
                self.show_backup();
                self.look_back();
                self.after_backup();
            }
            Err(Fault::Cancelled) => {
                let who = self.job_who.clone();
                std::thread::spawn(move || work::leave(&who));
                self.back_by = Some(Instant::now() + Duration::from_secs(180));
                if self.page == Page::BackingUp {
                    self.turn(Page::Backup, -1);
                }
            }
            Err(e) => {
                logs::line(&format!("backup: {}", e.english()));
                let folder = self.settings.backups.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
                let (why, help) = match &e {
                    Fault::Room(n) => (tf("backup-full", &[&folder]), tf("backup-full-help", &[&bytes(*n)])),
                    Fault::Told("backup-away", _) => (e.to_string(), t("backup-away-help")),
                    e => (e.to_string(), String::new()),
                };
                self.backup_stopped(false, why, help);
            }
        }
    }

    /// On to the installation with this backup, or without one.
    fn go_on_with(&mut self, backup: Option<PathBuf>) {
        if let Some(p) = &backup {
            let who = self.pick.as_ref().map(|d| d.serial.clone()).unwrap_or_default();
            self.settings.backed_up(&who, p.clone());
            settings::save(&self.settings);
        }
        self.backup = backup;
        self.show_backup();
        self.after_backup();
    }

    fn backup_stopped(&mut self, unplugged: bool, why: String, help: String) {
        self.unplugged = unplugged;
        let ui = self.ui();
        let a = ui.global::<App>();
        a.set_backup_unplugged(unplugged);
        a.set_backup_why(why.into());
        a.set_backup_help(help.into());
        self.turn(Page::BackupStopped, 0);
    }

    // --- Meta's update, between the backup and SteamOS -------------------------------------------------------------------------------

    /// What comes next once the backup is made, or nobody wants one.
    fn after_backup(&mut self) {
        match self.facts.need() {
            Need::System => {
                self.show_meta();
                self.turn(Page::MetaOffer, 1);
            }
            Need::Pads => self.wait_for_pads(),
            Need::Nothing => self.turn(Page::Confirm, 1),
        }
    }

    fn show_meta(&self) {
        let ui = self.ui();
        let a = ui.global::<App>();
        let from = self.facts.meta.as_ref().map(|v| v.name.clone()).unwrap_or_default();
        a.set_meta_versions(format!("Horizon OS {from} → {}", meta::NAME).into());
        a.set_meta_title(tf("meta-updating", &[meta::NAME]).into());
        a.set_meta_size(bytes(meta::SIZE).into());
        a.set_meta_time(tf("minutes", &[&meta_minutes().to_string()]).into());
        // (the backup's own version: it may be one from before)
        let kept = self.backup.as_ref().and_then(|p| backup::first_line(p)).filter(|h| h.system == System::Horizon).map(|h| h.meta()).filter(|v| !v.is_empty() && v != meta::NAME);
        a.set_meta_keeps(kept.as_ref().map_or(String::new(), |v| tf("meta-keeps", &[v])).into());
        a.set_meta_keeps_text(kept.as_ref().map_or(String::new(), |v| tf("meta-keeps-text", &[v])).into());
    }

    fn update_meta(&mut self) {
        let Some(d) = self.pick.clone().filter(|_| self.job.is_none()) else { return };
        self.start(Job::Meta, meta::STEPS);
        self.ui().global::<App>().set_meta_asks(false);
        settings::set_updating(Some(&Updating { serial: d.serial.clone(), storage: self.facts.storage, backup: self.backup.clone(), saves: self.saves.clone() }));
        self.show_meta();
        self.turn(Page::MetaUpdating, 1);
        let work = self.work(d.serial);
        std::thread::spawn(move || {
            let _awake = sys::keep_awake();
            let r = work.update_meta();
            post(move |s| s.meta_updated(r));
        });
    }

    fn meta_updated(&mut self, r: engine::Res<Versions>) {
        self.job = None;
        match r {
            Ok(v) => {
                logs::line(&format!("Meta's software is {}", v.name));
                self.facts.meta = Some(v);
                self.wait_for_pads();
            }
            Err(e) => {
                logs::line(&format!("Meta's update: {}", e.english()));
                self.note(e.english());
                let help = match &e {
                    Fault::Room(n) => tf("backup-full-help", &[&bytes(*n)]),
                    Fault::Net(_) => t("net-help"),
                    Fault::Told("err-updater", _) => t("err-updater-help"),
                    Fault::Told("err-meta-start", _) => String::new(),
                    _ => t("meta-stopped-help"),
                };
                let why = match &e {
                    Fault::Room(_) => tf("room-low", &[&bytes(self.free.unwrap_or(0)), &bytes(meta::SIZE)]),
                    Fault::Net(_) => t("net-none"),
                    e => e.to_string(),
                };
                notify(&t("meta-stopped"), &why);
                self.show_course();
                self.meta_stopped(false, why, help);
            }
        }
        self.bars();
    }

    fn meta_stopped(&mut self, unplugged: bool, why: String, help: String) {
        self.unplugged = unplugged;
        let ui = self.ui();
        let a = ui.global::<App>();
        a.set_meta_unplugged(unplugged);
        a.set_meta_why(why.into());
        a.set_meta_help(help.into());
        self.turn(Page::MetaStopped, 0);
    }

    /// The headset may have been updated by hand meanwhile: the page that offers it, or that says it failed, goes on by itself then.
    fn look_at_versions(&mut self) {
        let found = |s: &State| s.pick.as_ref().and_then(|p| s.seen.devices.iter().find(|d| d.serial == p.serial && d.mode == scan::Mode::Android)).cloned();
        let Some(d) = found(self).filter(|_| !self.looking) else { return };
        self.looking = true;
        std::thread::spawn(move || {
            let v = meta::versions(&d);
            // (it asks four things of the headset: not all the time)
            std::thread::sleep(Duration::from_millis(if cfg!(test) { 10 } else { 4000 }));
            post(move |s| {
                s.looking = false;
                let Some(v) = v.filter(|_| s.job.is_none() && matches!(s.page, Page::MetaOffer | Page::MetaStopped)) else { return };
                let done = v.need() != Need::System && v.build.contains("/vr_monterey/");
                s.facts.meta = Some(v);
                if done {
                    s.wait_for_pads();
                }
            });
        });
    }

    /// The controllers get their firmware from Android, not from here.
    fn wait_for_pads(&mut self) {
        let Some(d) = self.pick.clone().filter(|_| self.job.is_none()) else { return };
        self.start(Job::Pads, &[("android", 1.0)]);
        self.show_pads(&self.facts.meta.as_ref().map(|v| v.pads.clone()).unwrap_or_default());
        let ui = self.ui();
        let a = ui.global::<App>();
        a.set_meta_unplugged(false);
        a.set_pads_slow(false);
        let work = self.work(d.serial);
        let mine = work.stop.clone();
        let slow = work.stop.clone();
        std::thread::spawn(move || {
            let _awake = sys::keep_awake();
            let r = work.wait_for_pads();
            post(move |s| {
                if s.job.as_ref().is_some_and(|j| j.1.is(&mine)) {
                    logs::line(if r.is_ok() { "the controllers are up to date" } else { "nobody waits for the controllers any more" });
                    s.job = None;
                    s.meta_done();
                }
            });
        });
        // (measured on no headset: long enough for two controllers, one after the other)
        slint::Timer::single_shot(Duration::from_secs(360), move || {
            with(|s| {
                if s.job.as_ref().is_some_and(|j| j.1.is(&slow)) {
                    s.ui().global::<App>().set_pads_slow(true);
                }
            });
        });
        self.turn(Page::Pads, 1);
        self.pads_asked = false;
    }

    fn show_pads(&mut self, pads: &[meta::Pad]) {
        self.ui().global::<App>().set_pads(model(pad_lines(pads)));
        // someone has to come and press their buttons: said once, and not when they are done already
        if !self.pads_asked && self.page == Page::Pads && !(pads.len() > 1 && pads.iter().all(meta::Pad::fits)) {
            self.pads_asked = true;
            notify(&t("pads"), &t("pads-2"));
        }
    }

    /// On to the installation, updated or not.
    fn meta_done(&mut self) {
        settings::set_updating(None);
        self.show_backup();
        self.turn(Page::Confirm, 1);
    }

    /// The app ended in the middle of it: the same headset and the same backup. Its page goes on by itself when the update is there.
    fn update_goes_on(&mut self, u: Updating) {
        self.pick = Some(scan::Device { serial: u.serial, mode: scan::Mode::Android, product: scan::PRODUCT.into(), name: String::new(), storage: u.storage });
        self.facts.storage = u.storage;
        self.backup = u.backup.filter(|p| backup::there(p));
        self.saves = u.saves.filter(|p| backup::there(p));
        self.show_saves();
        self.show_backup();
        self.look_back();
        self.show_meta();
        self.course = Course::new(meta::STEPS);
        self.show_course();
        self.meta_stopped(false, t("meta-cut"), t("meta-stopped-help"));
    }

    // --- the long works --------------------------------------------------------------------------------------------------------------

    fn start(&mut self, job: Job, steps: &[(&str, f64)]) {
        self.job = Some((job, Stop::default()));
        self.course = Course::new(steps);
        self.since = Instant::now();
        self.log.clear();
        self.task.clear();
        self.ui().global::<App>().set_log_follows(true);
        (self.unplugged, self.away) = (false, false);
        self.ui().global::<App>().set_backup_away(false);
        self.ui().global::<App>().set_meta_asks(false);
        self.ui().global::<App>().set_cancel_asks(false);
        self.parts.set_vec(parts(&self.course, true));
        logs::line(&format!("{job:?} starts"));
        self.show_course();
        self.creeps();
    }

    /// The bars' own moves, for as long as there is a work.
    fn creeps(&mut self) {
        self.crept = Instant::now();
        self.creep.start(slint::TimerMode::Repeated, Duration::from_millis(200), || {
            with(|s| s.creep());
        });
    }

    fn creep(&mut self) {
        let dt = self.crept.elapsed().as_secs_f64().min(1.0);
        self.crept = Instant::now();
        if self.job.is_none() && self.updating.is_none() {
            return self.creep.stop();
        }
        // (the controllers' wait is for the person, not for a work)
        if self.job.as_ref().is_some_and(|j| j.0 != Job::Pads) && !self.unplugged && !self.away {
            self.course.tick(dt);
            self.show_course();
        }
        if let Some(bar) = &self.updating {
            let v = {
                let mut c = bar.lock().unwrap();
                c.tick(dt);
                c.value()
            };
            let ui = self.ui();
            let a = ui.global::<App>();
            a.set_job_value(v as f32);
            a.set_job_detail(percent(v).into());
        }
    }

    /// The engine's side of the job that was just started: what happens there comes back here.
    fn work(&mut self, serial: String) -> Work {
        let stop = self.job.as_ref().map(|j| j.1.clone()).unwrap_or_default();
        let mine = stop.clone();
        let tell: Tell = Arc::new(move |e| {
            if mine.check().is_err() && !matches!(e, Event::Led(_)) {
                return; // what a work that was told to stop still says is not the next one's
            }
            // progress and the LED come many times a second: only the last of them matters
            static LED: Mutex<Option<Option<[u8; 3]>>> = Mutex::new(None);
            static LAST: Mutex<Option<Event>> = Mutex::new(None);
            match e {
                Event::Led(c) => {
                    if LED.lock().unwrap().replace(c).is_none() {
                        post(|s| {
                            let c = LED.lock().unwrap().take().flatten();
                            s.led(c);
                        });
                    }
                }
                Event::Progress(..) => {
                    if LAST.lock().unwrap().replace(e).is_none() {
                        post(|s| {
                            if let Some(e) = LAST.lock().unwrap().take() {
                                s.event(e);
                            }
                        });
                    }
                }
                e => post(move |s| s.event(e)),
            }
        });
        self.job_who = serial.clone();
        Work { serial, channel: self.installs(), logs: true, tell, stop }
    }

    fn led(&self, c: Option<[u8; 3]>) {
        let ui = self.ui();
        let a = ui.global::<App>();
        a.set_led_live(c.is_some() && !STILL.load(Ordering::Relaxed)); // (its colours pulse)
        if let Some(c) = c {
            led_colours(&a, c);
        }
    }

    fn event(&mut self, e: Event) {
        if self.job.is_none() {
            return;
        }
        match &e {
            Event::Lost(lost) => return self.lost(*lost),
            Event::Away(away) => {
                self.away = *away;
                self.ui().global::<App>().set_backup_away(*away);
                if *away {
                    notify(&t("backup-away"), &t("backup-away-wait"));
                }
                return;
            }
            Event::Asks(asks) => {
                self.ui().global::<App>().set_meta_asks(*asks);
                // (the pages of Meta's update and of the controllers say it themselves)
                if !matches!(self.job, Some((Job::Meta | Job::Pads, _))) {
                    self.lost(*asks);
                }
                return;
            }
            Event::Pads(p) => {
                let p = p.clone();
                if let Some(v) = &mut self.facts.meta {
                    v.pads = p.clone();
                }
                return self.show_pads(&p);
            }
            Event::Headset(s) => self.job_who = s.clone(),
            Event::Kept(p) => {
                // (whatever comes next: it is not made twice)
                self.settings.backed_up(&self.job_who.clone(), p.clone());
                settings::save(&self.settings);
                self.ui().global::<App>().set_keep_first(false);
                self.kept = Some(p.clone());
                self.note("the backup of SteamOS is made and checked".into());
                return;
            }
            Event::Saves(p) => {
                match self.job {
                    Some((Job::Backup | Job::Install, _)) => {
                        self.saves = Some(p.clone());
                        self.show_saves();
                    }
                    Some((Job::Horizon, _)) => (self.saves, self.kept) = (Some(p.clone()), Some(p.clone())),
                    _ => self.kept = Some(p.clone()),
                }
                if matches!(self.job, Some((Job::Install, _))) {
                    self.remember();
                }
                return;
            }
            Event::Log(l) => {
                if let Some(t) = work::task(l) {
                    self.task = t.into();
                }
                self.note(l.clone());
            }
            Event::Start(n) => {
                self.task.clear();
                self.note(en(&step_key(n), &[]));
            }
            Event::Done(n) => self.note(en("line-done", &[&en(&step_key(n), &[])])),
            _ => {}
        }
        let before = self.course.at;
        self.course.event(&e);
        if let (Some((Job::Install, _)), true) = (&self.job, before != self.course.at || matches!(e, Event::Start(_))) {
            self.remember();
        }
        self.show_course();
    }

    fn remember(&self) {
        let old = settings::running().unwrap_or_default();
        let r = Running {
            serial: self.job_who.clone(),
            test: self.settings.test_versions,
            dev: self.dev,
            step: self.course.step().into(),
            percent: (self.course.value() * 100.0) as u32,
            backup: self.backup.clone(),
            saves: self.saves.clone(),
            begun: false, // (what the engine said of it stays)
            version_known: self.facts.meta.is_some(),
            beside: old.beside,
            size: old.size,
            replace: old.replace,
        };
        settings::set_running(Some(&r));
    }

    fn remember_as(&self, beside: bool, size: f64, replace: bool) {
        let r = Running {
            serial: self.job_who.clone(),
            test: self.settings.test_versions,
            dev: self.dev,
            step: self.course.step().into(),
            percent: (self.course.value() * 100.0) as u32,
            backup: self.backup.clone(),
            saves: self.saves.clone(),
            begun: false,
            version_known: self.facts.meta.is_some(),
            beside,
            size,
            replace,
        };
        settings::set_running(Some(&r));
    }

    fn note(&mut self, l: String) {
        logs::line(&l);
        self.log.push(logs::Stamp(self.since).line(&l));
        if self.log.len() > 400 {
            self.log.drain(..100);
        }
        // A whole layout of the text for each line stops the window's moves: packages come a hundred a second (2026-12-23).
        if !self.log_due && self.ui().global::<App>().get_details_open() {
            self.log_due = true;
            slint::Timer::single_shot(Duration::from_millis(200), || {
                with(|s| s.show_log());
            });
        }
    }

    fn show_log(&mut self) {
        self.log_due = false;
        let ui = self.ui();
        let a = ui.global::<App>();
        // somebody reads further up: the text waits for them to come back to its end, where it goes on
        if a.get_details_open() && !a.get_log_follows() {
            return;
        }
        a.set_log(if a.get_details_open() { self.log.join("\n").into() } else { "".into() });
    }

    fn show_course(&mut self) {
        let ui = self.ui();
        let a = ui.global::<App>();
        let c = &self.course;
        let new = parts(c, self.job.is_some() && !self.unplugged);
        if new.len() != slint::Model::row_count(&*self.parts) {
            self.parts.set_vec(new);
        } else {
            for (i, p) in new.into_iter().enumerate() {
                if slint::Model::row_data(&*self.parts, i).as_ref() != Some(&p) {
                    slint::Model::set_row_data(&*self.parts, i, p);
                }
            }
        }
        a.set_value(c.value() as f32);
        a.set_percent(percent(c.value()).into());
        a.set_remains(if c.ended { "".into() } else { remains(c.left(self.since.elapsed().as_secs_f64())).into() });
        a.set_step_name(step_name(c.step()).into());
        let long = if c.long() && self.job.is_some() && !self.unplugged { t("takes-long") } else { String::new() };
        a.set_step_more([self.task.as_str(), &long].into_iter().filter(|s| !s.is_empty()).collect::<Vec<_>>().join(" · ").into());
        // seconds of a wait and percents of a battery are no sizes
        let sized = c.total > 1_000_000;
        a.set_step_detail(if sized { tf("of", &[&bytes(c.done), &bytes(c.total)]) } else { String::new() }.into());
        self.cable();
        self.bars();
    }

    /// What goes through the cable, twice a second.
    fn cable(&mut self) {
        let (out, back) = (engine::agent::CABLE.out.load(Ordering::Relaxed), engine::agent::CABLE.back.load(Ordering::Relaxed));
        let dt = self.meter.2.elapsed().as_secs_f64();
        if dt >= 0.5 {
            let smooth = |old: f64, new: f64| if new == 0.0 && old < 2e3 { 0.0 } else { old * 0.5 + new * 0.5 };
            self.meter =
                (out, back, Instant::now(), smooth(self.meter.3, (out - self.meter.0) as f64 / dt), smooth(self.meter.4, (back - self.meter.1) as f64 / dt));
        }
        let (o, b) = (self.meter.3, self.meter.4);
        let ui = self.ui();
        let a = ui.global::<App>();
        a.set_usb_out(lang::rate(o).into());
        a.set_usb_in(lang::rate(b).into());
        a.set_usb_out_on(o >= flow::QUIET);
        a.set_usb_in_on(b >= flow::QUIET);
        self.dots();
        if o > 1e5 && self.course.total > 1_000_000 && !self.course.ended && self.page == Page::Installing {
            let d = tf("of", &[&bytes(self.course.done), &bytes(self.course.total)]);
            a.set_step_detail(format!("{d} · {}", lang::rate(o)).into());
        }
    }

    /// The page shows the cable: the installer runs on the headset for this work, and what goes to it and comes back is counted. The
    /// games' saves alone go by ssh or adb, where nothing counts: a cable at rest there would be untrue.
    fn by_cable(&self) -> bool {
        match self.page {
            Page::Installing => true,
            Page::BackingUp => !self.ui().global::<App>().get_saves_only(),
            Page::Operation => matches!(self.job, Some((Job::Repair | Job::Rollback | Job::Horizon | Job::Keep | Job::Restore, _))),
            _ => false,
        }
    }

    /// The cable's dots leave and arrive. Nothing runs for them on another page, nor when nothing goes through.
    fn dots(&mut self) {
        let shown = self.by_cable() && !STILL.load(Ordering::Relaxed);
        let now = self.opened.elapsed().as_secs_f64();
        let mut next: Option<f64> = None;
        for ((flow, model), rate) in self.dots.iter_mut().zip([self.meter.3, self.meter.4]) {
            let rate = if shown { rate } else { 0.0 };
            let (arrived, new) = flow.step(now, rate);
            for _ in 0..arrived {
                model.remove(0);
            }
            if let Some(takes) = new {
                model.push((takes * 1e3) as i64);
            }
            next = [next, flow.next(rate)].into_iter().flatten().reduce(f64::min);
        }
        match next {
            Some(t) => self.dots_next.start(slint::TimerMode::SingleShot, Duration::from_secs_f64((t - now).clamp(0.005, 5.0)), || {
                with(|s| s.dots());
            }),
            None => self.dots_next.stop(),
        }
    }

    fn lost(&mut self, lost: bool) {
        let job = self.job.as_ref().map(|j| j.0);
        if job == Some(Job::Pads) {
            return self.ui().global::<App>().set_meta_unplugged(lost); // (its page says it, and stays)
        }
        self.unplugged = lost;
        self.show_course();
        if lost {
            if self.ui().global::<App>().get_meta_asks() {
                self.note(en("connect-2", &[]));
                notify(&t("connect-2"), &t("connect-2-text"));
                return self.stopped(StopKind::Unplugged, String::new(), t("connect-2-text"));
            }
            self.note(en("unplugged", &[]));
            notify(&t("unplugged"), &t("note-unplugged"));
            match job {
                Some(Job::Backup) => self.backup_stopped(true, t("backup-unplugged"), t("backup-unplugged-help")),
                Some(Job::Meta) => self.meta_stopped(true, t("unplugged"), t("meta-unplugged-help")),
                Some(Job::Keep) => self.stopped(StopKind::Unplugged, String::new(), t("backup-unplugged-help")),
                _ => self.stopped(StopKind::Unplugged, String::new(), t("unplugged-help")),
            }
        } else {
            let back = match job {
                Some(Job::Backup) => Page::BackingUp,
                Some(Job::Meta) => Page::MetaUpdating,
                Some(Job::Install) => Page::Installing,
                _ => Page::Operation,
            };
            self.turn(back, 0);
        }
    }

    fn stopped(&mut self, kind: StopKind, why: String, help: String) {
        let ui = self.ui();
        let a = ui.global::<App>();
        a.set_stop(kind);
        a.set_stop_why(why.into());
        a.set_stop_help(help.into());
        a.set_remains("".into());
        self.turn(Page::Stopped, 0);
    }

    /// To an installation, from its beginning.
    fn set_out(&mut self) {
        self.forgotten.clear();
        self.again = false;
        self.pick = None;
        self.backup = None;
        self.saves = None;
        self.show_saves();
        self.show_backup();
        self.turn(Page::Connect, 1);
        self.connect();
    }

    fn install(&mut self) {
        if self.job.is_some() {
            return;
        }
        let serial = self.pick.as_ref().map(|d| d.serial.clone()).unwrap_or_default();
        // (one that is gone on with, whose SteamOS may be the new one already, takes nothing from it any more)
        let first = self.again && self.wants_saves() && !settings::running().is_some_and(|r| r.begun);
        let ui = self.ui();
        let a = ui.global::<App>();
        a.set_saves_back("".into());
        let (own, saves) = (self.saves_sum.map_or(5.0, |s| s.seconds()), self.saves.clone());
        let mut steps = work::INSTALL.to_vec();
        if first {
            steps.insert(0, ("saves", own));
        }
        if first || saves.is_some() {
            steps.push(("saves", own));
        }
        let ui0 = self.ui();
        let a_ui = ui0.global::<App>();
        let replace = self.change_from.take().is_some();
        let beside = !replace && a_ui.get_install_type() == 1 && a_ui.get_can_beside();
        let size = self.chosen_size();
        let (kind, size, replace) = if replace { (work::InstallType::Whole, 24.0, true) } else if beside { (work::InstallType::Beside, size, false) } else { (work::InstallType::Whole, 24.0, false) };
        // A resume (the app was closed and started again mid-install) goes on with what was chosen then,
        // not with what the page shows now, when the saved Running says beside or replace: the wrong kind
        // would erase Horizon OS (a whole install with replace) or make a beside one from nothing. begun
        // is the normal state of one in progress (settings::begun sets it when the agent takes the order),
        // so it says nothing here and is not asked; a leftover Running is exactly an unfinished install.
        // A saved *whole* resume has no kind stored and takes the page's current toggle. A deliberate
        // layout change (change_from) has the user's fresh yes and wins. The CLI resume does the same.
        let (kind, size, replace) = match settings::running() {
            Some(r) if !replace && (r.beside || r.replace) => {
                (if r.beside { work::InstallType::Beside } else { work::InstallType::Whole }, r.size, r.replace)
            }
            _ => (kind, size, replace),
        };
        a_ui.set_replacing_dual(replace);
        self.start(Job::Install, &steps);
        self.installed_kind = Some(kind);
        let (folder, version) = (self.settings.backups.clone(), self.settings.known().map(|k| k.version.clone()).unwrap_or_default());
        let work = self.work(serial);
        if kind == work::InstallType::Beside {
            self.remember_as(true, size, false);
        } else {
            self.remember_as(false, 24.0, replace);
        }
        self.cover(covers::steam);
        self.turn(Page::Installing, 1);
        std::thread::spawn(move || {
            let _awake = sys::keep_awake();
            let kept = if first && kind == work::InstallType::Whole { some(work.keep_saves(System::SteamOS, &version, &folder)) } else { Ok(saves) };
            let r = kept.and_then(|saves| {
                work.install_as(kind, size, replace)?;
                // Beside keeps Horizon OS's data: the saves stay on the PC for a whole-device install (or
                // the headset's page) to put back. Say so (Fault::Told: shown in the user's language,
                // logged in English), instead of dropping them silently.
                if kind != work::InstallType::Whole && saves.is_some() {
                    return Ok(Some(Err(engine::Fault::Told("saves-beside", Vec::new()))));
                }
                Ok(saves.filter(|_| kind == work::InstallType::Whole).map(|p| work.give_saves(&p)))
            });
            post(move |s| s.installed(r));
        });
    }

    /// `r`: what came of the saves, when there were some to put on it.
    fn installed(&mut self, r: engine::Res<Option<engine::Res<Back>>>) {
        self.job = None;
        match r {
            Ok(put) => {
                // (SteamOS is on it all the same: they are put there another time, from the headset's page)
                let ui = self.ui();
                let a = ui.global::<App>();
                // saves-beside (the saves stay on the PC by design on a beside install) is a note, not a
                // failure: only a real fault gets the warn tint.
                let beside_note = matches!(&put, Some(Err(engine::Fault::Told("saves-beside", _))));
                a.set_saves_failed(matches!(&put, Some(Err(e)) if !beside_note));
                if let Some(put) = put {
                    let said = put.as_ref().map(back_text).unwrap_or_else(|e| match e {
                        engine::Fault::Told("saves-beside", _) => t("saves-beside"),
                        e => tf("saves-failed", &[&e.to_string()]),
                    });
                    if let Err(e) = &put
                        && !matches!(e, engine::Fault::Told("saves-beside", _))
                    {
                        logs::line(&format!("the saves were not put back: {}", e.english()));
                    }
                    a.set_saves_back(said.into());
                }
                self.saves = None;
                self.show_saves();
                self.course.end();
                self.show_course();
                settings::set_running(None);
                let who = self.job_who.clone();
                // the layout the install just made is known now (beside: "file"); without it change_type
                // refuses until the headset is seen again. Recorded for every beside install, not only
                // when the saves note fired (N2).
                let layout = if self.installed_kind == Some(work::InstallType::Beside) { "file" } else { "" };
                self.settings.saw(Known { serial: who.clone(), storage: self.facts.storage, seen: work::now(), layout: layout.into(), ..Default::default() });
                self.settings.chosen = who.clone();
                if let Some(b) = &self.backup {
                    self.settings.backed_up(&who, b.clone());
                }
                settings::save(&self.settings);
                self.known = None;
                notify(&t("done"), &t("note-done"));
                self.turn(Page::Done, 1);
            }
            // the installer found an old Horizon OS that Android could not tell of: the update is offered now, nothing was erased
            Err(Fault::Told("meta-old", v)) if v.len() == 3 => {
                self.note(format!("Horizon OS {} is on the headset: its update comes first", v[0]));
                settings::set_running(None);
                self.facts.meta = Versions::told(&v[1], &v[2]);
                self.show_meta();
                notify(&t("meta-first"), &t("meta-first-text"));
                self.turn(Page::MetaOffer, 1);
            }
            Err(e) => {
                let step = step_name(self.course.step());
                self.note(en("line-stopped", &[&en(&step_key(self.course.step()), &[])]));
                self.note(e.english());
                let (why, help, note) = match &e {
                    Fault::Net(_) => (tf("stopped-net", &[&step]), t("stopped-net-help"), t("note-net")),
                    e => (e.to_string(), t("stopped-help"), t("note-stopped")),
                };
                notify(&t("stopped"), &note);
                self.show_course();
                self.stopped(StopKind::Failed, why, help);
            }
        }
        self.bars();
    }

    // --- repair, the version before, Horizon OS ------------------------------------------------------------------------------------

    /// `backup`: what is put back; for the way back to Horizon OS, None is as new.
    fn operate(&mut self, job: Job, backup: Option<PathBuf>) {
        if self.job.is_some() {
            return;
        }
        let ui = self.ui();
        let a = ui.global::<App>();
        let first = job == Job::Horizon && a.get_keep_first() && a.get_headset() != Headset::Horizon;
        let folder = (job == Job::Keep || first).then(|| self.settings.backups.clone());
        let mut steps: Vec<(&str, f64)> = match (job, &backup) {
            (Job::Horizon | Job::Restore, Some(b)) => engine::backup::steps(b),
            (Job::Keep, _) => backup::keep_steps(self.steamos_size()).into_iter().chain([("steamos", 45.0)]).collect(),
            (Job::Horizon, None) => vec![("files", 10.0), ("boot", 20.0), ("stock", 75.0), ("restart", 20.0)],
            (Job::Rollback, _) => work::ROLLBACK.to_vec(),
            _ => work::REPAIR.to_vec(),
        };
        if first {
            steps.splice(..2, backup::keep_steps(self.steamos_size()));
        }
        // the games' saves that Encore has, before everything else: SteamOS has to run for it
        let saves = job == Job::Horizon && self.on() && self.wants_saves();
        let own = ("saves", self.saves_sum.map_or(5.0, |s| s.seconds()));
        match job {
            Job::SavesKeep | Job::SavesPut => steps = vec![own],
            _ if saves => steps.insert(0, own),
            _ => {}
        }
        let system = self.runs_games().unwrap_or(System::SteamOS);
        let quest = self.quest().cloned();
        let version = self.settings.known().map(|k| k.version.clone()).unwrap_or_default();
        let all = self.settings.backups.clone();
        self.start(job, &steps);
        self.kept = None;
        a.set_operation_why("".into());
        a.set_operation_cancels(matches!(job, Job::Keep | Job::SavesKeep));
        a.set_operation_folder(false);
        let title = match job {
            Job::Repair => "repairing",
            Job::Rollback => "rolling-back",
            Job::Keep => "keeping-steamos",
            Job::Restore => "restoring-steamos",
            Job::SavesKeep => "saves-keeping",
            Job::SavesPut => "saves-putting",
            _ => "going-horizon",
        };
        a.set_operation_title(t(title).into());
        a.set_operation_done(false);
        self.turn(Page::Operation, 1);
        let work = self.work(if job == Job::Restore { self.restores() } else { self.who() });
        let kept = backup.is_some();
        std::thread::spawn(move || {
            let _awake = sys::keep_awake();
            if job == Job::SavesPut {
                let r = work.put_saves(&backup.unwrap_or_default(), system, &all);
                return post(move |s| match r {
                    Ok(b) => {
                        s.kept = b.replaced.clone();
                        s.ui().global::<App>().set_operation_end(back_text(&b).into());
                        s.operated(job, false, Ok(()));
                    }
                    Err(e) => s.operated(job, false, Err(e)),
                });
            }
            if job == Job::SavesKeep {
                let version = match quest.filter(|_| system == System::Horizon) {
                    Some(d) => meta::versions(&d).map(|v| v.name).unwrap_or_default(),
                    None => version,
                };
                let r = work.keep_saves(system, &version, &all).map(|_| ());
                return post(move |s| s.operated(job, false, r));
            }
            if saves && let Err(e) = some(work.keep_saves(System::SteamOS, &version, &all)) {
                return post(move |s| s.operated(job, kept, Err(e)));
            }
            let r = match (job, backup) {
                (Job::Repair, _) => work.repair(),
                (Job::Rollback, _) => work.rollback(),
                (Job::Keep, _) => work.back_up(&folder.unwrap_or_default()).map(|_| ()),
                (Job::Restore, Some(b)) => work.restore(&b, System::SteamOS, None),
                (_, Some(b)) => work.restore(&b, System::Horizon, folder.as_deref()),
                _ => work.stock(folder.as_deref()),
            };
            post(move |s| s.operated(job, kept, r));
        });
    }

    fn operated(&mut self, job: Job, kept: bool, r: engine::Res<()>) {
        self.job = None;
        let ui = self.ui();
        let a = ui.global::<App>();
        match r {
            Ok(()) => {
                self.course.end();
                let (title, end, button) = match job {
                    Job::Repair => ("repaired", "repaired-end", "to-headset"),
                    Job::Rollback => ("rolled-back", "repaired-end", "to-headset"),
                    Job::Keep => ("steamos-kept", "", "to-headset"),
                    Job::Restore => ("steamos-restored", "steamos-restored-end", "to-headset"),
                    Job::SavesKeep => ("saves-kept", "", "to-headset"),
                    Job::SavesPut => ("saves-back", "", "to-headset"),
                    _ if kept => ("horizon-back", "horizon-back-end", "finish"),
                    _ => ("horizon-back", "horizon-new-end", "finish"),
                };
                a.set_operation_title(t(title).into());
                let end = match &self.kept {
                    // (of the file: its name and size)
                    Some(p) if job == Job::Keep => told(p, ""),
                    Some(p) if job == Job::SavesKeep => saves::first_line(p).map_or(String::new(), |h| h.told()),
                    _ if job == Job::SavesPut => a.get_operation_end().into(),
                    _ if job == Job::Horizon && self.saves.take().is_some() => format!("{}\n{}", t(end), t("saves-later")),
                    _ => t(end),
                };
                a.set_operation_end(end.clone().into());
                a.set_operation_folder(self.kept.is_some() && job != Job::Restore);
                a.set_operation_button(t(button).into());
                a.set_operation_done(true);
                if matches!(job, Job::Horizon | Job::Restore) {
                    settings::whole(&self.job_who);
                }
                if job == Job::Horizon {
                    self.settings.left(&self.job_who);
                    settings::save(&self.settings);
                    self.known = None;
                }
                if job == Job::Restore {
                    let storage = self.settings.headsets.iter().find(|k| k.serial == self.job_who).map_or(self.facts.storage, |k| k.storage);
                    self.settings.saw(Known { serial: self.job_who.clone(), storage, seen: work::now(), ..Default::default() });
                    self.settings.chosen = self.job_who.clone();
                    settings::save(&self.settings);
                    (self.known, self.asked, self.restore_from) = (None, None, Page::Headset);
                }
                notify(&t(title), &end);
                self.turn(Page::Operation, 0);
            }
            Err(e) => {
                logs::line(&format!("{job:?}: {}", e.english()));
                let why = match &e {
                    Fault::Cancelled => String::new(),
                    Fault::Room(n) => tf("backup-full-help", &[&bytes(*n)]),
                    e => e.to_string(),
                };
                let to = match job {
                    Job::Horizon => Page::Horizon,
                    Job::Restore => Page::Restore,
                    Job::Keep => Page::Keep,
                    Job::SavesKeep => Page::Headset,
                    Job::SavesPut => Page::Saves,
                    _ => Page::Help,
                };
                if e == Fault::Cancelled {
                    // (the work was stopped wherever it was: a headset that waits in the installer goes back to SteamOS)
                    let who = self.job_who.clone();
                    std::thread::spawn(move || work::leave(&who));
                } else if matches!(to, Page::Help | Page::Headset) {
                    self.flash(tf("op-stopped", &[&why]));
                }
                // (a line that goes after three seconds is not seen by who comes back after ten minutes)
                a.set_operation_why(match job {
                    _ if why.is_empty() => why,
                    Job::Keep => why,
                    _ => tf("op-stopped", &[&why]),
                }.into());
                self.turn(to, -1);
            }
        }
        self.bars();
    }

    // --- the headset that runs SteamOS ------------------------------------------------------------------------------------------------

    /// Who runs SteamOS there, and how it is: one that the app does not know yet joins the list.
    fn ask(&mut self) {
        let on = self.seen.steamos == headset::Link::On;
        // its battery and storage, now and then: each look is a short ssh command there
        if on && !self.asking && self.asked.is_none_or(|a| a.elapsed() > headset::look_again(self.known.as_ref())) {
            self.asked = Some(Instant::now());
            self.asking = true;
            std::thread::spawn(|| {
                let r = headset::state();
                let built = web::pack().map(|p| p.name);
                post(move |s| {
                    s.asking = false;
                    s.built = built;
                });
                post(move |s| match r {
                    Ok(k) => s.told(k),
                    Err(e) => logs::line(&format!("state: {}", e.english())),
                });
            });
        }
    }

    fn told(&mut self, k: headset::State) {
        if self.seen.steamos != headset::Link::On {
            return; // it left meanwhile
        }
        let before = self.plugged();
        self.at = Some(k.serial.clone());
        if self.forgotten.contains(&k.serial) {
            return;
        }
        let known = Known {
            serial: k.serial.clone(),
            storage: scan::model(k.size),
            battery: k.battery,
            used: k.used,
            swap: k.swap,
            version: name(&k.release, &k.version),
            seen: work::now(),
            layout: k.layout.clone(),
        };
        self.follow(&before);
        let there = self.plugged();
        let opens = joins(&mut self.settings, known, &there, self.page, self.job.is_some());
        settings::save(&self.settings);
        if self.settings.chosen == k.serial {
            self.known = Some(k);
            self.look_for_release();
        }
        if opens {
            self.arrive();
        }
        self.show_headset();
    }

    fn headset(&mut self) {
        self.ask();
        self.look_for_release();
        self.show_headset();
    }

    /// What is out, asked of GitHub again when the answer is old.
    fn look_for_release(&mut self) {
        let c = self.channel();
        let version = self.known.as_ref().map(|k| k.version.clone()).unwrap_or_default();
        if !old(&mut self.release_for, c, &version, Instant::now()) {
            return;
        }
        let at = Instant::now();
        if self.release_for.replace(Asked { channel: c, at, version }).is_some_and(|a| a.channel != c || a.at.elapsed() < HOUR) {
            self.release = None; // (another channel, or another version on the headset, which may be later than the one known)
        }
        std::thread::spawn(move || {
            let r = web::release(c);
            post(move |s| {
                if s.release_for.as_ref().is_some_and(|a| a.at == at) {
                    s.release = r.ok();
                    s.show_headset();
                }
            });
        });
    }

    fn show_headset(&self) {
        let ui = self.ui();
        let a = ui.global::<App>();
        let quest = self.quest();
        let last = self.settings.known().cloned();
        let k = self.known.clone().unwrap_or_default();
        let on = self.on();
        let link = if self.seen.steamos == headset::Link::On && !on { headset::Link::Nothing } else { self.seen.steamos };
        let mode = match (link, quest.map(|d| d.mode)) {
            (headset::Link::On, _) if k.asleep => Headset::Asleep,
            (headset::Link::On, _) if !k.failed.is_empty() => Headset::Reverted,
            (headset::Link::On, _) => Headset::Usb,
            (headset::Link::Starting, _) => Headset::Other,
            (_, None) if self.restarting.is_some_and(|a| a.elapsed() < Duration::from_secs(120)) => Headset::Other,
            (_, Some(scan::Mode::Bootloader)) => Headset::Bootloader,
            // (left there by a work that did not end)
            (_, None) if self.in_installer() => Headset::Bootloader,
            (_, Some(_)) => Headset::Horizon,
            _ => Headset::Away,
        };
        a.set_headset(mode);
        a.set_can_saves(self.runs_games().is_some());
        a.set_can_keep(!matches!(mode, Headset::Away | Headset::Horizon));
        if matches!(self.page, Page::Keep | Page::Horizon) && self.known.as_ref().map(|k| k.used) != self.shown_used.replace(self.known.as_ref().map(|k| k.used)) {
            self.show_keep();
        }
        let (state, message) = match mode {
            Headset::Usb => ("state-usb", k.pads_message()),
            Headset::Reverted => ("state-usb", tf("reverted-help", &[&name("", &k.failed), &name(&k.release, &k.version)])),
            Headset::Asleep => ("state-asleep", t("asleep-help")),
            Headset::Bootloader => (if self.in_installer() { "state-installer" } else { "state-bootloader" }, t("bootloader-help")),
            Headset::Horizon => ("state-horizon", t("horizon-help")),
            Headset::Other => ("state-starting", String::new()),
            _ => ("state-away", last.as_ref().filter(|l| l.seen > 0).map_or(t("away-help"), |l| tf("away-seen", &[&sys::local_time(l.seen)]))),
        };
        a.set_headset_state(t(state).into());
        a.set_message(message.into());
        let storage = quest.map(|d| d.storage).filter(|s| *s > 0).or(last.as_ref().map(|l| l.storage)).unwrap_or(0);
        let gb = |n: u32| format!("{n} {}", t("unit-gb"));
        a.set_model(if storage > 0 { gb(storage) } else { String::new() }.into());
        let show = last.filter(|_| mode != Headset::Horizon);
        a.set_battery(
            show.as_ref()
                .filter(|l| l.battery > 0)
                .map_or(String::new(), |l| if on && k.charging { tf("charging", &[&l.battery.to_string()]) } else { format!("{} %", l.battery) })
                .into(),
        );
        a.set_battery_value(show.as_ref().map_or(0.0, |l| l.battery as f32 / 100.0));
        a.set_storage(show.as_ref().filter(|l| l.used > 0).map_or(String::new(), |l| tf("of", &[&bytes(l.used), &gb(l.storage)])).into());
        a.set_storage_value(show.as_ref().map_or(0.0, |l| l.used as f32 / (l.storage.max(1) as f32 * 1e9)));
        a.set_system(
            match (&show, mode) {
                (_, Headset::Horizon) => t("not-installed"),
                (Some(l), _) if !l.version.is_empty() => tf("version", &[&l.version]),
                _ => String::new(),
            }
            .into(),
        );
        let layout = show.as_ref().map(|l| l.layout.as_str()).filter(|l| !l.is_empty()).unwrap_or(self.facts.layout.as_str());
        a.set_layout(
            match layout {
                "file" if matches!(mode, Headset::Usb | Headset::Horizon) => t("layout-file"),
                "whole" if mode == Headset::Usb => t("layout-whole"),
                _ => String::new(),
            }
            .into(),
        );
        a.set_dual_boot(layout == "file" && matches!(mode, Headset::Usb | Headset::Horizon));
        // what is newer than what it has
        let next = self.release.as_ref().filter(|r| on && !k.version.is_empty() && web::offers(r, &k.release, &k.version));
        a.set_system_next(next.map_or(String::new(), |r| tf("version-next", &[&r.name()])).into());
        // (not the one it runs already)
        let built = self.built.as_ref().filter(|b| on && !runs(&k.version, b));
        a.set_built(built.map_or(String::new(), |b| format!("{} {b}", t("channel-dev"))).into());
        a.set_update_built(self.of_built);
        if self.of_built && self.page == Page::Update {
            a.set_update_title(format!("SteamOS {}", self.next_name()).into());
            a.set_update_news("".into());
        } else if let Some(r) = &self.release {
            let title = if self.page == Page::Update {
                if r.title.is_empty() || r.tag == "test" { format!("SteamOS {}", r.name()) } else { r.title.clone() }
            } else {
                tf("version-out", &[&r.name()])
            };
            a.set_update_title(title.into());
            a.set_update_news(r.news.clone().into());
        }
        if a.get_update_state() == 0 {
            a.set_update_back(tf("update-keeps", &[&name(&k.release, &k.version)]).into());
        }
        let previous = if k.previous.is_empty() { String::new() } else { name(&k.previous_release, &k.previous) };
        a.set_previous(if quest.is_some_and(|d| d.mode == scan::Mode::Bootloader) && previous.is_empty() { "…".into() } else { previous.clone() }.into());
        self.show_list();
        let strings = ui.global::<T>();
        strings.set_rollback_effect(tf("rollback-effect", &[&previous]).into());
        strings.set_rollback_do(if previous.is_empty() { t("rollback") } else { tf("rollback-do", &[&previous]) }.into());
    }

    /// Every headset of the list, then those without SteamOS that are plugged in: (its number, what is known of it).
    fn all(&self) -> Vec<(String, Option<Known>)> {
        let listed = self.settings.headsets.iter().map(|k| (k.serial.clone(), Some(k.clone())));
        let there = self.plugged();
        // (one whose number is not known yet may be one of the list)
        let more = there.into_iter().filter(|s| !s.is_empty() && !self.settings.lists(s) && !self.forgotten.contains(s)).map(|s| (s, None));
        listed.chain(more).collect()
    }

    fn show_list(&self) {
        let ui = self.ui();
        let a = ui.global::<App>();
        let all = self.all();
        a.set_several(all.len() > 1);
        a.set_any_headset(!self.settings.headsets.is_empty());
        let chosen = self.settings.chosen.clone();
        let serial = if all.len() > 1 { chosen.clone() } else { String::new() };
        a.set_serial_end(end_of(&serial).into());
        a.set_serial(serial.into());
        let about = [if chosen.is_empty() { String::new() } else { tf("serial-number", &[&chosen]) }, self.backup_days.get(&chosen).cloned().unwrap_or_default()];
        a.set_about(about.iter().filter(|p| !p.is_empty()).map(|p| capital(p)).collect::<Vec<_>>().join(" · ").into());
        let count = |n: Option<usize>| n.map_or(String::new(), |n| n.to_string());
        a.set_backup_count(count(self.backup_counts.get(&chosen).copied()).into());
        a.set_saves_count(count(self.saves_count).into());
        let rows = all.iter().map(|(serial, known)| {
            let device = self.seen.devices.iter().find(|d| d.serial == *serial);
            let (state, there) = match device.map(|d| d.mode) {
                _ if self.at.as_ref() == Some(serial) => ("state-usb", true),
                _ if self.seen.installer && self.seen.installer_serial == *serial => ("state-installer", true),
                Some(scan::Mode::Bootloader) => ("state-bootloader", true),
                Some(_) => ("state-horizon", true),
                None => ("state-away", false),
            };
            Row { serial: serial.into(), end: end_of(serial).into(), state: t(state).into(), there, shown: *serial == chosen, listed: known.is_some() }
        });
        let rows: Vec<Row> = rows.collect();
        // (only what changed, in its place: made again each second, a tab would lose the click that is on it, and the strip its place)
        let shown = a.get_headsets();
        if shown.row_count() != rows.len() {
            return a.set_headsets(model(rows));
        }
        for (i, row) in rows.into_iter().enumerate() {
            if shown.row_data(i).as_ref() != Some(&row) {
                shown.set_row_data(i, row);
            }
        }
    }

    /// The last backup of each headset, for its page.
    fn look_at_backups(&mut self) {
        let all: Vec<_> = self.all().into_iter().map(|(s, _)| (self.settings.backups_of(&s), s)).filter(|(_, s)| !s.is_empty()).collect();
        let folder = self.settings.backups.clone();
        std::thread::spawn(move || {
            let (mut days, mut counts) = (HashMap::new(), HashMap::new());
            for (last, s) in all {
                let its = backup::all(s.clone(), folder.clone(), last, None);
                counts.insert(s.clone(), its.iter().filter(|b| b.0.system == System::SteamOS).count());
                if let Some((h, _)) = its.first() {
                    days.insert(s, last_backup(h));
                }
            }
            let saves = saves::all(&folder).len();
            post(move |s| {
                (s.backup_days, s.backup_counts, s.saves_count) = (days, counts, Some(saves));
                s.show_list();
            });
        });
    }

    /// Off the list. The last one: the app is as it was at its first start.
    fn forget(&mut self, serial: &str) {
        let ui = self.ui();
        if self.at_work() || ui.global::<App>().get_update_state() == 1 {
            return;
        }
        logs::line("a headset is taken off the list");
        self.forgotten.push(serial.into());
        let last = self.settings.forget(serial);
        settings::save(&self.settings);
        (self.known, self.asked, self.restarting, self.picked_backup) = (None, None, None, None);
        ui.global::<App>().set_update_state(0);
        self.show_headset();
        if last {
            (self.pick, self.backup, self.again) = (None, None, false);
            if !STILL.load(Ordering::Relaxed) {
                intro(&ui);
            }
            self.turn(Page::Welcome, 0);
        }
    }

    /// What the page Update puts on the headset, as people call it.
    fn next_name(&self) -> String {
        match &self.built {
            Some(b) if self.of_built => format!("{} {b}", t("channel-dev")),
            _ => self.release.as_ref().map(|r| r.name()).unwrap_or_default(),
        }
    }

    fn do_update(&mut self) {
        let ui = self.ui();
        let a = ui.global::<App>();
        a.set_update_state(1);
        a.set_job_state(t("update-get").into());
        a.set_job_value(0.0);
        a.set_job_detail("0 %".into());
        let channel = if self.of_built { web::Channel::Local } else { self.channel() };
        let name = self.next_name();
        let who = self.who();
        // until the headset says what it has to make, the bar creeps through a first twentieth of it
        let mut first = Course::new(&[("prep", 1.0), ("pkgs", 19.0)]);
        first.scale = 30.0;
        let bar = Arc::new(Mutex::new(first));
        self.updating = Some(bar.clone());
        self.creeps();
        let tell: Tell = Arc::new(move |e| {
            let mut c = bar.lock().unwrap();
            if let Event::Plan(p) = &e {
                // the components that changed, each as long as it is big; copying and checking take their share
                let sum: f64 = p.iter().map(|x| x.1).sum::<f64>().max(1.0);
                let mut s = vec![("prep".to_string(), sum * 0.1)];
                s.extend(p.iter().map(|(n, w)| (n.clone(), w.max(sum * 0.02))));
                s.push(("finish".into(), sum * 0.1));
                // (their sizes: an update of a few components takes a few minutes in all)
                let all = s.iter().map(|x| x.1).sum::<f64>();
                c.replan(s, 150.0 / all);
            }
            c.event(&e);
            let (v, step) = (c.value(), c.step().to_string());
            post(move |s| {
                let ui = s.ui();
                let a = ui.global::<App>();
                a.set_job_value(v as f32);
                a.set_job_detail(percent(v).into());
                a.set_job_state(
                    t(match step.as_str() {
                        "prep" => "update-make",
                        "finish" => "step-finish",
                        _ => "update-get",
                    })
                    .into(),
                );
            });
        });
        std::thread::spawn(move || {
            let r = headset::update(&who, channel, tell, Stop::default());
            post(move |s| {
                s.updating = None;
                let ui = s.ui();
                let a = ui.global::<App>();
                match r {
                    Ok(()) => {
                        a.set_update_state(2);
                        a.set_update_back(tf("update-next", &[&name]).into());
                    }
                    Err(e) => {
                        a.set_update_state(0);
                        s.flash(tf("update-failed", &[&e.to_string()]));
                    }
                }
            });
        });
    }

    /// Switch a dual-boot headset to a whole-device SteamOS install: this erases Horizon OS and its userdata.
    fn change_type(&mut self) {
        if !self.known.as_ref().is_some_and(|k| k.layout == "file") {
            return self.flash(t("err-change-whole"));
        }
        self.change_from = Some(1);
        self.install_type = 0;
        self.ui().global::<App>().set_install_type(0);
        self.ui().global::<App>().set_replacing_dual(true);
        self.backup = None;
        self.saves = None;
        self.show_saves();
        self.show_backup();
        self.turn(Page::Confirm, 1);
    }

    fn choices(&mut self) {
        let backup = self.picked_backup.clone().filter(|p| backup::there(p));
        let ui = self.ui();
        let a = ui.global::<App>();
        a.set_horizon_ready(true);
        let mut v = Vec::new();
        if let Some(p) = &backup {
            v.push(Choice { name: t("with-backup").into(), detail: told(p, &self.picked_title).into() });
        }
        v.push(Choice { name: t("as-new").into(), detail: "".into() });
        a.set_horizon_choices(model(v));
        a.set_horizon_index(0);
        self.picked_backup = backup;
    }

    /// The page Horizon OS opens: the last backup in the folder of the backups, or where the last one was made (it was looked for
    /// there only, and one moved to another drive was not offered, 2026-12-23).
    fn look_for_choices(&mut self) {
        self.picked_backup = None;
        self.choices();
        self.ui().global::<App>().set_horizon_ready(false);
        let serial = self.who();
        let (folder, last) = (self.settings.backups.clone(), self.settings.backups_of(&serial));
        std::thread::spawn(move || {
            let p = backup::latest(serial, folder, last, Some(System::Horizon));
            post(move |s| {
                if s.picked_backup.is_none() {
                    s.picked_title = p.as_ref().map_or(String::new(), |b| b.0.title());
                    s.picked_backup = p.map(|b| b.1);
                    s.choices();
                }
            });
        });
    }
}

/// (a test has nobody to tell)
fn notify(title: &str, text: &str) {
    if !cfg!(test) {
        sys::notify(title, text);
    }
}

/// A backup: the system it brings back, its name and size.
fn told(p: &Path, system: &str) -> String {
    let size = std::fs::metadata(p).map_or(0, |m| m.len());
    let name = p.file_stem().unwrap_or_default().to_string_lossy();
    // (its name says it already since 2026-12-24)
    let system = if system.is_empty() || name.contains(system) { String::new() } else { format!("{system}, ") };
    format!("{system}{name}, {}", bytes(size))
}

/// The saves that were kept; none to keep is no fault.
fn some(r: engine::Res<PathBuf>) -> engine::Res<Option<PathBuf>> {
    match r {
        Err(Fault::Told("saves-none-there", _)) => Ok(None),
        r => r.map(Some),
    }
}

/// Seconds: a backup of SteamOS younger than this is not offered again before it is erased.
const RECENT: u64 = 3 * 3600;

/// The same on the headset's page, where its day is enough.
fn last_backup(h: &backup::Head) -> String {
    format!("{}, {}", tf("last-backup", &[h.day()]), h.title())
}

/// The last characters of a serial number: enough to tell two headsets apart.
fn end_of(serial: &str) -> &str {
    serial.get(serial.len().saturating_sub(5)..).unwrap_or_default()
}

fn row(d: &scan::Device) -> Device {
    let serial = tf("serial-number", &[&d.serial]);
    Device {
        name: scan::title(d).into(),
        detail: if d.storage > 0 { format!("{} {}, {serial}", d.storage, t("unit-gb")) } else { serial }.into(),
        state: t(if d.is_quest() { "compatible" } else { "incompatible" }).into(),
        ok: d.is_quest(),
    }
}

/// Both controllers, as the page's lines.
pub fn pad_lines(pads: &[meta::Pad]) -> Vec<Pad> {
    words::pad_lines(pads).into_iter().map(|(name, state, ok)| Pad { name: name.into(), state: state.into(), ok }).collect()
}

/// Whether the headset's version is this commit, as short as everywhere: "3-a52196b" is a52196b.
fn runs(version: &str, commit: &str) -> bool {
    !commit.is_empty() && name("", version) == commit
}

/// The LED's colour, given to the window: one for each theme (ui/setup.slint takes the one of the theme that is on).
pub fn led_colours(a: &App, c: [u8; 3]) {
    let of = |dark| {
        let [r, g, b] = bar_colour(c, dark);
        slint::Color::from_rgb_u8(r, g, b)
    };
    a.set_led(of(true));
    a.set_led_light(of(false));
}

/// The bar's colour while the headset's LED is `c`. On the dark theme the LED's own. On the light one it could not be seen: the
/// white of the fade, the yellow and the green were as light as the page (2026-12-25). There white becomes a slate blue, so that
/// the fade still goes from grey to blue with the LED, and whatever is too light is darkened, its hue kept, until it stands
/// 3:1 from the bar's track and more from the page.
pub fn bar_colour(c: [u8; 3], dark: bool) -> [u8; 3] {
    let c = shown(c);
    if dark {
        return c;
    }
    const SLATE: [u8; 3] = [0x4d, 0x6f, 0x96];
    // (how white it is: 0 for a pure colour)
    let white = *c.iter().min().unwrap() as f32 / (*c.iter().max().unwrap()).max(1) as f32;
    let mixed: [f32; 3] = std::array::from_fn(|i| linear(c[i]) * (1.0 - white) + linear(SLATE[i]) * white);
    let less = (LIGHT_MOST / luminance(mixed)).min(1.0);
    // (rounded down: never above)
    mixed.map(|v| {
        let v = v * less;
        let s = if v <= 0.003_130_8 { v * 12.92 } else { 1.055 * v.powf(1.0 / 2.4) - 0.055 };
        (s * 255.0) as u8
    })
}

/// The light theme's track is 0.566: 3:1 from it is 0.155 at most.
const LIGHT_MOST: f32 = 0.15;

/// sRGB to light, and its brightness as the eye has it (WCAG's).
fn linear(v: u8) -> f32 {
    let s = v as f32 / 255.0;
    if s <= 0.040_45 { s / 12.92 } else { ((s + 0.055) / 1.055).powf(2.4) }
}

fn luminance(l: [f32; 3]) -> f32 {
    0.2126 * l[0] + 0.7152 * l[1] + 0.0722 * l[2]
}

/// A folder as people read it: "Documents\Quest1-SteamOS", or the whole of it when it is somewhere else.
fn short(p: &std::path::Path) -> String {
    let home = sys::documents();
    match p.strip_prefix(&home) {
        Ok(rest) => std::path::Path::new(home.file_name().unwrap_or_default()).join(rest).to_string_lossy().trim_end_matches(['\\', '/']).to_string(),
        Err(_) => p.to_string_lossy().into_owned(),
    }
}

/// A folder or a file the user picks, in the system's own window.
fn pick<X: Send + 'static>(what: impl FnOnce() -> Option<X> + Send + 'static, then: impl FnOnce(&mut State, X) + Send + 'static) {
    std::thread::spawn(move || {
        if let Some(p) = what() {
            post(move |s| then(s, p));
        }
    });
}

fn copy_text(text: String) {
    // (kept for as long as the app runs: on Linux the text lives in the program that copied it)
    static BOARD: Mutex<Option<arboard::Clipboard>> = Mutex::new(None);
    let mut b = BOARD.lock().unwrap();
    if b.is_none() {
        *b = arboard::Clipboard::new().ok();
    }
    if let Some(b) = b.as_mut() {
        let _ = b.set_text(text);
    }
}

fn wire(ui: &Main) {
    let a = ui.global::<App>();
    a.on_start(|| {
        with(|s| {
            s.settings.installed = !s.settings.headsets.is_empty();
            s.set_out();
        });
    });
    a.on_already(|| {
        with(|s| {
            s.settings.installed = true;
            settings::save(&s.settings);
            s.turn(Page::Headset, 1);
        });
    });
    a.on_back(|| {
        with(|s| {
            let to = match s.page {
                Page::Backup => Page::Checks,
                Page::Help if s.aside.is_some() => {
                    if let Some(was) = s.aside.take() {
                        (s.pick, s.backup, s.saves, s.again) = (was.pick, was.backup, was.saves, was.again);
                    }
                    Page::Stopped
                }
                Page::Keep | Page::Saves => Page::Headset,
                Page::Restore => s.restore_from,
                Page::Confirm if s.again => Page::Help,
                Page::Confirm | Page::MetaOffer => Page::Backup,
                Page::Locked | Page::Checks => Page::Connect,
                _ => Page::Welcome,
            };
            if to == Page::Connect {
                s.pick = None;
            }
            // (a single headset would be taken again at once: from the checks, back means the first page)
            let to = if to == Page::Connect { Page::Welcome } else { to };
            s.turn(if to == Page::Welcome && !s.settings.headsets.is_empty() { Page::Headset } else { to }, -1);
        });
    });
    a.on_next(|| {
        with(|s| match s.page {
            Page::Driver => s.turn(Page::Connect, 1),
            Page::Choose => {
                let i = s.ui().global::<App>().get_device_index();
                if let Some(d) = s.listed.get(i.max(0) as usize).filter(|d| d.is_quest()).cloned() {
                    s.take(d);
                }
            }
            Page::Checks => {
                s.show_backup();
                s.turn(Page::Backup, 1);
            }
            _ => {}
        });
    });
    a.on_check_again(|| {
        with(|s| {
            s.facts.unlocked = None;
            s.turn(Page::Checks, -1);
            s.show_checks();
            s.check();
        });
    });
    a.on_open_queststack(|| sys::open("https://github.com/starseed12345/QuestStack"));
    a.on_do_backup(|| {
        with(|s| {
            s.with = With::Copy;
            s.back_up();
        });
    });
    a.on_retry_backup(|| {
        with(State::back_up);
    });
    a.on_no_backup(|| {
        with(|s| {
            if let Some((_, stop)) = s.job.take() {
                stop.stop();
            }
            // (once it stopped, this means without the saves too)
            if s.page == Page::Backup && s.wants_saves() {
                s.with = With::Nothing;
                return s.back_up();
            }
            s.go_on_with(None);
        });
    });
    a.on_use_backup(|| {
        with(|s| {
            let Some(p) = s.found.clone() else { return };
            if s.wants_saves() {
                s.with = With::Found(p);
                return s.back_up();
            }
            s.go_on_with(Some(p));
        });
    });
    a.on_do_meta(|| {
        with(State::update_meta);
    });
    a.on_skip_meta(|| {
        with(|s| {
            if s.job.is_none() {
                logs::line("on without Meta's update");
                s.meta_done();
            }
        });
    });
    a.on_skip_pads(|| {
        with(|s| {
            if let Some((_, stop)) = &s.job {
                stop.stop();
            }
        });
    });
    a.on_cancel_backup(|| {
        with(|s| {
            if let Some((_, stop)) = &s.job {
                stop.stop();
            }
        });
    });
    a.on_pick_folder(|| {
        pick(
            || rfd::FileDialog::new().pick_folder(),
            |s, p| {
                s.settings.backups = p;
                settings::save(&s.settings);
                s.show_backup();
                if s.page == Page::Keep {
                    return s.show_keep();
                }
                s.look_back();
                if s.page == Page::BackupStopped {
                    s.back_up();
                }
            },
        );
    });
    a.on_open_folder(|| {
        with(|s| sys::open(s.backup.as_deref().and_then(|p| p.parent()).unwrap_or(&s.settings.backups)));
    });
    a.on_install(|| {
        with(|s| {
            if s.job.is_none() {
                settings::set_running(None); // the user's yes is for a new one, whatever was there
                s.install();
            }
        });
    });
    a.on_change_type(|| {
        with(|s| {
            if !s.at_work() {
                s.change_type();
            }
        });
    });
    a.on_resume(|| {
        with(State::install);
    });
    a.on_read_log(|| {
        with(|s| s.show_log());
    });
    a.on_copy_log(|| {
        with(|s| {
            copy_text(logs::scrub(&s.log.join("\n")));
            s.flash(t("copied"));
        });
    });
    a.on_open_logs(|| sys::open(logs::folder()));
    a.on_copy_report(|| {
        with(|s| {
            copy_text(logs::report(&s.log.join("\n")));
            s.flash(t("copied"));
        });
    });
    a.on_fetch_logs(|| {
        let who = with(|s| {
            s.ui().global::<App>().set_logs_busy(true);
            s.who()
        });
        std::thread::spawn(move || {
            let folder = sys::documents();
            let r = headset::logs(&who.unwrap_or_default(), &folder);
            post(move |s| {
                s.ui().global::<App>().set_logs_busy(false);
                match r {
                    Ok(p) => {
                        s.flash(tf("logs-got", &[&short(p.parent().unwrap_or(&p))]));
                        sys::open(p.parent().unwrap_or(&p));
                    }
                    Err(e) => s.flash(tf("err-ssh", &[&e.to_string()])),
                }
            });
        });
    });
    a.on_go(|p| {
        with(|s| {
            // (the headset's page offered to start SteamOS in the middle of a restore, 2026-12-23)
            // From an installation that stopped, to Help alone, and from there back to it (until 2026-12-26 there was no way back, and with the cable out the
            // button did nothing). A work that waits for its headset still runs: Help then only says what to do when the headset does not start
            let reads = |p| matches!(p, Page::Help | Page::Dead);
            if s.at_work() && !(p == Page::Help && s.page == Page::Stopped) && !(s.aside.is_some() && reads(p) && reads(s.page)) {
                return;
            }
            if s.page == Page::Stopped {
                s.aside = Some(Aside { pick: s.pick.clone(), backup: s.backup.clone(), saves: s.saves.clone(), again: s.again });
            }
            s.ui().global::<App>().set_operation_why("".into());
            if p == Page::Horizon {
                s.ui().global::<App>().set_keep_first(true);
                s.look_for_choices();
                s.look_for_kept();
                let who = s.who();
                s.saves = None;
                s.look_for_saves(s.on().then_some((who, System::SteamOS)));
            }
            if p == Page::Saves {
                s.look_for_saves_files();
            }
            if matches!(p, Page::Horizon | Page::Keep) {
                s.show_keep();
            }
            if p == Page::Restore {
                s.restore_from = s.page;
                let of = s.restores();
                s.look_for_steamos(of);
            }
            let deep = |p| matches!(p, Page::Dead | Page::Horizon | Page::Update | Page::Keep | Page::Restore | Page::Saves);
            let way = if p == Page::Backup {
                -1
            } else if deep(p) {
                1
            } else if deep(s.page) || s.page == Page::Help {
                -1
            } else {
                1
            };
            s.turn(p, way);
        });
    });
    a.on_open_files(|| {
        let who = with(|s| {
            s.ui().global::<App>().set_disk_busy(true);
            s.who()
        });
        std::thread::spawn(move || {
            let r = headset::open_files(&who.unwrap_or_default());
            post(move |s| {
                s.ui().global::<App>().set_disk_busy(false);
                if let Err(e) = r {
                    logs::line(&format!("files: {}", e.english()));
                    s.flash(e.to_string());
                }
            });
        });
    });
    a.on_open_shell(|| {
        let who = with(|s| s.who()).unwrap_or_default();
        std::thread::spawn(move || {
            if let Err(e) = headset::open_shell(&who) {
                logs::line(&format!("terminal: {}", e.english()));
                let said = if matches!(e, Fault::Told(..)) { e.to_string() } else { tf("err-ssh", &[&e.to_string()]) };
                post(move |s| s.flash(said));
            }
        });
    });
    a.on_see_update(|built| {
        with(|s| {
            // (one that is at work, or ready, is the one to see)
            if s.ui().global::<App>().get_update_state() == 0 {
                s.of_built = built;
            }
            s.turn(Page::Update, 1);
            s.show_headset();
        });
    });
    a.on_do_update(|| {
        with(State::do_update);
    });
    a.on_restart_headset(|| {
        with(|s| {
            let who = s.who();
            std::thread::spawn(move || {
                if let Err(e) = headset::restart(&who) {
                    post(move |s| s.flash(e.to_string()));
                }
            });
            s.restarting = Some(Instant::now());
            s.ui().global::<App>().set_update_state(0);
            s.turn(Page::Headset, -1);
        });
    });
    a.on_open_release(|| {
        with(|s| sys::open(s.release.as_ref().map(|r| r.page.clone()).filter(|p| !p.is_empty()).unwrap_or(format!("{}/releases", web::REPO))));
    });
    a.on_start_steamos(|| {
        with(|s| {
            if s.at_work() {
                return;
            }
            if s.in_installer() {
                s.restarting = Some(Instant::now());
                let who = s.who();
                std::thread::spawn(move || work::leave(&who));
            } else if let Some(d) = s.quest().cloned() {
                s.restarting = Some(Instant::now());
                std::thread::spawn(move || {
                    engine::tools::refill_starts(&d.serial);
                    let _ = engine::tools::fastboot(&d.serial, &["reboot"], 20);
                });
            }
        });
    });
    a.on_repair(|| {
        with(|s| s.operate(Job::Repair, None));
    });
    a.on_rollback(|| {
        with(|s| {
            if s.on() {
                let who = s.who();
                std::thread::spawn(move || {
                    let r = headset::rollback(&who);
                    post(move |s| match r {
                        Ok(()) => {
                            s.restarting = Some(Instant::now());
                            s.turn(Page::Headset, -1);
                        }
                        Err(e) => s.flash(tf("op-stopped", &[&e.to_string()])),
                    });
                });
            } else {
                s.operate(Job::Rollback, None);
            }
        });
    });
    a.on_reinstall(|| {
        with(|s| {
            // (Horizon OS is on it, or nothing says that SteamOS is: the whole way, with its checks and its backup)
            if s.quest().is_some_and(|d| d.mode == scan::Mode::Android || !s.settings.lists(&d.serial)) {
                return s.set_out();
            }
            s.backup = None;
            s.again = true;
            let dual = s.known.as_ref().is_some_and(|k| k.layout == "file") || s.facts.layout == "file";
            s.install_type = if dual { 1 } else { 0 };
            s.ui().global::<App>().set_install_type(s.install_type);
            s.ui().global::<App>().set_replacing_dual(false);
            // (it says who it is, or it is asked in its bootloader)
            let of = |serial: String| scan::Device { serial, mode: scan::Mode::Bootloader, product: scan::PRODUCT.into(), name: String::new(), storage: 0 };
            let who = s.who();
            s.look_for_steamos(who);
            s.pick = Some(s.who()).filter(|w| !w.is_empty()).map(|w| s.quest().filter(|d| d.serial == w).cloned().unwrap_or_else(|| of(w)));
            s.saves = None;
            s.show_saves();
            let of = s.who();
            s.look_for_saves(s.on().then_some((of, System::SteamOS)));
            s.show_backup();
            s.turn(Page::Confirm, 1);
        });
    });
    a.on_pick_backup(|| {
        let who = with(|s| s.who()).unwrap_or_default();
        pick(
            // (looked at here, not on the window's thread: it goes through the whole file, 15,000 places of a disk)
            move || rfd::FileDialog::new().add_filter("Oculus Quest", &[backup::EXTENSION]).pick_file().map(|p| (backup::of(&p, &who, System::Horizon), p)),
            |s, (about, p)| match about {
                Ok(h) => {
                    s.picked_title = h.title();
                    s.picked_backup = Some(p);
                    s.choices();
                }
                Err(e) => s.flash(e.to_string()),
            },
        );
    });
    a.on_to_horizon(|| {
        with(|s| {
            let i = s.ui().global::<App>().get_horizon_index();
            // (what the page offers stays as it is: it is there again if this fails)
            let backup = s.picked_backup.clone().filter(|_| i != 1);
            s.operate(Job::Horizon, backup);
        });
    });
    a.on_do_keep(|| {
        with(|s| s.operate(Job::Keep, None));
    });
    a.on_pick_steamos(|| {
        let who = with(|s| s.restores()).unwrap_or_default();
        pick(
            move || rfd::FileDialog::new().add_filter("SteamOS", &[backup::EXTENSION]).pick_file().map(|p| (backup::of(&p, &who, System::SteamOS), p)),
            |s, (about, p)| match about {
                Ok(h) => {
                    s.steamos.retain(|b| b.1 != p);
                    s.steamos.insert(0, (h, p));
                    s.show_steamos();
                }
                Err(e) => s.flash(e.to_string()),
            },
        );
    });
    a.on_restore_steamos(|| {
        with(|s| {
            let i = s.ui().global::<App>().get_steamos_index();
            if let Some((_, p)) = s.steamos.get(i.max(0) as usize).cloned() {
                s.operate(Job::Restore, Some(p));
            }
        });
    });
    a.on_do_saves(|| {
        with(|s| s.operate(Job::SavesKeep, None));
    });
    a.on_pick_saves(|| {
        pick(
            || rfd::FileDialog::new().add_filter("Oculus Quest", &[saves::EXTENSION]).pick_file().map(|p| (saves::check(&p), p)),
            |s, (about, p)| match about {
                Ok(h) => {
                    s.saves_files.retain(|b| b.1 != p);
                    s.saves_files.insert(0, (h, p));
                    s.show_saves_files();
                }
                Err(e) => s.flash(e.to_string()),
            },
        );
    });
    a.on_put_saves(|| {
        with(|s| {
            let i = s.ui().global::<App>().get_saves_index();
            if let Some((_, p)) = s.saves_files.get(i.max(0) as usize).cloned().filter(|_| s.runs_games().is_some()) {
                s.operate(Job::SavesPut, Some(p));
            }
        });
    });
    a.on_open_kept(|| {
        with(|s| sys::open(s.kept.as_deref().and_then(|p| p.parent()).unwrap_or(&s.settings.backups)));
    });
    a.on_choose_headset(|i| {
        with(|s| s.choose_tab(i.max(0) as usize));
    });
    a.on_forget_headset(|i| {
        with(|s| {
            if let Some((serial, Some(_))) = s.all().into_iter().nth(i.max(0) as usize) {
                s.forget(&serial);
            }
        });
    });
    a.on_operation_close(|| {
        with(|s| {
            let to = if s.settings.installed { Page::Headset } else { Page::Welcome };
            s.turn(to, 1);
        });
    });
    a.on_set_language(|i| {
        with(|s| {
            s.settings.language = if i <= 0 { String::new() } else { lang::all()[i as usize - 1].0.clone() };
            settings::save(&s.settings);
            lang::choose(&s.settings.language);
            let ui = s.ui();
            speak(&ui);
            ui.global::<App>().set_language(i);
            s.show_checks();
            s.show_backup();
            s.show_meta();
            s.show_headset();
            s.show_course();
        });
    });
    a.on_set_look(|i| {
        with(|s| {
            s.settings.look = i;
            settings::save(&s.settings);
            look(&s.ui(), i);
        });
    });
    a.on_set_channel(|i| {
        with(|s| {
            s.settings.test_versions = i == 1;
            settings::save(&s.settings);
            s.show_channel();
        });
    });
    a.on_set_app_channel(|i| {
        with(|s| {
            s.settings.app_test = Some(i == 1);
            settings::save(&s.settings);
        });
    });
    // once the settings are closed, and not under the hand of somebody who only looks at the list
    a.on_settings_closed(|| {
        if let Some((s, page)) = with(|s| (s.settings.clone(), s.page))
            && APP_CHANNEL.swap(crate::update::tests(&s), Ordering::Relaxed) != crate::update::tests(&s)
        {
            update_app(s, move |s| s.turn(page, 0));
        }
    });
    a.on_set_installs(|i| {
        with(|s| {
            s.dev = i == 2;
            if !s.dev {
                s.settings.test_versions = i == 1;
                settings::save(&s.settings);
            }
            s.show_channel();
        });
    });
    a.on_set_logs(|on| {
        with(|s| {
            s.settings.logs = on;
            settings::save(&s.settings);
            logs::enable(on);
        });
    });
    a.on_see_first_start(|| {
        with(|s| {
            if s.at_work() {
                return;
            }
            let ui = s.ui();
            ui.global::<App>().set_settings_open(false);
            intro(&ui);
            s.turn(Page::Welcome, 0);
        });
    });
    a.on_open_github(|| sys::open(web::REPO));
    a.on_open_issue(|| sys::open(format!("{}/issues/new/choose", web::REPO)));
    a.on_open_licences(|| {
        let p = sys::cache_dir().join("licences.txt");
        if std::fs::write(&p, crate::licences()).is_ok() {
            sys::open(p);
        }
    });
    a.on_install_driver(install_driver);
    a.on_allow_usb(|| {
        std::thread::spawn(|| {
            if let Err(e) = sys::allow_usb() {
                post(move |s| s.flash(e));
            }
        });
    });

    // --- the window
    let w = ui.as_weak();
    let window = move |f: fn(&Main)| {
        let w = w.clone();
        move || {
            if let Some(ui) = w.upgrade() {
                f(&ui)
            }
        }
    };
    a.on_minimise(window(|ui| ui.window().set_minimized(true)));
    a.on_maximise(window(|ui| {
        let on = !ui.window().is_maximized();
        ui.window().set_maximized(on);
        ui.global::<App>().set_maximised(on);
    }));
    a.on_close(window(|ui| {
        if !ui.global::<App>().get_locked_open() && !close_asks(&ui.global::<App>()) {
            let _ = slint::quit_event_loop();
        }
    }));
    a.on_drag(window(|ui| {
        ui.window().with_winit_window(|w| {
            let _ = w.drag_window();
        });
        let_go(ui);
    }));
    let w = ui.as_weak();
    a.on_resize(move |side| {
        use slint::winit_030::winit::window::ResizeDirection as D;
        const SIDES: [D; 8] = [D::North, D::NorthEast, D::East, D::SouthEast, D::South, D::SouthWest, D::West, D::NorthWest];
        if let Some(ui) = w.upgrade() {
            ui.window().with_winit_window(|w| {
                let _ = w.drag_resize_window(SIDES[side.clamp(0, 7) as usize]);
            });
            let_go(&ui);
        }
    });
    #[cfg(target_os = "macos")]
    mac_keys(ui);
    // Alt+F4, the task bar: not in the middle of an installation
    let w = ui.as_weak();
    ui.window().on_close_requested(move || {
        if w.upgrade().is_some_and(|ui| ui.global::<App>().get_locked_open() || close_asks(&ui.global::<App>())) {
            slint::CloseRequestResponse::KeepWindowShown
        } else {
            let _ = slint::quit_event_loop();
            slint::CloseRequestResponse::HideWindow
        }
    });
}

/// The window is closed in the middle of a backup: the question of its button "Cancel" comes up, and the window stays.
fn close_asks(a: &App) -> bool {
    let backing_up = with(|s| s.job.as_ref().is_some_and(|(j, _)| matches!(j, Job::Backup | Job::Keep))).unwrap_or(false);
    if backing_up {
        a.set_cancel_asks(true);
    }
    backing_up
}

/// The desktop moves or resizes the window from here on, and on Linux it keeps the mouse for that: on Wayland the button's release never comes
/// to the app. Slint then held the title bar for pressed, gave it every click after that one, and each began a move again: nothing in the window
/// answered any more (issue #192). So the button is let go here, once Slint is done with the press.
fn let_go(ui: &Main) {
    if cfg!(target_os = "linux") {
        let w = ui.as_weak();
        slint::Timer::single_shot(std::time::Duration::ZERO, move || {
            if let Some(ui) = w.upgrade() {
                ui.window().dispatch_event(slint::platform::WindowEvent::PointerExited);
            }
        });
    }
}

/// The app has no menu bar on macOS (sys::select_backend): Command+Q and Command+W close as the window's button does, Command+M
/// minimises.
#[cfg(target_os = "macos")]
fn mac_keys(ui: &Main) {
    use slint::winit_030::{EventResult, winit::event::ElementState, winit::event::WindowEvent, winit::keyboard::Key};
    let w = ui.as_weak();
    let command = std::cell::Cell::new(false);
    ui.window().on_winit_window_event(move |_, e| {
        match e {
            WindowEvent::ModifiersChanged(m) => command.set(m.state().super_key()),
            WindowEvent::KeyboardInput { event, .. } if command.get() && event.state == ElementState::Pressed => {
                let Some(ui) = w.upgrade() else { return EventResult::Propagate };
                match &event.logical_key {
                    Key::Character(c) if c == "q" || c == "w" => ui.global::<App>().invoke_close(),
                    Key::Character(c) if c == "m" => ui.global::<App>().invoke_minimise(),
                    _ => return EventResult::Propagate,
                }
                return EventResult::PreventDefault;
            }
            _ => {}
        }
        EventResult::Propagate
    });
}

fn install_driver() {
    let say = |state: &'static str, detail: String, value: f32, works: bool, done: bool| {
        post(move |s| {
            let ui = s.ui();
            let a = ui.global::<App>();
            a.set_job_state(t(state).into());
            a.set_job_detail(detail.into());
            a.set_job_value(value);
            a.set_job_works(works);
            a.set_job_done(done);
        });
    };
    say("driver-get", String::new(), 0.0, true, false);
    std::thread::spawn(move || {
        let r = sys::install_driver(|v| say(if v < 0.8 { "driver-get" } else { "driver-put" }, percent(v as f64), v, true, false));
        match r {
            Ok(()) => say("driver-ok", String::new(), 1.0, false, true),
            Err(e) => {
                logs::line(&format!("driver: {e}"));
                say("driver-failed", String::new(), 0.0, false, false);
            }
        }
    });
}

/// The boot animation with its sound, then the welcome fades in; its film starts with the fade, so that it moves as it appears.
fn intro(ui: &Main) {
    if INTRO.swap(true, Ordering::Relaxed) {
        return;
    }
    SKIP.store(false, Ordering::Relaxed);
    WELCOME.store(false, Ordering::Relaxed);
    if let Some(f) = film::still(film::FILM, 0.0) {
        ui.global::<App>().set_clip(Image::from_rgba8(f));
    }
    ui.global::<App>().set_boot(Image::default()); // (not the last picture of the time before)
    ui.global::<App>().set_intro(1.0);
    ui.global::<App>().on_skip_intro(|| SKIP.store(true, Ordering::Relaxed));
    let w = ui.as_weak();
    let (drawn, seen) = std::sync::mpsc::channel();
    std::thread::spawn(move || {
        let wav = sound::boot();
        // The first picture and the sound wait for the window to draw at its pace: at the app's start that takes 0.5 s more, and
        // the animation was seen, and heard, from its middle (2026-12-23).
        let _ = w.upgrade_in_event_loop(move |_| fluid(drawn, Instant::now(), 0));
        let _ = seen.recv();
        let mut heard = None;
        film::play(film::BOOT, false, |f| {
            heard.get_or_insert_with(|| sound::play(wav));
            let _ = w.upgrade_in_event_loop(|ui| ui.global::<App>().set_boot(Image::from_rgba8(f)));
            !SKIP.load(Ordering::Relaxed)
        });
        if let Some(h) = heard.filter(|_| SKIP.load(Ordering::Relaxed)) {
            h.stop();
        }
        let _ = w.upgrade_in_event_loop(|ui| {
            ui.global::<App>().set_intro(0.0);
            INTRO.store(false, Ordering::Relaxed);
            with(|s| s.film_plays());
        });
    });
}
/// Tells `drawn` once three timers in a row came on time (the event loop is held while the window opens), 2 s after `from` at most.
fn fluid(drawn: std::sync::mpsc::Sender<()>, from: Instant, on_time: u32) {
    if on_time == 3 || from.elapsed() > Duration::from_secs(2) {
        let _ = drawn.send(());
        return;
    }
    let asked = Instant::now();
    slint::Timer::single_shot(Duration::from_millis(16), move || {
        let late = asked.elapsed() > Duration::from_millis(40);
        fluid(drawn, from, if late { 0 } else { on_time + 1 });
    });
}
static INTRO: AtomicBool = AtomicBool::new(false);
static SKIP: AtomicBool = AtomicBool::new(false);

/// The film of the welcome page plays as long as the page shows, from its start each time.
fn welcome_film(ui: &Main) {
    static ONCE: std::sync::Once = std::sync::Once::new();
    let w = ui.as_weak();
    ONCE.call_once(|| {
        std::thread::spawn(move || {
            loop {
                while !WELCOME.load(Ordering::Relaxed) {
                    std::thread::sleep(Duration::from_millis(100));
                }
                film::play(film::FILM, true, |f| {
                    let _ = w.upgrade_in_event_loop(move |ui| {
                        if with(|s| s.page == Page::Welcome).unwrap_or(true) {
                            ui.global::<App>().set_clip(Image::from_rgba8(f));
                        }
                    });
                    WELCOME.load(Ordering::Relaxed)
                });
            }
        });
    });
}
static WELCOME: AtomicBool = AtomicBool::new(false);

/// Written by a second start of the app (main.rs): this one's window comes to the front.
pub fn show_file() -> PathBuf {
    sys::cache_dir().join("show")
}

/// The state of the window, with nothing done yet.
fn begin(ui: &Main, s: Settings, running: Option<&Running>, dev: bool) {
    let a = ui.global::<App>();
    let parts = Rc::new(VecModel::default());
    a.set_parts(ModelRc::from(parts.clone()));
    let dots: [(flow::Flow, Rc<VecModel<i64>>); 2] = Default::default();
    a.set_dots_out(ModelRc::from(dots[0].1.clone()));
    a.set_dots_in(ModelRc::from(dots[1].1.clone()));
    STATE.with(|st| {
        *st.borrow_mut() = Some(State {
            ui: ui.as_weak(),
            dev,
            backup: running.and_then(|r| r.backup.clone()).filter(|p| backup::there(p)),
            settings: s,
            page: Page::None,
            place: 0.0,
            risen: 0.0,
            front_b: false,
            seen: Default::default(),
            pick: None,
            listed: Vec::new(),
            facts: Facts::default(),
            free: None,
            net: None,
            looking: false,
            back_by: None,
            estimate: None,
            again: false,
            install_type: 0,
            beside_size: 24.0,
            change_from: None,
            job: None,
            course: Course::new(work::INSTALL),
            since: Instant::now(),
            creep: slint::Timer::default(),
            crept: Instant::now(),
            away: false,
            updating: None,
            log: Vec::new(),
            parts,
            meter: (0, 0, Instant::now(), 0.0, 0.0),
            dots,
            dots_next: slint::Timer::default(),
            opened: Instant::now(),
            unplugged: false,
            wall: Stop::default(),
            tips: Default::default(),
            tip_next: Default::default(),
            known: None,
            at: None,
            missed: 0,
            forgotten: Vec::new(),
            backup_days: HashMap::new(),
            backup_counts: HashMap::new(),
            steamos_made: String::new(),
            saves_count: None,
            job_who: String::new(),
            installed_kind: None,
            restarting: None,
            asked: None,
            asking: false,
            release: None,
            release_for: None,
            built: None,
            of_built: false,
            picked_backup: None,
            picked_title: String::new(),
            steamos: Vec::new(),
            restore_from: Page::Headset,
            aside: None,
            kept: None,
            shown_used: Default::default(),
            saves: running.and_then(|r| r.saves.clone()).filter(|p| backup::there(p)),
            with: With::Copy,
            saves_look: Stop::default(),
            saves_sum: None,
            saves_files: Vec::new(),
            pads_asked: false,
            found: None,
            log_due: false,
            task: String::new(),
        })
    });
}

/// Opens the window and stays until it is closed.
pub fn run(plain: bool) -> Result<(), slint::PlatformError> {
    #[cfg(target_os = "macos")]
    sys::select_backend(plain)?;
    #[cfg(not(target_os = "macos"))]
    {
        let selector = slint::BackendSelector::new();
        let selector = if plain { selector.backend_name("winit".into()).renderer_name("software".into()) } else { selector };
        selector
            .with_winit_window_attributes_hook(|a| {
                #[cfg(windows)]
                let a = {
                    use slint::winit_030::winit::platform::windows::WindowAttributesExtWindows;
                    a.with_undecorated_shadow(true)
                };
                a
            })
            .select()?;
    }
    let kept = settings::kept();
    let mut s = settings::load();
    lang::choose(&s.language);
    logs::enable(s.logs);
    logs::line(&format!("Quest1-SteamOS {} starts", crate::VERSION));
    let ui = Main::new()?;
    speak(&ui);
    look(&ui, s.look);
    still(&ui, sys::less_motion());
    let a = ui.global::<App>();
    a.set_version(crate::VERSION.into());
    a.set_wall_gap(crate::covers::gap());
    a.set_language(lang::all().iter().position(|l| l.0 == s.language).map_or(0, |i| i as i32 + 1));
    a.set_look(s.look);
    a.set_logs(s.logs);
    a.set_channel(s.test_versions as i32);
    a.set_app_channel(crate::update::tests(&s) as i32);
    APP_CHANNEL.store(crate::update::tests(&s), Ordering::Relaxed);
    a.set_app_by_winget(crate::update::winget().is_some());
    if crate::update::is_new(kept, &s.app_ran, crate::VERSION) {
        a.set_app_updated(tf("app-updated", &[crate::update::name()]).into());
        a.set_app_told(true);
    }
    s.app_ran = crate::VERSION.into();
    settings::save(&s);
    let local = web::local();
    let dev = local.is_some();
    a.set_local(local.map_or(String::new(), |l| l.1).into());
    a.set_installs(if dev { 2 } else { s.test_versions as i32 });
    let first = !s.installed;
    let running = settings::running();
    begin(&ui, s, running.as_ref(), dev);
    wire(&ui);
    with(|s| s.show_backup());

    if let Some(r) = running {
        // it was installing when it ended: a crash, or the PC went off
        with(|s| {
            s.settings.test_versions = r.test;
            s.dev = r.dev;
            s.show_channel();
            s.pick =
                Some(scan::Device { serial: r.serial.clone(), mode: scan::Mode::Bootloader, product: scan::PRODUCT.into(), name: String::new(), storage: 0 });
            s.course.event(&Event::Start(r.step.clone()));
            s.show_course();
            s.turn(Page::None, 0);
            s.stopped(StopKind::Crashed, String::new(), t("crashed-help"));
        });
    } else if let Some(u) = settings::updating() {
        with(|s| {
            s.turn(Page::None, 0);
            s.update_goes_on(u);
        });
    } else {
        update_first(first);
    }
    std::thread::spawn(|| {
        let mut scanner = scan::Scanner::default();
        loop {
            let seen = scanner.look();
            post(move |s| s.saw(seen));
            std::thread::sleep(Duration::from_millis(900));
        }
    });
    let tick = slint::Timer::default();
    tick.start(slint::TimerMode::Repeated, Duration::from_millis(500), || {
        if std::fs::remove_file(show_file()).is_ok() {
            with(|s| {
                let ui = s.ui();
                ui.window().set_minimized(false);
                ui.window().with_winit_window(|w| w.focus_window());
            });
        }
        with(|s| {
            s.film_plays();
            if s.job.is_some() {
                s.show_course();
            }
        });
    });
    // (it can be switched while the app is open; asking is free on Windows, a process elsewhere)
    std::thread::spawn(|| {
        loop {
            std::thread::sleep(Duration::from_secs(if cfg!(windows) { 1 } else { 10 }));
            let on = sys::less_motion();
            if on != STILL.load(Ordering::Relaxed) {
                post(move |s| still(&s.ui(), on));
            }
        }
    });
    headset::watch_files();
    ui.show()?;
    slint::run_event_loop()?;
    headset::close_files();
    if let Some(Some(who)) = with(|s| s.job.as_ref().filter(|j| j.0 == Job::Pads).map(|_| s.job_who.clone())) {
        meta::awake(&who, false);
    }
    // (a backup can be left in the middle: the headset goes back to where it was, and the copy goes on another time)
    // Anything else that waits there stays when it is not whole: the restore that failed would be started
    if settings::running().is_none() {
        let backs_up = |s: &mut State| s.job.as_ref().is_some_and(|j| j.0 == Job::Backup) || s.job.is_none() && s.page == Page::BackupStopped;
        match with(|s| (s.job.is_none(), backs_up(s).then(|| s.job_who.clone()))) {
            Some((_, Some(who))) => work::closing(Some(&who)),
            Some((true, None)) => work::closing(None),
            _ => {}
        }
    }
    engine::tools::end();
    logs::line("closed");
    Ok(())
}

/// The app is made the last one before anything else, without a question: everyone installs with the same one. Without internet it
/// opens as it is.
fn update_first(first: bool) {
    let open = move |s: &mut State| {
        let to = if first { Page::Welcome } else { Page::Headset };
        if s.page != to {
            s.turn(to, 0);
        }
    };
    with(open);
    if first && STILL.load(Ordering::Relaxed) {
        // no film plays unasked: a picture of it stands there (the button in the settings still shows the animation)
        if let Some(f) = film::still(film::FILM, 5.0) {
            with(|s| s.ui().global::<App>().set_clip(Image::from_rgba8(f)));
        }
    } else if first {
        with(|s| intro(&s.ui()));
    }
    if let Some(s) = with(|s| s.settings.clone()) {
        update_app(s, open);
    }
}

/// The channel that the app was last looked for in.
static APP_CHANNEL: AtomicBool = AtomicBool::new(false);

/// The app becomes the one of its channel, if it is not. `back`: to where it was, when it could not.
fn update_app(settings: Settings, back: impl FnOnce(&mut State) + Send + 'static) {
    std::thread::spawn(move || {
        if let Some(p) = crate::update::winget() {
            if let Some(v) = crate::update::at_winget(&p) {
                logs::line(&format!("app update: winget has {v} of {p}"));
                post(move |s| {
                    let ui = s.ui();
                    let a = ui.global::<App>();
                    a.set_app_updated(tf("app-update-winget", &[&v, &format!("winget upgrade {p}")]).into());
                    a.set_app_told(true);
                    a.set_app_current(false);
                });
            }
            return;
        }
        let Some(r) = crate::update::wanted(&settings) else { return };
        let tag = r.name();
        // GitHub may answer half a minute later: something may run on the headset by then, and the app would end under it
        let (say, may) = std::sync::mpsc::channel();
        post(move |s| {
            let busy = s.at_work() || s.looking || s.ui().global::<App>().get_update_state() == 1;
            let _ = say.send(!busy);
            if busy {
                return;
            }
            let ui = s.ui();
            let a = ui.global::<App>();
            SKIP.store(true, Ordering::Relaxed);
            a.set_intro(0.0);
            a.set_app_current(false);
            a.set_job_state(tf("app-update-get", &[&tag]).into());
            a.set_job_works(true);
            s.turn(Page::AppUpdate, 0);
        });
        if !may.recv().unwrap_or(false) {
            return;
        }
        let done = crate::update::replace(&r, |d, all| {
            post(move |s| {
                let ui = s.ui();
                let a = ui.global::<App>();
                a.set_job_value(d as f32 / all.max(1) as f32);
                a.set_job_detail(tf("of", &[&bytes(d), &bytes(all)]).into());
            });
        });
        match done {
            Ok(()) => {
                let sum = r.app.map(|a| a.2).unwrap_or_default();
                post(|s| {
                    s.settings.app_sum = sum;
                    settings::save(&s.settings);
                    s.ui().global::<App>().set_job_state(t("app-update-restart").into());
                });
                std::thread::sleep(Duration::from_millis(600));
                crate::update::AGAIN.store(true, Ordering::Relaxed);
                let _ = slint::invoke_from_event_loop(|| {
                    let _ = slint::quit_event_loop();
                });
            }
            Err(e) => {
                logs::line(&format!("app update: {}", e.english()));
                post(back);
            }
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Of the pages' sources: no button stops a backup by itself, and only an installation that stopped has a bar of another colour than the LED's.
    #[test]
    fn a_backup_stops_after_a_question_and_every_work_shows_the_led() {
        let (bars, setup) = (include_str!("../ui/bars.slint"), include_str!("../ui/setup.slint"));
        let headset = include_str!("../ui/headset.slint");
        let stops = |s: &str| s.matches("App.cancel-backup()").count();
        assert_eq!((stops(bars), stops(setup), stops(headset)), (1, 0, 0));
        assert_eq!(setup.matches("App.cancel-asks = true").count(), setup.matches("text: T.cancel;").count());
        let card = setup.split("component Work-card ").nth(1).unwrap().split("\n}").next().unwrap();
        assert!(card.contains("fill: !App.led-live ? Theme.accent : Theme.dark ? App.led : App.led-light;"));
        let own: Vec<_> = setup.split("Work-card {").skip(1).filter(|s| s[..s.find('}').unwrap()].contains("fill:")).collect();
        assert!(own.len() == 1 && own[0].contains("Theme.danger"), "{own:?}");
    }

    #[test]
    fn what_is_out_is_asked_again_when_the_headset_was_updated() {
        use web::Channel::{Stable, Test};
        let now = Instant::now();
        let asked = |version: &str| Some(Asked { channel: Test, at: now, version: version.into() });
        assert!(old(&mut None, Test, "", now));
        let mut a = asked("");
        assert!(!old(&mut a, Test, "", now) && !old(&mut a, Test, "14-9db4788", now)); // it says its version: the same answer holds
        assert!(old(&mut a, Test, "15-03289b6", now)); // updated from Steam's menu, the app left open
        let mut a = asked("15-03289b6");
        assert!(!old(&mut a, Test, "15-03289b6", now) && !old(&mut a, Test, "", now)); // unplugged for a moment
        assert!(old(&mut a, Stable, "15-03289b6", now));
        assert!(!old(&mut a, Test, "15-03289b6", now + HOUR) && old(&mut a, Test, "15-03289b6", now + HOUR + Duration::from_secs(1)));
    }

    #[test]
    fn every_work_through_the_installer_shows_the_cable() {
        let setup = include_str!("../ui/setup.slint");
        let has = |page: &str| setup.split(&format!("component {page} ")).nth(1).unwrap().split("\n}").next().unwrap().contains("Cable { }");
        assert!(has("Installing-page") && has("Backing-up-page") && has("Operation-page"));
    }

    #[test]
    fn the_bar_is_seen_in_every_colour_of_the_led() {
        // the page's own colours, from the theme
        let theme = include_str!("../ui/theme.slint");
        let of = |name: &str, dark: bool| {
            let line = theme.lines().find(|l| l.contains(&format!("> {name}: dark ?"))).unwrap();
            let hex = line.split('#').nth(if dark { 1 } else { 2 }).unwrap();
            let v = u32::from_str_radix(&hex[..6], 16).unwrap();
            [(v >> 16) as u8, (v >> 8) as u8, v as u8]
        };
        let contrast = |a: [u8; 3], b: [u8; 3]| {
            let (a, b) = (luminance(a.map(linear)), luminance(b.map(linear)));
            (a.max(b) + 0.05) / (a.min(b) + 0.05)
        };
        // the installer's LED (installer/agent.py): from white to blue at 70, the rainbow, and green or red at the end
        let mut leds: Vec<[u8; 3]> = (0..=100u32).map(|k| [(70 * (100 - k) / 100) as u8, (70 - 50 * k / 100) as u8, 70]).collect();
        for x in 0..=70 {
            leds.extend([[70, x, 0], [70 - x, 70, 0], [0, 70, x], [0, 70 - x, 70], [x, 0, 70], [70, 0, 70 - x]]);
        }
        for c in leds {
            assert_eq!(bar_colour(c, true), shown(c), "the dark theme is as it was");
            let light = bar_colour(c, false);
            for page in ["track", "panel", "bg"] {
                let k = contrast(light, of(page, false));
                assert!(k >= 3.0, "{c:?} shows as {light:?}: {k:.2} from {page}");
            }
        }
        // the fade keeps its two ends apart: a grey and a blue
        let (white, blue) = (bar_colour([70, 70, 70], false), bar_colour([0, 20, 70], false));
        assert!(blue[2] as i32 - blue[0] as i32 > white[2] as i32 - white[0] as i32 + 80, "{white:?} {blue:?}");
    }

    #[test]
    fn the_version_it_runs_is_no_update() {
        assert!(runs("1-a52196b", "a52196b"));
        assert!(runs("a52196bffe11", "a52196b"));
        assert!(!runs("1-a52196b", "11248f9"));
        assert!(!runs("", "11248f9") && !runs("", ""));
    }

    const SETUP: [Page; 5] = [Page::Welcome, Page::Driver, Page::Connect, Page::Choose, Page::Wrong];

    fn k(serial: &str) -> Known {
        Known { serial: serial.into(), ..Default::default() }
    }

    #[test]
    fn a_headset_with_steamos_joins_the_list_and_ends_the_setup() {
        use engine::fake::{At, plug};
        let look = || {
            let seen = scan::Scanner::default().look();
            let at = headset::state().map(|s| s.serial).unwrap_or_default();
            (seen.steamos == headset::Link::On, seen.plugged(&at), at)
        };
        for page in SETUP {
            // the first one ever, alone or beside one under Android
            for list in [vec![("A1", At::SteamOS)], vec![("B1", At::Android), ("A1", At::SteamOS)]] {
                let _f = plug(&list);
                let (on, plugged, at) = look();
                let mut set = Settings::default();
                assert!(on && joins(&mut set, k(&at), &plugged, page, false), "{page:?}");
                assert!(set.installed && set.chosen == "A1" && set.lists("A1"), "the next start opens on it");
                // it is known now: the way to an installation of another one is not left for it
                assert!(!joins(&mut set, k(&at), &plugged, page, false));
            }
            // under a work, it joins, and nothing else changes
            let mut set = Settings::default();
            set.saw(k("C1"));
            set.chosen = "C1".into();
            assert!(!joins(&mut set, k("A1"), &["A1".into()], page, true) && set.lists("A1") && set.chosen == "C1");
        }
        // another one was taken for an installation already, or the page is not one of the setup
        for page in [Page::Checks, Page::Locked, Page::Backup, Page::BackingUp, Page::BackupStopped, Page::Confirm, Page::Installing, Page::Stopped, Page::Done] {
            let mut set = Settings::default();
            assert!(!joins(&mut set, k("A1"), &["A1".into(), "B1".into()], page, false) && set.lists("A1"), "{page:?}");
            assert!(!free_setup(page, false));
        }
        assert!(SETUP.iter().all(|p| free_setup(*p, false) && !free_setup(*p, true)));
    }

    /// The window without a screen, and what other threads want done on its own.
    struct Quiet(Rc<slint::platform::software_renderer::MinimalSoftwareWindow>);
    type Todo = Box<dyn FnOnce() + Send>;
    static TODO: Mutex<Vec<Todo>> = Mutex::new(Vec::new());
    struct Later;

    impl slint::platform::EventLoopProxy for Later {
        fn quit_event_loop(&self) -> Result<(), slint::EventLoopError> {
            Ok(())
        }
        fn invoke_from_event_loop(&self, f: Todo) -> Result<(), slint::EventLoopError> {
            TODO.lock().unwrap().push(f);
            Ok(())
        }
    }

    impl slint::platform::Platform for Quiet {
        fn create_window_adapter(&self) -> Result<Rc<dyn slint::platform::WindowAdapter>, slint::PlatformError> {
            Ok(self.0.clone())
        }
        fn new_event_loop_proxy(&self) -> Option<Box<dyn slint::platform::EventLoopProxy>> {
            Some(Box::new(Later))
        }
    }

    /// What is plugged in, looked at as the app does, until everything that was asked is answered.
    fn look(scanner: &mut scan::Scanner) {
        let seen = scanner.look();
        with(|s| s.saw(seen));
        let start = Instant::now(); // (a busy PC takes its time)
        while start.elapsed() < Duration::from_secs(60) {
            for f in std::mem::take(&mut *TODO.lock().unwrap()) {
                f();
            }
            if with(|s| !s.asking).unwrap() && TODO.lock().unwrap().is_empty() {
                return;
            }
            std::thread::sleep(Duration::from_millis(5));
        }
        panic!("no answer");
    }

    #[test]
    fn the_window_with_headsets_that_come_and_go() {
        use engine::fake::{At, plug};
        let window = slint::platform::software_renderer::MinimalSoftwareWindow::new(Default::default());
        slint::platform::set_platform(Box::new(Quiet(window))).unwrap();
        let ui = Main::new().unwrap();
        wire(&ui);
        STILL.store(true, Ordering::Relaxed); // (no film)
        let backups = std::env::temp_dir().join("q1app-no-backups");
        let mut fresh = Settings::default();
        fresh.backups = backups;
        let open = |page: Page| {
            begin(&ui, fresh.clone(), None, false);
            with(|s| {
                s.release_for = Some(Asked { channel: web::Channel::Stable, at: Instant::now(), version: String::new() }); // (nothing is asked of GitHub)
                s.page = page;
            });
            scan::Scanner::default()
        };
        let page = || with(|s| s.page).unwrap();
        let chosen = || with(|s| (s.settings.chosen.clone(), s.settings.headsets.len())).unwrap();
        let app = ui.global::<App>();

        // the cable shows for what goes through the installer, not for the saves alone, which nothing counts
        let _ = open(Page::None);
        for (at, job, saves_only, shows) in [
            (Page::BackingUp, Job::Backup, false, true),
            (Page::BackingUp, Job::Backup, true, false),
            (Page::Operation, Job::Keep, false, true),
            (Page::Operation, Job::Rollback, false, true),
            (Page::Operation, Job::Restore, false, true),
            (Page::Operation, Job::SavesKeep, false, false),
            (Page::Operation, Job::Repair, false, true),
            (Page::Operation, Job::SavesPut, false, false),
            (Page::Operation, Job::Horizon, false, true),
        ] {
            app.set_saves_only(saves_only);
            with(|s| {
                (s.page, s.job) = (Page::None, Some((job, Stop::default())));
                s.turn(at, 0);
                s.job = None;
            });
            assert_eq!(app.get_cable(), shows, "{job:?}, the saves alone: {saves_only}");
            assert_eq!(app.get_cable_reads(), matches!(job, Job::Backup | Job::Keep), "{job:?}: which way does the work");
        }
        app.set_saves_only(false);
        // what the headset installs just now is beside the step's name, and after a while that it takes long
        with(|s| {
            s.start(Job::Install, work::INSTALL);
            let shows = |s: &mut State| {
                s.show_course();
                s.ui().global::<App>().get_step_more().to_string()
            };
            s.event(Event::Start("pkgs".into()));
            assert_eq!(shows(s), "");
            s.event(Event::Log("installing samba...".into()));
            assert_eq!(shows(s), "samba");
            s.course.tick(11.0);
            assert_eq!(shows(s), format!("samba · {}", t("takes-long")));
            s.event(Event::Log(":: Running post-transaction hooks...".into()));
            s.event(Event::Progress("pkgs".into(), 9, 10));
            assert_eq!(shows(s), "", "it goes on");
            // the details follow the last line, and stand still while somebody reads further up
            let ui = s.ui();
            let a = ui.global::<App>();
            a.set_details_open(true);
            s.show_log();
            assert!(a.get_log().contains("post-transaction"));
            a.set_log_follows(false);
            s.note("another line".into());
            s.show_log();
            assert!(!a.get_log().contains("another line"));
            a.set_log_follows(true);
            s.show_log();
            assert!(a.get_log().contains("another line"));
            a.set_details_open(false);
            s.job = None;
        });

        // the first start on another PC: from each page of the setup, without a click, and for good
        for p in SETUP {
            for list in [vec![("A1", At::SteamOS)], vec![("B1", At::Android), ("A1", At::SteamOS)]] {
                let _f = plug(&list);
                let mut sc = open(p);
                look(&mut sc);
                assert_eq!((page(), chosen()), (Page::Headset, ("A1".into(), 1)), "{p:?} {list:?}");
                let kept = settings::load();
                assert!(kept.installed && kept.lists("A1"), "the next start opens on it");
                assert_eq!(app.get_headset(), Headset::Usb);
            }
        }
        // not under a work, nor once another one was taken for the installation
        for (p, job) in [(Page::BackingUp, Some(Job::Backup)), (Page::Installing, Some(Job::Install)), (Page::Operation, Some(Job::Horizon)), (Page::Backup, None), (Page::Confirm, None)] {
            let _f = plug(&[("B1", At::Android), ("A1", At::SteamOS)]);
            let mut sc = open(p);
            with(|s| {
                s.pick = Some(scan::Device { serial: "B1".into(), mode: scan::Mode::Android, product: scan::PRODUCT.into(), name: String::new(), storage: 64 });
                s.job = job.map(|j| (j, Stop::default()));
            });
            look(&mut sc);
            look(&mut sc);
            assert_eq!(page(), p, "{job:?}");
            assert_eq!(chosen().1, job.is_none() as usize, "it joins the list, once nothing runs");
            assert_eq!(with(|s| s.pick.as_ref().unwrap().serial.clone()).unwrap(), "B1");
        }

        // one is known; a second one comes alone: it joins, and is shown
        let f = plug(&[("A1", At::SteamOS), ("B1", At::Out)]);
        let mut sc = open(Page::Welcome);
        look(&mut sc);
        assert!(!app.get_several(), "as simple as with one");
        f.change(|q| (q[0].at, q[1].at) = (At::Out, At::Out));
        look(&mut sc);
        assert_eq!(app.get_headset(), Headset::Away);
        f.change(|q| q[1].at = At::SteamOS);
        look(&mut sc);
        look(&mut sc);
        assert_eq!((chosen(), app.get_headset(), app.get_several()), (("B1".into(), 2), Headset::Usb, true));
        // the other one is picked: B is there, and is not taken for it, whatever is asked
        with(|s| s.turn(Page::Headset, 1));
        with(|s| s.choose("A1".into()));
        look(&mut sc);
        assert_eq!((app.get_headset(), app.get_serial().as_str(), with(|s| s.who()).unwrap()), (Headset::Away, "A1", "A1".into()));
        let rows: Vec<_> = app.get_headsets().iter().map(|r| (r.shown, r.there, r.listed)).collect();
        assert_eq!(rows, [(true, false, true), (false, true, true)]);
        // a tab each, that stay the same ones as they change
        let tabs = app.get_headsets();
        assert_eq!(tabs.iter().map(|r| r.end.to_string()).collect::<Vec<_>>(), ["A1", "B1"]);
        with(|s| s.choose_tab(1));
        assert_eq!((chosen().0.as_str(), page(), app.get_about().contains("B1")), ("B1", Page::Headset, true));
        assert_eq!(tabs.iter().map(|r| r.shown).collect::<Vec<_>>(), [false, true]);
        with(|s| s.choose_tab(0));
        // an installation that stopped does not hold the window: Help, and from there everything
        with(|s| s.stopped(StopKind::Failed, String::new(), String::new()));
        app.invoke_go(Page::Headset);
        assert_eq!(page(), Page::Stopped, "it would offer to start what is half there");
        app.invoke_go(Page::Help);
        assert_eq!((page(), with(|s| s.at_work()).unwrap(), app.get_aside()), (Page::Help, false, true));
        // ... and back to it, as it was, whatever was looked at meanwhile (somebody "couldn't find a way back", 2026-12-26)
        app.invoke_go(Page::Headset);
        assert_eq!((page(), app.get_aside()), (Page::Headset, true), "the tabs are free, for another headset");
        app.invoke_go(Page::Help);
        with(|s| (s.saves, s.again) = (Some("saves".into()), true));
        app.invoke_back();
        app.invoke_go(Page::Help);
        app.invoke_go(Page::Dead);
        app.invoke_go(Page::Help);
        with(|s| (s.saves, s.again, s.backup) = (None, false, Some("another".into())));
        app.invoke_back();
        assert_eq!((page(), app.get_aside()), (Page::Stopped, false));
        assert_eq!(with(|s| (s.saves.clone(), s.again, s.backup.clone())).unwrap(), (None, false, None), "what it had when Help was opened the second time");
        // the cable came out: the work waits for the headset, and Help is there to read
        with(|s| s.start(Job::Install, work::INSTALL));
        with(|s| s.lost(true));
        app.invoke_go(Page::Help);
        assert_eq!((page(), app.get_aside(), app.get_at_work()), (Page::Help, true, true));
        app.invoke_go(Page::Dead);
        assert_eq!(page(), Page::Dead);
        app.invoke_go(Page::Horizon);
        assert_eq!(page(), Page::Dead, "nothing else is begun beside it");
        with(|s| s.lost(false));
        assert_eq!((page(), app.get_aside()), (Page::Installing, false), "it goes on by itself");
        with(|s| s.job = None);
        with(|s| s.stopped(StopKind::Failed, String::new(), String::new()));
        app.invoke_go(Page::Help);
        // once Horizon OS is back, that installation is not gone on with: it would erase it. Another headset's still is
        for (whose, stays) in [("A1", false), ("B1", true)] {
            settings::set_running(Some(&settings::Running { serial: whose.into(), test: false, dev: false, step: "files".into(), percent: 0, backup: None, saves: None, begun: true, version_known: false, beside: false, size: 0.0, replace: false }));
            settings::whole("A1");
            assert_eq!(settings::running().is_some(), stays);
        }
        settings::set_running(None);
        // on Help, nothing changes it by itself
        with(|s| s.turn(Page::Help, 1));
        f.change(|q| q[1].at = At::Out);
        look(&mut sc);
        f.change(|q| q[1].at = At::SteamOS);
        look(&mut sc);
        look(&mut sc);
        assert_eq!(chosen().0, "A1");
        // one after the other off the list: nothing is done to them, and after the last one the app is as new
        with(|s| s.forget("A1"));
        assert_eq!((chosen(), page()), (("B1".into(), 1), Page::Help));
        with(|s| s.forget("B1"));
        for _ in 0..5 {
            look(&mut sc);
        }
        assert_eq!((chosen(), page()), ((String::new(), 0), Page::Welcome), "still plugged in, it does not come back by itself");
        assert_eq!(settings::load(), fresh);
        assert!(f.done("A1").is_empty() && f.done("B1").is_empty());
        // plugged in again, it does
        f.change(|q| q[1].at = At::Out);
        for _ in 0..3 {
            look(&mut sc);
        }
        f.change(|q| q[1].at = At::SteamOS);
        look(&mut sc);
        assert_eq!((chosen(), page()), (("B1".into(), 1), Page::Headset));
        drop(f);

        // the app starts again after an installation that was cut: it is offered to go on with, unless its headset is back in Horizon OS
        for (whose, at, kind, stays) in [
            ("A1", At::Android, StopKind::Crashed, false),
            ("B1", At::Android, StopKind::Crashed, true), // another headset's
            ("A1", At::Bootloader, StopKind::Crashed, true),
            ("A1", At::Android, StopKind::Failed, true), // it stopped just now: the page says why
        ] {
            let _f = plug(&[("A1", at)]);
            let mut sc = open(Page::None);
            settings::set_running(Some(&settings::Running { serial: whose.into(), test: false, dev: false, step: "files".into(), percent: 0, backup: None, saves: None, begun: true, version_known: false, beside: false, size: 0.0, replace: false }));
            with(|s| {
                s.pick = Some(scan::Device { serial: whose.into(), mode: scan::Mode::Bootloader, product: scan::PRODUCT.into(), name: String::new(), storage: 0 });
                s.stopped(kind, String::new(), String::new());
            });
            look(&mut sc);
            assert_eq!((page() == Page::Stopped, settings::running().is_some()), (stays, stays), "{whose} {kind:?}");
            if !stays {
                assert!(page() == Page::Welcome && with(|s| s.pick.is_none()).unwrap(), "from the first page");
            }
        }
        settings::set_running(None);

        // installed again from Help while Horizon OS is on it: with the checks and the backup, not at the last question at once
        let f = plug(&[("C1", At::Android)]); // (its own number: what is read of it may come after the next part has begun)
        let mut sc = open(Page::Help);
        look(&mut sc);
        app.invoke_reinstall();
        assert!(!with(|s| s.again).unwrap() && page() != Page::Confirm, "{:?}", page());
        drop(f);

        // --- an old headset, from its backup to the question before the installation
        use engine::fake::Updater;
        let v7 = "oculus/vr_monterey/monterey:7.1.1/NGI77B/333700.3780.0:user/release-keys";
        let pads = |v: &str| ["Left", "Right"].map(|s| format!("Paired device: x, Type: {s}, Firmware: {v}, Battery: 60%\n")).concat();
        let old = |updater| {
            let f = plug(&[("A1", At::Android)]);
            f.change(|q| (q[0].build, q[0].pads, q[0].updater) = ((v7.into(), "1564600671".into()), pads("1.12.1"), updater));
            let sc = open(Page::Backup);
            let d = scan::Device { serial: "A1".into(), mode: scan::Mode::Android, product: scan::PRODUCT.into(), name: String::new(), storage: 64 };
            with(|s| {
                s.facts = Facts { storage: 64, meta: meta::versions(&d), ..Default::default() };
                s.pick = Some(d);
                s.after_backup();
            });
            assert_eq!(page(), Page::MetaOffer);
            (f, sc)
        };
        let until = |sc: &mut scan::Scanner, to: Page| {
            for _ in 0..600 {
                look(sc);
                if page() == to {
                    return;
                }
                std::thread::sleep(Duration::from_millis(20));
            }
            panic!("{:?} and not {to:?}", page());
        };
        let (f, mut sc) = old(Updater::Takes);
        assert_eq!((app.get_meta_versions().as_str(), app.get_meta_keeps().as_str()), ("Horizon OS v7 → v50", ""), "no backup to speak of");
        with(State::update_meta);
        assert!(settings::updating().is_some_and(|u| u.serial == "A1" && u.storage == 64) && app.get_locked_open());
        until(&mut sc, Page::Pads);
        assert!(!app.get_locked_open(), "nothing is lost by closing the app there");
        f.change(|q| q[0].pads = pads("1.17.2"));
        until(&mut sc, Page::Confirm);
        assert!(settings::updating().is_none() && with(|s| s.facts.need()).unwrap() == Need::Nothing);
        drop(f);
        // refused, then updated in the headset by hand: its page goes on by itself; nobody waits for the controllers
        let (f, mut sc) = old(Updater::Refuses);
        with(State::update_meta);
        until(&mut sc, Page::MetaStopped);
        look(&mut sc);
        assert_eq!((page(), app.get_meta_why()), (Page::MetaStopped, t("meta-refused").into()));
        f.change(|q| q[0].build.0 = meta::LAST.into());
        until(&mut sc, Page::Pads);
        app.on_skip_pads(|| {
            with(|s| s.job.as_ref().unwrap().1.stop());
        });
        app.invoke_skip_pads();
        until(&mut sc, Page::Confirm);
        drop(f);
        // the app ended in the middle, and is started again
        let (f, _) = old(Updater::Takes);
        let mut sc = open(Page::None);
        with(|s| s.update_goes_on(Updating { serial: "A1".into(), storage: 64, backup: Some("gone.q1backup".into()), saves: None }));
        assert_eq!((page(), with(|s| s.backup.is_none())), (Page::MetaStopped, Some(true)));
        with(State::update_meta);
        until(&mut sc, Page::Pads);
        f.change(|q| q[0].pads = pads("1.17.2"));
        until(&mut sc, Page::Confirm);
        drop(f);

        // --- SteamOS kept, Horizon OS back, then SteamOS again in the middle of an installation
        engine::fake::image();
        let d = std::env::temp_dir().join(format!("q1app-gui-kept-{}", std::process::id()));
        std::fs::create_dir_all(&d).unwrap();
        // (another headset is plugged in all along: nothing is done to it)
        let f = plug(&[("A1", At::SteamOS), ("B1", At::Android)]);
        let mut sc = open(Page::Welcome);
        with(|s| (s.settings.backups, s.dev) = (d.clone(), true));
        look(&mut sc);
        assert_eq!((page(), app.get_can_keep()), (Page::Headset, true));
        with(|s| {
            s.turn(Page::Keep, 1);
            s.show_keep();
        });
        // (20 GB in use, 4.3 of them the swap file: 12.4 at most in the file)
        assert_eq!(app.get_steamos_size().as_str(), tf("at-most", &[&bytes(with(|s| s.steamos_size().unwrap().file).unwrap())]));
        with(|s| s.operate(Job::Keep, None));
        assert!(app.get_operation_cancels() && !app.get_locked_open());
        // closed in the middle of it: the question, and the work goes on
        assert!(!app.get_cancel_asks() && close_asks(&app) && app.get_cancel_asks());
        app.set_cancel_asks(false);
        let done = |sc: &mut scan::Scanner| {
            for _ in 0..600 {
                look(sc);
                if with(|s| s.job.is_none()).unwrap() {
                    return;
                }
                std::thread::sleep(Duration::from_millis(20));
            }
            panic!("it does not end");
        };
        done(&mut sc);
        assert_eq!((page(), app.get_operation_done(), app.get_operation_folder(), f.at("A1")), (Page::Operation, true, true, At::SteamOS));
        assert!(app.get_operation_end().contains("SteamOS 1.0.0"), "{}", app.get_operation_end());
        // the headset's page says how many there are to put back
        with(|s| s.turn(Page::Headset, 1));
        for _ in 0..200 {
            if app.get_backup_count() == "1" {
                break;
            }
            look(&mut sc);
        }
        assert_eq!((app.get_backup_count().as_str(), app.get_saves_count().as_str()), ("1", "0"));
        with(|s| s.turn(Page::Operation, 0));
        let kept = with(|s| s.settings.steamos_backups["A1"].clone()).unwrap();
        // the way back, without another backup: SteamOS' own is not offered for it, and the page knows that it was just made
        app.invoke_go(Page::Horizon);
        assert!(page() == Page::Horizon && app.get_keep_first(), "until the folder has answered");
        let made = with(|s| s.steamos_made.clone());
        assert_eq!(made.as_deref(), Some(""));
        for _ in 0..200 {
            if app.get_horizon_ready() && !app.get_keep_first() {
                break;
            }
            look(&mut sc);
        }
        assert_eq!((app.get_horizon_ready(), app.get_horizon_choices().row_count()), (true, 1), "as new, and nothing else");
        let made = with(|s| s.steamos_made.clone()).unwrap();
        assert!(!app.get_keep_first() && made.len() == 16 && app.get_keep_first_text().ends_with(&tf("last-backup", &[&made])), "{}", app.get_keep_first_text());
        with(|s| s.operate(Job::Horizon, None));
        done(&mut sc);
        assert_eq!((f.at("A1"), chosen().1), (At::Android, 0));
        // it is installed again: its SteamOS is offered, and put back on it alone
        let a1 = scan::Device { serial: "A1".into(), mode: scan::Mode::Android, product: scan::PRODUCT.into(), name: String::new(), storage: 64 };
        with(|s| {
            s.pick = Some(a1);
            s.look_back();
            s.turn(Page::Confirm, 1);
        });
        for _ in 0..200 {
            if app.get_steamos_ready() {
                break;
            }
            look(&mut sc);
        }
        assert!(app.get_steamos_found().starts_with("SteamOS 1.0.0, "), "{}", app.get_steamos_found());
        with(|s| {
            s.restore_from = Page::Confirm;
            s.turn(Page::Restore, 1);
            assert_eq!((s.restores().as_str(), s.steamos[0].1.as_path()), ("A1", kept.as_path()));
            s.operate(Job::Restore, Some(kept.clone()));
        });
        done(&mut sc);
        assert_eq!((page(), app.get_operation_why().as_str(), f.at("A1"), chosen()), (Page::Operation, "", At::SteamOS, ("A1".into(), 1)));
        // a file that is gone: its page says why, and the headset is as it was
        with(|s| s.operate(Job::Restore, Some(d.join("gone.q1backup"))));
        done(&mut sc);
        assert!(page() == Page::Restore && !app.get_operation_why().is_empty() && f.at("A1") == At::SteamOS);
        assert!(f.done("B1").is_empty() && f.at("B1") == At::Android);
        drop(f);
        std::fs::remove_dir_all(&d).unwrap();

        // --- the games' saves: from Horizon OS to Encore through an installation, and back with Horizon OS
        std::fs::create_dir_all(&d).unwrap();
        let f = plug(&[("A1", At::Android)]);
        let save = "/sdcard/Android/data/com.example.game/files/slot1";
        f.change(|q| {
            q[0].packages = vec!["com.example.game"];
            q[0].sdcard.insert(save.into(), (b"Horizon".to_vec(), 1_766_580_000));
        });
        let mut sc = open(Page::Checks);
        with(|s| (s.settings.backups, s.dev) = (d.clone(), true));
        look(&mut sc);
        let a1 = scan::Device { serial: "A1".into(), mode: scan::Mode::Android, product: scan::PRODUCT.into(), name: String::new(), storage: 64 };
        with(|s| {
            (s.pick, s.facts) = (Some(a1), Facts { storage: 64, ..Default::default() });
            s.turn(Page::Backup, 1);
        });
        let box_says = |sc: &mut scan::Scanner| {
            for _ in 0..300 {
                look(sc);
                if with(|s| s.saves_sum.is_some()).unwrap() {
                    return app.get_saves_text().to_string();
                }
                std::thread::sleep(Duration::from_millis(10));
            }
            panic!("no saves");
        };
        assert!(app.get_saves_text().contains('…') && app.get_keep_saves(), "it can be left alone before the headset answers");
        assert_eq!(box_says(&mut sc), tf("saves-keep", &[&Sum { games: 1, bytes: 7 }.text()]));
        // without a backup: the saves alone, and the headset does not restart for them
        app.invoke_no_backup();
        assert_eq!((page(), app.get_saves_only()), (Page::BackingUp, true));
        until(&mut sc, Page::Confirm);
        assert!(app.get_saves_made().contains(&t("saves-not-all")), "what is kept is not said to be all: {}", app.get_saves_made());
        assert!( !app.get_backup_made() && f.done("A1").is_empty());
        app.invoke_back();
        app.invoke_no_backup();
        assert_eq!((page(), app.get_saves_text().as_str()), (Page::Confirm, ""), "once is enough");
        app.invoke_install();
        assert!(settings::running().unwrap().saves.is_some(), "an app that ends knows of them at its next start");
        until(&mut sc, Page::Done);
        assert!(!app.get_saves_failed() && app.get_saves_back().contains("Encore"), "{}", app.get_saves_back());
        assert!(app.get_saves_back().contains(&t("saves-not-all")));
        let encore = |f: &engine::fake::Fake| {
            let mut e = Default::default();
            f.change(|q| e = q[0].encore.clone());
            e
        };
        assert_eq!(encore(&f)["com.example.game/data/files/slot1"].0, b"Horizon");
        // back to Horizon OS: Encore's saves first
        look(&mut sc);
        app.invoke_go(Page::Horizon);
        box_says(&mut sc);
        app.set_keep_first(false);
        f.change(|q| q[0].encore.values_mut().for_each(|v| v.0 = b"Encore".to_vec()));
        app.invoke_to_horizon();
        done(&mut sc);
        assert_eq!((page(), app.get_operation_why().as_str(), f.at("A1")), (Page::Operation, "", At::Android));
        assert!(app.get_operation_end().contains(&t("saves-later")), "{}", app.get_operation_end());
        // the game is installed again there: its page puts the last ones back
        with(|s| s.settings.chosen = "A1".into());
        app.invoke_operation_close();
        look(&mut sc);
        with(|s| s.turn(Page::Headset, 1));
        assert!(app.get_can_saves());
        app.invoke_go(Page::Saves);
        for _ in 0..200 {
            if app.get_saves_ready() {
                break;
            }
            look(&mut sc);
        }
        assert_eq!((app.get_saves_choices().row_count(), app.get_saves_choices().row_data(0).unwrap().name.contains("SteamOS")), (2, true));
        app.invoke_put_saves();
        done(&mut sc);
        assert_eq!((page(), app.get_operation_why().as_str(), app.get_operation_folder()), (Page::Operation, "", true));
        assert!(app.get_operation_end().contains(&t("saves-replaced")));
        f.change(|q| assert_eq!(q[0].sdcard[save].0, b"Encore"));
        // nothing is erased when they were wanted and could not be kept (a file where the folder should be)
        f.change(|q| (q[0].at, q[0].steamos) = (At::SteamOS, true));
        with(|s| s.settings.backups = d.join("file"));
        std::fs::write(d.join("file"), "x").unwrap();
        for _ in 0..3 {
            look(&mut sc);
        }
        app.invoke_go(Page::Horizon);
        box_says(&mut sc);
        app.set_keep_first(false);
        f.change(|q| q[0].done.clear());
        app.invoke_to_horizon();
        done(&mut sc);
        assert!(page() == Page::Horizon && !app.get_operation_why().is_empty() && f.at("A1") == At::SteamOS && !f.done("A1").contains(&"/stock".into()));
        drop(f);
        std::fs::remove_dir_all(d).unwrap();
        STATE.with(|s| *s.borrow_mut() = None);

        // the desktop took the mouse to move the window, and its release never came (Linux): the next click is the button's it is on
        if cfg!(target_os = "linux") {
            use slint::platform::{PointerEventButton::Left, WindowEvent};
            let w = ui.window();
            w.set_size(slint::PhysicalSize::new(1280, 800));
            let _ = ui.show();
            let to = |x: f32, y: f32| w.dispatch_event(WindowEvent::PointerMoved { position: slint::LogicalPosition::new(x, y) });
            let down = |x: f32, y: f32| w.dispatch_event(WindowEvent::PointerPressed { position: slint::LogicalPosition::new(x, y), button: Left });
            let up = |x: f32, y: f32| w.dispatch_event(WindowEvent::PointerReleased { position: slint::LogicalPosition::new(x, y), button: Left });
            app.set_settings_open(false);
            for _ in 0..2 {
                to(640.0, 22.0);
                down(640.0, 22.0);
                std::thread::sleep(Duration::from_millis(5));
                slint::platform::update_timers_and_animations();
            }
            let gear = 1280.0 - 3.5 * 48.0;
            to(gear, 22.0);
            down(gear, 22.0);
            up(gear, 22.0);
            assert!(app.get_settings_open(), "the title bar still holds the mouse");
        }
    }

    #[test]
    fn a_new_headset_does_not_take_the_place_of_the_one_that_is_shown() {
        let mut set = Settings::default();
        joins(&mut set, k("A1"), &["A1".into()], Page::Headset, false);
        assert!(!joins(&mut set, k("B1"), &["B1".into(), "A1".into()], Page::Help, false));
        assert_eq!((set.chosen.as_str(), set.headsets.len()), ("A1", 2));
        // (alone, it is shown: Settings::follows, on the headset's page only)
        assert!(!joins(&mut set, k("B1"), &["B1".into()], Page::Help, false) && set.chosen == "A1");
        // one without SteamOS was shown, and is still there with it: it stays
        set.chosen = "D1".into();
        joins(&mut set, k("D1"), &["D1".into()], Page::Headset, false);
        assert_eq!((set.chosen.as_str(), set.headsets.len()), ("D1", 3));
    }

    #[test]
    fn small_words() {
        assert_eq!(name("1.0.0", "3-abcdef1234"), "1.0.0");
        assert_eq!(name("", "3-abcdef1234"), "abcdef1");
        assert_eq!((end_of("1PEXAMPLE04F2A"), end_of("A1"), end_of("")), ("04F2A", "A1", ""));
        assert_eq!((capital("số sê-ri 1"), capital("")), ("Số sê-ri 1".into(), String::new()));
        assert_eq!(shown([70, 70, 70]), [255, 255, 255]);
        assert_eq!(shown([12, 32, 70])[2], 255);
    }

    #[test]
    fn every_step_has_a_name() {
        for (n, _) in work::INSTALL.iter().chain(work::REPAIR).chain(meta::STEPS).chain(&[
            ("charge", 0.0),
            ("copy", 0.0),
            ("check", 0.0),
            ("erase", 0.0),
            ("system", 0.0),
            ("sysfiles", 0.0),
            ("data", 0.0),
            ("stock", 0.0),
            ("restart", 0.0),
            ("saves", 0.0),
            ("steamos", 0.0),
        ]) {
            assert!(!step_name(n).starts_with("step-") && !step_name(n).starts_with("op-"), "{n}");
        }
    }
}
