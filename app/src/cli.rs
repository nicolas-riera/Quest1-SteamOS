//! The command line, on Linux: `q1steamos install`, `status`... The same engine and the same words as the window.
use crate::engine::backup::System;
use crate::engine::meta::{self, Need, Versions};
use crate::engine::saves;
use crate::engine::work::{self, Course, Facts, Work};
use crate::engine::{self, Event, Fault, Stop, Tell, agent, backup, cable, headset, scan, tools, web};
use crate::lang::{self, bytes, t, tf};
use crate::settings::{self, Known, Running, Settings, Updating};
use crate::{logs, sys};
use std::io::{IsTerminal, Write};
use std::path::PathBuf;
use std::process::ExitCode;
use std::sync::atomic::Ordering;
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

const COMMANDS: &[(&str, &[&str])] = &[
    ("install", &["install", "resume", "check"]),
    ("backup", &["backup", "restore", "saves"]),
    ("headset", &["status", "files", "shell", "update", "rollback", "repair", "stock", "logs"]),
];

// --- colours, only in a terminal ------------------------------------------------------------------------------------------------
fn paint(code: &str, s: &str) -> String {
    if std::io::stdout().is_terminal() && std::env::var_os("NO_COLOR").is_none() { format!("\x1b[{code}m{s}\x1b[0m") } else { s.into() }
}
fn bold(s: &str) -> String {
    paint("1", s)
}
fn blue(s: &str) -> String {
    paint("38;2;91;184;255", s)
}
fn good(s: &str) -> String {
    paint("38;2;126;212;146", s)
}
fn warn(s: &str) -> String {
    paint("38;2;242;193;78", s)
}
fn bad(s: &str) -> String {
    paint("38;2;255;148;134", s)
}

#[derive(Default)]
struct Options {
    device: Option<String>,
    to: Option<PathBuf>,
    backup: Option<PathBuf>,
    json: bool,
    wait: bool,
    close: bool,
    report: bool,
    yes: bool,
    /// A release, though there is a version built on this PC.
    release: bool,
    /// The one built on this PC, asked for.
    dev: bool,
    /// Install type: whole-device (default) or beside Horizon OS in a file.
    beside: bool,
    /// Size of the beside image in GiB (default 24).
    size: f64,
    /// Deliberately change an existing dual-boot headset to SteamOS only (formats userdata).
    replace: bool,
    rest: Vec<String>,
}

pub fn run(args: &[String]) -> ExitCode {
    #[cfg(unix)]
    sys::more_files();
    let mut set = settings::load();
    let mut o = Options::default();
    let mut language = set.language.clone();
    let mut words = Vec::new();
    let mut it = args.iter().cloned();
    while let Some(a) = it.next() {
        match a.as_str() {
            "--" => o.rest.extend(it.by_ref()),
            "--lang" => language = it.next().unwrap_or_default(), // (for this once: it is not kept)
            "--channel" => {
                let c = it.next();
                set.test_versions = c.as_deref() == Some("test");
                o.dev = c.as_deref() == Some("dev");
                o.release = !o.dev;
            }
            "--serial" | "--device" => o.device = it.next(),
            "--to" => o.to = it.next().map(Into::into),
            "--backup" => o.backup = it.next().map(Into::into),
            "--json" => o.json = true,
            "--wait" => o.wait = true,
            "--close" => o.close = true,
            "--report" => o.report = true,
            "--yes" => o.yes = true,
            "--beside" => o.beside = true,
            "--size" => {
                // a wrong number is refused, not silently turned into 24 GiB (update.py and the agent
                // refuse loudly; the CLI must too)
                let said = it.next();
                match said.as_deref().map(|s| s.parse::<f64>()) {
                    Some(Ok(n)) if (16.0..=1024.0).contains(&n) => o.size = n,
                    _ => {
                        eprintln!("{}", tf("err-size", &[said.as_deref().unwrap_or("16–1024")]));
                        return ExitCode::from(2);
                    }
                }
            }
            "--replace" => o.replace = true,
            "--version" => {
                println!("{}", crate::VERSION);
                return ExitCode::SUCCESS;
            }
            "-h" | "--help" => words.insert(0, "help".to_string()),
            _ => words.push(a),
        }
    }
    lang::choose(&language);
    logs::enable(set.logs);
    let command = words.first().cloned().unwrap_or("help".into());
    logs::line(&format!("q1steamos {command}"));
    if command == "help" {
        help();
        return ExitCode::SUCCESS;
    }
    o.rest.splice(0..0, words.into_iter().skip(1));
    crate::update::clean();
    if settings::running().is_none() && settings::updating().is_none() {
        own_update(&mut set);
    }
    let mut c = Cli { set, o, version_known: false };
    let r = match command.as_str() {
        "install" => c.install(),
        "resume" => c.resume(),
        "check" => c.checks().map(|_| ()),
        "backup" => c.backup_only(),
        "restore" => c.restore(),
        "saves" => c.saves(),
        "status" => c.status(),
        "files" => c.files(),
        "shell" => return c.shell(),
        "update" => c.update(),
        "rollback" => c.rollback(),
        "repair" => c.repair(),
        "stock" => c.stock(),
        "logs" => c.logs(),
        x => {
            eprintln!("{}\n", bad(&tf("cli-unknown", &[x])));
            help();
            return ExitCode::from(2);
        }
    };
    tools::end();
    match r {
        Ok(()) => ExitCode::SUCCESS,
        Err(Fault::Cancelled) => {
            println!("{}", t("cli-nothing-done"));
            ExitCode::from(1)
        }
        Err(e) => {
            logs::line(&format!("{command}: {}", e.english()));
            eprintln!("{}", bad(&said(&e)));
            ExitCode::from(1)
        }
    }
}

fn said(e: &Fault) -> String {
    match e {
        Fault::Room(n) => tf("backup-full-help", &[&bytes(*n)]),
        e => e.to_string(),
    }
}

fn help() {
    println!("{}  {}\n", bold("Quest1-SteamOS"), t("cli-about"));
    for (g, names) in COMMANDS {
        println!("{}", bold(&t(&format!("cli-group-{g}"))));
        for n in *names {
            println!("  {}{}", blue(&format!("{n:<13}")), t(&format!("cli-{n}")));
        }
        println!();
    }
    println!("{}  --lang CODE   --channel stable|test|dev   --serial NUMBER   --beside --size GiB   --replace   --json   --help", bold(&t("cli-options")));
}

