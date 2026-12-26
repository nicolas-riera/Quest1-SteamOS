//! A report, strictly: docs/game-reports.md.
use serde::{Deserialize, Serialize};
use serde_json::Value;

pub const MAX_BYTES: usize = 2048;

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "lowercase")]
pub enum End {
    Closed,
    Crash,
    Memory,
    Still,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "lowercase")]
pub enum Input {
    Hands,
    Controllers,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Settings {
    pub panel_hz: Option<u32>,
    pub eye_width: Option<u32>,
    pub eye_height: Option<u32>,
    pub spectator: Option<bool>,
    pub room_view: Option<bool>,
    pub dashboard_percent: Option<u32>,
    pub input: Option<Input>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Report {
    pub format: u32,
    pub headset: String,
    pub package: String,
    pub version_code: u32,
    pub system: String,
    pub engine: String,
    pub seconds: u32,
    pub fps_mean: Option<f64>,
    pub fps_low1: Option<f64>,
    pub fps_low01: Option<f64>,
    pub stall_ms: Option<u32>,
    pub late_percent: Option<f64>,
    pub end: End,
    pub settings: Settings,
}

const KEYS: usize = 14;
const SETTINGS_KEYS: usize = 7;

fn word(c: u8) -> bool {
    c.is_ascii_alphanumeric() || c == b'_'
}

pub fn package(s: &str) -> bool {
    (3..=100).contains(&s.len())
        && s.as_bytes()[0].is_ascii_alphabetic()
        && s.contains('.')
        && s.split('.').all(|part| !part.is_empty() && part.bytes().all(word))
}

pub fn headset(s: &str) -> bool {
    s.len() == 32 && s.bytes().all(|c| matches!(c, b'0'..=b'9' | b'a'..=b'f'))
}

fn version(s: &str) -> bool {
    (1..=24).contains(&s.len()) && s.bytes().all(|c| word(c) || matches!(c, b'.' | b'+' | b'-'))
}

fn within<T: PartialOrd>(v: &Option<T>, min: T, max: T) -> bool {
    v.as_ref().is_none_or(|v| *v >= min && *v <= max)
}

/// None: not a report. Why is not said: the sender that is ours never makes one that is refused.
pub fn parse(body: &[u8]) -> Option<Report> {
    if body.len() > MAX_BYTES {
        return None;
    }
    // Unknown and repeated keys, wrong types and numbers that do not fit are refused here (serde).
    let r: Report = serde_json::from_slice(body).ok()?;
    // serde also takes an array for a struct, and no key for a null: every key must be there, in two objects.
    let all: Value = serde_json::from_slice(body).ok()?;
    if all.as_object()?.len() != KEYS || all.get("settings")?.as_object()?.len() != SETTINGS_KEYS {
        return None;
    }
    let s = &r.settings;
    let ok = r.format == 1
        && headset(&r.headset)
        && package(&r.package)
        && r.version_code <= i32::MAX as u32
        && version(&r.system)
        && version(&r.engine)
        && r.seconds <= 86_400
        && r.seconds.is_multiple_of(10)
        && (r.seconds >= 60 || r.end == End::Crash)
        && within(&r.fps_mean, 0.0, 200.0)
        && within(&r.fps_low1, 0.0, 200.0)
        && within(&r.fps_low01, 0.0, 200.0)
        && within(&r.stall_ms, 0, 600_000)
        && within(&r.late_percent, 0.0, 100.0)
        && within(&s.panel_hz, 30, 144)
        && within(&s.eye_width, 256, 4096)
        && within(&s.eye_height, 256, 4096)
        && within(&s.dashboard_percent, 0, 100);
    ok.then_some(r)
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Forget {
    headset: String,
}

/// The number of `POST /v1/forget`.
pub fn parse_forget(body: &[u8]) -> Option<String> {
    let v: Value = serde_json::from_slice(body).ok()?;
    v.as_object()?;
    let f: Forget = serde_json::from_slice(body).ok()?;
    headset(&f.headset).then_some(f.headset)
}
