//! The games behind a long work: the person's own Steam games during an installation, the headset's Meta games during its backup.
//! Covers are read from Steam's folder or fetched when they are shown: none is in the program.
use crate::engine::{Stop, tools, web};
use crate::sys;
use slint::{Rgba8Pixel, SharedPixelBuffer};
use std::collections::HashMap;
use std::path::{Path, PathBuf};

pub type Picture = SharedPixelBuffer<Rgba8Pixel>;

/// Without Steam on the PC: games people play on such a headset or on SteamOS, VR and not.
const FALLBACK: &[u32] = &[
    620980, 546560, 438100, 450390, 617830, 823500, 1592190, 629730, 448280, 739630, 620, 400, 220, 413150, 367520, 1145360, 504230, 105600, 292030, 1245620,
    1086940, 427520, 264710, 268910, 588650, 646570, 1794680, 548430, 782330, 753640, 322330, 227300,
];
const COLUMNS: usize = 8;
const WIDTH: u32 = 240;

/// Eight columns of the person's Steam games.
pub fn steam(stop: &Stop) -> Vec<Picture> {
    let mut own: Vec<Vec<u8>> = Vec::new();
    if let Some(dir) = sys::steam_dir() {
        let mut games = installed(&dir);
        let types = types(&dir, &games);
        games.retain(|g| types.get(g).is_none_or(|t| t == "game"));
        shuffle(&mut games);
        own = games.iter().filter_map(|g| local(&dir, *g)).take(48).collect();
    }
    if own.len() < COLUMNS {
        let mut ids = FALLBACK.to_vec();
        shuffle(&mut ids);
        let urls: Vec<_> = ids.iter().map(|i| format!("https://cdn.cloudflare.steamstatic.com/steam/apps/{i}/library_600x900.jpg")).collect();
        own.extend(fetch(&urls, stop));
    }
    columns(&own, 3, 2)
}

/// Eight columns of the games that are on the headset (Android still runs on it).
pub fn meta(serial: &str, stop: &Stop) -> Vec<Picture> {
    let list = tools::adb(serial, &["shell", "pm", "list", "packages", "-3"], 15).unwrap_or_default();
    let mut names: Vec<String> = list
        .lines()
        .filter_map(|l| l.trim().strip_prefix("package:"))
        .filter(|p| p.chars().all(|c| c.is_ascii_alphanumeric() || "._-".contains(c)))
        .map(str::to_string)
        .collect();
    shuffle(&mut names);
    names.truncate(48);
    let urls: Vec<_> = names.iter().map(|p| format!("https://raw.githubusercontent.com/basti564/LauncherIcons/main/oculus_square/{p}.jpg")).collect();
    columns(&fetch(&urls, stop), 1, 1)
}

/// The games of all of Steam's libraries, tools left out.
fn installed(steam: &Path) -> Vec<u32> {
    let folders = std::fs::read_to_string(steam.join("steamapps/libraryfolders.vdf")).unwrap_or_default();
    let mut libraries: Vec<PathBuf> = vdf_values(&folders, "path").into_iter().map(|p| PathBuf::from(p.replace("\\\\", "\\"))).collect();
    if libraries.is_empty() {
        libraries.push(steam.into());
    }
    let mut out = Vec::new();
    for l in libraries {
        for e in std::fs::read_dir(l.join("steamapps")).into_iter().flatten().flatten() {
            let n = e.file_name().to_string_lossy().into_owned();
            let Some(id) = n.strip_prefix("appmanifest_").and_then(|n| n.strip_suffix(".acf")).and_then(|n| n.parse().ok()) else { continue };
            let name = std::fs::read_to_string(e.path()).ok().and_then(|t| vdf_values(&t, "name").into_iter().next()).unwrap_or_default();
            let tool = ["Proton", "Steam Linux Runtime", "Steamworks", "SteamVR", "Redistributable"].iter().any(|t| name.contains(t));
            if !tool && !out.contains(&id) {
                out.push(id);
            }
        }
    }
    out
}

