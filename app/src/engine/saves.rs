//! The saves of the headset's games, in one file of the PC: taken from Horizon OS before it is erased, given to Encore on SteamOS, and the
//! other way (docs/quest-games.md, "The saves of the games").
//!
//! From Horizon OS, only what adb may read without root: each game's own folder of the shared storage. What a game keeps in its private
//! storage (Unity's PlayerPrefs) cannot be read there, so nothing here ever says that a game's whole save was kept.
//!
//! The file: `MAGIC`, a line of JSON (`Head`), then a tar compressed with zstd, whose hash is in that line. Its members are
//! PACKAGE/data/... (Android/data/PACKAGE), PACKAGE/shared/... (/sdcard/PACKAGE) and PACKAGE/private/... (/data/data/PACKAGE, from Encore
//! only). It is not tied to a headset, and can be put back as often as one likes.
use super::backup::{System, there};
use super::work::Work;
use super::{Event, Fault, Res, Stop, headset, other, tools};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::collections::{BTreeMap, BTreeSet};
use std::fs::File;
use std::io::{BufReader, BufWriter, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant, SystemTime};

const MAGIC: &[u8] = b"Q1SAVES1\n";
pub const EXTENSION: &str = "q1saves";
/// A larger file is something the game downloaded, not a save.
pub const BIG: u64 = 64 << 20;
/// A game with more than this keeps something else there than saves: it is left out as a whole, never cut in the middle.
const GAME_FILES: usize = 5000;
const GAME_BYTES: u64 = 1 << 30;
/// The folder, in that of the backups, of what was on the headset where saves were put back.
pub const REPLACED: &str = "Replaced saves";
const AREAS: [&str; 3] = ["data", "shared", "private"];

// --- what is taken (the same rules in device/quest1-saves.py; tests/saves_cases.json checks both) ----------------------------------

/// A game's package name. Meta's own and the system's are no games.
pub fn package(s: &str) -> bool {
    let part = |p: &str| !p.is_empty() && p.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_');
    let low = s.to_ascii_lowercase();
    let system = ["com.oculus.", "com.meta.", "com.facebook.", "com.android.", "com.google.android.", "com.qualcomm.", "com.qti."];
    s.len() <= 200 && s.contains('.') && s.split('.').all(part) && s.as_bytes()[0].is_ascii_alphabetic() && !system.iter().any(|p| low.starts_with(p))
}

/// A path inside a game's folder, and nowhere else.
pub fn safe(path: &str) -> bool {
    let part = |p: &str| !p.is_empty() && p != "." && p != ".." && p.len() <= 255;
    path.len() <= 1024 && path.split('/').all(part) && !path.chars().any(|c| c.is_control() || c == '\\' || c == '\u{fffd}')
}

/// Is this file something the game wrote for itself? Not what it can make or download again, and nothing that runs.
pub fn wanted(path: &str, size: u64) -> bool {
    const FOLDERS: [&str; 7] = ["cache", "code_cache", "unitycache", "il2cpp", "mods", "libs", "lib"];
    const KINDS: [&str; 18] = [
        "apk", "apks", "xapk", "obb", "so", "dex", "jar", "odex", "vdex", "oat", "dll", "exe", "unity3d", "bundle", "assetbundle", "assets", "pak", "ress",
    ];
    let low = path.to_lowercase();
    let (folders, name) = low.rsplit_once('/').unwrap_or(("", &low));
    let kind = name.rsplit_once('.').map_or("", |n| n.1);
    size <= BIG && !folders.split('/').any(|f| FOLDERS.contains(&f)) && !KINDS.contains(&kind)
}

/// Code by its first bytes, whatever its name: ELF, Android's DEX, a script.
fn runs(data: &[u8]) -> bool {
    [&b"\x7fELF"[..], b"dex\n", b"#!"].iter().any(|m| data.starts_with(m))
}

// --- the file ---------------------------------------------------------------------------------------------------------------------

#[derive(Debug, Clone, PartialEq, Default, Serialize, Deserialize)]
pub struct Game {
    pub package: String,
    pub files: usize,
    pub bytes: u64,
    /// Files that are not in it: too big, or the headset did not give them.
    #[serde(default)]
    pub left: usize,
    /// It holds the game's private storage too.
    #[serde(default)]
    pub private: bool,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct Head {
    /// "2026-12-24 15:02".
    pub made: String,
    pub serial: String,
    /// Where the saves come from, and its version.
    pub system: System,
    pub version: String,
    pub games: Vec<Game>,
    /// Of what comes after this line.
    pub sha: String,
}

impl Head {
    pub fn title(&self) -> String {
        format!("{} {}", self.system.name(), self.version).trim().into()
    }
    /// Horizon OS gives a part of the saves only: whoever is told of this file is told of that too.
    pub fn partial(&self) -> bool {
        self.system == System::Horizon
    }
    /// What it holds, as people read it.
    pub fn told(&self) -> String {
        let sum = crate::words::capital(&Sum::of(self).text());
        if self.partial() { format!("{sum}\n{}", crate::lang::t("saves-not-all")) } else { sum }
    }
    pub fn bytes(&self) -> u64 {
        self.games.iter().map(|g| g.bytes).sum()
    }
}

fn hex(h: &[u8]) -> String {
    h.iter().map(|b| format!("{b:02x}")).collect()
}

fn damaged(what: &str) -> Fault {
    Fault::Told("backup-damaged", vec![what.into()])
}

/// A file being made: under another name until it is whole and was read again.
struct Pack {
    folder: PathBuf,
    part: PathBuf,
    tar: Option<tar::Builder<zstd::Encoder<'static, BufWriter<File>>>>,
    games: Vec<Game>,
}

impl Pack {
    fn new(folder: &Path) -> Res<Pack> {
        std::fs::create_dir_all(folder)?;
        let part = folder.join(format!("{}.{EXTENSION}.part", std::process::id()));
        let tar = tar::Builder::new(zstd::Encoder::new(BufWriter::new(File::create(&part)?), 6)?);
        Ok(Pack { folder: folder.into(), part, tar: Some(tar), games: Vec::new() })
    }

