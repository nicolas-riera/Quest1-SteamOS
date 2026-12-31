//! What the app remembers: %APPDATA%\Quest1-SteamOS\settings.json, or ~/.config/quest1-steamos/settings.json.
use crate::engine::backup::{self, System};
use crate::sys;
use serde::{Deserialize, Serialize, de::DeserializeOwned};
use std::collections::BTreeMap;
use std::io::Write;
use std::path::PathBuf;
use std::sync::Mutex;

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Settings {
    /// "" follows the system.
    pub language: String,
    /// 0 the system's, 1 dark, 2 light.
    pub look: i32,
    /// The headset's channel: the test versions of SteamOS.
    pub test_versions: bool,
    /// The app's own. None: nobody chose, it stays what it is (update::tests).
    pub app_test: Option<bool>,
    /// The app that ran last, "" before 0.1.1, which kept nothing of it.
    pub app_ran: String,
    /// The sha256 of what the last update of the app put in place.
    pub app_sum: String,
    pub backups: PathBuf,
    pub logs: bool,
    /// The welcome was seen and SteamOS is on a headset: the app opens on it.
    pub installed: bool,
    /// The headsets that run SteamOS, in the order they came.
    pub headsets: Vec<Known>,
    /// The serial number of the one that everything acts on, "" as long as there was no choice to make.
    pub chosen: String,
    /// The last backup of each headset, by its serial number ("": from before 2026-12-24, it was not kept whose it is).
    pub backups_made: BTreeMap<String, PathBuf>,
    /// The same of SteamOS: neither hides the other.
    pub steamos_backups: BTreeMap<String, PathBuf>,
    /// (what these were until then: one of each)
    #[serde(skip_serializing)]
    last_backup: Option<PathBuf>,
    #[serde(skip_serializing)]
    headset: Option<Known>,
}

#[derive(Debug, Clone, PartialEq, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct Known {
    /// "" for one that was known before its number was kept, until it is seen again.
    pub serial: String,
    pub storage: u32,
    pub battery: u32,
    pub used: u64,
    /// What of it is its swap file.
    pub swap: u64,
    pub version: String,
    /// Unix time.
    pub seen: u64,
    /// How SteamOS is installed: "file" beside Horizon OS, "whole" alone, "" when unknown.
    pub layout: String,
}

impl Default for Settings {
    fn default() -> Self {
        Settings {
            language: String::new(),
            look: 0,
            test_versions: false,
            app_test: None,
            app_ran: String::new(),
            app_sum: String::new(),
            backups: sys::documents().join("Quest1-SteamOS"),
            logs: true,
            installed: false,
            headsets: Vec::new(),
            chosen: String::new(),
            backups_made: BTreeMap::new(),
            steamos_backups: BTreeMap::new(),
            last_backup: None,
            headset: None,
        }
    }
}

impl Settings {
    /// What an older app kept, in its new place.
    fn renewed(mut self) -> Settings {
        if let Some(k) = self.headset.take().filter(|_| self.headsets.is_empty()) {
            self.headsets.push(k);
        }
        if let Some(p) = self.last_backup.take() {
            self.backups_made.entry(String::new()).or_insert(p);
        }
        self
    }

    /// The one that everything acts on, as it was last seen.
    pub fn known(&self) -> Option<&Known> {
        self.headsets.iter().find(|k| k.serial == self.chosen).or(self.headsets.first().filter(|_| self.chosen.is_empty()))
    }

    pub fn lists(&self, serial: &str) -> bool {
        self.headsets.iter().any(|k| k.serial == serial)
    }

    /// A headset that runs SteamOS was seen: it is in the list from now on. True when it was not.
    pub fn saw(&mut self, k: Known) -> bool {
        self.installed = true;
        let at = self.headsets.iter().position(|o| o.serial == k.serial).or_else(|| self.headsets.iter().position(|o| o.serial.is_empty()));
        let new = at.is_none();
        match at {
            Some(i) => self.headsets[i] = k,
            None => self.headsets.push(k),
        }
        new
    }

    /// It does not run SteamOS any more.
    pub fn gone(&mut self, serial: &str) {
        self.headsets.retain(|k| k.serial != serial);
        if self.chosen == serial {
            self.chosen = self.headsets.first().map(|k| k.serial.clone()).unwrap_or_default();
        }
        self.installed = !self.headsets.is_empty();
    }

    /// Horizon OS was put back on this one. One that is not in the list takes no other one out of it, but one whose number was never kept;
    /// "": it did not say its number, so it is the one that everything acts on.
    pub fn left(&mut self, serial: &str) {
        let who = if serial.is_empty() { self.chosen.clone() } else { self.headsets.iter().map(|k| &k.serial).find(|s| *s == serial).cloned().unwrap_or_default() };
        self.gone(&who);
    }

