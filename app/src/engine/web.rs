//! The project's files on GitHub: the last release, or the version being tested.
use super::{Fault, Res, Stop};
use serde_json::Value;
use sha2::{Digest, Sha256};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::sync::LazyLock;
use std::time::Duration;

pub const REPO: &str = "https://github.com/nicolas-riera/Quest1-SteamOS";
const API: &str = "https://api.github.com/repos/nicolas-riera/Quest1-SteamOS";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Channel {
    Stable,
    Test,
    /// The version built on this PC (local()).
    Local,
}

impl Channel {
    pub fn name(self) -> &'static str {
        match self {
            Channel::Stable => "stable",
            Channel::Test => "test",
            Channel::Local => "local", // (the installer takes what its own update.conf says: tools/build-boot.sh, BASE)
        }
    }
    pub fn base(self) -> String {
        match self {
            Channel::Stable | Channel::Local => format!("{REPO}/releases/latest/download/"),
            Channel::Test => format!("{REPO}/releases/download/test/"),
        }
    }
}

/// Development: the installer built on this PC and its version, the commit in the manifest.json beside it, "dev" without one. It is
/// Q1_INSTALLER, or out/installer.img of the repository this program was built in (app/README.md).
pub fn local() -> Option<(PathBuf, String)> {
    let own = std::env::var_os("Q1_INSTALLER").map(PathBuf::from).filter(|p| p.is_file());
    let img = own.or_else(|| built_beside(&std::env::current_exe().ok()?))?;
    let name = local_name(&img);
    Some((img, name))
}

fn built_beside(me: &Path) -> Option<PathBuf> {
    let repo = me.ancestors().skip(1).find(|d| d.join("tools/build-boot.sh").is_file())?;
    Some(repo.join("out/installer.img")).filter(|p| p.is_file())
}

fn local_name(img: &Path) -> String {
    let man = std::fs::read(img.with_file_name("manifest.json")).ok().and_then(|b| serde_json::from_slice::<Value>(&b).ok());
    man.as_ref().and_then(|m| m["commit"].as_str()?.get(..7)).unwrap_or("dev").to_string()
}

static HTTP: LazyLock<ureq::Agent> = LazyLock::new(|| {
    ureq::Agent::config_builder()
        .timeout_connect(Some(Duration::from_secs(10)))
        .timeout_recv_response(Some(Duration::from_secs(30)))
        .user_agent("Quest1-SteamOS") // (GitHub's API wants one; the program's name and nothing of the user)
        .build()
        .into()
});

fn fault(e: ureq::Error) -> Fault {
    match e {
        ureq::Error::StatusCode(404) => Fault::Told("err-no-release", Vec::new()),
        e => Fault::Net(super::plain(&e)),
    }
}

/// Is GitHub, which everything comes from, within reach?
pub fn online() -> bool {
    HTTP.head(REPO).config().timeout_global(Some(Duration::from_secs(8))).build().call().is_ok()
}

pub fn json(url: &str) -> Res<Value> {
    let mut r = HTTP.get(url).config().timeout_global(Some(Duration::from_secs(30))).build().call().map_err(fault)?;
    r.body_mut().read_json().map_err(|e| Fault::Net(super::plain(&e)))
}

pub fn small(url: &str, most: u64) -> Res<Vec<u8>> {
    let mut r = HTTP.get(url).config().timeout_global(Some(Duration::from_secs(30))).build().call().map_err(fault)?;
    r.body_mut().with_config().limit(most).read_to_vec().map_err(|e| Fault::Net(super::plain(&e)))
}

pub fn manifest(channel: Channel) -> Res<Value> {
    json(&(channel.base() + "manifest.json"))
}

pub fn sha256(path: &Path) -> std::io::Result<String> {
    let mut f = std::fs::File::open(path)?;
    let (mut h, mut b) = (Sha256::new(), vec![0; 1 << 20]);
    loop {
        match f.read(&mut b)? {
            0 => return Ok(hex(&h.finalize())),
            n => h.update(&b[..n]),
        }
    }
}

pub fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