/// The program is made the last one before anything else, as the window's; it goes on by itself in the new one.
fn own_update(set: &mut Settings) {
    if let Some(r) = crate::update::wanted(set) {
        println!("{}", tf("app-update-get", &[&r.name()]));
        if crate::update::replace(&r, |_, _| {}).is_ok() {
            // (not `set`, which holds what this command line asked for)
            let mut s = settings::load();
            s.app_sum = r.app.map(|a| a.2).unwrap_or_default();
            settings::save(&s);
            use std::os::unix::process::CommandExt;
            let me = std::env::var_os("APPIMAGE").map(PathBuf::from).or_else(|| std::env::current_exe().ok());
            if let Some(me) = me {
                let _ = std::process::Command::new(me).args(std::env::args_os().skip(1)).exec();
            }
        }
    }
}

fn ask(question: &str) -> String {
    print!("{question}");
    let _ = std::io::stdout().flush();
    let mut s = String::new();
    let _ = std::io::stdin().read_line(&mut s);
    s.trim().to_string()
}

fn title(n: u32, part: &str) {
    println!("\n{} {}\n", blue(&format!("[{n}/4]")), bold(&t(part)));
}

struct Cli {
    set: Settings,
    o: Options,
    /// Horizon OS' version was asked for and shown (settings::Running).
    version_known: bool,
}

impl Cli {
    fn channel(&self) -> web::Channel {
        if self.set.test_versions { web::Channel::Test } else { web::Channel::Stable }
    }

    /// The version an installation takes: the one built on this PC when there is one.
    fn installs(&self) -> web::Channel {
        if !self.o.release && web::local().is_some() { web::Channel::Local } else { self.channel() }
    }

    fn agree(&self, question: &str) -> engine::Res<()> {
        if self.o.yes || ask(&tf("cli-confirm", &[question])).to_lowercase().starts_with(&t("cli-yes")) { Ok(()) } else { Err(Fault::Cancelled) }
    }

    /// What erases the headset asks for a word, not for a key.
    fn erase(&self) -> engine::Res<()> {
        let w = t("cli-word");
        if self.o.yes || ask(&tf("cli-type-word", &[&w])).to_lowercase() == w { Ok(()) } else { Err(Fault::Cancelled) }
    }

    // --- the headset to work on ----------------------------------------------------------------------------------------------------
    fn pick(&self) -> engine::Res<scan::Device> {
        println!("{}", t("connect"));
        println!("  1. {}\n  2. {}\n", t("cli-plug-1"), t("cli-plug-2"));
        print!("{} ", t("waiting-headset"));
        let _ = std::io::stdout().flush();
        let mut scanner = scan::Scanner::default();
        let mut told = String::new();
        loop {
            let all = scanner.look().devices;
            let quests: Vec<_> =
                all.iter().filter(|d| d.is_quest()).filter(|d| self.o.device.as_ref().is_none_or(|e| d.serial.ends_with(e.as_str()))).collect();
            match quests.len() {
                0 => {
                    // each other device is named once
                    let others: Vec<_> = all.iter().filter(|d| !d.product.is_empty() && !d.is_quest()).map(scan::title).collect();
                    let names = others.join(", ");
                    if !names.is_empty() && names != told {
                        println!("\n  {} {:<18} {}\n{}", bad("✕"), t("check-model"), names, tf("wrong-text", &[&names]));
                        told = names;
                    }
                }
                1 => {
                    println!("{}\n", good(&t("cli-recognised")));
                    return Ok(quests[0].clone());
                }
                n => {
                    println!("\n");
                    for (i, d) in quests.iter().enumerate() {
                        println!(
                            "  {}  {}   {} {}   {}   {}",
                            bold(&(i + 1).to_string()),
                            bold(&scan::title(d)),
                            d.storage,
                            t("unit-gb"),
                            d.serial,
                            good(&t("compatible"))
                        );
                    }
                    println!("\n{}", t("cli-only-that"));
                    if let Some(d) = ask(&tf("cli-which", &[&n.to_string()])).parse::<usize>().ok().and_then(|i| quests.get(i.wrapping_sub(1))) {
                        return Ok((*d).clone());
                    }
                }
            }
            std::thread::sleep(Duration::from_millis(900));
        }
    }

    fn checks(&self) -> engine::Res<(scan::Device, Facts)> {
        let d = self.pick()?;
        let stop = Stop::default();
        let mut f = Facts { storage: d.storage, battery: work::battery(&d), rates: work::rates(&d), meta: meta::versions(&d), unlocked: None, others: cable::others(), layout: String::new() };
        f.unlocked = Some(work::unlocked(&d, &stop)?);
        let mut last = String::new();
        loop {
            let l = work::checks(&f, sys::free_space(&sys::cache_dir()), Some(web::online()));
            let mut text = String::new();
            for c in &l {
                let ok = c.ok != Some(false);
                let mark = if !ok { bad("✕") } else if c.help.is_empty() { good("✓") } else { warn("!") };
                text += &format!(
                    "  {} {:<18} {}\n",
                    mark,
                    bold(&t(&format!("check-{}", c.id))),
                    if ok { c.value.clone() } else { bad(&c.value) }
                );
                if !c.help.is_empty() {
                    text += &format!("    {:<18} {}\n", "", c.help);
                }
            }
            if text != last {
                println!("{text}");
                last = text;
            }
            if f.unlocked == Some(false) {
                println!("{}\n{}\n{}", warn(&t("locked-warning")), t("cli-queststack"), blue("https://github.com/starseed12345/QuestStack"));
                return Err(Fault::Told("locked", Vec::new()));
            }
            if l.iter().all(|c| c.ok == Some(true)) {
                println!("{}", bold(&t("checks-ok")));
                return Ok((d, f));
            }
            println!("{}", t("checks-wait"));
            std::thread::sleep(Duration::from_secs(5));
            f.battery = work::battery(&d).or(f.battery);
            f.others = cable::others();
        }
    }

    // --- the bar -----------------------------------------------------------------------------------------------------------------
    /// The engine's side of a long work, with its bar on the terminal.
    fn work(&self, serial: &str, steps: &[(&str, f64)], names: fn(&str) -> String) -> (Work, Arc<Bar>) {
        let bar = Arc::new(Bar {
            c: Mutex::new(Course::new(steps)),
            since: Instant::now(),
            drawn: Mutex::new((Instant::now() - Duration::from_secs(9), String::new())),
            names,
            led: Mutex::new(None),
            before: Mutex::new((0, 0)),
            kept: Mutex::new(None),
            crept: Mutex::new((Instant::now(), false)),
        });
        let b = bar.clone();
        let tell: Tell = Arc::new(move |e| b.event(e));
        (Work { serial: serial.into(), channel: self.installs(), logs: true, tell, stop: Stop::default() }, bar)
    }