    /// The app no longer knows of it; nothing is done to the headset nor to its backups. True when it was the last one: the app is as new.
    pub fn forget(&mut self, serial: &str) -> bool {
        self.gone(serial);
        for made in [&mut self.backups_made, &mut self.steamos_backups] {
            made.remove(serial);
            if self.headsets.is_empty() {
                made.clear();
            }
        }
        self.headsets.is_empty()
    }

    /// Which headset the page of the headset shows, when that changes by itself as one is plugged in or pulled out: never away from one
    /// that is there. `before` and `now`: those that are plugged in, by their numbers ("": it has not said it yet).
    pub fn follows(&self, before: &[String], now: &[String]) -> Option<String> {
        if self.chosen.is_empty() || now.iter().any(|s| s.is_empty() || *s == self.chosen) {
            return None;
        }
        match now {
            [one] if !before.contains(one) => Some(one.clone()),
            // (one without SteamOS, that was only shown while it was there)
            _ if !self.lists(&self.chosen) => self.headsets.first().map(|k| k.serial.clone()),
            _ => None,
        }
    }

    /// A backup of this headset was made, or chosen.
    pub fn backed_up(&mut self, serial: &str, p: PathBuf) {
        let steamos = backup::first_line(&p).is_some_and(|h| h.system == System::SteamOS);
        let made = if steamos { &mut self.steamos_backups } else { &mut self.backups_made };
        made.insert(serial.into(), p);
    }

    /// Where a backup of this headset may be, beside the folder of the backups: of either system, its first line says which.
    pub fn backups_of(&self, serial: &str) -> Vec<PathBuf> {
        let mine = self.backups_made.iter().chain(&self.steamos_backups).filter(|(s, _)| serial.is_empty() || s.is_empty() || *s == serial);
        mine.map(|(_, p)| p.clone()).collect()
    }
}

/// An installation at work, on the disk so that the app finds it again after a crash or a restart of the PC.
#[derive(Debug, Clone, PartialEq, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct Running {
    pub serial: String,
    pub test: bool,
    /// The version built on this PC (web::local).
    pub dev: bool,
    pub step: String,
    pub percent: u32,
    pub backup: Option<PathBuf>,
    /// The games' saves that go to the headset once SteamOS runs there (engine/saves.rs).
    pub saves: Option<PathBuf>,
    /// The headset took the order to erase itself: a whole SteamOS found there later is the one this installation made.
    pub begun: bool,
    /// Horizon OS' version was on the page: an old one is there because the user wants no update.
    pub version_known: bool,
    /// Install SteamOS in a file beside Horizon OS instead of a whole-device install.
    pub beside: bool,
    /// The beside image size in GiB.
    pub size: f64,
    /// A deliberate change from the beside layout to SteamOS only (formats userdata).
    pub replace: bool,
}

/// Meta's update at work, before an installation (engine/meta.rs): what the app needs to go on with it after its end.
#[derive(Debug, Clone, PartialEq, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct Updating {
    pub serial: String,
    pub storage: u32,
    /// The one made before it, which keeps the old version.
    pub backup: Option<PathBuf>,
    pub saves: Option<PathBuf>,
}

pub fn updating() -> Option<Updating> {
    read("meta-update.json")
}

/// None: it is done, or nobody wants it any more.
pub fn set_updating(u: Option<&Updating>) {
    match u {
        Some(u) => write("meta-update.json", u, true),
        None => {
            let _ = std::fs::remove_file(sys::config_dir().join("meta-update.json"));
        }
    }
}

fn read<T: DeserializeOwned>(name: &str) -> Option<T> {
    serde_json::from_slice(&std::fs::read(sys::config_dir().join(name)).ok()?).ok()
}

/// `sure`: on the disk before it takes the place of the other. A PC that loses its power left an empty file, and no way back to the
/// installation it was for. (Not for the settings, saved four times a minute on the window's thread.)
fn write<T: Serialize>(name: &str, v: &T, sure: bool) {
    let p = sys::config_dir().join(name);
    let new = p.with_extension("new");
    let whole = |mut f: std::fs::File| {
        f.write_all(&serde_json::to_vec_pretty(v).unwrap())?;
        if sure { f.sync_all() } else { Ok(()) }
    };
    if std::fs::File::create(&new).and_then(whole).is_ok() {
        let _ = std::fs::rename(new, p);
    }
}

/// Has an app run here before?
pub fn kept() -> bool {
    sys::config_dir().join("settings.json").exists()
}

pub fn load() -> Settings {
    read::<Settings>("settings.json").unwrap_or_default().renewed()
}

pub fn save(s: &Settings) {
    write("settings.json", s, false);
}

pub fn running() -> Option<Running> {
    read("installation.json")
}

/// (the window's thread writes it at each step, the work's thread once: neither undoes the other)
static RUNNING: Mutex<()> = Mutex::new(());

