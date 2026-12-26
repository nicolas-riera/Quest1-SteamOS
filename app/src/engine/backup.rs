//! A headset kept in one file of the PC, and put back from it.
//!
//! The micro Linux reads the partitions an installation changes (installer/blocks.py), by pieces of 4 MB, only their blocks in use.
//! The file: `MAGIC`, a line of JSON (`Head`), then one record per piece in any order, each compressed by itself with its own hash,
//! then an end. A copy that was cut goes on after its last whole piece. Horizon OS' `userdata` is encrypted with keys that never leave
//! the headset, so a backup only makes sense on the headset it came from, and it comes back with the very system it had. SteamOS' own is
//! not encrypted, but holds what is of one headset too: a backup of it goes back to its own as well.
use super::agent::Agent;
use super::meta::Versions;
use super::{Event, Fault, Res, Stop, Tell, other, scan, tools};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use sha2::{Digest, Sha256};
use std::collections::HashSet;
use std::fs::File;
use std::io::{BufReader, BufWriter, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, AtomicU64, AtomicUsize, Ordering};
use std::time::{Duration, Instant};

const MAGIC: &[u8] = b"Q1BACKUP1\n";
/// What an installation writes, and so what a backup of Horizon OS must hold. Nothing else is ever restored.
pub const PARTS: &[&str] = &["boot_a", "boot_b", "system_a", "system_b", "userdata"];
pub const EXTENSION: &str = "q1backup";
const WORKERS: usize = 3;
/// Bytes a second through the cable, for the time told before it starts: 40 MB/s measured on a USB 2 port (2026-12-23), where the port
/// is the limit.
pub const SPEED: u64 = 40_000_000;

/// The system that a backup holds.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum System {
    /// (also what a backup is that does not say it: one made before 2026-12-24)
    #[default]
    Horizon,
    SteamOS,
}

impl System {
    pub fn name(self) -> &'static str {
        match self {
            System::Horizon => "Horizon OS",
            System::SteamOS => "SteamOS",
        }
    }
    /// The partitions it is made of. SteamOS has its own copy of what it takes of Meta's system, and never looks at `system_a` and `_b`,
    /// which its installation erased: in its backup they are not, and a Horizon OS that is there stays in them, unused.
    pub fn parts(self) -> &'static [&'static str] {
        match self {
            System::Horizon => PARTS,
            System::SteamOS => &["boot_a", "boot_b", "userdata"],
        }
    }
    /// The step in which the system itself is put back: Horizon OS' is a partition of its own.
    fn step(self) -> &'static str {
        if self == System::Horizon { "system" } else { "sysfiles" }
    }
}

