//! The strings, from lang/*.json. A string a language does not have shows in English.
use std::collections::HashMap;
use std::sync::{LazyLock, RwLock};

include!(concat!(env!("OUT_DIR"), "/lang.rs"));

type Strings = HashMap<String, String>;
static ALL: LazyLock<Vec<(&str, Strings)>> = LazyLock::new(|| LANGS.iter().map(|(c, j)| (*c, serde_json::from_str(j).unwrap())).collect());
static NOW: LazyLock<RwLock<usize>> = LazyLock::new(|| RwLock::new(index("en")));

fn index(code: &str) -> usize {
    // "pt_BR.UTF-8", "zh-Hant-HK", "es-MX", "nn_NO@euro"
    let code = code.split(['.', '@']).next().unwrap_or("").replace('_', "-").to_lowercase();
    let mut parts = code.split('-');
    let short = parts.next().unwrap_or("");
    let rest: Vec<&str> = parts.collect();
    let has = |p: &[&str]| rest.iter().any(|r| p.contains(r));
    let find = |c: &str| ALL.iter().position(|(k, _)| k.eq_ignore_ascii_case(c));
    let wanted = match short {
        // the writing, not the country, chooses the file: Hong Kong and Macao write as Taiwan does
        "zh" if has(&["hant"]) || (!has(&["hans"]) && has(&["tw", "hk", "mo"])) => "zh-TW",
        "zh" => "zh-CN",
        "es" if rest.is_empty() || has(&["es"]) => "es",
        "es" => "es-419",
        "pt" if has(&["br"]) => "pt-BR",
        "no" | "nn" => "nb",
        short => short,
    };
    find(wanted).or_else(|| find("en")).unwrap()
}

/// (code, the language's own name), in the order of the choices.
pub fn all() -> Vec<(String, String)> {
    let mut all: Vec<_> = ALL.iter().map(|(c, s)| (c.to_string(), s.get("language-name").cloned().unwrap_or(c.to_string()))).collect();
    // by name, as one reads a list: Latin, then Greek, Cyrillic, Thai and the East Asian ones ("Č" with "C")
    all.sort_by_cached_key(|(_, name)| name.to_lowercase().replace('č', "c"));
    all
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

/// The installing page's tips: "tip-1", "tip-2"... as far as English goes.
pub fn tips() -> Vec<String> {
    (1..).map(|n| format!("tip-{n}")).take_while(|k| ALL[index("en")].1.contains_key(k)).map(|k| t(&k)).collect()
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
            let missing: Vec<_> = en.keys().filter(|k| !s.contains_key(*k)).collect();
            assert!(missing.is_empty(), "{code}: not translated: {missing:?}");
            // what is typed is compared in lower case
            for k in ["cli-word", "cli-yes"] {
                assert_eq!(s[k], s[k].to_lowercase(), "{code}: {k}");
            }
        }
    }

    #[test]
    fn every_language_has_the_tips() {
        let en = &ALL[index("en")].1;
        let count = en.keys().filter(|k| k.starts_with("tip-")).count();
        assert!(count >= 20);
        // numbered without a gap: the first missing number would end the list
        assert_eq!(tips().len(), count);
        for (code, s) in ALL.iter() {
            for n in 1..=count {
                assert!(s.contains_key(&format!("tip-{n}")), "{code}: tip-{n}");
            }
        }
    }

    #[test]
    fn a_system_language_finds_its_file() {
        assert_eq!(ALL[index("fr_FR.UTF-8")].0, "fr");
        assert_eq!(ALL[index("fr-CA")].0, "fr");
        assert_eq!(ALL[index("xx")].0, "en");
        assert_eq!(ALL[index("C")].0, "en");
        for (system, file) in [
            ("zh-CN", "zh-CN"), ("zh_SG.UTF-8", "zh-CN"), ("zh-Hans", "zh-CN"), ("zh-Hans-HK", "zh-CN"), ("zh", "zh-CN"),
            ("zh_TW.UTF-8", "zh-TW"), ("zh-HK", "zh-TW"), ("zh-MO", "zh-TW"), ("zh-Hant", "zh-TW"), ("zh-Hant-CN", "zh-TW"),
            ("pt-PT", "pt"), ("pt_AO", "pt"), ("pt_BR.UTF-8", "pt-BR"),
            ("es-ES", "es"), ("es", "es"), ("es_ES@euro", "es"), ("es-MX", "es-419"), ("es_AR.UTF-8", "es-419"), ("es-419", "es-419"), ("es-US", "es-419"),
            ("nb-NO", "nb"), ("nn_NO.UTF-8", "nb"), ("no", "nb"), ("de_CH", "de"), ("ja_JP.eucJP", "ja"),
        ] {
            assert_eq!(ALL[index(system)].0, file, "{system}");
        }
    }

    #[test]
    fn every_language_can_be_chosen() {
        // (by its file's name, as the settings keep it: "uwu-plus" was read as uwu of the country "plus")
        for (code, _) in ALL.iter() {
            assert_eq!(ALL[index(code)].0, *code);
        }
    }
}