/// `url` to `out`, unless it is there already. The file only gets its name once its hash is the one wanted.
pub fn download(url: &str, out: &Path, want: &str, stop: &Stop, mut told: impl FnMut(u64)) -> Res<()> {
    if sha256(out).is_ok_and(|s| s == want) {
        return Ok(());
    }
    let part = out.with_extension("part");
    let mut last = Fault::Other(String::new());
    for attempt in 0..4 {
        if attempt > 0 {
            stop.sleep(1500 * attempt)?;
        }
        match one(url, &part, stop, &mut told) {
            Ok(got) if got == want => return Ok(std::fs::rename(&part, out)?),
            Ok(got) => {
                last = Fault::Told("err-net-files", vec![format!("sha256 {got}, {want} expected")]);
                if attempt > 0 {
                    break; // twice the same wrong file: it is what the server has
                }
            }
            Err(Fault::Net(e)) => last = Fault::Net(e),
            Err(e) => return Err(e),
        }
    }
    let _ = std::fs::remove_file(&part);
    Err(last)
}

fn one(url: &str, part: &Path, stop: &Stop, told: &mut impl FnMut(u64)) -> Res<String> {
    let mut r = HTTP.get(url).call().map_err(fault)?;
    let mut from = r.body_mut().with_config().limit(4 << 30).reader();
    let mut to = std::fs::File::create(part)?;
    let (mut h, mut b, mut n) = (Sha256::new(), vec![0; 1 << 17], 0u64);
    loop {
        stop.check()?;
        let k = from.read(&mut b).map_err(|e| Fault::Net(super::plain(&e)))?;
        if k == 0 {
            to.sync_all()?;
            return Ok(hex(&h.finalize()));
        }
        to.write_all(&b[..k])?;
        h.update(&b[..k]);
        n += k as u64;
        told(n);
    }
}

/// What a release is called and says of itself.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct Release {
    pub tag: String,
    pub title: String,
    pub news: String,
    pub page: String,
    /// The app for this system: address, size, sha256.
    pub app: Option<(String, u64, String)>,
}

impl Release {
    /// What people call it: its number, or the commit the test version was built from ("Test version (20e3696)").
    pub fn name(&self) -> String {
        match self.commit() {
            c if self.tag == "test" && !c.is_empty() => c.into(),
            _ => self.tag.clone(),
        }
    }

    fn commit(&self) -> &str {
        self.title.rsplit_once('(').map_or("", |(_, c)| c.trim_end_matches(')')).get(..7).unwrap_or("")
    }
}

pub fn release(channel: Channel) -> Res<Release> {
    let v = json(&match channel {
        Channel::Stable | Channel::Local => format!("{API}/releases/latest"),
        Channel::Test => format!("{API}/releases/tags/test"),
    })?;
    Ok(read_release(&v))
}

pub const APP_FILE: &str = if cfg!(windows) {
    "Quest1-SteamOS.exe"
} else if cfg!(target_os = "macos") {
    "Quest1-SteamOS.dmg"
} else {
    "Quest1-SteamOS-x86_64.AppImage"
};

fn read_release(v: &Value) -> Release {
    let s = |v: &Value| v.as_str().unwrap_or("").to_string();
    let app = v["assets"].as_array().into_iter().flatten().find(|a| a["name"] == APP_FILE).and_then(|a| {
        let sum = a["digest"].as_str()?.strip_prefix("sha256:")?.to_string();
        Some((s(&a["browser_download_url"]), a["size"].as_u64()?, sum))
    });
    let tag = s(&v["tag_name"]).trim_start_matches('v').to_string();
    Release { title: s(&v["name"]), news: plain(&s(&v["body"])), page: s(&v["html_url"]), tag, app }
}

/// A release's text without its Markdown: the pages show plain text. Badges, images and HTML go, lists stay.
fn plain(md: &str) -> String {
    let mut out: Vec<String> = Vec::new();
    for l in md.replace('\r', "").lines() {
        let mut l = l.trim_end().to_string();
        while let (Some(a), Some(b)) = (l.find('<'), l.find('>')) {
            if a > b {
                break;
            }
            l.replace_range(a..=b, "");
        }
        // ![alt](address) goes, [words](address) keeps its words
        while let Some(m) = l.find("](") {
            let Some(e) = l[m..].find(')').map(|e| m + e) else { break };
            let Some(a) = l[..m].rfind('[') else { break };
            let image = l[..a].ends_with('!');
            let words = if image { String::new() } else { l[a + 1..m].to_string() };
            l.replace_range(a - image as usize..=e, &words);
        }
        let mut l = l.replace("**", "").replace('`', "");
        let t = l.trim_start();
        if let Some(h) = t.strip_prefix('#') {
            l = h.trim_start_matches('#').trim().to_string();
        } else if let Some(i) = t.strip_prefix("- ").or_else(|| t.strip_prefix("* ")) {
            l = format!("•  {i}");
        }
        if !l.trim().is_empty() || out.last().is_some_and(|p| !p.is_empty()) {
            out.push(l.trim_end().to_string());
        }
    }
    out.join("\n").trim().to_string()
}