    fn game(&mut self, package: &str) -> &mut Game {
        let i = self.games.iter().position(|g| g.package == package).unwrap_or_else(|| {
            self.games.push(Game { package: package.into(), ..Default::default() });
            self.games.len() - 1
        });
        &mut self.games[i]
    }

    /// `path`: "data/files/x". What runs is not taken: false.
    fn add(&mut self, package: &str, path: &str, data: &[u8], time: u64) -> Res<bool> {
        if runs(data) {
            return Ok(false);
        }
        let mut h = tar::Header::new_gnu();
        h.set_size(data.len() as u64);
        h.set_mode(0o600);
        h.set_mtime(time);
        self.tar.as_mut().unwrap().append_data(&mut h, format!("{package}/{path}"), data)?;
        let g = self.game(package);
        g.files += 1;
        g.bytes += data.len() as u64;
        g.private |= path.starts_with("private/");
        Ok(true)
    }

    fn end(mut self, serial: &str, system: System, version: &str) -> Res<PathBuf> {
        self.games.retain(|g| g.files > 0);
        if self.games.is_empty() {
            return Err(Fault::Told("saves-none-there", Vec::new()));
        }
        let f = self.tar.take().unwrap().into_inner()?.finish()?.into_inner().map_err(|e| Fault::from(e.into_error()))?;
        drop(f);
        let made = crate::sys::local_stamp(super::work::now());
        let (mut sha, mut body) = (Sha256::new(), File::open(&self.part)?);
        std::io::copy(&mut body, &mut Hasher(&mut sha))?;
        let head = Head { made, serial: serial.into(), system, version: version.into(), games: std::mem::take(&mut self.games), sha: hex(&sha.finalize()) };
        let new = self.part.with_extension("new");
        let mut whole = || -> Res<PathBuf> {
            let mut out = File::create(&new)?;
            out.write_all(MAGIC)?;
            out.write_all(&serde_json::to_vec(&head).map_err(other)?)?;
            out.write_all(b"\n")?;
            body.seek(SeekFrom::Start(0))?;
            std::io::copy(&mut body, &mut out)?;
            out.sync_all()?;
            drop(out);
            check(&new)?;
            let day = head.made.get(..10).unwrap_or_default();
            let number = if serial.is_empty() { String::new() } else { format!(" {serial}") };
            let name = |n: u32| format!("Oculus Quest{number} {day} game saves{}.{EXTENSION}", if n > 1 { format!(" ({n})") } else { String::new() });
            let to = (1..).map(|n| self.folder.join(name(n))).find(|p| !p.exists()).unwrap();
            std::fs::rename(&new, &to)?;
            Ok(to)
        };
        let made = whole();
        let _ = std::fs::remove_file(&new);
        made
    }
}

impl Drop for Pack {
    fn drop(&mut self) {
        self.tar = None; // (Windows deletes no open file)
        let _ = std::fs::remove_file(&self.part);
    }
}

struct Hasher<'a>(&'a mut Sha256);

impl Write for Hasher<'_> {
    fn write(&mut self, b: &[u8]) -> std::io::Result<usize> {
        self.0.update(b);
        Ok(b.len())
    }
    fn flush(&mut self) -> std::io::Result<()> {
        Ok(())
    }
}

fn head(f: &mut impl Read) -> Res<Head> {
    let mut m = [0; MAGIC.len()];
    f.read_exact(&mut m).map_err(|_| damaged("start"))?;
    let (mut line, mut b) = (Vec::new(), [0u8]);
    while m == MAGIC && line.len() < 4 << 20 {
        f.read_exact(&mut b).map_err(|_| damaged("start"))?;
        if b[0] == b'\n' {
            return serde_json::from_slice(&line).map_err(|_| damaged("start"));
        }
        line.push(b[0]);
    }
    Err(damaged("start"))
}

/// What a file says of itself, without reading the rest.
pub fn first_line(path: &Path) -> Option<Head> {
    head(&mut BufReader::new(File::open(path).ok()?)).ok()
}

/// The same once all of it was read, and is as it was made: what it holds, and the tar inside.
fn open(path: &Path) -> Res<(Head, zstd::Decoder<'static, BufReader<BufReader<File>>>)> {
    let mut f = BufReader::new(File::open(path)?);
    let h = head(&mut f)?;
    let at = f.stream_position()?;
    let mut sha = Sha256::new();
    std::io::copy(&mut f, &mut Hasher(&mut sha))?;
    if hex(&sha.finalize()) != h.sha {
        return Err(damaged("contents"));
    }
    f.seek(SeekFrom::Start(at))?;
    Ok((h, zstd::Decoder::new(f)?))
}

/// The file is whole, and holds nothing but saves.
pub fn check(path: &Path) -> Res<Head> {
    let (h, body) = open(path)?;
    let mut n = 0;
    members(body, |_, _, _, _| {
        n += 1;
        Ok(())
    })?;
    if n != h.games.iter().map(|g| g.files).sum::<usize>() || !h.games.iter().all(|g| package(&g.package)) { Err(damaged("contents")) } else { Ok(h) }
}

