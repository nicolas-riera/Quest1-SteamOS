//! What the app does to a headset. No window here: the graphical app (gui.rs) and the command line (cli.rs) both drive it, and get
//! told what happens through a `Tell`.
pub mod agent;
pub mod backup;
pub mod headset;
pub mod scan;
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
    /// Something to show as it is.
    Other(String),
}

pub type Res<T> = Result<T, Fault>;

impl std::fmt::Display for Fault {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        match self {
            Fault::Cancelled => write!(f, "cancelled"),
            Fault::Net(s) | Fault::Other(s) => write!(f, "{s}"),
            Fault::Room(n) => write!(f, "{n} bytes are missing"),
        }
    }
}

impl From<std::io::Error> for Fault {
    fn from(e: std::io::Error) -> Self {
        if e.kind() == std::io::ErrorKind::StorageFull { Fault::Room(0) } else { Fault::Other(e.to_string()) }
    }
}

pub fn other<E: std::fmt::Display>(e: E) -> Fault {
    Fault::Other(e.to_string())
}

/// Asks a work to stop.
#[derive(Clone, Default)]
pub struct Stop(Arc<AtomicBool>);

impl Stop {
    pub fn stop(&self) {
        self.0.store(true, Ordering::Relaxed);
    }
    pub fn check(&self) -> Res<()> {
        if self.0.load(Ordering::Relaxed) { Err(Fault::Cancelled) } else { Ok(()) }
    }
    /// A pause that ends at once when the work is asked to stop.
    pub fn sleep(&self, ms: u64) -> Res<()> {
        for _ in 0..ms.div_ceil(50) {
            self.check()?;
            std::thread::sleep(std::time::Duration::from_millis(50.min(ms)));
        }
        self.check()
    }
}
