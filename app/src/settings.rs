//! What the app remembers: %APPDATA%\Quest1-SteamOS\settings.json, or ~/.config/quest1-steamos/settings.json.
use crate::sys;
use serde::{Deserialize, Serialize, de::DeserializeOwned};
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
    pub test_versions: bool,
    pub backups: PathBuf,
    pub logs: bool,
    /// The welcome was seen and SteamOS is on a headset: the app opens on it.
    pub installed: bool,
    pub last_backup: Option<PathBuf>,
    /// The headset as it was last seen.
    pub headset: Option<Known>,
}

#[derive(Debug, Clone, PartialEq, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct Known {
    pub storage: u32,
    pub battery: u32,
    pub used: u64,
    pub version: String,
    /// Unix time.
    pub seen: u64,
}

impl Default for Settings {
    fn default() -> Self {
        Settings {
            language: String::new(),
            look: 0,
            test_versions: false,
            backups: sys::documents().join("Quest1-SteamOS"),
            logs: true,
            installed: false,
            last_backup: None,
            headset: None,
        }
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
    /// The headset took the order to erase itself: a whole SteamOS found there later is the one this installation made.
    pub begun: bool,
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

pub fn load() -> Settings {
    read("settings.json").unwrap_or_default()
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