    // --- installing -----------------------------------------------------------------------------------------------------------------
    fn install(&mut self) -> engine::Res<()> {
        title(1, "part-headset");
        let (d, mut f) = self.checks()?;
        self.version_known = f.meta.is_some();
        if self.o.beside && self.o.replace {
            return Err(Fault::Other("--beside and --replace cannot be combined".into()));
        }
        if self.o.beside {
            // Install beside Horizon OS: keep Horizon OS and its data, no wipe.
            println!("{}\n", bold(&t("install-beside")));
            let (serial, storage) = (d.serial.clone(), f.storage);
            self.confirm_beside(&serial, storage)?;
            self.go_beside(&serial, storage, None, None)
        } else {
            title(2, "part-backup");
            let saves = self.keep_saves(&d.serial, System::Horizon, &f.meta.as_ref().map(|v| v.name.clone()).unwrap_or_default())?;
            println!("{}\n", bold(&t("backup")));
            let size = backup::estimate(&d);
            println!(
                "  {}  {}   {}",
                bold("1"),
                t("backup-yes"),
                size.map_or(String::new(), |n| format!("{}, {}", tf("at-most", &[&bytes(n.file)]), tf("minutes", &[&(n.seconds() / 60 + 1).to_string()])))
            );
            println!("  {}  {}   {}\n", bold("2"), t("backup-no"), t("cli-everything-lost"));
            let mut kept = None;
            if !self.o.yes && ask(&t("cli-choice")) == "1" {
                let folder = self.o.to.clone().unwrap_or(self.set.backups.clone());
                let other = ask(&tf("cli-folder", &[&folder.to_string_lossy()]));
                kept = Some(self.save(&d, if other.is_empty() { folder } else { other.into() }, &f.meta.clone().unwrap_or_default())?);
            }
            self.meta(&d.serial, &mut f, kept.clone(), saves.clone())?;
            self.confirm(&d.serial, f.storage, kept, saves)
        }
    }

    /// The beside confirmation page: asks, and the caller goes on (with what the user agreed to).
    fn confirm_beside(&mut self, _serial: &str, _storage: u32) -> engine::Res<()> {
        title(3, "part-confirm");
        let size = if self.o.size >= 16.0 { self.o.size } else { 24.0 };
        println!("{}\n", bad(&t("confirm-beside")));
        println!("  {}  {}", good(&t("kept")), t("erased-beside"));
        println!("  {}  {}", good(&t("kept")), t("kept-text"));
        println!("  {}  {size} {}", t("beside-size"), t("unit-gb"));
        println!("  {}  {}", t("steamos-version"), match self.installs() {
            web::Channel::Local => format!("{} {}", t("channel-dev"), web::local().map_or(String::new(), |l| l.1)),
            c => c.name().into(),
        });
        println!();
        self.agree(&t("cli-beside-now"))
    }

    /// The beside install, asked for and confirmed: a fresh one, or the go on after a confirm_beside.
    fn go_beside(&mut self, serial: &str, storage: u32, kept: Option<PathBuf>, saves: Option<PathBuf>) -> engine::Res<()> {
        let size = if self.o.size >= 16.0 { self.o.size } else { 24.0 };
        settings::set_running(None);
        self.go_as(serial, storage, kept, saves, work::InstallType::Beside, size, false)
    }

    /// The games' saves in a file, when there are some and the user wants it: before the headset leaves its system.
    fn keep_saves(&self, serial: &str, system: System, version: &str) -> engine::Res<Option<PathBuf>> {
        let sum = match saves::look(serial, system, &Stop::default()) {
            Ok(s) if s.games > 0 => s,
            r => {
                if let Err(e) = r {
                    logs::line(&format!("saves: {}", e.english()));
                }
                return Ok(None);
            }
        };
        if self.agree(&tf("saves-keep", &[&sum.text()])).is_err() {
            return Ok(None);
        }
        self.take_saves(serial, system, version, sum.seconds()).map(Some)
    }

    fn take_saves(&self, serial: &str, system: System, version: &str, seconds: f64) -> engine::Res<PathBuf> {
        let (w, bar) = self.work(serial, &[("saves", seconds)], copy_name);
        let r = w.keep_saves(system, version, &self.o.to.clone().unwrap_or(self.set.backups.clone()));
        bar.end(r.is_ok());
        let p = r?;
        println!("{} {}: {}\n{}\n", good("✓"), t("saves-kept"), p.display(), saves::first_line(&p).map_or(String::new(), |h| h.told()));
        Ok(p)
    }

    /// The saves alone: of the system that runs there into a file, or a file's to its games.
    fn saves(&mut self) -> engine::Res<()> {
        let (serial, system, version) = if headset::link() == headset::Link::On {
            let serial = self.there()?;
            let k = headset::state()?;
            (serial, System::SteamOS, crate::words::name(&k.release, &k.version))
        } else {
            let d = self.pick()?;
            let v = meta::versions(&d).map(|v| v.name).unwrap_or_default();
            (d.serial, System::Horizon, v)
        };
        let Some(p) = self.o.rest.first().map(PathBuf::from) else {
            return self.take_saves(&serial, system, &version, 30.0).map(|_| ());
        };
        let h = saves::check(&p)?;
        println!("{}  {}, {}\n{}", bold(&t("saves")), h.title(), h.made, h.told());
        self.agree(&t("restore"))?;
        let (w, bar) = self.work(&serial, &[("saves", saves::Sum::of(&h).seconds())], copy_name);
        let r = w.put_saves(&p, system, &self.set.backups);
        bar.end(r.is_ok());
        println!("{} {}\n{}", good("✓"), good(&t("saves-back")), crate::words::back_text(&r?));
        Ok(())
    }