/// Each file of a tar of saves: (package, "data/files/x", its time, its contents). Neither the headset nor a file is believed: anything
/// that is not a plain file of a game's own folder ends it.
fn members(tar: impl Read, mut each: impl FnMut(&str, &str, u64, Vec<u8>) -> Res<()>) -> Res<()> {
    for e in tar::Archive::new(tar).entries()? {
        let mut e = e?;
        let name = String::from_utf8(e.path_bytes().into_owned()).map_err(|_| damaged("name"))?;
        let (pack, path) = name.split_once('/').ok_or(damaged("name"))?;
        let (area, rest) = path.split_once('/').ok_or(damaged("name"))?;
        let size = e.size();
        if !e.header().entry_type().is_file() || !package(pack) || !AREAS.contains(&area) || !safe(rest) || !wanted(rest, size) {
            return Err(damaged("name"));
        }
        let mut data = Vec::new();
        (&mut e).take(BIG + 1).read_to_end(&mut data)?;
        if data.len() as u64 != size || runs(&data) {
            return Err(damaged("contents"));
        }
        each(pack, path, e.header().mtime().unwrap_or(0), data)?;
    }
    Ok(())
}

/// The files of saves in a folder, the last one first. A folder that does not answer has none.
pub fn all(folder: &Path) -> Vec<(Head, PathBuf)> {
    if !there(folder) {
        return Vec::new();
    }
    let files = std::fs::read_dir(folder).into_iter().flatten().flatten().map(|f| f.path());
    let mut all: Vec<_> = files.filter(|p| p.extension().is_some_and(|e| e == EXTENSION)).filter_map(|p| Some((first_line(&p)?, p))).collect();
    // (two in one minute: by the files' own times)
    let when = |a: &(Head, PathBuf)| (a.0.made.clone(), std::fs::metadata(&a.1).and_then(|m| m.modified()).ok());
    all.sort_by_key(|a| std::cmp::Reverse(when(a)));
    all
}

// --- Horizon OS, by adb ----------------------------------------------------------------------------------------------------------------

#[derive(Debug, Clone, PartialEq)]
struct Item {
    /// "data/files/x".
    path: String,
    size: u64,
    time: u64,
}

/// A game's readable saves on the headset.
#[derive(Debug, Clone, PartialEq, Default)]
struct Found {
    package: String,
    files: Vec<Item>,
    left: usize,
}

fn quote(s: &str) -> String {
    format!("'{}'", s.replace('\'', r"'\''"))
}

/// Where "data/files/x" of a game is on the headset.
fn place(package: &str, path: &str) -> String {
    match path.split_once('/') {
        Some(("shared", rest)) => format!("/sdcard/{package}/{rest}"),
        Some((_, rest)) => format!("/sdcard/Android/data/{package}/{rest}"),
        None => unreachable!("each path has its area"),
    }
}

struct Android<'a> {
    serial: &'a str,
    stop: &'a Stop,
}

/// Whole parts of `all` whose paths fit in one command: Windows takes 32,000 characters, and adb asks for less.
fn batches<X>(all: &[X], size: impl Fn(&X) -> (usize, u64)) -> Vec<&[X]> {
    let (mut out, mut from, mut sum) = (Vec::new(), 0, (0, 0));
    for (i, x) in all.iter().enumerate() {
        let (n, b) = size(x);
        if i > from && (sum.0 + n > 6000 || sum.1 + b > 16 << 20) {
            out.push(&all[from..i]);
            (from, sum) = (i, (0, 0));
        }
        sum = (sum.0 + n, sum.1 + b);
    }
    if from < all.len() {
        out.push(&all[from..]);
    }
    out
}

