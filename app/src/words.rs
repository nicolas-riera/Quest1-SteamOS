//! What the window and the command line say with the same words.
use crate::engine::meta::{self, Side};
use crate::engine::saves::Back;
use crate::lang::{t, tf};

/// A version as people know it: its release's number, else the short name of what it was built from.
pub fn name(release: &str, version: &str) -> String {
    if release.is_empty() { version.rsplit('-').next().unwrap_or(version).chars().take(7).collect() } else { release.into() }
}

pub fn step_name(n: &str) -> String {
    t(&step_key(n))
}

/// Its string.
pub fn step_key(n: &str) -> String {
    let own = format!("step-{n}");
    if t(&own) != own {
        return own;
    }
    match n {
        "saves" => "saves",
        "copy" => "backup-copy",
        "check" => "backup-check",
        "erase" => "op-erase",
        "system" => "op-system",
        "sysfiles" => "op-system-files",
        "stock" => "op-stock",
        "data" => "op-data",
        _ => "op-restart",
    }
    .into()
}

/// Both controllers, seen or not: (its name, how it is, whether it is up to date).
pub fn pad_lines(pads: &[meta::Pad]) -> Vec<(String, String, bool)> {
    let line = |(side, name)| {
        // (of two on the same side, the one that is not done)
        let p = pads.iter().filter(|p| p.side == side).min_by_key(|p| p.fits());
        let state = match p {
            Some(p) if p.fits() => t("up-to-date"),
            Some(p) if p.old() => tf("pad-old", &[&p.version()]),
            _ => t("pad-unseen"),
        };
        (t(name), state, p.is_some_and(|p| p.fits()))
    };
    [(Side::Left, "pad-left"), (Side::Right, "pad-right")].into_iter().map(line).collect()
}

/// What Meta's update takes, in minutes.
pub fn meta_minutes() -> u32 {
    (meta::STEPS.iter().map(|s| s.1).sum::<f64>() / 60.0).ceil() as u32 + 3 // (and the controllers)
}

/// What came of saves that were put back, as people read it.
pub fn back_text(b: &Back) -> String {
    let games = |key: &str, n: usize| (n > 0).then(|| tf(key, &[&tf("saves-games", &[&n.to_string()])]));
    let first = if b.encore { games("saves-wait", b.games) } else { Some(format!("{}.", capital(&tf("saves-games", &[&b.games.to_string()])))) };
    let old = b.replaced.is_some().then(|| t("saves-replaced"));
    let part = b.partial.then(|| t("saves-not-all"));
    [first, games("saves-partly", b.partly.len()), games("saves-missing", b.missing.len()), part, old].into_iter().flatten().collect::<Vec<_>>().join("\n")
}

/// A line's first word: "serial number ..." is written for the middle of a sentence.
pub fn capital(s: &str) -> String {
    let mut c = s.chars();
    c.next().map_or(String::new(), |f| f.to_uppercase().chain(c).collect())
}

/// The LED's colour as the bar shows it: at full light whatever the LED's own, whose top is far below 255.
pub fn shown(c: [u8; 3]) -> [u8; 3] {
    let top = *c.iter().max().unwrap() as f32;
    if top < 1.0 { [0x24, 0x36, 0x4b] } else { c.map(|v| (v as f32 * 255.0 / top) as u8) }
}
