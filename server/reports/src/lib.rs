//! The server of the Quest games' performance reports. The contract is docs/game-reports.md, the threats README.md.

pub mod admin;
pub mod config;
pub mod http;
pub mod limit;
pub mod report;
pub mod server;
pub mod store;
#[cfg(windows)]
pub mod win;

use sha2::{Digest, Sha256};
use std::io::Write;
use std::path::Path;

/// data/server.log: 1 MB and one older copy. Nothing that came from a client is ever given to it.
pub fn log(dir: &Path, line: &str) {
    let file = dir.join("data").join("server.log");
    if std::fs::metadata(&file).is_ok_and(|m| m.len() > 1 << 20) {
        let _ = std::fs::rename(&file, file.with_extension("log.1"));
    }
    if let Ok(mut f) = std::fs::OpenOptions::new().append(true).create(true).open(&file) {
        let _ = writeln!(f, "{} {line}", store::day_text(store::today()));
    }
    let _ = writeln!(std::io::stderr(), "{line}");
}

pub fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

/// What the database keeps of a headset's number: enough to group, not enough to delete with.
pub fn digest(text: &str) -> String {
    hex(&Sha256::digest(text.as_bytes())[..16])
}
