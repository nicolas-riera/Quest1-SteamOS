//! The SQLite file, data/reports.db. Prepared statements only: no value is ever part of a statement's text.
use crate::digest;
use crate::report::{End, Input, Report};
use rusqlite::types::ValueRef;
use rusqlite::{Connection, params};
use std::collections::BTreeMap;
use std::path::Path;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

/// Reports of a game that the summary looks at: the newest.
const PER_GAME: usize = 2000;
const MAX_GAMES: usize = 5000;

pub fn today() -> i64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |d| (d.as_secs() / 86_400) as i64)
}

/// Days since 1970-01-01 as YYYY-MM-DD (Howard Hinnant's civil_from_days).
pub fn day_text(day: i64) -> String {
    let z = day + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z.rem_euclid(146_097);
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    format!("{:04}-{m:02}-{d:02}", yoe + era * 400 + i64::from(m <= 2))
}

pub fn parse_day(s: &str) -> Option<i64> {
    let mut parts = s.split('-');
    let (y, m, d): (i64, i64, i64) = (parts.next()?.parse().ok()?, parts.next()?.parse().ok()?, parts.next()?.parse().ok()?);
    if parts.next().is_some() || !(1970..=9999).contains(&y) || !(1..=12).contains(&m) || !(1..=31).contains(&d) {
        return None;
    }
    let y = y - i64::from(m <= 2);
    let yoe = y.rem_euclid(400);
    let doy = (153 * (if m > 2 { m - 3 } else { m + 9 }) + 2) / 5 + d - 1;
    let day = y.div_euclid(400) * 146_097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719_468;
    (day_text(day) == s).then_some(day)
}

/// One report as the admin page shows it. `headset` is the digest.
#[derive(Debug)]
pub struct Row {
    pub id: i64,
    pub day: String,
    pub headset: String,
    pub values: Vec<String>,
}

pub const COLUMNS: [&str; 18] = [
    "package", "version_code", "system", "engine", "seconds", "fps_mean", "fps_low1", "fps_low01", "stall_ms",
    "late_percent", "ending", "panel_hz", "eye_width", "eye_height", "spectator", "room_view", "dashboard_percent", "input",
];

/// What the admin page filters by; an empty one does not filter.
#[derive(Default, Debug)]
pub struct Filter {
    pub headset: String,
    pub package: String,
    pub version_code: String,
    pub ending: String,
}

fn text(v: ValueRef<'_>) -> String {
    match v {
        ValueRef::Null | ValueRef::Blob(_) => String::new(),
        ValueRef::Integer(n) => n.to_string(),
        ValueRef::Real(x) => x.to_string(),
        ValueRef::Text(t) => String::from_utf8_lossy(t).into_owned(),
    }
}

/// The digest of an ID as Encore shows it (32 digits, in groups); of anything else, what matches no headset.
pub fn digest_of_id(shown: &str) -> String {
    let id: String = shown.chars().filter(|c| c.is_ascii_hexdigit()).map(|c| c.to_ascii_lowercase()).collect();
    if id.len() == 32 && shown.chars().all(|c| c.is_ascii_hexdigit() || c == ' ' || c == '-') { digest(&id) } else { String::new() }
}

pub struct Store {
    db: Connection,
}