/// What each app is, by Steam's own list ("game", "tool", "application"...): appcache/appinfo/appinfo_*.vdf. Its layout is Valve's
/// and may change: whatever it does not understand is left out.
fn types(steam: &Path, wanted: &[u32]) -> HashMap<u32, String> {
    let mut out = HashMap::new();
    for e in std::fs::read_dir(steam.join("appcache/appinfo")).into_iter().flatten().flatten() {
        if e.path().extension().is_some_and(|x| x == "vdf")
            && let Ok(b) = std::fs::read(e.path())
        {
            read_types(&b, wanted, &mut out);
        }
    }
    out
}

/// A header of 44 bytes, a directory of 80 bytes an app (id, offset, size...), the names of the keys, then a hash of 20 bytes and binary
/// key-values for each app.
fn read_types(b: &[u8], wanted: &[u32], out: &mut HashMap<u32, String>) -> Option<()> {
    let u = |at: usize| Some(u32::from_le_bytes(b.get(at..at + 4)?.try_into().ok()?) as usize);
    if u(0)? != 0x0756_442a {
        return None;
    }
    let (n, directory, names) = (u(16)?, u(20)?, u(28)?);
    let text = b.get(44 + directory..44 + directory + names)?;
    let keys: Vec<&[u8]> = text.split(|c| *c == 0).collect();
    let id = |name: &str| keys.iter().position(|k| *k == name.as_bytes());
    let (common, kind) = (id("common")?, id("type")?);
    for i in 0..n {
        let (app, at) = (u(44 + 80 * i)? as u32, u(48 + 80 * i)?);
        if wanted.contains(&app)
            && let Some(t) = find_type(b, 44 + directory + names + at + 20, common, kind)
        {
            out.insert(app, t.to_lowercase());
        }
    }
    Some(())
}

/// The "type" of the block "common", wherever that one is.
fn find_type(b: &[u8], mut at: usize, common: usize, kind: usize) -> Option<String> {
    let mut path = Vec::new();
    loop {
        let k = *b.get(at)?;
        at += 1;
        if k == 8 {
            path.pop()?;
            continue;
        }
        let key = u32::from_le_bytes(b.get(at..at + 4)?.try_into().ok()?) as usize;
        at += 4;
        match k {
            0 => path.push(key),
            1 => {
                let end = at + b.get(at..)?.iter().position(|c| *c == 0)?;
                if key == kind && path.last() == Some(&common) {
                    return Some(String::from_utf8_lossy(&b[at..end]).into_owned());
                }
                at = end + 1;
            }
            2 => at += 4,
            7 | 10 => at += 8,
            _ => return None,
        }
    }
}

fn vdf_values(text: &str, key: &str) -> Vec<String> {
    text.lines()
        .filter_map(|l| {
            let mut p = l.trim().split('"');
            (p.nth(1)? == key).then(|| p.nth(1).map(str::to_string)).flatten()
        })
        .collect()
}

/// A cover Steam keeps on this PC: librarycache/<id>/library_600x900.jpg, or one folder deeper.
fn local(steam: &Path, id: u32) -> Option<Vec<u8>> {
    let dir = steam.join(format!("appcache/librarycache/{id}"));
    let good = |p: &Path| {
        p.file_name().map(|n| n.to_string_lossy()).is_some_and(|n| n == "library_600x900.jpg" || (n.starts_with("library_capsule") && n.ends_with(".jpg")))
    };
    let mut folders = vec![dir];
    while let Some(d) = folders.pop() {
        for e in std::fs::read_dir(d).into_iter().flatten().flatten() {
            let p = e.path();
            if p.is_dir() {
                folders.push(p);
            } else if good(&p) {
                return std::fs::read(p).ok();
            }
        }
    }
    None
}

fn fetch(urls: &[String], stop: &Stop) -> Vec<Vec<u8>> {
    let next = std::sync::atomic::AtomicUsize::new(0);
    let out = std::sync::Mutex::new(Vec::new());
    std::thread::scope(|s| {
        for _ in 0..6 {
            s.spawn(|| {
                while let Some(u) = urls.get(next.fetch_add(1, std::sync::atomic::Ordering::Relaxed)) {
                    if stop.check().is_err() {
                        break;
                    }
                    if let Ok(d) = web::small(u, 4 << 20) {
                        out.lock().unwrap().push(d);
                    }
                }
            });
        }
    });
    out.into_inner().unwrap()
}

