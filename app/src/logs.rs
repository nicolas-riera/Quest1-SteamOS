//! The app's own log: one file, capped, and the one before it. Serial numbers are cut to their end.
use std::fs::{File, OpenOptions};
use std::io::Write;
use std::path::PathBuf;
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Instant, SystemTime, UNIX_EPOCH};

const CAP: u64 = 1 << 20;
static ON: AtomicBool = AtomicBool::new(true);
static FILE: Mutex<Option<File>> = Mutex::new(None);

pub fn folder() -> PathBuf {
    let d = crate::sys::cache_dir().join("logs");
    let _ = std::fs::create_dir_all(&d);
    d
}

pub fn enable(on: bool) {
    ON.store(on, Ordering::Relaxed);
}

pub fn line(text: &str) {
    if !ON.load(Ordering::Relaxed) {
        return;
    }
    let mut f = FILE.lock().unwrap_or_else(|e| e.into_inner());
    let p = folder().join("app.log");
    if f.is_none() || std::fs::metadata(&p).is_ok_and(|m| m.len() > CAP) {
        *f = None;
        if std::fs::metadata(&p).is_ok_and(|m| m.len() > CAP) {
            let _ = std::fs::rename(&p, folder().join("app.1.log"));
        }
        *f = OpenOptions::new().create(true).append(true).open(&p).ok();
    }
    if let Some(f) = f.as_mut() {
        let _ = writeln!(f, "{} {}", clock(), scrub(text));
    }
}

/// UTC, "2026-12-23 04:05:06".
pub fn clock() -> String {
    let s = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
    let (y, m, d) = date(s / 86400);
    format!("{y}-{m:02}-{d:02} {:02}:{:02}:{:02}", s / 3600 % 24, s / 60 % 60, s % 60)
}

/// The civil date of a number of days since 1970 (Howard Hinnant's algorithm).
pub fn date(days: u64) -> (u64, u64, u64) {
    let z = days + 719_468;
    let (era, doe) = (z / 146_097, z % 146_097);
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    (yoe + era * 400 + (m <= 2) as u64, m, doy - (153 * mp + 2) / 5 + 1)
}

/// Without what says whose it is: serial numbers, the user's folder, their name.
pub fn scrub(text: &str) -> String {
    let mut s = text.to_string();
    for k in ["USERPROFILE", "HOME"] {
        if let Ok(h) = std::env::var(k)
            && h.len() > 3
        {
            s = s.replace(&h, "~").replace(&h.replace('\\', "/"), "~");
        }
    }
    // a headset's serial number: 14 letters and digits, both of them
    let mut out = String::new();
    let mut word = String::new();
    for c in s.chars().chain([' ']) {
        if c.is_ascii_alphanumeric() {
            word.push(c);
            continue;
        }
        let serial = word.len() == 14
            && word.chars().any(|c| c.is_ascii_digit())
            && word.chars().any(|c| c.is_ascii_uppercase())
            && !word.chars().any(|c| c.is_ascii_lowercase());
        if serial {
            out += &format!("…{}", &word[10..])
        } else {
            out += &word
        }
        word.clear();
        out.push(c);
    }
    out.pop();
    out
}

/// The minutes and seconds since the work began, in front of each line of the page's details.
pub struct Stamp(pub Instant);

impl Stamp {
    pub fn line(&self, text: &str) -> String {
        let s = self.0.elapsed().as_secs();
        format!("{:2}:{:02}  {text}", s / 60, s % 60)
    }
}

/// What someone sends us when something went wrong: the end of the log, scrubbed line by line as it was written.
pub fn report(more: &str) -> String {
    let log = std::fs::read_to_string(folder().join("app.log")).unwrap_or_default();
    let last: Vec<&str> = log.lines().rev().take(300).collect();
    let last: Vec<&str> = last.into_iter().rev().collect();
    format!("Quest1-SteamOS {} ({})\n{}\n\n{}\n", crate::VERSION, std::env::consts::OS, scrub(more), last.join("\n"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn serials_and_folders_go() {
        // (a made-up number with the shape of a headset's)
        assert_eq!(scrub("fastboot -s 1PABCDE0123456 flash"), "fastboot -s …3456 flash");
        assert_eq!(scrub("sha256 0123456789abcd"), "sha256 0123456789abcd");
    }

    #[test]
    fn dates() {
        assert_eq!(date(0), (1970, 1, 1));
        assert_eq!(date(20_810), (2026, 12, 23));
    }
}