    fn confirm(&mut self, serial: &str, storage: u32, kept: Option<PathBuf>, saves: Option<PathBuf>) -> engine::Res<()> {
        title(3, "part-confirm");
        println!("{}\n", bad(&t("confirm")));
        let row = |k: &str, v: String| println!("  {:<16} {v}", k);
        row(&t("part-backup"), if kept.is_some() { good(&t("cli-done-checked")) } else { bad(&t("cli-none-lost")) });
        if let Some(h) = saves.as_deref().and_then(saves::first_line) {
            row(&t("saves"), good(&h.told().replace('\n', ". ")));
        }
        row(&bad(&t("erased")), t("erased-text"));
        let steamos = backup::latest(serial.into(), self.set.backups.clone(), self.set.backups_of(serial), Some(System::SteamOS));
        if let Some((h, p)) = steamos {
            println!("  {}  {}, {}\n  {}", good(&t("steamos-backup-there")), h.title(), h.made, blue(&format!("q1steamos restore \"{}\"", p.display())));
        }
        row(&good(&t("kept")), t("kept-text"));
        row(&t("steamos-version"), match self.installs() {
            web::Channel::Local => format!("{} {}", t("channel-dev"), web::local().map_or(String::new(), |l| l.1)),
            c => c.name().into(),
        });
        println!();
        if let Err(e) = self.erase() {
            // after a backup it is in the installer, where neither adb nor fastboot would find it again
            work::leave(serial);
            return Err(e);
        }
        settings::set_running(None);
        self.go(serial, storage, kept, saves)
    }

    /// Meta's update before SteamOS, when the headset or its controllers need it: the same steps as the window's (engine/meta.rs).
    fn meta(&self, serial: &str, f: &mut Facts, kept: Option<PathBuf>, saves: Option<PathBuf>) -> engine::Res<()> {
        if f.need() == Need::System {
            let from = f.meta.as_ref().map(|v| v.name.clone()).unwrap_or_default();
            println!("\n{}\n\n{}", bold(&t("meta-first")), t("meta-first-text"));
            println!("  Horizon OS {from} → {}, {}, {}", meta::NAME, bytes(meta::SIZE), tf("minutes", &[&crate::words::meta_minutes().to_string()]));
            if kept.is_some() {
                println!("  {}. {}", good(&tf("meta-keeps", &[&from])), tf("meta-keeps-text", &[&from]));
            }
            println!("\n  {}  {}\n  {}  {}\n", bold("1"), t("do-update"), bold("2"), t("meta-skip"));
            if !self.o.yes && ask(&t("cli-choice")) != "1" {
                return Ok(());
            }
            settings::set_updating(Some(&Updating { serial: serial.into(), storage: f.storage, backup: kept, saves }));
            self.update_meta(serial, f)?;
        }
        if f.need() == Need::Nothing && settings::updating().is_none() {
            return Ok(());
        }
        self.pads(serial)?;
        settings::set_updating(None);
        Ok(())
    }

    fn update_meta(&self, serial: &str, f: &mut Facts) -> engine::Res<()> {
        let _awake = sys::keep_awake();
        println!("{} {}\n", warn(&t("do-not-unplug")), t("meta-restarts"));
        let (w, bar) = self.work(serial, meta::STEPS, step_name);
        let r = w.update_meta();
        bar.end(r.is_ok());
        if let Err(e) = &r {
            if matches!(e, Fault::Told("err-updater", _)) {
                println!("{}", t("err-updater-help"));
            }
            println!("{}\n{}. {}\n{}", t("meta-stopped-help"), t("meta-by-hand"), t("meta-by-hand-text"), t("cli-try-resume"));
        }
        f.meta = Some(r?);
        Ok(())
    }

    /// Until Android has updated the controllers, or Enter.
    fn pads(&self, serial: &str) -> engine::Res<()> {
        println!("\n{}\n\n  1. {}. {}\n  2. {}. {}\n", bold(&t("pads")), t("pads-1"), t("pads-1-text"), t("pads-2"), t("pads-2-text"));
        println!("{}\n", t("pads-skip-text"));
        let tell: Tell = Arc::new(|e| match e {
            Event::Pads(p) => {
                for (name, state, ok) in crate::words::pad_lines(&p) {
                    println!("  {} {:<20} {}", if ok { good("✓") } else { warn("…") }, name, state);
                }
                println!();
            }
            Event::Lost(true) => println!("{}. {}", warn(&t("unplugged")), t("waiting-headset")),
            Event::Lost(false) => println!("{}", good(&t("cli-recognised"))),
            Event::Log(l) => logs::line(&l),
            _ => {}
        });
        let (stop, done) = (Stop::default(), Stop::default());
        // (nobody can press Enter when nothing is typed there: then it is waited for)
        if std::io::stdin().is_terminal() {
            println!("{}\n", t("cli-pads-skip"));
            let (mine, over) = (stop.clone(), done.clone());
            std::thread::spawn(move || {
                // looked at, not read: the next question's answer is not for this one
                while over.check().is_ok() {
                    let mut p = libc::pollfd { fd: 0, events: libc::POLLIN, revents: 0 };
                    if unsafe { libc::poll(&mut p, 1, 200) } > 0 {
                        ask("");
                        return mine.stop();
                    }
                }
            });
        }
        let _awake = sys::keep_awake();
        let r = (Work { serial: serial.into(), channel: self.installs(), logs: true, tell, stop }).wait_for_pads();
        done.stop();
        match r {
            Err(Fault::Cancelled) | Ok(_) => Ok(()),
            Err(e) => Err(e),
        }
    }

    fn resume(&mut self) -> engine::Res<()> {
        if let Some(u) = settings::updating() {
            // it ended in Meta's update: that first, then the question that every installation asks
            let mut f = Facts { storage: u.storage, ..Default::default() };
            self.update_meta(&u.serial, &mut f)?;
            self.pads(&u.serial)?;
            settings::set_updating(None);
            self.version_known = true;
            return self.confirm(&u.serial, u.storage, u.backup, u.saves);
        }
        let r = settings::running().ok_or_else(|| Fault::Told("cli-no-resume", Vec::new()))?;
        self.set.test_versions = r.test;
        self.o.release = !r.dev;
        self.version_known = r.version_known;
        let kind = if r.beside { work::InstallType::Beside } else { work::InstallType::Whole };
        self.go_as(&r.serial, 0, r.backup, r.saves, kind, if r.size > 0.0 { r.size } else { 24.0 }, r.replace)
    }

    fn go(&mut self, serial: &str, storage: u32, kept: Option<PathBuf>, saves: Option<PathBuf>) -> engine::Res<()> {
        self.go_as(serial, storage, kept, saves, work::InstallType::Whole, 24.0, self.o.replace)
    }