impl Store {
    pub fn open(dir: &Path) -> rusqlite::Result<Store> {
        let db = Connection::open(dir.join("data").join("reports.db"))?;
        db.busy_timeout(Duration::from_secs(5))?;
        // WAL and FULL: a report that was answered 204 is on the disk, and a kill in the middle of a write leaves a good file.
        db.pragma_update(None, "journal_mode", "WAL")?;
        db.pragma_update(None, "synchronous", "FULL")?;
        db.pragma_update(None, "secure_delete", "ON")?;
        db.pragma_update(None, "trusted_schema", "OFF")?;
        // 256 MB at the most, whatever else goes wrong
        db.pragma_update(None, "max_page_count", 65_536)?;
        // The key is a random number: the order in which reports came is not kept.
        db.execute_batch(
            "CREATE TABLE IF NOT EXISTS reports(id INTEGER PRIMARY KEY, day INTEGER NOT NULL, headset TEXT NOT NULL,
             package TEXT NOT NULL, version_code INTEGER, system TEXT, engine TEXT, seconds INTEGER, fps_mean REAL,
             fps_low1 REAL, fps_low01 REAL, stall_ms INTEGER, late_percent REAL, ending TEXT, panel_hz INTEGER,
             eye_width INTEGER, eye_height INTEGER, spectator INTEGER, room_view INTEGER, dashboard_percent INTEGER,
             input TEXT) STRICT;
             CREATE INDEX IF NOT EXISTS by_package ON reports(package, day);
             CREATE INDEX IF NOT EXISTS by_day ON reports(day);
             CREATE INDEX IF NOT EXISTS by_headset ON reports(headset);",
        )?;
        Ok(Store { db })
    }

    pub fn add(&self, r: &Report, day: i64) -> rusqlite::Result<()> {
        let end = match r.end {
            End::Closed => "closed",
            End::Crash => "crash",
            End::Memory => "memory",
            End::Still => "still",
        };
        let input = r.settings.input.as_ref().map(|i| match i {
            Input::Hands => "hands",
            Input::Controllers => "controllers",
        });
        let s = &r.settings;
        self.db
            .prepare_cached(
                "INSERT INTO reports VALUES(random(),?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,?18,?19,?20)",
            )?
            .execute(params![
                day, digest(&r.headset), r.package, r.version_code, r.system, r.engine, r.seconds, r.fps_mean, r.fps_low1,
                r.fps_low01, r.stall_ms, r.late_percent, end, s.panel_hz, s.eye_width, s.eye_height, s.spectator, s.room_view,
                s.dashboard_percent, input
            ])?;
        Ok(())
    }

    /// (all reports, those of `day`)
    pub fn counts(&self, day: i64) -> rusqlite::Result<(u64, u32)> {
        let all: i64 = self.db.query_row("SELECT count(*) FROM reports", [], |r| r.get(0))?;
        let of_day: i64 = self.db.query_row("SELECT count(*) FROM reports WHERE day = ?1", [day], |r| r.get(0))?;
        Ok((all as u64, of_day as u32))
    }

    /// The public summary: a game from `min_headsets` headsets on, each of which counts once, whatever it sent.
    pub fn summary(&self, min_headsets: usize) -> rusqlite::Result<String> {
        #[derive(Default)]
        struct Headset {
            sessions: usize,
            broken: usize,
            numbers: [Vec<f64>; 3],
        }
        fn median(v: &mut [f64]) -> Option<f64> {
            v.sort_by(f64::total_cmp);
            let n = v.len();
            (n > 0).then(|| (v[(n - 1) / 2] + v[n / 2]) / 2.0)
        }
        let mut out = serde_json::Map::new();
        let mut finish = |package: String, headsets: BTreeMap<String, Headset>| {
            if headsets.len() < min_headsets.max(1) || out.len() >= MAX_GAMES {
                return;
            }
            let (mut sessions, mut broken) = (0, 0.0);
            let mut numbers: [Vec<f64>; 3] = Default::default();
            let count = headsets.len();
            for (_, mut h) in headsets {
                sessions += h.sessions;
                broken += h.broken as f64 / h.sessions as f64;
                for (all, mine) in numbers.iter_mut().zip(h.numbers.iter_mut()) {
                    all.extend(median(mine));
                }
            }
            let [mean, low, late] = numbers.map(|mut v| median(&mut v).map(|x| (x * 10.0).round() / 10.0));
            out.insert(
                package,
                serde_json::json!({"sessions": sessions, "fps_mean": mean, "fps_low1": low, "late_percent": late,
                    "crash_percent": (broken * 100.0 / count as f64).round() as u32}),
            );
        };
        let mut q = self.db.prepare_cached(
            "SELECT package, headset, ending, fps_mean, fps_low1, late_percent FROM reports ORDER BY package, day DESC",
        )?;
        let mut rows = q.query([])?;
        let (mut package, mut headsets, mut taken) = (String::new(), BTreeMap::<String, Headset>::new(), 0);
        while let Some(row) = rows.next()? {
            let now: String = row.get(0)?;
            if now != package {
                finish(std::mem::replace(&mut package, now), std::mem::take(&mut headsets));
                taken = 0;
            }
            if taken == PER_GAME {
                continue;
            }
            taken += 1;
            let h = headsets.entry(row.get(1)?).or_default();
            h.sessions += 1;
            h.broken += usize::from(row.get::<_, String>(2)? != "closed");
            for (i, numbers) in h.numbers.iter_mut().enumerate() {
                if let Some(v) = row.get::<_, Option<f64>>(3 + i)? {
                    numbers.push(v);
                }
            }
        }
        finish(package, headsets);
        Ok(serde_json::json!({"format": 1, "games": out}).to_string())
    }

    /// Reports by headset then day, for the admin page: (how many match, those of the page).
    /// `headset`: a digest, or the ID that Encore shows its user, who gave it to have their reports removed.
    pub fn list(&self, f: &Filter, skip: u64, take: u32) -> rusqlite::Result<(u64, Vec<Row>)> {
        const WHERE: &str = "(?1 = '' OR headset IN (?1, ?5)) AND (?2 = '' OR package = ?2)
            AND (?3 = '' OR CAST(version_code AS TEXT) = ?3) AND (?4 = '' OR ending = ?4)";
        let shown = digest_of_id(&f.headset);
        let p = params![f.headset, f.package, f.version_code, f.ending, shown];
        let all: i64 = self.db.query_row(&format!("SELECT count(*) FROM reports WHERE {WHERE}"), p, |r| r.get(0))?;
        let mut q = self.db.prepare(&format!(
            "SELECT id, day, headset, {} FROM reports WHERE {WHERE} ORDER BY headset, day DESC, id LIMIT ?6 OFFSET ?7",
            COLUMNS.join(", ")
        ))?;
        let rows = q
            .query_map(params![f.headset, f.package, f.version_code, f.ending, shown, take, skip as i64], |r| {
                Ok(Row {
                    id: r.get(0)?,
                    day: day_text(r.get(1)?),
                    headset: r.get(2)?,
                    values: (0..COLUMNS.len()).map(|i| r.get_ref(3 + i).map(text)).collect::<rusqlite::Result<_>>()?,
                })
            })?
            .collect::<rusqlite::Result<_>>()?;
        Ok((all as u64, rows))
    }

    pub fn delete_id(&self, id: i64) -> rusqlite::Result<usize> {
        self.db.execute("DELETE FROM reports WHERE id = ?1", [id])
    }

    pub fn delete_headset(&self, digest: &str) -> rusqlite::Result<usize> {
        self.db.execute("DELETE FROM reports WHERE headset = ?1", [digest])
    }

    pub fn delete_package(&self, package: &str) -> rusqlite::Result<usize> {
        self.db.execute("DELETE FROM reports WHERE package = ?1", [package])
    }

    pub fn delete_day(&self, day: i64) -> rusqlite::Result<usize> {
        self.db.execute("DELETE FROM reports WHERE day = ?1", [day])
    }

    /// Every report, one JSON object a line.
    pub fn export(&self, out: &mut dyn std::io::Write) -> Result<(), Box<dyn std::error::Error>> {
        let mut q = self.db.prepare("SELECT * FROM reports ORDER BY day, id")?;
        let names: Vec<String> = q.column_names().map(str::to_string).collect();
        let mut rows = q.query([])?;
        while let Some(row) = rows.next()? {
            let mut object = serde_json::Map::new();
            for (i, name) in names.iter().enumerate().skip(1) {
                let value = match row.get_ref(i)? {
                    ValueRef::Null | ValueRef::Blob(_) => serde_json::Value::Null,
                    ValueRef::Integer(n) if name == "day" => day_text(n).into(),
                    ValueRef::Integer(n) => n.into(),
                    ValueRef::Real(x) => x.into(),
                    ValueRef::Text(t) => String::from_utf8_lossy(t).into_owned().into(),
                };
                object.insert(name.clone(), value);
            }
            writeln!(out, "{}", serde_json::Value::Object(object))?;
        }
        Ok(())
    }

    /// A whole copy, also while the server runs. The file must not be there yet.
    pub fn backup(&self, file: &str) -> rusqlite::Result<()> {
        self.db.execute("VACUUM INTO ?1", [file]).map(|_| ())
    }

    pub fn check(&self) -> rusqlite::Result<String> {
        self.db.query_row("PRAGMA integrity_check", [], |r| r.get(0))
    }
}