pub fn begun() {
    let _one = RUNNING.lock().unwrap();
    if let Some(r) = running() {
        write("installation.json", &Running { begun: true, ..r }, true);
    }
}

/// The headset of the installation at work says its number.
pub fn of(serial: &str) {
    let _one = RUNNING.lock().unwrap();
    if let Some(r) = running() {
        write("installation.json", &Running { serial: serial.into(), ..r }, true);
    }
}

/// None: no installation, or a new one that the user has just accepted.
pub fn set_running(r: Option<&Running>) {
    let _one = RUNNING.lock().unwrap();
    match r {
        Some(r) => write("installation.json", &Running { begun: r.begun || running().is_some_and(|b| b.begun), ..r.clone() }, true),
        None => {
            let _ = std::fs::remove_file(sys::config_dir().join("installation.json"));
        }
    }
}

/// This headset holds something whole again, whatever an installation had begun on it: going on with that one would erase it.
pub fn whole(serial: &str) {
    if running().is_some_and(|r| crate::engine::same(&r.serial, serial)) {
        set_running(None);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn k(serial: &str, storage: u32) -> Known {
        Known { serial: serial.into(), storage, ..Default::default() }
    }

    #[test]
    fn what_an_older_app_kept_becomes_the_first_of_the_list() {
        let old = r#"{"installed": true, "last_backup": "x/a.q1backup", "headset": {"storage": 64, "battery": 50, "version": "1.0"}}"#;
        let mut s = serde_json::from_str::<Settings>(old).unwrap().renewed();
        assert_eq!((s.headsets.len(), s.known().unwrap().storage), (1, 64));
        assert_eq!(s.backups_of("A"), [PathBuf::from("x/a.q1backup")], "whose it is, its file tells");
        // seen again, it says its number: still one
        assert!(!s.saw(k("A", 64)) && s.headsets.len() == 1 && s.known().unwrap().serial == "A");
        let text = serde_json::to_string(&s).unwrap();
        assert!(!text.contains("last_backup") && !text.contains("\"headset\""));
        assert_eq!(serde_json::from_str::<Settings>(&text).unwrap().renewed(), s);
    }

    #[test]
    fn horizon_os_on_one_that_is_not_in_the_list() {
        let list = |s: &Settings| s.headsets.iter().map(|k| k.serial.clone()).collect::<Vec<_>>();
        let mut s = Settings::default();
        s.saw(k("A", 64));
        s.chosen = "A".into();
        s.left("B"); // (installed from another PC)
        assert_eq!((list(&s), s.chosen.as_str(), s.installed), (vec!["A".to_string()], "A", true));
        // it did not say its number: the one that is shown
        s.saw(k("C", 64));
        s.left("");
        assert_eq!((list(&s), s.chosen.as_str()), (vec!["C".to_string()], "C"));
        s.left("C");
        assert!(list(&s).is_empty() && s.chosen.is_empty() && !s.installed);
        // one that an older app kept without its number may be any
        s.saw(k("", 64));
        s.left("B");
        assert!(!s.installed);
    }

    #[test]
    fn a_list_of_headsets() {
        let mut s = Settings::default();
        assert!(s.known().is_none());
        assert!(s.saw(k("A", 64)) && s.saw(k("B", 128)) && !s.saw(k("A", 65)) && s.installed);
        assert_eq!(s.headsets.iter().map(|k| k.storage).collect::<Vec<_>>(), [65, 128]);
        s.chosen = "B".into();
        assert_eq!(s.known().unwrap().storage, 128);
        s.backups_made = BTreeMap::from([("A".into(), "a".into()), ("B".into(), "b".into())]);
        assert_eq!(s.backups_of("B"), [PathBuf::from("b")]);
        assert_eq!(s.backups_of("").len(), 2);
        s.steamos_backups.insert("B".into(), "steam".into());
        assert_eq!(s.backups_of("B"), [PathBuf::from("b"), PathBuf::from("steam")], "the way back stays known");
        // one that is plugged in alone is shown, but never in the place of one that is there
        let f = |b: &[&str], n: &[&str]| s.follows(&b.iter().map(|s| s.to_string()).collect::<Vec<_>>(), &n.iter().map(|s| s.to_string()).collect::<Vec<_>>());
        assert_eq!((f(&[], &["A"]), f(&["B"], &["B", "A"]), f(&[], &["A", "C"])), (Some("A".into()), None, None));
        assert_eq!((f(&[], &[""]), f(&["A"], &["A"]), f(&["B"], &[])), (None, None, None), "B stays, also when it is pulled out");
        // forgotten: only here, and what everything acts on is one of the list again
        assert!(!s.forget("B") && s.chosen == "A" && s.installed && !s.backups_made.contains_key("B"));
        // the last one: as at the first start, but for what is no headset's
        s.look = 2;
        assert!(s.forget("A"));
        assert_eq!(s, Settings { look: 2, ..Default::default() });
    }
}