impl Android<'_> {
    fn sh(&self, command: &str, secs: u64) -> Res<String> {
        self.stop.check()?;
        tools::adb(self.serial, &["shell", command], secs).map_err(|e| self.gone(e))
    }

    fn gone(&self, e: String) -> Fault {
        let here = tools::adb_devices().iter().any(|(s, st)| s == self.serial && st == "device");
        if here { Fault::Other(format!("adb: {e}")) } else { Fault::Told("unplugged", Vec::new()) }
    }

    /// Android runs and shows its storage: the checks have just restarted it.
    fn wait(&self) -> Res<()> {
        let end = Instant::now() + Duration::from_secs(if cfg!(test) { 2 } else { 180 });
        let mut stay = super::scan::Stay::default();
        loop {
            let state = tools::adb_state(self.serial);
            let here = state == "device";
            if !here {
                stay.onward(self.serial);
            }
            if here && self.sh("[ \"$(getprop sys.boot_completed)\" = 1 ] && [ -d /sdcard/Android ] && echo ready", 10).is_ok_and(|s| s.trim() == "ready") {
                return Ok(());
            }
            if Instant::now() > end {
                return Err(Fault::Told(if here { "err-saves-android" } else if state == "unauthorized" { "connect-2-text" } else { "unplugged" }, Vec::new()));
            }
            self.stop.sleep(1000)?;
        }
    }

    /// The games that were installed on it, from the store or not.
    fn packages(&self) -> Res<BTreeSet<String>> {
        let l = self.sh("pm list packages -3", 30)?;
        Ok(l.lines().filter_map(|l| l.trim().strip_prefix("package:")).filter(|p| package(p)).map(str::to_string).collect())
    }

    /// The files of these games that adb can read, whatever they are: (package, file).
    fn list(&self, packages: &BTreeSet<String>) -> Res<Vec<(String, Item)>> {
        let mut out = Vec::new();
        let names: Vec<_> = packages.iter().collect();
        for (area, at) in [("data", "/sdcard/Android/data"), ("shared", "/sdcard")] {
            for some in batches(&names, |n| (n.len() + 3, 0)) {
                let names = some.iter().map(|p| quote(p)).collect::<Vec<_>>().join(" ");
                let l = self.sh(&format!("cd {at} && find {names} -type f -exec stat -c '%s %Y %n' {{}} + 2>/dev/null; true"), 120)?;
                out.extend(l.lines().filter_map(|l| listed(l, area)).filter(|(p, _)| packages.contains(p)));
            }
        }
        out.sort_by(|a, b| (&a.0, &a.1.path).cmp(&(&b.0, &b.1.path)));
        Ok(out)
    }

    fn games(&self) -> Res<Vec<Found>> {
        let mut games: Vec<Found> = Vec::new();
        for (package, f) in self.list(&self.packages()?)? {
            if games.last().is_none_or(|g| g.package != package) {
                games.push(Found { package, ..Default::default() });
            }
            let g = games.last_mut().unwrap();
            let inside = f.path.split_once('/').unwrap().1;
            if safe(inside) && wanted(inside, f.size) {
                g.files.push(f);
            } else if !safe(inside) || wanted(inside, 0) {
                g.left += 1;
            }
        }
        games.retain(|g| {
            let much = g.files.len() > GAME_FILES || g.files.iter().map(|f| f.size).sum::<u64>() > GAME_BYTES;
            if much {
                crate::logs::line(&format!("saves: {} files of {} are no saves: left out", g.files.len(), g.package));
            }
            !much && !g.files.is_empty()
        });
        Ok(games)
    }

    /// Whole files, checked against the headset's own hashes. None: it did not give this one, or it changed meanwhile.
    fn read(&self, files: &[(String, u64)]) -> Res<Vec<Option<Vec<u8>>>> {
        let get = |some: &[(String, u64)]| -> Res<Vec<Option<Vec<u8>>>> {
            self.stop.check()?;
            let names = some.iter().map(|f| quote(&f.0)).collect::<Vec<_>>().join(" ");
            let size: u64 = some.iter().map(|f| f.1).sum();
            let sums = self.sums(&names)?;
            let all = tools::adb_bytes(self.serial, &format!("cat {names} 2>/dev/null"), 60 + size / 1_000_000).map_err(|e| self.gone(e))?;
            let mut at = 0;
            Ok(some
                .iter()
                .map(|(path, size)| {
                    let data = all.get(at..at + *size as usize);
                    at += *size as usize;
                    data.filter(|d| sums.get(path).is_some_and(|s| *s == hex(&Sha256::digest(d)))).map(<[u8]>::to_vec)
                })
                .collect())
        };
        let mut all = get(files)?;
        if files.len() > 1 && all.iter().any(Option::is_none) {
            // one that is not as it was listed moves all those behind it: each by itself
            for (d, f) in all.iter_mut().zip(files).filter(|(d, _)| d.is_none()) {
                *d = get(std::slice::from_ref(f))?.pop().flatten();
            }
        }
        Ok(all)
    }

    fn sums(&self, names: &str) -> Res<BTreeMap<String, String>> {
        let l = self.sh(&format!("sha256sum {names} 2>/dev/null; true"), 120)?;
        Ok(l.lines().filter_map(|l| l.split_once("  ")).map(|(h, p)| (p.to_string(), h.to_string())).collect())
    }

    /// These games' files into `pack`. What was taken: (package, "data/files/x").
    fn take(&self, games: &[Found], pack: &mut Pack, told: impl Fn(u64)) -> Res<BTreeSet<(String, String)>> {
        let (mut done, mut taken) = (0, BTreeSet::new());
        for g in games {
            // (a game that runs writes on)
            self.sh(&format!("am force-stop {}", g.package), 20)?;
            pack.game(&g.package).left += g.left;
            for some in batches(&g.files, |f| (f.path.len() + g.package.len() + 26, f.size)) {
                let places: Vec<_> = some.iter().map(|f| (place(&g.package, &f.path), f.size)).collect();
                for (f, data) in some.iter().zip(self.read(&places)?) {
                    match data {
                        // (only what is in the file: a restore removes what it says was taken)
                        Some(d) => {
                            if pack.add(&g.package, &f.path, &d, f.time)? {
                                taken.insert((g.package.clone(), f.path.clone()));
                            }
                        }
                        None => pack.game(&g.package).left += 1,
                    }
                    done += f.size;
                }
                told(done);
            }
        }
        Ok(taken)
    }
}

/// A line of the headset's list: "1200 1766580000 com.x.y/files/save.dat".
fn listed(l: &str, area: &str) -> Option<(String, Item)> {
    let mut w = l.splitn(3, ' ');
    let (size, time, name) = (w.next()?.parse().ok()?, w.next()?.parse().ok()?, w.next()?);
    let (package, path) = name.split_once('/')?;
    Some((package.into(), Item { path: format!("{area}/{path}"), size, time }))
}

// --- what the app asks for ----------------------------------------------------------------------------------------------------------------

/// What there is to keep, before anything is.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct Sum {
    pub games: usize,
    pub bytes: u64,
}