    #[allow(clippy::too_many_arguments)] // the CLI's install step, one line with everything chosen
    fn go_as(&mut self, serial: &str, storage: u32, kept: Option<PathBuf>, saves: Option<PathBuf>, kind: work::InstallType, size: f64, replace: bool) -> engine::Res<()> {
        title(4, "part-install");
        println!("{} {}\n", warn(&t("do-not-unplug")), t("screens-off"));
        settings::set_running(Some(&Running { serial: serial.into(), test: self.set.test_versions, dev: self.installs() == web::Channel::Local, step: "files".into(), percent: 0, backup: kept.clone(), saves: saves.clone(), begun: false, version_known: self.version_known, beside: kind == work::InstallType::Beside, size, replace }));
        // Ctrl+C would leave a headset half written: it is told so instead
        unsafe { libc::signal(libc::SIGINT, no_stop as *const () as libc::sighandler_t) };
        let _awake = sys::keep_awake();
        let (w, bar) = self.work(serial, work::INSTALL, step_name);
        let r = w.install_as(kind, size, replace);
        unsafe { libc::signal(libc::SIGINT, libc::SIG_DFL) };
        bar.end(r.is_ok());
        if let Err(Fault::Told("meta-old", v)) = &r
            && v.len() == 3
        {
            // the installer found an old Horizon OS that Android could not tell of; nothing was erased
            settings::set_running(None);
            self.version_known = true;
            let mut f = Facts { storage, meta: Versions::told(&v[1], &v[2]), ..Default::default() };
            self.meta(serial, &mut f, kept.clone(), saves.clone())?;
            // the user's consent was for the install kind they chose: beside keeps Horizon OS, and the
            // whole-device text (erased) is a different yes. Ask once more (the yes was for the install
            // that just found the old Horizon OS), then go on with the kind they picked and the size
            // they chose (go_beside re-derives it from --size, as the fresh path does).
            return match kind {
                work::InstallType::Beside => {
                    println!("{}\n", bold(&t("install-beside")));
                    self.confirm_beside(serial, storage)?;
                    self.go_beside(serial, storage, kept, saves)
                }
                work::InstallType::Whole => self.go_as(serial, storage, kept, saves, kind, size, replace),
            };
        }
        if let Err(e) = r {
            if matches!(e, Fault::Net(_)) {
                println!("{}", t("note-net").split(['.', '。']).next().unwrap_or_default());
            }
            println!("{}", t("cli-try-resume"));
            return Err(e);
        }
        let who = settings::running().map(|r| r.serial).unwrap_or_default();
        if let Some(b) = settings::running().and_then(|r| r.backup) {
            self.set.backed_up(&who, b);
        }
        settings::set_running(None);
        self.set.saw(Known { serial: who.clone(), storage, seen: work::now(), ..Default::default() });
        settings::save(&self.set);
        println!("\n{} {} {}", good("✓"), good(&t("done")), t("note-done"));
        // (SteamOS is on it all the same: they can be put there another time)
        if let Some(p) = saves {
            let (w, bar) = self.work(&who, &[("saves", 5.0)], copy_name);
            let r = w.give_saves(&p);
            bar.end(r.is_ok());
            match r {
                Ok(b) => println!("{} {}\n{}", good("✓"), good(&t("saves-back")), crate::words::back_text(&b)),
                Err(e) => println!("{}\n{}", warn(&tf("saves-failed", &[&said(&e)])), blue(&format!("q1steamos saves \"{}\"", p.display()))),
            }
        }
        for i in 1..=3 {
            println!("  {i}. {}. {}", t(&format!("done-{i}")), t(&format!("done-{i}-text")));
        }
        Ok(())
    }

    // --- backups -------------------------------------------------------------------------------------------------------------------
    fn save(&mut self, d: &scan::Device, folder: PathBuf, meta: &Versions) -> engine::Res<PathBuf> {
        let size = backup::estimate(d);
        if let Some(e) = size.and_then(|n| backup::no_room(&folder, n.file)) {
            println!("{}", t("cli-other-folder"));
            return Err(e);
        }
        let size = size.map_or(500, |n| n.seconds());
        let _awake = sys::keep_awake();
        let (w, bar) = self.work(&d.serial, &[("files", 10.0), ("boot", 20.0), ("copy", size as f64), ("check", 40.0)], copy_name);
        let r = w.installer().and_then(|i| {
            w.keep_critical(&i.agent); // (now: Meta's updater may write before the installation does)
            backup::Copy { agent: &i.agent, tell: w.tell.clone(), stop: w.stop.clone() }.save(&folder, meta)
        });
        bar.end(r.is_ok());
        match r {
            Ok(p) => {
                println!("{} {}", good("✓"), tf("cli-made", &[&p.to_string_lossy()]));
                self.set.backed_up(&d.serial, p.clone());
                self.set.backups = folder;
                settings::save(&self.set);
                Ok(p)
            }
            Err(e) => {
                // the headset is still in the installer, where neither adb nor fastboot would find it again
                work::leave(&d.serial);
                println!("{}", t("nothing-changed"));
                if matches!(e, Fault::Room(_)) {
                    println!("{}", t("cli-other-folder"));
                }
                Err(e)
            }
        }
    }

    /// A backup of the headset that runs SteamOS.
    fn keep(&mut self, serial: &str) -> engine::Res<()> {
        let folder = self.o.to.clone().unwrap_or(self.set.backups.clone());
        println!("{}\n", bold(&t("keep-steamos")));
        let size = self.steamos_size();
        println!("  {}  {}\n", folder.display(), size.map_or(String::new(), |n| tf("at-most", &[&bytes(n.file)])));
        if let Some(e) = size.and_then(|n| backup::no_room(&folder, n.file)) {
            return Err(e);
        }
        let _awake = sys::keep_awake();
        let steps: Vec<_> = backup::keep_steps(size).into_iter().chain([("steamos", 45.0)]).collect();
        let (w, bar) = self.work(serial, &steps, copy_name);
        let r = w.back_up(&folder);
        bar.end(r.is_ok());
        self.kept(&bar, serial);
        r?;
        self.set.backups = folder;
        settings::save(&self.set);
        Ok(())
    }

    /// What a backup of the SteamOS that is there will be.
    fn steamos_size(&self) -> Option<backup::Size> {
        headset::state().ok().map(|k| backup::Size::of_steamos(k.used, k.size, k.swap))
    }

    /// The backup of SteamOS that a work made, whatever came after it.
    fn kept(&mut self, bar: &Bar, serial: &str) {
        if let Some(p) = bar.kept.lock().unwrap().take() {
            println!("{} {}", good("✓"), tf("cli-made", &[&p.to_string_lossy()]));
            self.set.backed_up(serial, p);
            settings::save(&self.set);
        }
    }

