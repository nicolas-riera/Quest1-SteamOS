//! The games behind a long work: the person's own Steam games during an installation, the headset's Meta games during its backup.
//! Covers are read from Steam's folder or fetched when they are shown: none is in the program.
use crate::engine::{Stop, tools, web};
use crate::sys;
use slint::{Rgba8Pixel, SharedPixelBuffer};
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
    let good = |p: &Path| p.file_name().is_some_and(|n| ["library_600x900.jpg", "library_capsule.jpg"].iter().any(|g| n == *g));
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

fn shuffle<T>(v: &mut [T]) {
    use std::hash::{BuildHasher, Hasher};
    let mut x = std::collections::hash_map::RandomState::new().build_hasher().finish() | 1;
    for i in (1..v.len()).rev() {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        v.swap(i, x as usize % (i + 1));
    }
}

/// The covers laid out in columns that loop: each a picture `WIDTH` wide, a gap under each cover.
fn columns(files: &[Vec<u8>], tall: u32, wide: u32) -> Vec<Picture> {
    const GAP: u32 = 13;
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