/// Has the headset something else than this release? A release has a number above its own; the test version, which has none, says the
/// commit it was built from ("Test version (20e3696)"), and a headset's version ends with its own ("2-20e3696").
pub fn offers(r: &Release, release: &str, version: &str) -> bool {
    if r.tag != "test" {
        return release.is_empty() || later(&r.tag, release);
    }
    let commit = r.commit();
    !commit.is_empty() && !version.is_empty() && !version.ends_with(commit)
}

/// Is `there` a later version than `here`? A build that is no release ("dev") never has a later one.
pub fn later(there: &str, here: &str) -> bool {
    let n = |s: &str| s.split('.').map(|p| p.parse::<u32>().ok()).collect::<Option<Vec<_>>>();
    matches!((n(there), n(here)), (Some(a), Some(b)) if a > b)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn versions() {
        assert!(later("1.10.0", "1.9.3"));
        assert!(!later("1.0.0", "1.0.0"));
        assert!(!later("test", "1.0.0"));
        assert!(!later("1.0.0", "dev"));
    }

    #[test]
    fn an_installer_built_here_says_its_version() {
        let d = std::env::temp_dir().join(format!("q1-local-{}", std::process::id()));
        std::fs::create_dir_all(&d).unwrap();
        let img = d.join("installer-here.img");
        assert_eq!(local_name(&img), "dev");
        std::fs::write(d.join("manifest.json"), r#"{"commit": "0123456789abcdef"}"#).unwrap();
        assert_eq!(local_name(&img), "0123456");
        // out/installer.img of the repository the program is in, and of nothing else
        let me = d.join("app/Quest1-SteamOS.exe");
        std::fs::create_dir_all(d.join("out")).unwrap();
        std::fs::write(d.join("out/installer.img"), "x").unwrap();
        assert_eq!(built_beside(&me), None);
        std::fs::create_dir_all(d.join("tools")).unwrap();
        std::fs::write(d.join("tools/build-boot.sh"), "x").unwrap();
        assert_eq!(built_beside(&me), Some(d.join("out/installer.img")));
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn what_a_headset_is_offered() {
        let of = |tag: &str, title: &str| Release { tag: tag.into(), title: title.into(), ..Default::default() };
        let test = of("test", "Test version (20e3696)");
        assert!(offers(&test, "", "1-abcdef0") && !offers(&test, "", "2-20e3696") && !offers(&test, "", ""));
        assert!(offers(&of("1.1.0", ""), "1.0.0", "3-abcdef0") && !offers(&of("1.0.0", ""), "1.0.0", "3-abcdef0"));
        assert!(offers(&of("1.0.0", ""), "", "3-abcdef0"), "from a test version to a release");
        assert_eq!((test.name(), of("1.1.0", "SteamOS (b)").name()), ("20e3696".into(), "1.1.0".into()));
        assert_eq!(of("test", "Test version").name(), "test");
    }

    #[test]
    fn a_release_as_plain_text() {
        let md =
            "[![Windows](https://x/y.svg)](https://x/app.exe)\r\n\r\n## News\n- **Faster** streaming, see [the page](https://a.b/c)\n\n\n* `x`\n<details>\n";
        assert_eq!(plain(md), "News\n•  Faster streaming, see the page\n\n•  x");
    }

    #[test]
    fn the_app_of_a_release() {
        let v = serde_json::json!({"tag_name": "v1.2.0", "name": "SteamOS 1.2", "body": "", "html_url": "p", "assets": [
            {"name": APP_FILE, "size": 5, "digest": "sha256:ab", "browser_download_url": "u"}]});
        let r = read_release(&v);
        assert_eq!((r.tag.as_str(), r.app), ("1.2.0", Some(("u".into(), 5, "ab".into()))));
    }
}