impl Sum {
    pub fn of(h: &Head) -> Sum {
        Sum { games: h.games.len(), bytes: h.bytes() }
    }
    /// "games: 12, 340 MB".
    pub fn text(&self) -> String {
        format!("{}, {}", crate::lang::tf("saves-games", &[&self.games.to_string()]), crate::lang::bytes(self.bytes))
    }
    /// Seconds, for the bar.
    pub fn seconds(&self) -> f64 {
        5.0 + self.games as f64 + self.bytes as f64 / 15e6
    }
}

/// What can be kept of the headset's games; nothing is changed on it.
pub fn look(serial: &str, system: System, stop: &Stop) -> Res<Sum> {
    if system == System::Horizon {
        let a = Android { serial, stop };
        a.wait()?;
        let all = a.games()?;
        return Ok(Sum { games: all.len(), bytes: all.iter().flat_map(|g| &g.files).map(|f| f.size).sum() });
    }
    let v: serde_json::Value = serde_json::from_str(&headset::run(serial, &encore("list")).map_err(old)?).map_err(other)?;
    let games: Vec<Game> = serde_json::from_value(v["games"].clone()).map_err(other)?;
    Ok(Sum { games: games.len(), bytes: games.iter().map(|g| g.bytes).sum() })
}

/// (79: a SteamOS from before this)
fn encore(what: &str) -> String {
    format!("command -v quest1-saves >/dev/null || exit 79; quest1-saves {what}")
}

fn old(e: Fault) -> Fault {
    if matches!(&e, Fault::Other(s) if s.starts_with("79 ")) { Fault::Told("err-saves-old", Vec::new()) } else { e }
}

/// What came of saves that were put back.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct Back {
    /// To Encore, whose games take theirs at their next start.
    pub encore: bool,
    /// The file holds what adb could read alone (Head::partial).
    pub partial: bool,
    pub games: usize,
    /// Games that got nothing: not installed there, or nothing of theirs can be written there.
    pub missing: Vec<String>,
    /// Games of which a part could not be written: their private storage.
    pub partly: Vec<String>,
    /// What was there before, when there was something.
    pub replaced: Option<PathBuf>,
}

impl Work {
    /// The saves of the headset's games, in a file of `folder`. `version`: that system's.
    pub fn keep_saves(&self, system: System, version: &str, folder: &Path) -> Res<PathBuf> {
        let tell = &self.tell;
        tell(Event::Start("saves".into()));
        let mut pack = Pack::new(folder)?;
        if system == System::Horizon {
            let a = Android { serial: &self.serial, stop: &self.stop };
            a.wait()?;
            let games = a.games()?;
            let total: u64 = games.iter().flat_map(|g| &g.files).map(|f| f.size).sum();
            a.take(&games, &mut pack, |n| tell(Event::Progress("saves".into(), n, total)))?;
        } else {
            let total = look(&self.serial, system, &self.stop)?.bytes;
            let mut done = 0;
            headset::pipe(&self.serial, &encore("get"), None, &mut |out| {
                members(out, |package, path, time, data| {
                    self.stop.check()?;
                    done += data.len() as u64;
                    tell(Event::Progress("saves".into(), done, total));
                    pack.add(package, path, &data, time).map(|_| ())
                })
            })
            .map_err(old)?;
        }
        let p = pack.end(&self.serial, system, version)?;
        let h = first_line(&p).ok_or(damaged("start"))?;
        for g in h.games.iter().filter(|g| g.left > 0) {
            tell(Event::Log(format!("saves of {}: {} files left out", g.package, g.left)));
        }
        tell(Event::Log(format!("saves kept: {} games, {} bytes", h.games.len(), h.bytes())));
        tell(Event::Saves(p.clone()));
        tell(Event::Done("saves".into()));
        Ok(p)
    }

    /// The saves of a file to the headset's games: to Encore, which gives each to its game at its next start, or to the games that are
    /// installed in Horizon OS. What is there already is kept: on the headset by Encore, in a file of `folder` from Horizon OS.
    pub fn put_saves(&self, path: &Path, system: System, folder: &Path) -> Res<Back> {
        let tell = &self.tell;
        tell(Event::Start("saves".into()));
        let h = check(path)?;
        let back = if system == System::Horizon { self.to_android(path, &h, folder)? } else { self.to_encore(path, &h)? };
        tell(Event::Log(format!("saves put back: {} games, {} not there, {} in part", back.games, back.missing.len(), back.partly.len())));
        tell(Event::Done("saves".into()));
        Ok(back)
    }

    /// The same right after an installation, whose first start may still answer late.
    pub fn give_saves(&self, path: &Path) -> Res<Back> {
        for n in 0.. {
            match self.put_saves(path, System::SteamOS, Path::new("")) {
                Err(Fault::Other(e)) if n < 5 => (self.tell)(Event::Log(format!("saves, once more: {e}"))),
                r => return r,
            }
            self.stop.sleep(3000)?;
        }
        unreachable!()
    }

    fn to_encore(&self, path: &Path, h: &Head) -> Res<Back> {
        let mut body = open(path)?.1;
        let mut said = String::new();
        headset::pipe(&self.serial, &encore("put"), Some(&mut body), &mut |out| Ok(_ = out.read_to_string(&mut said)?)).map_err(old)?;
        let v: serde_json::Value = serde_json::from_str(&said).map_err(other)?;
        let games = v["games"].as_u64().unwrap_or(0) as usize;
        if games != h.games.len() { Err(Fault::Other(format!("the headset took {games} of {} games", h.games.len()))) } else { Ok(Back { encore: true, partial: h.partial(), games, ..Default::default() }) }
    }