    fn backup_only(&mut self) -> engine::Res<()> {
        if headset::link() == headset::Link::On
            && let Ok(serial) = self.there()
        {
            return self.keep(&serial);
        }
        let d = self.pick()?;
        let folder = self.o.to.clone().unwrap_or(self.set.backups.clone());
        self.save(&d, folder, &meta::versions(&d).unwrap_or_default())?;
        // the headset is still in the installer: back to where it was
        work::leave(&d.serial);
        Ok(())
    }

    fn restore(&mut self) -> engine::Res<()> {
        let p = self.o.rest.first().map(PathBuf::from).or(self.o.backup.clone()).ok_or_else(|| Fault::Told("cli-need-file", Vec::new()))?;
        if backup::about(&p)?.system == System::SteamOS {
            return self.restore_steamos(&p);
        }
        self.o.backup = Some(p);
        self.stock()
    }

    fn restore_steamos(&mut self, p: &std::path::Path) -> engine::Res<()> {
        let serial = self.serial()?;
        if headset::link() == headset::Link::On && headset::state().map(|k| k.layout == "file").unwrap_or(false) {
            return Err(Fault::Told("err-restore-dual", Vec::new()));
        }
        let h = backup::of(p, &serial, System::SteamOS)?;
        println!("{}  {}, {}", bold(&t("restore-steamos")), h.title(), h.made);
        println!("{} {}", bad(&t("confirm")), t("restore-warning"));
        self.erase()?;
        let _awake = sys::keep_awake();
        let (w, bar) = self.work(&serial, &backup::steps(p), copy_name);
        let r = w.restore(p, System::SteamOS, None);
        bar.end(r.is_ok());
        r?;
        settings::whole(&serial);
        self.set.saw(Known { serial: h.serial, seen: work::now(), ..Default::default() });
        settings::save(&self.set);
        println!("{} {} {}", good("✓"), good(&t("steamos-restored")), t("steamos-restored-end"));
        Ok(())
    }

    // --- a headset that runs SteamOS ---------------------------------------------------------------------------------------------------
    fn status(&mut self) -> engine::Res<()> {
        let mut scanner = scan::Scanner::default();
        let seen = loop {
            let s = scanner.look();
            if !self.o.wait || s.steamos == headset::Link::On {
                break s;
            }
            std::thread::sleep(Duration::from_secs(1));
        };
        let mine = |serial: &str| self.o.device.as_ref().is_none_or(|e| serial.ends_with(e.as_str()));
        let quest = seen.quests().find(|d| mine(&d.serial));
        let on = seen.steamos == headset::Link::On;
        let k = if on { Some(headset::state()?).filter(|k| mine(&k.serial)) } else { None };
        let on = k.is_some();
        let link = if on || seen.steamos == headset::Link::Starting { seen.steamos } else { headset::Link::Nothing };
        let word = match (link, quest.map(|d| d.mode)) {
            (headset::Link::On, _) if k.as_ref().is_some_and(|k| k.asleep) => "asleep",
            (headset::Link::On, _) => "usb",
            (headset::Link::Starting, _) => "starting",
            (_, Some(scan::Mode::Bootloader)) => "bootloader",
            (_, Some(_)) => "horizon",
            _ => "away",
        };
        let last = self.set.headsets.iter().find(|k| mine(&k.serial)).cloned();
        let serial = k.as_ref().map(|k| k.serial.clone()).or(quest.map(|d| d.serial.clone())).or(last.as_ref().map(|l| l.serial.clone())).unwrap_or_default();
        if self.o.json {
            let k = k.unwrap_or_default();
            println!(
                "{}",
                serde_json::json!({"state": word, "serial": serial, "battery": k.battery, "charging": k.charging, "used": k.used, "size": k.size, "version": k.version, "release": k.release, "previous": k.previous, "layout": k.layout})
            );
            return Ok(());
        }
        let storage = k.as_ref().map(|k| scan::model(k.size)).or(quest.map(|d| d.storage)).or(last.as_ref().map(|l| l.storage)).unwrap_or(0);
        let gb = if storage > 0 { format!(", {storage} {}", t("unit-gb")) } else { String::new() };
        let state = t(&format!("state-{word}"));
        let number = if serial.is_empty() { String::new() } else { format!(", {}", tf("serial-number", &[&serial])) };
        println!("{}{gb}{number}   {}\n", bold("Oculus Quest"), if on { good(&state) } else { warn(&state) });
        let Some(k) = k else {
            println!(
                "{}",
                match word {
                    "bootloader" => "q1steamos repair".into(),
                    "horizon" => "q1steamos install".into(),
                    _ => last.filter(|l| l.seen > 0).map_or(t("away-help"), |l| tf("away-seen", &[&sys::local_time(l.seen)])),
                }
            );
            return Ok(());
        };
        let name = crate::words::name(&k.release, &k.version);
        let next = web::release(self.channel()).ok().filter(|r| web::offers(r, &k.release, &k.version)).map(|r| r.name());
        println!("  {:<11} {}", bold(&t("battery")), if k.charging { tf("charging", &[&k.battery.to_string()]) } else { format!("{} %", k.battery) });
        println!("  {:<11} {}", bold(&t("storage")), tf("of", &[&bytes(k.used), &format!("{storage} {}", t("unit-gb"))]));
        println!(
            "  {:<11} {}{}",
            bold("SteamOS"),
            tf("version", &[&name]),
            next.as_ref().map_or(String::new(), |n| format!(", {}", blue(&tf("version-next", &[n]))))
        );
        if !k.layout.is_empty() {
            println!("  {:<11} {}", bold(&t("check-layout")), t(if k.layout == "file" { "layout-file" } else if k.layout == "whole" { "layout-whole" } else { "layout-unknown" }));
        }
        if !k.failed.is_empty() {
            println!("\n{}", warn(&tf("reverted-help", &[&crate::words::name("", &k.failed), &name])));
        }
        if !k.old_pads.is_empty() {
            println!("\n{}", warn(&k.pads_message()));
        }
        if next.is_some() {
            println!("\n{}", t("cli-to-update"));
        }
        self.set.saw(Known { serial, storage, battery: k.battery, used: k.used, swap: k.swap, version: name, seen: work::now(), layout: k.layout });
        settings::save(&self.set);
        Ok(())
    }

    /// The headset that runs SteamOS, by its number ("" when it does not say it): the one that was asked for, or whichever is there.
    fn there(&self) -> engine::Res<String> {
        if headset::link() != headset::Link::On {
            return Err(Fault::Told("cli-no-headset", Vec::new()));
        }
        let Some(asked) = &self.o.device else { return Ok(headset::state().map(|k| k.serial).unwrap_or_default()) };
        let serial = headset::state()?.serial;
        if serial.ends_with(asked.as_str()) { Ok(serial) } else { Err(Fault::Told("other-headset", vec![asked.clone()])) }
    }

