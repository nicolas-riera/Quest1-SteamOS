//! What the app does to a headset. No window here: the graphical app (gui.rs) and the command line (cli.rs) both drive it, and get
//! told what happens through a `Tell`.
pub mod agent;
pub mod backup;
pub mod cable;
pub mod critical;
#[cfg(test)]
pub mod fake;
pub mod headset;
pub mod meta;
#[cfg(target_os = "linux")]
mod nm;
pub mod saves;
pub mod scan;
pub mod serve;
pub mod tools;
pub mod web;
pub mod work;

use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};

#[derive(Debug, Clone, PartialEq)]
pub enum Event {
    /// How much each component of this work weighs, when the headset knows it.
    Plan(Vec<(String, f64)>),
    Start(String),
    Progress(String, u64, u64),
    Done(String),
    Log(String),
    /// The headset does not answer any more (true), or does again (false).
    Lost(bool),
    /// The backup's drive or network share does not answer any more (true), or does again (false).
    Away(bool),
    /// The serial number of the headset at work, when only it could tell.
    Headset(String),
    /// Android waits for the user's yes to this PC (true), or no longer does (false).
    Asks(bool),
    /// The controllers, as Android says them (meta.rs).
    Pads(Vec<meta::Pad>),
    /// A backup of SteamOS was made and checked, whatever comes next (work.rs).
    Kept(std::path::PathBuf),
    /// The games' saves were kept, in this file (saves.rs).
    Saves(std::path::PathBuf),
    /// The colour of the headset's LED, read from it; None when nothing there can tell.
    Led(Option<[u8; 3]>),
}

pub type Tell = Arc<dyn Fn(Event) + Send + Sync>;

/// Why a work stopped.
#[derive(Debug, Clone, PartialEq)]
pub enum Fault {
    Cancelled,
    /// The PC has no internet.
    Net(String),
    /// No room left on the PC: how many bytes are missing.
    Room(u64),
    /// Something to show as it is, in English.
    Other(String),
    /// One of the app's own strings: shown in its language, logged in English.
    Told(&'static str, Vec<String>),
}

pub type Res<T> = Result<T, Fault>;

impl std::fmt::Display for Fault {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        match self {
            Fault::Cancelled => write!(f, "cancelled"),
            Fault::Net(s) | Fault::Other(s) => write!(f, "{s}"),
            Fault::Room(n) => write!(f, "{n} bytes are missing"),
            Fault::Told(key, a) => write!(f, "{}", crate::lang::tf(key, &a.iter().map(String::as_str).collect::<Vec<_>>())),
        }
    }
}

impl Fault {
    /// For the logs.
    pub fn english(&self) -> String {
        match self {
            Fault::Told(key, a) => crate::lang::en(key, &a.iter().map(String::as_str).collect::<Vec<_>>()),
            e => e.to_string(),
        }
    }
}

/// An error in English. Windows gives its own in the PC's language: its kind and number say as much.
pub fn plain<E: std::fmt::Display + 'static>(e: &E) -> String {
    let any = e as &dyn std::any::Any;
    let io = any.downcast_ref::<std::io::Error>().or(match any.downcast_ref::<ureq::Error>() {
        Some(ureq::Error::Io(e)) => Some(e),
        _ => None,
    });
    match io.and_then(|e| Some((e.kind(), e.raw_os_error()?))) {
        Some((kind, n)) if cfg!(windows) => format!("{kind} (Windows error {n})"),
        _ => e.to_string(),
    }
}

impl From<std::io::Error> for Fault {
    fn from(e: std::io::Error) -> Self {
        match e.kind() {
            std::io::ErrorKind::StorageFull => Fault::Room(0),
            std::io::ErrorKind::FileTooLarge => Fault::Told("backup-fat", Vec::new()),
            _ => other(e),
        }
    }
}

pub fn other<E: std::fmt::Display + 'static>(e: E) -> Fault {
    Fault::Other(plain(&e))
}

/// Is `said` the headset `who`? Yes as long as one of the two is not known.
pub fn same(who: &str, said: &str) -> bool {
    who.is_empty() || said.is_empty() || who == said
}

/// Asks a work to stop.
#[derive(Clone, Default)]
pub struct Stop(Arc<AtomicBool>);

impl Stop {
    pub fn stop(&self) {
        self.0.store(true, Ordering::Relaxed);
    }
    /// The same work's, not only one that says the same.
    pub fn is(&self, other: &Stop) -> bool {
        Arc::ptr_eq(&self.0, &other.0)
    }
    pub fn check(&self) -> Res<()> {
        if self.0.load(Ordering::Relaxed) { Err(Fault::Cancelled) } else { Ok(()) }
    }
    /// A pause that ends at once when the work is asked to stop.
    pub fn sleep(&self, ms: u64) -> Res<()> {
        let ms = if cfg!(test) { ms.min(50) } else { ms };
        for _ in 0..ms.div_ceil(50) {
            self.check()?;
            std::thread::sleep(std::time::Duration::from_millis(50.min(ms)));
        }
        self.check()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_log_is_in_english() {
        // (Windows words its errors in the PC's language)
        let e = || std::io::Error::from_raw_os_error(5);
        let said = [plain(&e()), plain(&ureq::Error::Io(e())), other(e()).english(), Fault::from(e()).english()];
        if cfg!(windows) {
            assert!(said.iter().all(|s| s == "permission denied (Windows error 5)"), "{said:?}");
        }
        let f = Fault::Told("backup-damaged", vec!["start".into()]);
        assert_eq!(f.english(), crate::lang::en("backup-damaged", &["start"]));
        assert!(f.english().contains("start") && !f.english().contains("{0}"));
    }
}