/// The steps of putting a backup back, each as long as what it has to read or write: the PC's file at 400 MB/s, and 30 MB/s to the
/// headset, where that same port is the limit again.
pub fn steps(path: &Path) -> Vec<(&'static str, f64)> {
    let size = std::fs::metadata(path).map_or(0, |m| m.len());
    // (its first line only: the window's thread asks)
    let first = first_line(path);
    let used = |data: bool| first.as_ref().map_or(0, |h| h.parts.iter().filter(|p| (p.name == "userdata") == data).map(|p| h.sent(p)).sum::<u64>());
    let system = first.as_ref().map_or(System::Horizon, |h| h.system);
    let time = |bytes: u64, speed: u64| (bytes / speed) as f64 + 1.0;
    let mut steps = vec![
        ("files", 5.0),
        ("boot", 45.0),
        ("check", time(size, 400_000_000)),
        ("erase", 3.0),
        (system.step(), time(used(false), 30_000_000)),
        ("data", time(used(true), 30_000_000)),
        ("restart", 20.0),
    ];
    if system == System::SteamOS {
        steps.push(("steamos", 45.0)); // (it says when it runs; Horizon OS does not)
    }
    steps
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct Part {
    pub name: String,
    pub size: u64,
    /// Bytes in use.
    pub used: u64,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct Head {
    /// Which headset, as a hash of its serial number.
    pub id: String,
    /// "2026-12-24 15:02" (its day alone until 2026-12-24).
    pub made: String,
    /// The slot in use, "a" or "b".
    pub slot: String,
    /// Horizon OS's build, or SteamOS' version as the headset names it ("3-abcdef0").
    pub build: String,
    pub chunk: u64,
    pub parts: Vec<Part>,
    /// What userdata's file system said of itself (installer/blocks.py): another one after each start of the headset. "" before it did.
    #[serde(default)]
    pub mark: String,
    /// The headset's serial number, "" in a backup made before 2026-12-24.
    #[serde(default)]
    pub serial: String,
    /// What people call that build ("v7"), "" in a backup made before 2026-12-24, or when the headset did not say it.
    #[serde(default)]
    pub version: String,
    #[serde(default)]
    pub system: System,
}

impl Head {
    /// The version it brings back, as short as it can be told: "v7", else the build's number, "" when nothing of it is known.
    pub fn meta(&self) -> String {
        if self.version.is_empty() { super::meta::name(&self.build) } else { self.version.clone() }
    }
    /// "Horizon OS v7", "SteamOS 1.0.0".
    pub fn title(&self) -> String {
        format!("{} {}", self.system.name(), self.meta()).trim().into()
    }
    pub fn day(&self) -> &str {
        self.made.get(..10).unwrap_or(&self.made)
    }
    /// Is it made of what a backup of its system holds, and nothing else?
    fn whole(&self) -> bool {
        self.parts.iter().map(|p| p.name.as_str()).eq(self.system.parts().iter().copied())
    }
    /// Bytes of a partition that go through the cable, at most. SteamOS' file system is mostly made of empty tables: 256 bytes for each
    /// 16 kB of storage, 1 GB there of which 50 MB hold something.
    fn sent(&self, p: &Part) -> u64 {
        if self.system == System::SteamOS && p.name == "userdata" { p.used.saturating_sub(p.size / 64) } else { p.used }
    }
    fn used(&self) -> u64 {
        self.parts.iter().map(|p| self.sent(p)).sum()
    }
    /// What the file takes at most: what is in use in userdata, whose files are encrypted and do not shrink, and half of the systems.
    fn takes(&self) -> u64 {
        let takes = |p: &Part| match self.system {
            System::SteamOS if p.name == "userdata" => shrunk(self.sent(p)),
            _ if p.name == "userdata" => p.used,
            _ => p.used / 2,
        };
        self.parts.iter().map(takes).sum()
    }
    fn chunks(&self) -> Vec<(usize, u32)> {
        let mut v = Vec::new();
        for (i, p) in self.parts.iter().enumerate() {
            v.extend((0..p.size.div_ceil(self.chunk) as u32).map(|n| (i, n)));
        }
        v
    }
}

/// kind (1 a piece, 2 the end), part, encoding (0 as it is, 1 zstd), 0, number, stored bytes, bytes, sha256.
const RECORD: usize = 48;

struct Record {
    kind: u8,
    part: u8,
    enc: u8,
    n: u32,
    stored: u32,
    raw: u32,
    sha: [u8; 32],
}

impl Record {
    fn write(&self) -> [u8; RECORD] {
        let mut b = [0; RECORD];
        (b[0], b[1], b[2]) = (self.kind, self.part, self.enc);
        b[4..8].copy_from_slice(&self.n.to_le_bytes());
        b[8..12].copy_from_slice(&self.stored.to_le_bytes());
        b[12..16].copy_from_slice(&self.raw.to_le_bytes());
        b[16..].copy_from_slice(&self.sha);
        b
    }
    fn read(b: &[u8; RECORD]) -> Record {
        let u = |i: usize| u32::from_le_bytes(b[i..i + 4].try_into().unwrap());
        Record { kind: b[0], part: b[1], enc: b[2], n: u(4), stored: u(8), raw: u(12), sha: b[16..].try_into().unwrap() }
    }
}

fn head(f: &mut impl Read) -> Res<(Head, u64)> {
    let mut m = [0; MAGIC.len()];
    f.read_exact(&mut m).map_err(|_| damaged("start"))?;
    if m != MAGIC {
        return Err(damaged("start"));
    }
    let (mut line, mut b) = (Vec::new(), [0u8]);
    while line.len() < 1 << 16 {
        f.read_exact(&mut b).map_err(|_| damaged("start"))?;
        if b[0] == b'\n' {
            let h: Head = serde_json::from_slice(&line).map_err(|_| damaged("start"))?;
            return Ok((h, (MAGIC.len() + line.len() + 1) as u64));
        }
        line.push(b[0]);
    }
    Err(damaged("start"))
}

fn damaged(what: &str) -> Fault {
    Fault::Told("backup-damaged", vec![what.into()])
}

/// The records of a file one after the other: calls `each(record, position of its data)`, tells whether the end is there, and where
/// what is whole stops.
fn walk(f: &mut File, from: u64, mut each: impl FnMut(&Record, u64)) -> std::io::Result<(bool, u64)> {
    let len = f.metadata()?.len();
    let mut at = from;
    let mut r = BufReader::new(f);
    let mut b = [0; RECORD];
    while at + RECORD as u64 <= len {
        r.seek_relative(0)?;
        r.read_exact(&mut b)?;
        let k = Record::read(&b);
        if k.kind == 2 {
            return Ok((true, at));
        }
        let next = at + RECORD as u64 + k.stored as u64;
        if k.kind != 1 || next > len {
            break;
        }
        each(&k, at + RECORD as u64);
        r.seek_relative(k.stored as i64)?;
        at = next;
    }
    Ok((false, at))
}

/// What a backup says of itself in its first line, whole or not: quick enough for the window's thread.
pub fn first_line(path: &Path) -> Option<Head> {
    File::open(path).ok().and_then(|mut f| head(&mut f).ok()).map(|h| h.0)
}

/// What a backup says of itself, without reading all of it.
pub fn about(path: &Path) -> Res<Head> {
    let mut f = File::open(path)?;
    let (h, at) = head(&mut f)?;
    f.seek(SeekFrom::Start(at))?;
    if !walk(&mut f, at, |_, _| {})?.0 {
        return Err(Fault::Told("backup-unfinished", Vec::new()));
    }
    Ok(h)
}

/// Does this file or folder answer? A drive that was pulled, or a network share that is gone, can hold who asks for half a minute.
pub fn there(p: &Path) -> bool {
    let (tell, told) = std::sync::mpsc::channel();
    let p = p.to_path_buf();
    std::thread::spawn(move || {
        let _ = tell.send(p.exists());
    });
    told.recv_timeout(Duration::from_secs(2)).unwrap_or(false)
}

/// What went wrong with a file, said as what it is when its place is gone.
/// Why a backup of `size` bytes does not fit in its folder; None: it does. Asked before the headset restarts for it.
pub fn no_room(folder: &Path, size: u64) -> Option<Fault> {
    misfit(size, crate::sys::free_space(folder), crate::sys::file_limit(folder))
}

fn misfit(size: u64, free: Option<u64>, limit: Option<u64>) -> Option<Fault> {
    use crate::lang::bytes;
    if limit.is_some_and(|n| n < size) {
        return Some(Fault::Told("backup-fat", Vec::new()));
    }
    free.filter(|n| *n < size).map(|n| Fault::Told("room-low", vec![bytes(n), bytes(size)]))
}

fn away(place: &Path, e: Fault) -> Fault {
    if matches!(e, Fault::Other(_)) && !there(place) { Fault::Told("backup-away", Vec::new()) } else { e }
}

/// A piece of the backup, however long its drive or its network share is gone: the headset is half written, so nothing gives up here.
/// One that is there and wrong is read three times.
fn patient_piece(path: &Path, f: &Mutex<File>, gone: &AtomicBool, tell: &Tell, stop: &Stop, (r, at): (&Record, u64)) -> Res<Vec<u8>> {
    let mut bad = 0;
    loop {
        let e = match piece(&mut f.lock().unwrap(), r, at) {
            Ok(d) => {
                if gone.swap(false, Ordering::Relaxed) {
                    tell(Event::Away(false));
                }
                return Ok(d);
            }
            Err(e) => e,
        };
        bad += matches!(e, Fault::Told(..)) as u32;
        if bad >= 3 {
            return Err(e);
        }
        if bad == 0 && !gone.swap(true, Ordering::Relaxed) {
            tell(Event::Log(format!("the backup does not answer: {}", e.english())));
            tell(Event::Away(true));
        }
        stop.sleep(1000)?;
        // (what was open does not come back with the drive)
        if let Ok(new) = File::open(path) {
            *f.lock().unwrap() = new;
        }
    }
}

/// What a backup says of itself when it is one of this headset ("": whichever) and of this system: the restore asks the headset itself
/// again.
pub fn of(path: &Path, serial: &str, system: System) -> Res<Head> {
    let h = about(path)?;
    if h.system != system {
        return Err(Fault::Told("backup-of-system", vec![h.title()]));
    }
    if ident(serial).is_some_and(|i| i != h.id) { Err(not_its(&h)) } else { Ok(h) }
}

fn not_its(h: &Head) -> Fault {
    if h.serial.is_empty() { Fault::Told("backup-other-headset", Vec::new()) } else { Fault::Told("backup-of-headset", vec![h.serial.clone()]) }
}

/// The last whole backup of Horizon OS of this headset: in `folder`, or among the ones made last, wherever they are.
pub fn found(serial: &str, folder: &Path, last: &[PathBuf]) -> Option<(PathBuf, Head)> {
    let id = ident(serial)?;
    let mine = |p: PathBuf| about(&p).ok().filter(|h| h.id == id && h.system == System::Horizon).map(|h| (p, h));
    files(folder)
        .into_iter()
        .chain(last.iter().cloned())
        .filter_map(mine)
        .max_by_key(|(p, h)| (h.made.clone(), std::fs::metadata(p).and_then(|m| m.modified()).ok()))
}

/// The last one of `all`.
pub fn latest(serial: String, folder: PathBuf, last: Vec<PathBuf>, system: Option<System>) -> Option<(Head, PathBuf)> {
    all(serial, folder, last, system).into_iter().next()
}

/// The backups to be offered, the last one first, by what each file says of itself first: in `folder`, or `last`. `serial`: "" when the
/// headset cannot say it (one that runs SteamOS); whose it is and whether it is whole is checked before anything is written
/// (Copy::restore). `system`: None is any. A place that does not answer holds nobody for more than 8 s.
pub fn all(serial: String, folder: PathBuf, last: Vec<PathBuf>, system: Option<System>) -> Vec<(Head, PathBuf)> {
    let (tell, told) = std::sync::mpsc::channel();
    let id = ident(&serial);
    for list in [Box::new(move || files(&folder)) as Box<dyn FnOnce() -> Vec<PathBuf> + Send>, Box::new(move || last)] {
        let (tell, id) = (tell.clone(), id.clone());
        std::thread::spawn(move || {
            for p in list() {
                if let Some(h) = first_line(&p).filter(|h| id.as_ref().is_none_or(|i| *i == h.id) && system.is_none_or(|s| s == h.system)) {
                    let _ = tell.send((h, p));
                }
            }
        });
    }
    drop(tell);
    let until = Instant::now() + Duration::from_secs(8);
    let mut all: Vec<(Head, PathBuf)> = Vec::new();
    while let Ok(b) = told.recv_timeout(until.saturating_duration_since(Instant::now())) {
        // (one of the folder may be among the last too)
        if !all.iter().any(|a| a.1 == b.1) {
            all.push(b);
        }
    }
    all.sort_by(|a, b| (&b.0.made, &b.1).cmp(&(&a.0.made, &a.1)));
    all
}

/// The backups in a folder.
fn files(folder: &Path) -> Vec<PathBuf> {
    let all = std::fs::read_dir(folder).into_iter().flatten().flatten().map(|f| f.path());
    all.filter(|p| p.extension().is_some_and(|e| e == EXTENSION)).collect()
}

/// Which headset, as its installer says it (installer/blocks.py, ident).
pub(super) fn ident(serial: &str) -> Option<String> {
    let h = Sha256::digest(format!("quest1-backup:{serial}"));
    (!serial.is_empty()).then(|| h[..8].iter().map(|b| format!("{b:02x}")).collect())
}

pub struct Copy<'a> {
    pub agent: &'a Agent,
    pub tell: Tell,
    pub stop: Stop,
}

/// The cable, as the threads of a copy know it together.
struct Line {
    lost: AtomicBool,
    /// The last answer of this very headset.
    heard: Mutex<Instant>,
}

impl Default for Line {
    fn default() -> Self {
        Line { lost: AtomicBool::new(false), heard: Mutex::new(Instant::now()) }
    }
}

/// Nobody exchanges two headsets, both in the installer, in less.
const SURE: Duration = Duration::from_millis(if cfg!(test) { 40 } else { 1000 });

impl Copy<'_> {
    /// Asks until it is answered: a cable that was pulled is waited for. A headset that is there and says no, six times in a row, means no.
    fn patient<T>(&self, line: &Line, f: impl Fn() -> Res<T>) -> Res<T> {
        let (mut tries, mut noes) = (0, 0);
        loop {
            self.stop.check()?;
            // after a moment without a word of it: never a piece of another headset, nor into another one
            let here = tries == 0 && line.heard.lock().unwrap().elapsed() < SURE || self.agent.ours();
            let said = if here { f() } else { Err(Fault::Other(String::new())) };
            let e = match said {
                Ok(v) => {
                    *line.heard.lock().unwrap() = Instant::now();
                    if line.lost.swap(false, Ordering::Relaxed) {
                        (self.tell)(Event::Lost(false));
                    }
                    return Ok(v);
                }
                Err(e) => e,
            };
            if refused(&mut noes, here && tries > 0) {
                return Err(e);
            }
            tries += 1;
            if tries == 3 && !line.lost.swap(true, Ordering::Relaxed) {
                (self.tell)(Event::Lost(true));
            }
            // (another headset in its bootloader says nothing of this one)
            if tries > 3 && super::scan::place(self.agent.who()).is_some_and(|p| p != super::scan::Place::Installer) {
                return Err(Fault::Told("err-installer", Vec::new()));
            }
            self.stop.sleep(1000)?;
        }
    }

    /// The backup of the system that is there, into `folder`. It is read again and checked before it gets its name.
    /// `meta`: what Android said of itself, "" and "" without it. A SteamOS tells its version to the installer.
    pub fn save(&self, folder: &Path, meta: &Versions) -> Res<PathBuf> {
        self.save_to(folder, meta).map_err(|e| away(folder, e))
    }

    fn save_to(&self, folder: &Path, meta: &Versions) -> Res<PathBuf> {
        std::fs::create_dir_all(folder)?;
        let line = Line::default();
        let info = self.patient(&line, || self.agent.get("/info"))?;
        let (system, build, version) = match info["system"].as_str() {
            Some("steamos") => (System::SteamOS, info["version"].as_str().unwrap_or("").into(), steamos_version(&info)),
            // (as Horizon OS it would be offered for the way back)
            Some("partial") => return Err(Fault::Told("backup-no-system", Vec::new())),
            _ => (System::Horizon, meta.build.clone(), meta.name.clone()),
        };
        let v = self.patient(&line, || self.agent.get("/parts"))?;
        let mut h = Head {
            id: v["id"].as_str().unwrap_or("").into(),
            serial: self.agent.who().into(),
            made: crate::sys::local_stamp(super::work::now()),
            slot: v["slot"].as_str().unwrap_or("a").into(),
            build,
            version,
            system,
            chunk: v["chunk"].as_u64().ok_or_else(|| other("no chunk"))?,
            parts: serde_json::from_value(v["parts"].clone()).map_err(other)?,
            mark: v["mark"].as_str().unwrap_or("").into(),
        };
        if h.parts.iter().map(|p| p.name.as_str()).collect::<Vec<_>>() != PARTS {
            return Err(Fault::Other("the headset does not have the partitions of an Oculus Quest".into()));
        }
        h.parts.retain(|p| system.parts().contains(&p.name.as_str()));
        // (a drive that would refuse it in the middle, an hour later)
        if crate::sys::file_limit(folder).is_some_and(|n| n < h.takes()) {
            return Err(Fault::Told("backup-fat", Vec::new()));
        }
        let steamos = if system == System::SteamOS { ".steamos" } else { "" };
        let part = folder.join(format!("{}{steamos}.{EXTENSION}.part", h.id));
        let mut have = HashSet::new();
        let mut f = File::options().read(true).write(true).create(true).truncate(false).open(&part)?;
        // one that was cut goes on, if nothing was written on the headset since
        let mut at = 0;
        if let Ok((old, from)) = head(&mut f)
            && (&old.id, &old.slot, &old.parts, old.chunk, &old.mark, old.system) == (&h.id, &h.slot, &h.parts, h.chunk, &h.mark, h.system)
        {
            h = old;
            at = walk(&mut f, from, |r, _| {
                have.insert((r.part as usize, r.n));
            })?
            .1;
        }
        f.set_len(at)?;
        f.seek(SeekFrom::Start(at))?;
        if at == 0 {
            f.write_all(MAGIC)?;
            f.write_all(&serde_json::to_vec(&h).map_err(other)?)?;
            f.write_all(b"\n")?;
        }
        let todo: Vec<_> = h.chunks().into_iter().filter(|c| !have.contains(c)).collect();
        let total = h.used();
        let share = total as f64 / h.chunks().len().max(1) as f64;
        let done = AtomicU64::new((have.len() as f64 * share) as u64);
        // what is left to write must fit, the pieces that are there already do
        let left = 1.0 - done.load(Ordering::Relaxed) as f64 / total.max(1) as f64;
        let need = (h.takes() as f64 * left) as u64 + (64 << 20);
        if let Some(free) = crate::sys::free_space(folder)
            && free < need
        {
            return Err(Fault::Room(need - free));
        }
        (self.tell)(Event::Start("copy".into()));
        let (next, file) = (AtomicUsize::new(0), Mutex::new(BufWriter::with_capacity(1 << 20, f)));
        let bytes = AtomicU64::new(0);
        let failed: Mutex<Option<Fault>> = Mutex::new(None);
        std::thread::scope(|s| {
            for _ in 0..WORKERS {
                s.spawn(|| {
                    let work = || -> Res<()> {
                        while let Some(&(p, n)) = todo.get(next.fetch_add(1, Ordering::Relaxed)) {
                            if failed.lock().unwrap().is_some() {
                                break;
                            }
                            let raw = self.patient(&line, || self.agent.bytes(&format!("/chunk?part={}&n={n}", h.parts[p].name)))?;
                            let sha = Sha256::digest(&raw).into();
                            // most of userdata is encrypted and does not shrink: then it is kept as it is
                            let small = zstd::bulk::compress(&raw, 1)?;
                            let (enc, data) = if small.len() < raw.len() / 100 * 97 { (1, &small) } else { (0, &raw) };
                            let r = Record { kind: 1, part: p as u8, enc, n, stored: data.len() as u32, raw: raw.len() as u32, sha };
                            {
                                let mut f = file.lock().unwrap();
                                f.write_all(&r.write())?;
                                f.write_all(data)?;
                            }
                            bytes.fetch_add(raw.len() as u64, Ordering::Relaxed);
                            // the pieces are not all as full: the bar goes by what is in use, once it is known
                            let d = done.fetch_add(raw.len() as u64, Ordering::Relaxed) + raw.len() as u64;
                            (self.tell)(Event::Progress("copy".into(), d.min(total), total));
                        }
                        Ok(())
                    };
                    if let Err(e) = work() {
                        failed.lock().unwrap().get_or_insert(e);
                    }
                });
            }
        });
        // what is there stays, for the next try. (A full disk refuses the last bytes too: how much is missing is said all the same)
        let end = file.into_inner().unwrap().into_inner().map_err(|e| Fault::from(e.into_error()));
        let mut f = failed.into_inner().unwrap().map_or(end, Err).map_err(|e| match e {
            Fault::Room(0) => Fault::Room(total.saturating_sub(done.load(Ordering::Relaxed)) + (64 << 20)),
            e => e,
        })?;
        f.write_all(&Record { kind: 2, part: 0, enc: 0, n: h.chunks().len() as u32, stored: 0, raw: 0, sha: [0; 32] }.write())?;
        f.sync_all()?;
        drop(f);
        let _ = self.agent.post("/copied", &json!({}));
        (self.tell)(Event::Done("copy".into()));
        (self.tell)(Event::Start("check".into()));
        let sound = check(&part, &self.stop, |d, all| (self.tell)(Event::Progress("check".into(), d, all)));
        if matches!(sound, Err(Fault::Told("backup-damaged", _))) {
            // the next try would go on with the piece that is wrong, and end here again
            let _ = std::fs::remove_file(&part);
        }
        sound?;
        (self.tell)(Event::Done("check".into()));
        let out = free_name(folder, &h);
        std::fs::rename(&part, &out)?;
        Ok(out)
    }

    /// Puts a backup of `system` back on the headset it came from. The file is checked whole before anything is written.
    pub fn restore(&self, path: &Path, system: System) -> Res<Head> {
        let h = of(path, "", system).map_err(|e| away(path, e))?;
        if !h.whole() {
            return Err(damaged("parts"));
        }
        let line = Line::default();
        let v = self.patient(&line, || self.agent.get("/parts"))?;
        if v["id"].as_str() != Some(&h.id) {
            return Err(not_its(&h));
        }
        let now: Vec<Part> = serde_json::from_value(v["parts"].clone()).map_err(other)?;
        let same = h.parts.iter().all(|p| now.iter().any(|n| (&n.name, n.size) == (&p.name, p.size)));
        if !same || v["chunk"].as_u64() != Some(h.chunk) {
            return Err(Fault::Told("backup-other-headset", Vec::new()));
        }
        // SteamOS starts from the slot in use (work.rs, active), which Meta's updater may have changed since: that one gets the image that
        // was in use. The two can differ: a way back made by the app writes one of them only
        let crossed = h.system == System::SteamOS && v["slot"].as_str().is_some_and(|s| s != h.slot);
        let to = |name: &str| match name {
            "boot_a" if crossed => "boot_b".to_string(),
            "boot_b" if crossed => "boot_a".to_string(),
            n => n.to_string(),
        };
        (self.tell)(Event::Start("check".into()));
        check(path, &self.stop, |d, all| (self.tell)(Event::Progress("check".into(), d, all))).map_err(|e| away(path, e))?;
        (self.tell)(Event::Done("check".into()));
        // everything that is asked of the file is known before the headset is erased, but the pieces themselves
        let mut records = Vec::new();
        let mut f = File::open(path)?;
        let at = head(&mut f)?.1;
        f.seek(SeekFrom::Start(at))?;
        walk(&mut f, at, |r, p| records.push((Record { ..*r }, p)))?;
        (self.tell)(Event::Start("erase".into()));
        // (asked again after a cable pulled meanwhile, it erases again: nothing was written yet)
        self.patient(&line, || self.agent.post("/restore", &json!({"wipe": true})))?;
        (self.tell)(Event::Done("erase".into()));

        // the system first, then the data: two parts of the bar
        let sizes = |data: bool| records.iter().filter(|(r, _)| (h.parts[r.part as usize].name == "userdata") == data).map(|(r, _)| r.raw as u64).sum::<u64>();
        let (file, gone) = (Mutex::new(f), AtomicBool::new(false));
        for (step, data) in [(h.system.step(), false), ("data", true)] {
            let total = sizes(data).max(1);
            (self.tell)(Event::Start(step.into()));
            let todo: Vec<_> = records.iter().filter(|(r, _)| (h.parts[r.part as usize].name == "userdata") == data).collect();
            let (next, done) = (AtomicUsize::new(0), AtomicU64::new(0));
            let failed: Mutex<Option<Fault>> = Mutex::new(None);
            std::thread::scope(|s| {
                for _ in 0..WORKERS {
                    s.spawn(|| {
                        let work = || -> Res<()> {
                            while let Some((r, p)) = todo.get(next.fetch_add(1, Ordering::Relaxed)) {
                                if failed.lock().unwrap().is_some() {
                                    break;
                                }
                                let raw = patient_piece(path, &file, &gone, &self.tell, &self.stop, (r, *p))?;
                                let to = format!("/chunk?part={}&n={}", to(&h.parts[r.part as usize].name), r.n);
                                self.patient(&line, || self.agent.put(&to, &raw))?;
                                let d = done.fetch_add(raw.len() as u64, Ordering::Relaxed) + raw.len() as u64;
                                (self.tell)(Event::Progress(step.into(), d, total));
                            }
                            Ok(())
                        };
                        if let Err(e) = work() {
                            failed.lock().unwrap().get_or_insert(e);
                        }
                    });
                }
            });
            if let Some(e) = failed.into_inner().unwrap() {
                return Err(e);
            }
            (self.tell)(Event::Done(step.into()));
        }
        self.patient(&line, || self.agent.post("/copied", &json!({})))?;
        Ok(h)
    }
}