    fn files(&self) -> engine::Res<()> {
        if self.o.close {
            headset::close_files();
            println!("{} {}", good("✓"), t("cli-closed"));
            return Ok(());
        }
        headset::open_files(&self.there()?)?;
        println!("{} {}\n{}", good("✓"), t("cli-opened"), t("cli-close"));
        headset::stay_for_files();
        Ok(())
    }

    fn shell(&self) -> ExitCode {
        match self.there().and_then(|who| headset::shell_here(&who, &self.o.rest)) {
            Ok(n) => ExitCode::from(n as u8),
            Err(e) => {
                eprintln!("{}", bad(&said(&e)));
                ExitCode::FAILURE
            }
        }
    }

    fn update(&self) -> engine::Res<()> {
        let who = self.there()?;
        let k = headset::state()?;
        // (a version built here only when it is asked for: the headset of someone who builds may well follow the releases)
        let (channel, next) = if self.o.dev {
            let built = web::pack().ok_or(Fault::Other("no version built on this PC: tools/pack-local.py makes one".into()))?;
            let next = format!("{} {}", t("channel-dev"), built.name);
            println!("{}\n", bold(&next));
            (web::Channel::Local, next)
        } else {
            let r = web::release(self.channel())?;
            if !web::offers(&r, &k.release, &k.version) {
                println!("{}", t("cli-current"));
                return Ok(());
            }
            println!("{}\n{}\n", bold(&r.title), r.news);
            (self.channel(), r.name())
        };
        let name = crate::words::name(&k.release, &k.version);
        println!("{}\n", tf("update-keeps", &[&name]));
        self.agree(&t("cli-update-now"))?;
        let (w, bar) =
            self.work("", &[("prep", 1.0), ("pkgs", 10.0), ("frame", 6.0), ("meta", 2.0), ("hands", 1.0), ("ours", 3.0), ("finish", 1.0)], copy_name);
        let r2 = headset::update(&who, channel, w.tell.clone(), Stop::default());
        bar.end(r2.is_ok());
        r2?;
        println!("{} {} {}", good("✓"), good(&t("update-ready")), tf("update-next", &[&next]));
        if self.agree(&t("cli-restart-now")).is_ok() {
            headset::restart(&who)?;
        }
        Ok(())
    }

    fn rollback(&self) -> engine::Res<()> {
        let who = self.there()?;
        let k = headset::state()?;
        if k.previous.is_empty() {
            return Err(Fault::Other("there is no version before this one".into()));
        }
        self.agree(&tf("rollback-effect", &[&crate::words::name(&k.previous_release, &k.previous)]))?;
        headset::rollback(&who)
    }

    fn repair(&self) -> engine::Res<()> {
        println!("{} {}", good(&t("keeps-data")), t("repair-effect"));
        let serial = self.serial()?;
        self.agree(&t("repair-steamos"))?;
        let _awake = sys::keep_awake();
        let (w, bar) = self.work(&serial, work::REPAIR, copy_name);
        let r = w.repair();
        bar.end(r.is_ok());
        r?;
        println!("{} {}", good("✓"), good(&t("repaired")));
        Ok(())
    }

    /// The headset to work on, by its number: the one that was asked for, or the one that is plugged in; of several, which one is asked.
    /// "" when it does not say it yet.
    fn serial(&self) -> engine::Res<String> {
        let seen = scan::Scanner::default().look();
        let steamos = if seen.steamos == headset::Link::On { headset::state().map(|k| k.serial).unwrap_or_default() } else { String::new() };
        which(seen.plugged(&steamos), self.o.device.as_deref(), |all| {
            for (i, s) in all.iter().enumerate() {
                println!("  {}  {}   {s}", bold(&(i + 1).to_string()), bold("Oculus Quest"));
            }
            println!("\n{}", t("cli-only-that"));
            ask(&tf("cli-which", &[&all.len().to_string()]))
        })
    }

    fn stock(&mut self) -> engine::Res<()> {
        let from = self.o.backup.clone();
        if headset::link() == headset::Link::On && headset::state().map(|k| k.layout == "file").unwrap_or(false) {
            return Err(Fault::Told("err-stock-dual", Vec::new()));
        }
        let serial = self.serial()?;
        if let Some(p) = &from {
            let h = backup::of(p, &serial, System::Horizon)?;
            println!("{}  {}, {}", bold(&t("with-backup")), h.made, h.title());
        } else {
            println!("{}", bold(&t("as-new")));
        }
        let first = headset::link() == headset::Link::On && !self.o.yes && self.agree(&t("keep-first")).is_ok();
        let keep = first.then(|| self.o.to.clone().unwrap_or(self.set.backups.clone()));
        if let (Some(folder), Some(n)) = (&keep, self.steamos_size())
            && let Some(e) = backup::no_room(folder, n.file)
        {
            return Err(e);
        }
        if headset::link() == headset::Link::On {
            let version = headset::state().map(|k| crate::words::name(&k.release, &k.version)).unwrap_or_default();
            self.keep_saves(&serial, System::SteamOS, &version)?;
        }
        println!("{} {}", bad(&t("confirm")), t(if first { "horizon-warning-kept" } else { "horizon-warning" }));
        self.erase()?;
        let _awake = sys::keep_awake();
        let mut steps = match &from {
            Some(p) => backup::steps(p),
            None => vec![("files", 10.0), ("boot", 20.0), ("stock", 75.0), ("restart", 20.0)],
        };
        if first {
            steps.splice(..2, backup::keep_steps(self.steamos_size()));
        }
        let (w, bar) = self.work(&serial, &steps, copy_name);
        let r = match &from {
            Some(p) => w.restore(p, System::Horizon, keep.as_deref()),
            None => w.stock(keep.as_deref()),
        };
        bar.end(r.is_ok());
        self.kept(&bar, &serial);
        r?;
        settings::whole(&serial);
        self.set.left(&serial);
        settings::save(&self.set);
        println!("{} {} {}", good("✓"), good(&t("horizon-back")), t(if from.is_some() { "horizon-back-end" } else { "horizon-new-end" }));
        Ok(())
    }