pub(crate) fn shuffle<T>(v: &mut [T]) {
    use std::hash::{BuildHasher, Hasher};
    let mut x = std::collections::hash_map::RandomState::new().build_hasher().finish() | 1;
    for i in (1..v.len()).rev() {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        v.swap(i, x as usize % (i + 1));
    }
}

/// Between two covers, below and beside.
const GAP: u32 = 13;

/// The same in widths of a cover, for the columns' places on the page (main.slint, Wall).
pub fn gap() -> f32 {
    GAP as f32 / WIDTH as f32
}

/// The covers laid out in columns that loop: each a picture `WIDTH` wide, a gap under each cover.
fn columns(files: &[Vec<u8>], tall: u32, wide: u32) -> Vec<Picture> {
    let height = WIDTH * tall / wide;
    let covers: Vec<_> = files
        .iter()
        .filter_map(|d| image::load_from_memory(d).ok())
        .map(|i| i.resize_to_fill(WIDTH, height, image::imageops::FilterType::Triangle).to_rgba8())
        .collect();
    if covers.is_empty() {
        return Vec::new();
    }
    let rows = (1800 / (height + GAP) + 1) as usize;
    (0..COLUMNS)
        .map(|c| {
            let mut p = Picture::new(WIDTH, rows as u32 * (height + GAP));
            let out = p.make_mut_bytes();
            for r in 0..rows {
                // a cover comes back as late as their number allows, never beside itself
                let cover = &covers[(r * COLUMNS + c + r / covers.len().max(1)) % covers.len()];
                let at = (r as u32 * (height + GAP) * WIDTH * 4) as usize;
                out[at..at + cover.len()].copy_from_slice(cover);
                corners(&mut out[at..at + cover.len()], WIDTH as usize, height as usize, 10.0);
            }
            p
        })
        .collect()
}

/// Rounded corners: the pixels outside of them become transparent.
fn corners(px: &mut [u8], w: usize, h: usize, r: f32) {
    let n = r as usize;
    for y in 0..n {
        for x in 0..n {
            let (dx, dy) = (r - x as f32 - 0.5, r - y as f32 - 0.5);
            let a = (r - (dx * dx + dy * dy).sqrt() + 0.5).clamp(0.0, 1.0);
            for (i, j) in [(x, y), (w - 1 - x, y), (x, h - 1 - y), (w - 1 - x, h - 1 - y)] {
                // (Slint takes straight alpha)
                px[(j * w + i) * 4 + 3] = (a * 255.0) as u8;
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn steams_files() {
        let t = "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"C:\\\\Games\"\n\t}\n}";
        assert_eq!(vdf_values(t, "path"), ["C:\\\\Games"]);
    }

    #[test]
    fn what_an_app_is() {
        let mut b = vec![0u8; 44 + 80];
        let names = b"appinfo\0common\0type\0name\0";
        for (at, v) in [(0, 0x0756_442au32), (16, 1), (20, 80), (24, 4), (28, names.len() as u32), (44, 620), (48, 0)] {
            b[at..at + 4].copy_from_slice(&v.to_le_bytes());
        }
        b.extend(names);
        b.extend([7; 20]);
        // appinfo { common { name "x", type "Tool" } }
        b.extend(b"\0\0\0\0\0\0\x01\0\0\0\x01\x03\0\0\0x\0\x01\x02\0\0\0Tool\0\x08\x08");
        let mut out = HashMap::new();
        read_types(&b, &[620], &mut out).unwrap();
        assert_eq!(out[&620], "tool");
        assert!(read_types(b"something else, of another version", &[620], &mut out).is_none());
    }

    #[test]
    fn a_wall_of_few_covers() {
        let one = |c: u8| {
            let mut b = Vec::new();
            image::RgbImage::from_pixel(60, 90, image::Rgb([c, 0, 0])).write_to(&mut std::io::Cursor::new(&mut b), image::ImageFormat::Png).unwrap();
            b
        };
        let w = columns(&[one(10), one(200), one(90)], 3, 2);
        assert_eq!(w.len(), COLUMNS);
        assert!(w[0].height() > 1600);
        assert!(columns(&[], 3, 2).is_empty());
    }
}