/// After a request that failed: is it the headset that says no? `answers`: it was there just before.
fn refused(noes: &mut u32, answers: bool) -> bool {
    *noes = if answers { *noes + 1 } else { 0 };
    *noes > 5
}

fn piece(f: &mut File, r: &Record, at: u64) -> Res<Vec<u8>> {
    f.seek(SeekFrom::Start(at))?;
    let mut d = vec![0; r.stored as usize];
    f.read_exact(&mut d)?;
    let raw = if r.enc == 1 { zstd::bulk::decompress(&d, r.raw as usize).map_err(|_| damaged(&format!("{}/{}", r.part, r.n)))? } else { d };
    if Sha256::digest(&raw)[..] != r.sha {
        return Err(damaged(&format!("{}/{}", r.part, r.n)));
    }
    Ok(raw)
}

/// Reads the whole file again: every piece is there, once, and is what was read on the headset.
pub fn check(path: &Path, stop: &Stop, told: impl Fn(u64, u64) + Sync) -> Res<Head> {
    let mut f = File::open(path)?;
    let len = f.metadata()?.len();
    let (h, at) = head(&mut f)?;
    f.seek(SeekFrom::Start(at))?;
    let mut records = Vec::new();
    if !walk(&mut f, at, |r, p| records.push((Record { ..*r }, p)))?.0 {
        return Err(Fault::Told("backup-unfinished", Vec::new()));
    }
    let want: HashSet<_> = h.chunks().into_iter().collect();
    let have: HashSet<_> = records.iter().map(|(r, _)| (r.part as usize, r.n)).collect();
    if want != have || have.len() != records.len() {
        return Err(damaged("pieces"));
    }
    // (hashing is what takes long: one thread went at 190 MB/s)
    let (next, done, bad) = (AtomicUsize::new(0), AtomicU64::new(0), Mutex::new(None));
    std::thread::scope(|s| {
        for _ in 0..WORKERS {
            s.spawn(|| {
                let work = || -> Res<()> {
                    let mut f = File::open(path)?;
                    while let Some((r, p)) = records.get(next.fetch_add(1, Ordering::Relaxed)) {
                        if bad.lock().unwrap().is_some() {
                            break;
                        }
                        stop.check()?;
                        piece(&mut f, r, *p)?;
                        told(done.fetch_add(r.stored as u64, Ordering::Relaxed) + r.stored as u64, len);
                    }
                    Ok(())
                };
                if let Err(e) = work() {
                    bad.lock().unwrap().get_or_insert(e);
                }
            });
        }
    });
    bad.into_inner().unwrap().map_or(Ok(h), Err)
}