    fn logs(&self) -> engine::Res<()> {
        if self.o.report {
            println!("{}", logs::report(""));
            return Ok(());
        }
        let who = self.there()?;
        let p = headset::logs(&who, &self.o.to.clone().unwrap_or(sys::documents()))?;
        println!("{} {}", good("✓"), tf("logs-got", &[&p.to_string_lossy()]));
        Ok(())
    }
}

/// Of the headsets that are plugged in: the one whose number ends as asked, the only one, or the answer of `ask`.
fn which(mut all: Vec<String>, asked: Option<&str>, ask: impl Fn(&[String]) -> String) -> engine::Res<String> {
    if let Some(a) = asked {
        // (one that has not said its number is not taken for the one that was asked for; its own check comes with the work)
        all.retain(|s| s.ends_with(a));
        return all.pop().ok_or_else(|| Fault::Told("other-headset", vec![a.into()]));
    }
    match all.len() {
        0 | 1 => Ok(all.pop().unwrap_or_default()),
        _ => ask(&all).parse::<usize>().ok().and_then(|i| all.get(i.wrapping_sub(1)).cloned()).ok_or(Fault::Cancelled),
    }
}

extern "C" fn no_stop(_: libc::c_int) {
    SAY.store(true, Ordering::Relaxed);
}
static SAY: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

fn step_name(n: &str) -> String {
    t(&format!("step-{n}"))
}

fn copy_name(n: &str) -> String {
    crate::words::step_name(n)
}

/// The bar of the window, in characters: one part per step, the LED's colour, what goes through the cable.
struct Bar {
    c: Mutex<Course>,
    since: Instant,
    drawn: Mutex<(Instant, String)>,
    names: fn(&str) -> String,
    led: Mutex<Option<[u8; 3]>>,
    before: Mutex<(u64, u64)>,
    /// The backup of SteamOS that was made on the way.
    kept: Mutex<Option<PathBuf>>,
    /// When the bar last moved by itself, and whether the headset is away.
    crept: Mutex<(Instant, bool)>,
}

const WIDE: usize = 48;

impl Bar {
    fn event(&self, e: Event) {
        if let Event::Lost(away) | Event::Away(away) = &e {
            self.crept.lock().unwrap().1 = *away;
        }
        match &e {
            Event::Headset(s) => settings::of(s),
            Event::Led(c) => *self.led.lock().unwrap() = *c,
            Event::Log(l) => logs::line(l),
            Event::Saves(_) => {}
            Event::Kept(p) => *self.kept.lock().unwrap() = Some(p.clone()),
            Event::Lost(true) => self.say(&warn(&format!("{}. {}", t("unplugged"), t("waiting-headset")))),
            Event::Lost(false) => self.say(&good(&t("cli-recognised"))),
            Event::Asks(true) => self.say(&warn(&format!("{}. {}", t("connect-2"), t("connect-2-text")))),
            Event::Away(true) => self.say(&warn(&format!("{}. {}", t("backup-away"), t("backup-away-wait")))),
            e => self.c.lock().unwrap().event(e),
        }
        self.draw(false);
    }

    fn say(&self, s: &str) {
        print!("\r\x1b[K{s}\n");
    }

    fn draw(&self, now: bool) {
        if SAY.swap(false, Ordering::Relaxed) {
            self.say(&t("cli-no-stop"));
        }
        let mut d = self.drawn.lock().unwrap();
        let dt = d.0.elapsed().as_secs_f64();
        let live = std::io::stdout().is_terminal();
        if !now && dt < if live { 0.2 } else { 10.0 } {
            return;
        }
        d.0 = Instant::now();
        let mut c = self.c.lock().unwrap();
        // (drawn as often as the headset's LED is read, so it creeps here too)
        let mut crept = self.crept.lock().unwrap();
        if !crept.1 && !c.ended {
            c.tick(crept.0.elapsed().as_secs_f64().min(10.0));
        }
        crept.0 = Instant::now();
        let out = agent::CABLE.out.load(Ordering::Relaxed);
        let mut b = self.before.lock().unwrap();
        let rate = (out - b.0.min(out)) as f64 / dt.max(0.05);
        *b = (out, rate as u64);
        let detail = if c.total > 1_000_000 { format!("  {}", tf("of", &[&bytes(c.done), &bytes(c.total)])) } else { String::new() };
        let speed = if rate > 1e5 { format!(" · {}", lang::rate(rate)) } else { String::new() };
        let left = c.left(self.since.elapsed().as_secs_f64());
        let line = format!(
            "  {} {:>3} %  {}{detail}{speed}  {}",
            self.cells(&c),
            (c.value() * 100.0) as u32,
            bold(&(self.names)(c.step())),
            if c.ended { String::new() } else { tf("cli-minutes", &[&tf("minutes", &[&((left / 60.0).ceil() as u32).to_string()])]) }
        );
        if live {
            print!("\r\x1b[K{line}");
            let _ = std::io::stdout().flush();
        } else if line != d.1 {
            println!("{line}");
        }
        d.1 = line;
    }

    fn cells(&self, c: &Course) -> String {
        let sum: f64 = c.steps.iter().map(|s| s.1).sum();
        let [r, g, b] = self.led.lock().unwrap().map(crate::words::shown).unwrap_or([91, 184, 255]);
        let mut s = String::new();
        for (i, (_, w)) in c.steps.iter().enumerate() {
            let n = ((w / sum * WIDE as f64).round() as usize).max(1);
            let full = (c.fill(i) * n as f64).round() as usize;
            s += &paint(&format!("38;2;{r};{g};{b}"), &"█".repeat(full));
            s += &paint("38;2;70;97;127", &"░".repeat(n - full));
            s.push(' ');
        }
        s
    }

    fn end(&self, ok: bool) {
        if ok {
            self.c.lock().unwrap().end();
        }
        self.draw(true);
        println!();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn which_headset() {
        let all = || vec!["1PAAAA".to_string(), "1PBBBB".to_string()];
        let no = |_: &[String]| -> String { panic!("nothing to ask") };
        assert_eq!(which(all(), Some("BBB"), no), Ok("1PBBBB".into()));
        assert_eq!(which(all(), Some("C"), no), Err(Fault::Told("other-headset", vec!["C".into()])));
        assert_eq!(which(vec!["1PAAAA".into()], None, no), Ok("1PAAAA".into()));
        assert_eq!(which(Vec::new(), None, no), Ok(String::new()), "waited for, as before");
        assert_eq!(which(all(), None, |_| "2".into()), Ok("1PBBBB".into()));
        for nothing in ["", "0", "3", "x"] {
            assert_eq!(which(all(), None, |_| nothing.into()), Err(Fault::Cancelled));
        }
    }
}