    fn to_android(&self, path: &Path, h: &Head, folder: &Path) -> Res<Back> {
        let a = Android { serial: &self.serial, stop: &self.stop };
        a.wait()?;
        let installed = a.packages()?;
        let (there, missing): (Vec<_>, Vec<_>) = h.games.iter().map(|g| g.package.clone()).partition(|p| installed.contains(p));
        let mut back = Back { missing, partial: h.partial(), ..Default::default() };
        if there.is_empty() {
            return Err(Fault::Told("saves-no-game", Vec::new()));
        }
        // what these games have now goes to the PC first. A file that is not in that copy is never touched
        let games: BTreeSet<_> = there.iter().cloned().collect();
        let here: BTreeSet<_> = a.list(&games)?.into_iter().map(|(p, f)| (p, f.path)).collect();
        let now: Vec<_> = a.games()?.into_iter().filter(|g| games.contains(&g.package)).collect();
        let mut kept = BTreeSet::new();
        if !now.is_empty() {
            let mut pack = Pack::new(&folder.join(REPLACED))?;
            kept = a.take(&now, &mut pack, |_| {})?;
            if !kept.is_empty() {
                back.replaced = Some(pack.end(&self.serial, System::Horizon, "")?);
            }
        }
        for p in &there {
            a.sh(&format!("am force-stop {p}"), 20)?;
        }
        let temp = crate::sys::cache_dir().join(format!("save-{}", std::process::id()));
        let (mut done, total) = (0, h.bytes());
        let (mut new, mut wrong) = (BTreeSet::new(), BTreeSet::new());
        let sent = members(open(path)?.1, |package, path, time, data| {
            self.stop.check()?;
            done += data.len() as u64;
            let one = (package.to_string(), path.to_string());
            if !games.contains(package) || path.starts_with("private/") {
                return Ok(());
            }
            if here.contains(&one) && !kept.contains(&one) {
                wrong.insert(one.0);
                return Ok(());
            }
            let to = place(package, path);
            std::fs::write(&temp, &data)?;
            let f = File::options().write(true).open(&temp)?;
            // (the time is the file's word: one that no clock can hold is left out)
            if let Some(t) = SystemTime::UNIX_EPOCH.checked_add(Duration::from_secs(time)) {
                let _ = f.set_modified(t);
            }
            drop(f);
            tools::adb(&self.serial, &["push", &temp.to_string_lossy(), &to], 60 + data.len() as u64 / 1_000_000).map_err(|e| a.gone(e))?;
            if a.sums(&quote(&to))?.get(&to).is_none_or(|s| *s != hex(&Sha256::digest(&data))) {
                return Err(Fault::Other(format!("the headset did not keep a file of {package}")));
            }
            new.insert(one);
            (self.tell)(Event::Progress("saves".into(), done, total));
            Ok(())
        });
        let _ = std::fs::remove_file(&temp);
        sent?;
        // two games' states are not mixed: what is in the copy and not in the file goes
        let gone: Vec<_> = kept.difference(&new).filter(|(p, _)| !wrong.contains(p) && new.iter().any(|n| n.0 == *p)).map(|(p, f)| quote(&place(p, f))).collect();
        for some in batches(&gone, |g| (g.len() + 1, 0)) {
            a.sh(&format!("rm -f {}", some.join(" ")), 60)?;
        }
        // (a game that only has a private storage in the file got nothing)
        let (got, not): (Vec<_>, Vec<_>) = there.into_iter().partition(|p| new.iter().any(|n| n.0 == *p));
        back.games = got.len();
        back.partly = got.into_iter().filter(|p| wrong.contains(p) || h.games.iter().any(|g| g.package == *p && g.private)).collect();
        back.missing.extend(not);
        if back.games == 0 { Err(Fault::Told("saves-no-game", Vec::new())) } else { Ok(back) }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::engine::fake::{At, Fake, plug};
    use crate::engine::web::Channel;
    use std::sync::{Arc, Mutex};

    const GAME: &str = "com.example.game";

    fn folder(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("q1app-saves-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    fn work(serial: &str) -> Work {
        Work { serial: serial.into(), channel: Channel::Local, logs: true, tell: Arc::new(|_| {}), stop: Stop::default() }
    }

    fn on(q: &Fake, files: &[(&str, &[u8])]) {
        q.change(|q| {
            for (p, d) in files {
                q[0].sdcard.insert(p.to_string(), (d.to_vec(), 1_766_580_000));
            }
        });
    }

    fn at(q: &Fake, path: &str) -> Option<Vec<u8>> {
        let mut d = None;
        q.change(|q| d = q[0].sdcard.get(path).map(|f| f.0.clone()));
        d
    }

    #[test]
    fn what_a_save_is() {
        let v: serde_json::Value = serde_json::from_str(include_str!("../../../tests/saves_cases.json")).unwrap();
        let list = |k: &str| v[k].as_array().unwrap().clone();
        let s = |v: &serde_json::Value| v.as_str().unwrap().to_string();
        for (k, yes) in [("taken", true), ("left", false)] {
            for c in list(k) {
                assert!(safe(&s(&c[0])) && wanted(&s(&c[0]), c[1].as_u64().unwrap()) == yes, "{k}: {c}");
            }
        }
        assert!(list("never").iter().all(|c| !safe(&s(c))));
        assert!(list("packages").iter().all(|c| package(&s(c))) && list("no_packages").iter().all(|c| !package(&s(c))));
        assert!(runs(b"\x7fELF\x02") && runs(b"dex\n035") && !runs(b"PK") && !runs(b""));
    }

    #[test]
    fn horizon_os_to_encore_and_back() {
        let d = folder("there-and-back");
        let f = plug(&[("A1", At::Android)]);
        f.change(|q| q[0].packages = vec![GAME, "com.example.other", "com.oculus.thing", "com.example.empty"]);
        let data = "/sdcard/Android/data/com.example.game/files";
        let slot = format!("{data}/Slots/it's 1.sav");
        on(&f, &[
            (&slot, b"first"),
            (&format!("{data}/empty.dat"), b""),
            (&format!("{data}/il2cpp/Metadata/global-metadata.dat"), b"made from the APK"),
            (&format!("{data}/plugin.bin"), b"\x7fELF"),
            ("/sdcard/com.example.other/progress", b"other"),
            ("/sdcard/Android/data/com.oculus.thing/files/x", b"Meta's"),
            ("/sdcard/Android/data/com.not.installed/files/x", b"x"),
        ]);
        let stop = Stop::default();
        assert_eq!(look("A1", System::Horizon, &stop).map(|s| s.games), Ok(2));
        let said = Arc::new(Mutex::new(Vec::new()));
        let heard = said.clone();
        let w = Work { tell: Arc::new(move |e| heard.lock().unwrap().push(e)), ..work("A1") };
        let p = w.keep_saves(System::Horizon, "v50", &d).unwrap();
        assert!(said.lock().unwrap().contains(&Event::Saves(p.clone())));
        let h = check(&p).unwrap();
        assert_eq!((h.title().as_str(), h.serial.as_str(), h.bytes()), ("Horizon OS v50", "A1", 10));
        assert_eq!(h.games.iter().map(|g| (g.package.as_str(), g.files)).collect::<Vec<_>>(), [(GAME, 2), ("com.example.other", 1)]);
        assert!(p.file_name().unwrap().to_string_lossy().contains("A1"));
        assert_eq!(all(&d).len(), 1);
        assert_eq!(std::fs::read_dir(&d).unwrap().count(), 1, "nothing half made is left");
        assert!(f.done("A1").is_empty(), "nothing was changed on the headset");

        // --- SteamOS is on it now
        f.change(|q| (q[0].at, q[0].steamos) = (At::SteamOS, true));
        assert_eq!(w.put_saves(&p, System::SteamOS, &d).unwrap(), Back { encore: true, partial: true, games: 2, ..Default::default() });
        f.change(|q| {
            let e = &mut q[0].encore;
            assert_eq!(e["com.example.game/data/files/Slots/it's 1.sav"], (b"first".to_vec(), 1_766_580_000));
            assert_eq!(e["com.example.other/shared/progress"].0, b"other");
            // played there
            e.insert("com.example.game/data/files/Slots/it's 1.sav".into(), (b"second".to_vec(), 1_766_600_000));
            e.insert("com.example.game/private/shared_prefs/a.xml".into(), (b"<map/>".to_vec(), 1_766_600_000));
        });
        assert_eq!(look("A1", System::SteamOS, &stop).unwrap().games, 2);
        let q = w.keep_saves(System::SteamOS, "1.0.0", &d).unwrap();
        assert_ne!(p, q);
        assert!(check(&q).unwrap().games.iter().any(|g| g.package == GAME && g.private));

        // --- Horizon OS again: one of the two games is installed, and was started once
        f.change(|q| {
            q[0].at = At::Android;
            q[0].packages = vec![GAME];
            q[0].sdcard.clear();
        });
        on(&f, &[(&slot, b"new game"), (&format!("{data}/Slots/auto.sav"), b"auto"), (&format!("{data}/big.pak"), b"assets")]);
        let back = w.put_saves(&q, System::Horizon, &d).unwrap();
        assert_eq!((back.games, back.missing, back.partly), (1, vec!["com.example.other".to_string()], vec![GAME.to_string()]));
        assert_eq!((at(&f, &slot), at(&f, &format!("{data}/Slots/auto.sav"))), (Some(b"second".to_vec()), None));
        assert_eq!(at(&f, &format!("{data}/big.pak")), Some(b"assets".to_vec()), "not the app's to touch");
        // what was there is in a file of its own, that is not offered, and can be put back the same way
        let old = back.replaced.unwrap();
        assert_eq!((all(&d).len(), old.parent().unwrap()), (2, d.join(REPLACED).as_path()));
        w.put_saves(&old, System::Horizon, &d).unwrap();
        assert_eq!((at(&f, &slot), at(&f, &format!("{data}/Slots/auto.sav"))), (Some(b"new game".to_vec()), Some(b"auto".to_vec())));
        drop(f);
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn what_is_not_in_the_copy_is_never_removed() {
        let d = folder("not-in-the-copy");
        let f = plug(&[("A1", At::Android)]);
        f.change(|q| q[0].packages = vec![GAME]);
        let data = "/sdcard/Android/data/com.example.game/files";
        let (save, plugin) = (format!("{data}/a.sav"), format!("{data}/plugin.bin"));
        on(&f, &[(&save, b"first")]);
        let p = work("A1").keep_saves(System::Horizon, "", &d).unwrap();
        // the game has a program of its own since then: it is in no copy
        on(&f, &[(&save, b"second"), (&plugin, b"\x7fELF")]);
        assert_eq!(work("A1").put_saves(&p, System::Horizon, &d).unwrap().games, 1);
        assert_eq!((at(&f, &save), at(&f, &plugin)), (Some(b"first".to_vec()), Some(b"\x7fELF".to_vec())));
        // and it is all that the game has: there is nothing to keep, which is no reason to stop
        f.change(|q| _ = q[0].sdcard.remove(&save));
        assert_eq!(work("A1").put_saves(&p, System::Horizon, &d).unwrap().games, 1);
        assert_eq!((at(&f, &save), at(&f, &plugin)), (Some(b"first".to_vec()), Some(b"\x7fELF".to_vec())));
        drop(f);
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn a_time_that_no_clock_holds() {
        let d = folder("time");
        let f = plug(&[("A1", At::Android)]);
        f.change(|q| q[0].packages = vec![GAME]);
        let mut pack = Pack::new(&d).unwrap();
        assert!(pack.add(GAME, "data/files/a.sav", b"a", u64::MAX).unwrap());
        let p = pack.end("A1", System::Horizon, "").unwrap();
        assert_eq!(work("A1").put_saves(&p, System::Horizon, &d).unwrap().games, 1);
        assert_eq!(at(&f, "/sdcard/Android/data/com.example.game/files/a.sav"), Some(b"a".to_vec()));
        drop(f);
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn nothing_there_no_game_installed_an_old_steamos_or_another_headset() {
        let d = folder("nothing");
        let told = |k| Err::<PathBuf, _>(Fault::Told(k, Vec::new()));
        let f = plug(&[("A1", At::Android)]);
        assert_eq!(work("A1").keep_saves(System::Horizon, "", &d), told("saves-none-there"));
        f.change(|q| q[0].packages = vec![GAME]);
        on(&f, &[("/sdcard/Android/data/com.example.game/files/a", b"a")]);
        let p = work("A1").keep_saves(System::Horizon, "", &d).unwrap();
        f.change(|q| q[0].packages.clear());
        assert_eq!(work("A1").put_saves(&p, System::Horizon, &d), Err(Fault::Told("saves-no-game", Vec::new())));
        f.change(|q| q[0].at = At::Out);
        assert_eq!(work("A1").keep_saves(System::Horizon, "", &d), told("unplugged"));
        f.change(|q| (q[0].at, q[0].old) = (At::SteamOS, true));
        assert_eq!(work("A1").keep_saves(System::SteamOS, "", &d), told("err-saves-old"));
        assert_eq!(work("A1").put_saves(&p, System::SteamOS, &d), Err(Fault::Told("err-saves-old", Vec::new())));
        assert_eq!(work("B1").put_saves(&p, System::SteamOS, &d), Err(Fault::Told("other-headset", vec!["B1".into()])));
        assert_eq!(std::fs::read_dir(&d).unwrap().count(), 1);
        drop(f);
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn a_file_that_is_not_as_it_was_made() {
        let d = folder("damaged");
        let make = |name: &str, link: bool| {
            let mut tar = tar::Builder::new(zstd::Encoder::new(Vec::new(), 1).unwrap());
            let mut h = tar::Header::new_gnu();
            // (written by hand: the crate itself refuses such names)
            h.as_mut_bytes()[..name.len()].copy_from_slice(name.as_bytes());
            h.set_entry_type(if link { tar::EntryType::Symlink } else { tar::EntryType::Regular });
            h.set_size(if link { 0 } else { 1 });
            h.set_cksum();
            tar.append(&h, &b"x"[..if link { 0 } else { 1 }]).unwrap();
            let body = tar.into_inner().unwrap().finish().unwrap();
            let games = vec![Game { package: GAME.into(), files: 1, bytes: 1, ..Default::default() }];
            let head = Head { made: "2026-12-24 15:02".into(), serial: String::new(), system: System::Horizon, version: String::new(), games, sha: hex(&Sha256::digest(&body)) };
            let p = d.join("x.q1saves");
            std::fs::write(&p, [MAGIC, &serde_json::to_vec(&head).unwrap(), b"\n", &body].concat()).unwrap();
            check(&p).map(|_| p)
        };
        let p = make("com.example.game/data/files/a", false).unwrap();
        for bad in ["com.example.game/data/../../x", "/etc/x", "com.example.game/data/files/a.so", "com.example.game/etc/x", "com.oculus.x/data/files/a", "x"] {
            assert!(make(bad, false).is_err(), "{bad}");
        }
        assert!(make("com.example.game/data/files/a", true).is_err(), "a link");
        make("com.example.game/data/files/a", false).unwrap();
        let mut whole = std::fs::read(&p).unwrap();
        *whole.last_mut().unwrap() ^= 1;
        std::fs::write(&p, &whole).unwrap();
        assert_eq!(check(&p), Err(damaged("contents")));
        std::fs::write(&p, "Q1BACKUP1\n{}\n").unwrap();
        assert_eq!((check(&p), first_line(&p)), (Err(damaged("start")), None));
        // never to the headset
        let f = plug(&[("A1", At::SteamOS)]);
        assert!(work("A1").put_saves(&p, System::SteamOS, &d).is_err() && f.done("A1").is_empty());
        drop(f);
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn a_command_is_never_too_long() {
        let all: Vec<_> = (0..500).map(|i| (format!("{i:0100}"), 1u64)).collect();
        let b = batches(&all, |f| (f.0.len(), f.1));
        assert_eq!(b.iter().map(|b| b.len()).sum::<usize>(), 500);
        assert!(b.iter().all(|b| b.len() <= 60));
        assert_eq!(batches(&[20 << 20, 1, 1u64], |s| (1, *s)).len(), 2);
        assert_eq!(quote("it's; rm"), r"'it'\''s; rm'");
    }
}