/// SteamOS as people know it: its release's number, else the short name of what it was built from.
fn steamos_version(info: &Value) -> String {
    let t = |k: &str| info[k].as_str().unwrap_or("");
    let release = t("release").strip_prefix('v').filter(|r| r.starts_with(|c: char| c.is_ascii_digit()));
    release.unwrap_or(t("commit").get(..7).unwrap_or(t("version"))).into()
}

/// "Oculus Quest 1PABCDE0123456 2026-12-24 SteamOS 1.0.0.q1backup", or with a number when there is one already: a folder sorted by name
/// has each headset's together, the oldest first.
fn free_name(folder: &Path, h: &Head) -> PathBuf {
    let serial: String = h.serial.chars().filter(char::is_ascii_alphanumeric).collect();
    let title: String = h.title().chars().filter(|c| c.is_ascii_alphanumeric() || " .-".contains(*c)).collect();
    let what = ["Oculus Quest", &serial, h.day(), &title].into_iter().filter(|s| !s.is_empty()).collect::<Vec<_>>().join(" ");
    let name = |n: u32| folder.join(if n == 1 { format!("{what}.{EXTENSION}") } else { format!("{what} ({n}).{EXTENSION}") });
    (1..).map(name).find(|p| !p.exists()).unwrap()
}

