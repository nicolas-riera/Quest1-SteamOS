//! The strings, from lang/*.json. A string a language does not have shows in English.
use std::collections::HashMap;
use std::sync::{LazyLock, RwLock};

include!(concat!(env!("OUT_DIR"), "/lang.rs"));

type Strings = HashMap<String, String>;
static ALL: LazyLock<Vec<(&str, Strings)>> = LazyLock::new(|| LANGS.iter().map(|(c, j)| (*c, serde_json::from_str(j).unwrap())).collect());
static NOW: LazyLock<RwLock<usize>> = LazyLock::new(|| RwLock::new(index("en")));

fn index(code: &str) -> usize {
    let short = code.split(['-', '_', '.']).next().unwrap_or("").to_lowercase();
    let find = |c: &str| ALL.iter().position(|(k, _)| k.eq_ignore_ascii_case(c));
    find(&code.replace('_', "-")).or_else(|| find(&short)).or_else(|| find("en")).unwrap()
}

/// (code, the language's own name), in the order of the choices.
pub fn all() -> Vec<(String, String)> {
    ALL.iter().map(|(c, s)| (c.to_string(), s.get("language-name").cloned().unwrap_or(c.to_string()))).collect()
}

/// "" is the system's language.
pub fn choose(code: &str) {
    let system = if code.is_empty() { crate::sys::language() } else { String::new() };
    *NOW.write().unwrap() = index(if code.is_empty() { &system } else { code });
}

pub fn code() -> &'static str {
    ALL[*NOW.read().unwrap()].0
}

pub fn t(key: &str) -> String {
    let now = &ALL[*NOW.read().unwrap()].1;
    now.get(key).or_else(|| ALL[index("en")].1.get(key)).cloned().unwrap_or_else(|| key.to_string())
}

/// t with {0}, {1}... replaced.
pub fn tf(key: &str, args: &[&str]) -> String {
    put(t(key), args)
}

/// The same in English, whatever the app speaks: for the logs, which someone else reads.
pub fn en(key: &str, args: &[&str]) -> String {
    put(ALL[index("en")].1.get(key).cloned().unwrap_or_else(|| key.to_string()), args)
}

fn put(mut s: String, args: &[&str]) -> String {
    for (i, a) in args.iter().enumerate() {
        s = s.replace(&format!("{{{i}}}"), a);
    }
    s
}

/// A number of bytes as people read it: "41 Go", "2,9 Go", "212 Mo".
pub fn bytes(n: u64) -> String {
    let (v, u) = match n {
        0..1_000 => (n as f64, "unit-b"),
        1_000..1_000_000 => (n as f64 / 1e3, "unit-kb"),
        1_000_000..1_000_000_000 => (n as f64 / 1e6, "unit-mb"),
        _ => (n as f64 / 1e9, "unit-gb"),
    };
    format!("{} {}", number(v, if u == "unit-gb" && v < 10.0 { 1 } else { 0 }), t(u))
}

pub fn number(v: f64, decimals: usize) -> String {
    format!("{v:.decimals$}").replace('.', &t("decimal"))
}

/// Bytes a second.
pub fn rate(n: f64) -> String {
    if n >= 1e6 { format!("{} {}/s", number(n / 1e6, 1), t("unit-mb")) } else { format!("{} {}/s", number(n / 1e3, 0), t("unit-kb")) }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_language_is_sound() {
        let en = &ALL[index("en")].1;
        let holes = |s: &str| (0..4).filter(|i| s.contains(&format!("{{{i}}}"))).collect::<Vec<_>>();
        for (code, s) in ALL.iter() {
            assert_eq!(s.get("language-code").map(String::as_str), Some(*code), "{code}: language-code");
            for (k, v) in s {
                let e = en.get(k).unwrap_or_else(|| panic!("{code}: {k} is not a string of the app"));
                assert_eq!(holes(v), holes(e), "{code}: {k}: not the same {{0}} as in English");
                assert!(!v.is_empty(), "{code}: {k} is empty");
            }
        }
        // the two languages the project writes itself have everything
        assert_eq!(ALL[index("fr")].1.len(), en.len());
    }

    #[test]
    fn a_system_language_finds_its_file() {
        assert_eq!(ALL[index("fr_FR.UTF-8")].0, "fr");
        assert_eq!(ALL[index("fr-CA")].0, "fr");
        assert_eq!(ALL[index("xx")].0, "en");
    }
}