/// What a backup will be, known before anything starts.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Size {
    /// Bytes on the PC's disk, at most.
    pub file: u64,
    /// Bytes that go through the cable.
    pub sent: u64,
}

impl Size {
    /// `used`: the storage in use, as Android counts it. Its files are encrypted: they travel and are kept as they are. Beside them, both
    /// systems and both boot images: 5.5 GB, which are 3.8 without what is empty in them, and took 2.0 in the file (measured in a real
    /// backup, 2026-12-24; 5.2 were counted before). Half of the 5.5 are counted, for a system that shrinks less.
    fn of(used: u64) -> Size {
        Size { file: used + 2_750_000_000, sent: used + 4_000_000_000 }
    }
    /// The same of SteamOS, by what it says of its storage: `swap` stays out (installer/blocks.py). Beside the files, the file system's
    /// journal (a hundredth of the storage at most) and both boot images.
    pub fn of_steamos(used: u64, size: u64, swap: u64) -> Size {
        let (data, boot) = (used.saturating_sub(swap) + size / 100, 134_217_728);
        Size { file: shrunk(data) + boot / 2, sent: data + boot }
    }
    pub fn seconds(&self) -> u64 {
        self.sent / SPEED
    }
}

/// The steps of a backup of SteamOS until its file is checked, each as long as it takes.
pub fn keep_steps(size: Option<Size>) -> [(&'static str, f64); 4] {
    let check = size.map_or(40.0, |s| s.file as f64 / 4e8 + 1.0);
    [("files", 5.0), ("boot", 45.0), ("copy", size.map_or(500, |s| s.seconds()) as f64), ("check", check)]
}

/// SteamOS' files in a backup. They are not encrypted: those of the system, 8 GB of them at least with SteamVR and Steam, take less than
/// half (0.43 for Holo's, 2026-12-24). Games shrink little, so all that comes on top of it counts whole.
fn shrunk(data: u64) -> u64 {
    data - data.min(8_000_000_000) / 2
}

/// Asked of Android.
pub fn estimate(d: &scan::Device) -> Option<Size> {
    in_use(&tools::adb(&d.serial, &["shell", "df", "-k", "/data"], 8).ok()?).map(Size::of)
}

/// The bytes in use, of what `df -k` says of one file system.
fn in_use(df: &str) -> Option<u64> {
    let numbers = df.lines().nth(1)?.split_whitespace().nth(2)?;
    Some(numbers.parse::<u64>().ok()? * 1024)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::Arc;

    fn file(dir: &Path, cut: bool) -> PathBuf {
        let h = Head {
            id: "x".into(),
            made: "2026-12-23".into(),
            slot: "a".into(),
            build: "b".into(),
            chunk: 4,
            parts: vec![Part { name: "boot_a".into(), size: 10, used: 10 }],
            mark: String::new(),
            serial: String::new(),
            version: String::new(),
            system: System::Horizon,
        };
        let p = dir.join("t.q1backup");
        let mut f = File::create(&p).unwrap();
        f.write_all(MAGIC).unwrap();
        f.write_all(&serde_json::to_vec(&h).unwrap()).unwrap();
        f.write_all(b"\n").unwrap();
        for n in [2u32, 0, 1] {
            let raw = vec![n as u8; 1000];
            let z = zstd::bulk::compress(&raw, 1).unwrap();
            f.write_all(&Record { kind: 1, part: 0, enc: 1, n, stored: z.len() as u32, raw: 1000, sha: Sha256::digest(&raw).into() }.write()).unwrap();
            f.write_all(&z).unwrap();
        }
        if !cut {
            f.write_all(&Record { kind: 2, part: 0, enc: 0, n: 3, stored: 0, raw: 0, sha: [0; 32] }.write()).unwrap();
        }
        p
    }

    #[test]
    fn a_backup_says_what_it_will_take() {
        let df = "Filesystem     1K-blocks     Used Available Use% Mounted on\n/dev/block/sda16  52403200 12000000  40403200  23% /data\n";
        let s = Size::of(in_use(df).unwrap());
        assert_eq!((s.file, s.sent), (12_288_000_000 + 2_750_000_000, 12_288_000_000 + 4_000_000_000));
        assert_eq!((in_use(""), in_use("df: /data: Permission denied\n")), (None, None));
        // the copy asks the disk for no more than what was said, with the partitions as they are on a headset
        let part = |name: &str, used| Part { name: name.into(), size: used, used };
        let mut h = head(&mut File::open(file(&folder("size"), false)).unwrap()).unwrap().0;
        h.parts = vec![part("boot_a", 67_108_864), part("boot_b", 67_108_864), part("system_a", 2_684_354_560), part("system_b", 2_684_354_560), part("userdata", 12_288_000_000)];
        assert!(h.takes().abs_diff(s.file) < 10_000_000 && h.used() > h.takes());
    }

    #[test]
    fn a_backup_whose_drive_is_gone_for_a_while() {
        let d = folder("away");
        let path = file(&d, false);
        let mut f = File::open(&path).unwrap();
        let at = head(&mut f).unwrap().1;
        f.seek(SeekFrom::Start(at)).unwrap();
        let mut records = Vec::new();
        walk(&mut f, at, |r, p| records.push((Record { ..*r }, p))).unwrap();
        let want = piece(&mut f, &records[0].0, records[0].1).unwrap();
        // a file that can no longer be read (opened for writing only), its name gone too; it comes back a second later
        let dead = Mutex::new(File::create(d.join("dead")).unwrap());
        let hidden = d.join("hidden");
        std::fs::rename(&path, &hidden).unwrap();
        assert!(!there(&path) && there(&hidden));
        assert_eq!(away(&path, other("x")), Fault::Told("backup-away", Vec::new()));
        assert_eq!(away(&hidden, other("x")), other("x"));
        let said = Arc::new(Mutex::new(Vec::new()));
        let (s, gone) = (said.clone(), AtomicBool::new(false));
        let tell: Tell = Arc::new(move |e| {
            if let Event::Away(a) = e {
                s.lock().unwrap().push(a)
            }
        });
        let (from, to) = (hidden.clone(), path.clone());
        let back = std::thread::spawn(move || {
            std::thread::sleep(Duration::from_millis(1300));
            std::fs::rename(from, to).unwrap();
        });
        let got = patient_piece(&path, &dead, &gone, &tell, &Stop::default(), (&records[0].0, records[0].1)).unwrap();
        back.join().unwrap();
        assert_eq!(got, want);
        assert_eq!(*said.lock().unwrap(), [true, false]);
        // asked to stop meanwhile, it stops
        let stop = Stop::default();
        stop.stop();
        *dead.lock().unwrap() = File::create(d.join("dead")).unwrap();
        std::fs::remove_file(&path).unwrap();
        assert_eq!(patient_piece(&path, &dead, &gone, &tell, &stop, (&records[0].0, records[0].1)), Err(Fault::Cancelled));
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn the_backup_a_headset_has_already() {
        let d = folder("found");
        assert_eq!(ident("1ABC").unwrap(), "96254f676ae0a12e");
        let put = |name: &str, serial: &str, cut: bool| {
            let p = d.join(name);
            let text = std::fs::read(file(&d, cut)).unwrap();
            let at = text.windows(8).position(|w| w == b"\"id\":\"x\"").unwrap();
            let id = format!("\"id\":\"{}\"", ident(serial).unwrap());
            std::fs::write(&p, [&text[..at], id.as_bytes(), &text[at + 8..]].concat()).unwrap();
            std::fs::remove_file(d.join("t.q1backup")).unwrap();
            p
        };
        put("other.q1backup", "another", false);
        put("cut.q1backup", "1ABC", true);
        assert!(found("1ABC", &d, &[]).is_none());
        let p = put("mine.q1backup", "1ABC", false);
        assert_eq!(found("1ABC", &d, &[]).unwrap().0, p);
        assert_eq!(found("1ABC", Path::new("nowhere"), std::slice::from_ref(&p)).unwrap().0, p);
        assert!(found("", &d, std::slice::from_ref(&p)).is_none());
        // to be offered: by its first lines only, and any headset's when this one runs SteamOS, which does not say its serial number
        let ask = |serial: &str, folder: &Path, last: Option<&Path>| latest(serial.into(), folder.into(), last.map(Path::to_path_buf).into_iter().collect(), None).map(|b| b.1);
        assert_eq!(ask("1ABC", Path::new("nowhere"), Some(&p)), Some(p.clone()));
        assert!(ask("1ABC", &d, Some(Path::new("moved.q1backup"))).is_some_and(|f| f.starts_with(&d)));
        assert!(ask("", &d, None).is_some() && ask("nobody", &d, None).is_none() && ask("", Path::new("nowhere"), None).is_none());
        std::fs::remove_dir_all(d).unwrap();
    }

    fn folder(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("q1app-test-{name}-{}", std::process::id()));
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    /// A headset of five partitions, one piece each, whose userdata says `mark`; the pieces it was asked for.
    fn headset(mark: &str) -> (Agent, Arc<Mutex<Vec<String>>>) {
        let asked = Arc::new(Mutex::new(Vec::new()));
        let parts: Vec<_> = PARTS.iter().map(|n| json!({"name": n, "size": 1000, "used": 1000})).collect();
        let about = json!({"id": "x", "slot": "a", "chunk": 1000, "parts": parts, "mark": mark}).to_string();
        let log = asked.clone();
        let agent = crate::engine::agent::fake(move |what, _| match what {
            "GET /parts" => (200, about.clone().into()),
            w if w.starts_with("GET /chunk") => {
                log.lock().unwrap().push(w.to_string());
                (200, vec![7; 1000])
            }
            _ => (200, b"{}".to_vec()),
        });
        (agent, asked)
    }

    #[test]
    fn a_copy_that_was_cut_goes_on_or_not() {
        let d = folder("cut-copy");
        let save = |mark: &str| {
            let (agent, asked) = headset(mark);
            let r = Copy { agent: &agent, tell: Arc::new(|_| {}), stop: Stop::default() }.save_to(&d, &Versions::default());
            (r, asked.lock().unwrap().len())
        };
        let cut = |bad: bool| {
            // the file as it is when the app ends after three pieces, one of them never written by the PC's disk
            let p = save("one").0.unwrap();
            let mut b = std::fs::read(&p).unwrap();
            let start = MAGIC.len() + b[MAGIC.len()..].iter().position(|c| *c == b'\n').unwrap() + 1;
            let one = (b.len() - RECORD - start) / 5;
            b.truncate(start + 3 * one);
            if bad {
                b[start + 2 * one - 1] ^= 1;
            }
            std::fs::remove_file(p).unwrap();
            std::fs::write(d.join("x.q1backup.part"), b).unwrap();
        };
        cut(false);
        let (r, asked) = save("one");
        assert_eq!((r.is_ok(), asked), (true, 2), "three of the five are there");
        cut(false);
        let (r, asked) = save("two");
        assert_eq!((r.is_ok(), asked), (true, 5), "Android ran since: nothing of before is of the same moment");
        cut(true);
        assert!(matches!(save("one").0, Err(Fault::Told("backup-damaged", _))));
        let (r, asked) = save("one");
        assert_eq!((r.is_ok(), asked), (true, 5), "the wrong piece does not stay there for ever");
        std::fs::remove_dir_all(d).unwrap();
    }

    /// The pieces of a backup, by what they hold.
    fn holds(p: &Path) -> HashSet<Vec<u8>> {
        let mut f = File::open(p).unwrap();
        let at = head(&mut f).unwrap().1;
        f.seek(SeekFrom::Start(at)).unwrap();
        let mut records = Vec::new();
        walk(&mut f, at, |r, p| records.push((Record { ..*r }, p))).unwrap();
        records.iter().map(|(r, p)| piece(&mut f, r, *p).unwrap()).collect()
    }

    #[test]
    fn a_backup_is_of_one_headset_and_goes_back_to_it() {
        use crate::engine::fake::{At, plug};
        let d = folder("whose");
        let f = plug(&[("1PAAAA", At::Installer), ("1PBBBB", At::Out)]);
        // for a while the other one is there instead, in its installer too
        let swap = || {
            let mut out: Option<Instant> = None;
            move |q: &mut Vec<crate::engine::fake::Quest>, n: usize| {
                if n == 4 {
                    out = Some(Instant::now());
                }
                (q[0].at, q[1].at) = match out.map(|o| o.elapsed().as_millis()) {
                    None | Some(400..) => (At::Installer, At::Out),
                    Some(0..100 | 300..400) => (At::Out, At::Out),
                    Some(_) => (At::Out, At::Installer),
                };
            }
        };
        f.script(swap());
        let agent = Agent::of("1PAAAA");
        let copy = Copy { agent: &agent, tell: Arc::new(|_| {}), stop: Stop::default() };
        let old = Versions { build: "oculus/vr_monterey/monterey:7.1.1/NGI77B/333700.3780.0:user/release-keys".into(), name: "v7".into(), ..Default::default() };
        let p = copy.save(&d, &old).unwrap();
        let name = p.file_name().unwrap().to_string_lossy().into_owned();
        assert_eq!(name, format!("Oculus Quest 1PAAAA {} Horizon OS v7.q1backup", about(&p).unwrap().day()));
        assert_eq!((about(&p).unwrap().serial.as_str(), about(&p).unwrap().meta().as_str()), ("1PAAAA", "v7"));
        assert_eq!(holds(&p), HashSet::from([b"1PAAAA".repeat(200)]), "no piece of the other");
        drop(f);

        // put back on the other one: a no, with nothing written
        let f = plug(&[("1PBBBB", At::Installer)]);
        let other = Agent::of("1PBBBB");
        let r = Copy { agent: &other, tell: Arc::new(|_| {}), stop: Stop::default() }.restore(&p, System::Horizon);
        assert_eq!(r, Err(Fault::Told("backup-of-headset", vec!["1PAAAA".into()])));
        assert_eq!(of(&p, "1PBBBB", System::Horizon), r);
        assert!(f.done("1PBBBB").is_empty());
        drop(f);

        // on its own, with the other in its place for a while: all of it, and nothing into the other
        let f = plug(&[("1PAAAA", At::Installer), ("1PBBBB", At::Out)]);
        f.script(swap());
        copy.restore(&p, System::Horizon).unwrap();
        let done = f.done("1PAAAA");
        assert_eq!((done[0].as_str(), done.iter().filter(|x| *x == "put 1PAAAA").count(), done.last().unwrap().as_str()), ("/restore", 5, "/copied"));
        assert!(f.done("1PBBBB").is_empty());

        // one from before, without the number in its name nor in it, nor the version: found, checked and put back the same
        let old = d.join("Oculus Quest 2026-12-23.q1backup");
        let text = std::fs::read(&p).unwrap();
        let (a, s) = (MAGIC.len(), b",\"serial\":\"1PAAAA\",\"version\":\"v7\",\"system\":\"horizon\"");
        let at = a + text[a..].windows(s.len()).position(|w| w == s).unwrap();
        std::fs::write(&old, [&text[..at], &text[at + s.len()..]].concat()).unwrap();
        std::fs::remove_file(&p).unwrap();
        assert_eq!(found("1PAAAA", &d, &[]).unwrap().0, old);
        assert_eq!((about(&old).unwrap().version.as_str(), about(&old).unwrap().meta().as_str()), ("", "v7"), "its build tells");
        assert_eq!(of(&old, "1PBBBB", System::Horizon), Err(Fault::Told("backup-other-headset", Vec::new())));
        copy.restore(&old, System::Horizon).unwrap();
        assert!(of(&old, "1PAAAA", System::SteamOS).is_err_and(|e| e == Fault::Told("backup-of-system", vec!["Horizon OS v7".into()])));
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn a_backup_of_steamos_is_what_steamos_is_made_of() {
        use crate::engine::fake::{At, plug};
        let d = folder("steamos");
        let f = plug(&[("1PAAAA", At::Installer), ("1PBBBB", At::Out)]);
        f.change(|q| {
            q[0].steamos = true;
            q[0].slot = "b";
        });
        let agent = Agent::of("1PAAAA");
        let copy = Copy { agent: &agent, tell: Arc::new(|_| {}), stop: Stop::default() };
        let p = copy.save(&d, &Versions::default()).unwrap();
        let h = about(&p).unwrap();
        assert_eq!((h.title().as_str(), h.build.as_str(), h.slot.as_str(), h.whole()), ("SteamOS 1.0.0", "3-abcdef0", "b", true));
        assert_eq!(p.file_name().unwrap().to_string_lossy(), format!("Oculus Quest 1PAAAA {} SteamOS 1.0.0.q1backup", h.day()));
        assert_eq!(holds(&p).len(), 3, "both boot images and userdata");
        // one of Horizon OS beside it, later: each is only found as what it is
        f.change(|q| q[0].steamos = false);
        let horizon = copy.save(&d, &Versions::default()).unwrap();
        let last = |s| latest("1PAAAA".into(), d.clone(), vec![p.clone(), horizon.clone()], s).unwrap().1;
        assert_eq!((last(Some(System::SteamOS)), last(Some(System::Horizon))), (p.clone(), horizon.clone()));
        assert_eq!(all("1PAAAA".into(), d.clone(), vec![p.clone()], None).len(), 2, "each file once");
        assert!(all("1PBBBB".into(), d.clone(), vec![p.clone()], None).is_empty());
        assert_eq!(found("1PAAAA", &d, std::slice::from_ref(&p)).unwrap().0, horizon);
        // nor is it put back as the other, nor on another headset: nothing is written
        f.change(|q| q[0].done.clear());
        assert_eq!(copy.restore(&p, System::Horizon), Err(Fault::Told("backup-of-system", vec!["SteamOS 1.0.0".into()])));
        assert!(matches!(copy.restore(&horizon, System::SteamOS), Err(Fault::Told("backup-of-system", _))));
        assert!(f.done("1PAAAA").is_empty());
        f.change(|q| (q[0].at, q[1].at) = (At::Out, At::Installer));
        let other = Agent::of("1PBBBB");
        let r = Copy { agent: &other, tell: Arc::new(|_| {}), stop: Stop::default() }.restore(&p, System::SteamOS);
        assert_eq!(r, Err(Fault::Told("backup-of-headset", vec!["1PAAAA".into()])));
        assert!(f.done("1PBBBB").is_empty());
        // half an installation is neither
        let agent = crate::engine::agent::fake(|_, _| (200, br#"{"system": "partial"}"#.to_vec()));
        let r = Copy { agent: &agent, tell: Arc::new(|_| {}), stop: Stop::default() }.save(&d, &Versions::default());
        assert_eq!(r, Err(Fault::Told("backup-no-system", Vec::new())));
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn steamos_shrinks_and_its_games_do_not() {
        let gb = 1_000_000_000;
        // as installed: 8.7 GB and the swap file, on 56 GB
        let new = Size::of_steamos(13 * gb, 55 * gb, 4_294_967_296);
        assert!((4 * gb..6 * gb).contains(&new.file) && (8 * gb..10 * gb).contains(&new.sent), "{new:?}");
        // the copy asks the disk for no more than what was said: the bitmaps count the tables (a 64th) and the journal too
        let part = |name: &str, size, used| Part { name: name.into(), size, used };
        let d = folder("steamos-size");
        let mut h = first_line(&file(&d, false)).unwrap();
        std::fs::remove_dir_all(d).unwrap();
        h.system = System::SteamOS;
        let disk = 56_092_471_296;
        let used = 13 * gb - 4_294_967_296 + disk / 64 + 300_000_000;
        h.parts = vec![part("boot_a", 67_108_864, 67_108_864), part("boot_b", 67_108_864, 67_108_864), part("userdata", disk, used)];
        assert!(h.takes() <= new.file && h.used() <= new.sent, "{} {} {new:?}", h.takes(), h.used());
    }

    #[test]
    fn a_drive_that_takes_no_large_file_is_told_before() {
        let (four, gb) = (u32::MAX as u64, 1 << 30);
        assert_eq!(misfit(5 * gb, Some(30 * gb), Some(four)), Some(Fault::Told("backup-fat", Vec::new())), "a 32 GB stick, in FAT32");
        assert_eq!(misfit(3 * gb, Some(30 * gb), Some(four)), None);
        assert_eq!(misfit(5 * gb, Some(30 * gb), None), None);
        assert!(matches!(misfit(5 * gb, Some(gb), None), Some(Fault::Told("room-low", a)) if a.len() == 2));
        assert_eq!(misfit(5 * gb, None, None), None, "not known");
        assert_eq!(Fault::from(std::io::Error::from(std::io::ErrorKind::FileTooLarge)), Fault::Told("backup-fat", Vec::new()));
        assert_eq!(crate::sys::file_limit(&std::env::temp_dir()), None);
    }

    #[test]
    fn names_that_sort_and_that_every_system_takes() {
        let d = folder("names");
        let mut h = first_line(&file(&d, false)).unwrap();
        std::fs::remove_dir_all(d).unwrap();
        (h.made, h.version) = ("2026-12-24 15:02".into(), "v7".into());
        let mut n = |serial: &str| {
            h.serial = serial.into();
            free_name(Path::new(""), &h).to_string_lossy().into_owned()
        };
        assert_eq!((n("1PAB").as_str(), n("").as_str()), ("Oculus Quest 1PAB 2026-12-24 Horizon OS v7.q1backup", "Oculus Quest 2026-12-24 Horizon OS v7.q1backup"));
        assert_eq!(n("1P:/\\*?\"<>|\u{0}"), "Oculus Quest 1P 2026-12-24 Horizon OS v7.q1backup");
        (h.system, h.version, h.serial) = (System::SteamOS, "1.0/../0".into(), "1PAB".into());
        assert_eq!(free_name(Path::new(""), &h), Path::new("Oculus Quest 1PAB 2026-12-24 SteamOS 1.0..0.q1backup"));
        let v = |release: &str| steamos_version(&json!({"release": release, "commit": "abcdef0123", "version": "3-abcdef0"}));
        assert_eq!((v("v1.2.0"), v("test"), v("")), ("1.2.0".into(), "abcdef0".into(), "abcdef0".into()));
    }

    #[test]
    fn a_cable_that_comes_back_is_no_refusal() {
        let mut noes = 0;
        assert!(!(0..20).any(|_| refused(&mut noes, false)), "pulled for a minute");
        assert!(!refused(&mut noes, true), "it was just put back");
        assert!(!(0..4).any(|_| refused(&mut noes, true)) && refused(&mut noes, true));
    }

    #[test]
    fn a_whole_file_is_accepted_and_a_changed_one_refused() {
        let d = folder("check");
        let p = file(&d, false);
        assert_eq!(check(&p, &Stop::default(), |_, _| {}).unwrap().slot, "a");
        let mut b = std::fs::read(&p).unwrap();
        let last = b.len() - RECORD - 3;
        b[last] ^= 1;
        std::fs::write(&p, &b).unwrap();
        assert!(check(&p, &Stop::default(), |_, _| {}).is_err());
        assert!(about(&p).is_ok(), "its head is still readable");
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn a_cut_file_says_so() {
        let d = folder("cut");
        assert_eq!(about(&file(&d, true)), Err(Fault::Told("backup-unfinished", Vec::new())));
        std::fs::remove_dir_all(d).unwrap();
    }

    /// Against the real blocks.py, on files in place of the partitions: Q1_BLOCKS=127.0.0.1:port (tests/test_installer_blocks.py).
    #[test]
    fn real_agent() {
        let Ok(address) = std::env::var("Q1_BLOCKS") else { return };
        let agent = Agent::at(address.parse().unwrap());
        let d = PathBuf::from(std::env::var("Q1_BLOCKS_DIR").unwrap());
        let tell: Tell = Arc::new(|e| {
            if matches!(e, Event::Start(_) | Event::Done(_) | Event::Lost(_)) {
                println!("{e:?}")
            }
        });
        let c = Copy { agent: &agent, tell, stop: Stop::default() };
        match std::env::var("Q1_BLOCKS_DO").unwrap().as_str() {
            "save" => println!("saved {}", c.save(&d, &Versions::default()).unwrap().display()),
            "restore" => {
                let p = std::fs::read_dir(&d).unwrap().map(|e| e.unwrap().path()).find(|p| p.extension().is_some_and(|e| e == EXTENSION)).unwrap();
                println!("restored {:?}", c.restore(&p, about(&p).unwrap().system).unwrap().slot);
            }
            x => panic!("{x}"),
        }
    }
}
