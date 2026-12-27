//! The project's files on GitHub: the last release, or the version being tested.
use super::{Fault, Res, Stop};
use serde_json::Value;
use sha2::{Digest, Sha256};
use std::io::{Read, Seek, SeekFrom, Write};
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
/// Q1_INSTALLER, the one of a whole version (pack()), or out/installer.img of the repository this program was built in (app/README.md).
pub fn local() -> Option<(PathBuf, String)> {
    let own = std::env::var_os("Q1_INSTALLER").map(PathBuf::from).filter(|p| p.is_file());
    let img = own.or_else(|| pack().map(|p| p.dir.join("installer.img"))).or_else(|| Some(out()?.join("installer.img")).filter(|p| p.is_file()))?;
    let name = local_name(&img);
    Some((img, name))
}

/// Development: a whole version built on this PC, a folder with the files of a release.
#[derive(Debug, Clone, PartialEq)]
pub struct Pack {
    pub dir: PathBuf,
    /// Its commit, as short as everywhere.
    pub name: String,
    pub files: Vec<String>,
}

/// The one that tools/pack-local.py made in the repository this program was built in (out/local), or the folder Q1_LOCAL names.
pub fn pack() -> Option<Pack> {
    match std::env::var_os("Q1_LOCAL") {
        Some(d) => read_pack(Path::new(&d)),
        None => read_pack(&out()?.join("local")),
    }
}

/// None when one of its files is missing or is not as big as the manifest says: it is being made.
fn read_pack(dir: &Path) -> Option<Pack> {
    let man: Value = serde_json::from_slice(&std::fs::read(dir.join("manifest.json")).ok()?).ok()?;
    let name = man["commit"].as_str()?.get(..7)?.to_string();
    let mut files = vec!["manifest.json".to_string()];
    for (f, about) in man["files"].as_object()? {
        if std::fs::metadata(dir.join(f)).ok()?.len() != about["size"].as_u64()? {
            return None;
        }
        files.push(f.clone());
    }
    ["installer.img", "tree.zip"].iter().all(|n| files.iter().any(|f| f == n)).then(|| Pack { dir: dir.to_path_buf(), name, files })
}

impl Pack {
    /// At an address, as long as what this gives is kept.
    pub fn serve(&self) -> Res<super::serve::Server> {
        super::serve::Server::start(&self.dir, self.files.clone()).map_err(super::other)
    }
}

/// The folder "out" of the repository this program was built in.
fn out() -> Option<PathBuf> {
    out_beside(&std::env::current_exe().ok()?)
}

fn out_beside(me: &Path) -> Option<PathBuf> {
    Some(me.ancestors().skip(1).find(|d| d.join("tools/build-boot.sh").is_file())?.join("out"))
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

/// The installer's image of a version, by its manifest. The test version is without its manifest for some seconds at each push (6 s on
/// 2026-12-24, tools/ci/releases.py), and a file may be another version's than the manifest just read: it is read again a few times.
pub fn installer(channel: Channel, out: &Path, stop: &Stop, told: impl FnMut(u64, u64)) -> Res<()> {
    installer_at(&channel.base(), channel == Channel::Test, out, stop, told)
}

fn installer_at(base: &str, exists: bool, out: &Path, stop: &Stop, mut told: impl FnMut(u64, u64)) -> Res<()> {
    let mut tries = 0;
    loop {
        tries += 1;
        let got = json(&format!("{base}manifest.json")).and_then(|man| {
            let f = &man["files"]["installer.img"];
            let size = f["size"].as_u64().unwrap_or(0);
            download(&format!("{base}installer.img"), out, f["sha256"].as_str().unwrap_or(""), stop, |n| told(n, size))
        });
        match got {
            // (no manifest at all, but on the test channel: nothing was released yet)
            Err(Fault::Told(k, _)) if tries < 8 && (k == "err-net-files" || k == "err-no-release" && exists) => stop.sleep(5000)?,
            Err(Fault::Told("err-no-release", _)) if exists => return Err(Fault::Told("err-net-files", vec!["HTTP 404".into()])),
            got => return got,
        }
    }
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
        match one(url, &part, stop, SILENCE, &mut told) {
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

/// The same for a file of hundreds of MB: what came before it was cut, by the network or by the end of the app, is not downloaded again.
pub fn resume(url: &str, out: &Path, want: &str, size: u64, stop: &Stop, mut told: impl FnMut(u64)) -> Res<()> {
    if out.metadata().is_ok_and(|m| m.len() == size) && sha256(out).is_ok_and(|s| s == want) {
        return Ok(());
    }
    let part = out.with_extension("part");
    let (mut last, mut wrong) = (Fault::Net(String::new()), false);
    let mut attempt = 0;
    while attempt < 6 {
        if attempt > 0 {
            stop.sleep(1500 * attempt)?;
        }
        let before = part.metadata().map_or(0, |m| m.len());
        match more(url, &part, size, stop, SILENCE, &mut told) {
            Ok(got) if got == want => return Ok(std::fs::rename(&part, out)?),
            Ok(got) => {
                let _ = std::fs::remove_file(&part);
                last = Fault::Told("err-net-files", vec![format!("sha256 {got}, {want} expected")]);
                if wrong {
                    break; // twice the same wrong file: it is what the server has
                }
                wrong = true;
            }
            Err(Fault::Net(e)) => last = Fault::Net(e),
            Err(e) => return Err(e),
        }
        // (a slow line that is cut again and again still gets there)
        let came = part.metadata().map_or(0, |m| m.len()) > before + (4 << 20);
        attempt = if came { 1 } else { attempt + 1 };
    }
    Err(last)
}

/// What is missing of `part`, then the hash of the whole.
fn more(url: &str, part: &Path, size: u64, stop: &Stop, silence: Duration, told: &mut impl FnMut(u64)) -> Res<String> {
    let mut h = Sha256::new();
    let mut to = std::fs::File::options().create(true).truncate(false).read(true).write(true).open(part)?;
    if to.metadata()?.len() > size {
        to.set_len(0)?;
    }
    let (mut have, mut b) = (0, vec![0; 1 << 20]);
    loop {
        stop.check()?;
        let n = to.read(&mut b)?;
        if n == 0 {
            break;
        }
        h.update(&b[..n]);
        have += n as u64;
        told(have);
    }
    if have < size {
        let r = HTTP.get(url).header("Range", format!("bytes={have}-")).call().map_err(fault)?;
        if r.status() != 206 && have > 0 {
            // this server only gives the whole of it
            to.set_len(0)?;
            to.seek(SeekFrom::Start(0))?;
            (h, have) = (Sha256::new(), 0);
        }
        have = pour(r, &mut to, &mut h, have, stop, silence, told)?;
    }
    if have < size {
        return Err(Fault::Net(format!("{have} bytes of {size}")));
    }
    Ok(hex(&h.finalize()))
}

/// A connection without a byte for that long is given up (as installer/q1net.py does).
const SILENCE: Duration = Duration::from_secs(20);

fn one(url: &str, part: &Path, stop: &Stop, silence: Duration, told: &mut impl FnMut(u64)) -> Res<String> {
    let r = HTTP.get(url).call().map_err(fault)?;
    let (mut to, mut h) = (std::fs::File::create(part)?, Sha256::new());
    pour(r, &mut to, &mut h, 0, stop, silence, told)?;
    Ok(hex(&h.finalize()))
}

type Answer = ureq::http::Response<ureq::Body>;

/// An answer to the end of `to` and into `h`, `n` bytes of them there before; how many there are then.
fn pour(r: Answer, to: &mut std::fs::File, h: &mut Sha256, mut n: u64, stop: &Stop, silence: Duration, told: &mut impl FnMut(u64)) -> Res<u64> {
    let mut from = r.into_body().into_with_config().limit(4 << 30).reader();
    // read by a thread of its own: a Wi-Fi that went leaves a read that never ends, and nothing could stop the work any more
    let (give, take) = std::sync::mpsc::sync_channel(16);
    std::thread::spawn(move || {
        loop {
            let mut b = vec![0; 1 << 17];
            let r = from.read(&mut b).map(|k| {
                b.truncate(k);
                b
            });
            let last = r.as_ref().map_or(true, Vec::is_empty);
            if give.send(r).is_err() || last {
                return;
            }
        }
    });
    let mut heard = std::time::Instant::now();
    loop {
        stop.check()?;
        let b = match take.recv_timeout(Duration::from_millis(200)) {
            Ok(r) => r.map_err(|e| Fault::Net(super::plain(&e)))?,
            Err(_) if heard.elapsed() < silence => continue,
            Err(_) => return Err(Fault::Net(format!("nothing came for {} s", silence.as_secs()))),
        };
        if b.is_empty() {
            to.sync_all()?;
            return Ok(n);
        }
        heard = std::time::Instant::now();
        to.write_all(&b)?;
        h.update(&b);
        n += b.len() as u64;
        told(n);
    }
}

/// The sha256 of what it reads.
pub fn sum(mut from: impl Read) -> std::io::Result<String> {
    let mut h = Sha256::new();
    let mut b = vec![0; 1 << 20];
    loop {
        match from.read(&mut b)? {
            0 => return Ok(hex(&h.finalize())),
            n => h.update(&b[..n]),
        }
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
} else if cfg!(not(feature = "window")) {
    "q1steamos"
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
    fn a_connection_gone_silent_holds_nobody() {
        // a server that says 100 bytes, gives 5 and stays there
        let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let url = format!("http://{}/x", l.local_addr().unwrap());
        std::thread::spawn(move || {
            let mut kept = Vec::new();
            for mut c in l.incoming().flatten() {
                let _ = c.read(&mut [0; 4096]);
                let _ = c.write_all(b"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n12345");
                kept.push(c);
            }
        });
        let part = std::env::temp_dir().join(format!("q1-silent-{}", std::process::id()));
        let start = std::time::Instant::now();
        let got = one(&url, &part, &Stop::default(), Duration::from_secs(1), &mut |_| {});
        assert!(matches!(got, Err(Fault::Net(_))) && start.elapsed() >= Duration::from_secs(1), "{got:?}");
        let (stop, start) = (Stop::default(), std::time::Instant::now());
        let asks = stop.clone();
        let got = one(&url, &part, &stop, SILENCE, &mut |_| asks.stop());
        assert!(got == Err(Fault::Cancelled) && start.elapsed() < Duration::from_secs(5), "{got:?}");
        std::fs::remove_file(part).unwrap();
    }

    #[test]
    fn a_big_download_goes_on_where_it_was_cut() {
        // a server that gives 40 bytes of what is asked for at a time, and says less than it promised
        let data: Vec<u8> = (0..100u8).collect();
        let want = hex(&Sha256::digest(&data));
        let serve = |data: Vec<u8>, ranges: bool| {
            let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
            let url = format!("http://{}/x", l.local_addr().unwrap());
            let asked = std::sync::Arc::new(std::sync::Mutex::new(Vec::new()));
            let log = asked.clone();
            std::thread::spawn(move || {
                for mut c in l.incoming().flatten() {
                    let mut b = [0; 4096];
                    let n = c.read(&mut b).unwrap_or(0);
                    let text = String::from_utf8_lossy(&b[..n]).to_lowercase();
                    let from = text.split("bytes=").nth(1).and_then(|r| r.split('-').next()?.parse::<usize>().ok()).filter(|_| ranges);
                    log.lock().unwrap().push(from);
                    let rest = &data[from.unwrap_or(0)..];
                    let code = if from.is_some() { "206 Partial Content" } else { "200 OK" };
                    let _ = c.write_all(format!("HTTP/1.1 {code}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", rest.len()).as_bytes());
                    let _ = c.write_all(if ranges { &rest[..rest.len().min(40)] } else { rest });
                }
            });
            (url, asked)
        };
        let d = std::env::temp_dir().join(format!("q1-resume-{}", std::process::id()));
        std::fs::create_dir_all(&d).unwrap();
        let out = d.join("big.zip");
        let (url, asked) = serve(data.clone(), true);
        resume(&url, &out, &want, 100, &Stop::default(), |_| {}).unwrap();
        assert_eq!((std::fs::read(&out).unwrap(), asked.lock().unwrap().clone()), (data.clone(), vec![Some(0), Some(40), Some(80)]));
        // there already: nothing is asked
        resume("http://127.0.0.1:1/", &out, &want, 100, &Stop::default(), |_| {}).unwrap();
        // a server without ranges, half of another file there: from the start
        std::fs::remove_file(&out).unwrap();
        std::fs::write(d.join("big.part"), [9; 50]).unwrap();
        let (url, _) = serve(data.clone(), false);
        resume(&url, &out, &want, 100, &Stop::default(), |_| {}).unwrap();
        assert_eq!(std::fs::read(&out).unwrap(), data);
        // a wrong half, that the server completes: seen, thrown away, downloaded whole
        std::fs::remove_file(&out).unwrap();
        std::fs::write(d.join("big.part"), [9; 50]).unwrap();
        let (url, asked) = serve(data.clone(), true);
        resume(&url, &out, &want, 100, &Stop::default(), |_| {}).unwrap();
        assert_eq!(asked.lock().unwrap()[..3], [Some(50), Some(90), Some(0)]);
        // stopped, it keeps what came
        std::fs::remove_file(&out).unwrap();
        std::fs::write(d.join("big.part"), &data[..30]).unwrap();
        let stop = Stop::default();
        stop.stop();
        assert_eq!(resume(&url, &out, &want, 100, &stop, |_| {}), Err(Fault::Cancelled));
        assert_eq!(std::fs::read(d.join("big.part")).unwrap().len(), 30);
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn an_installer_whose_version_is_being_replaced_is_waited_for() {
        // each answer is one request's: the manifest gone, then the old one with the new image, then both of the new version
        let hash = |b: &[u8]| hex(&Sha256::digest(b));
        let man = |b: &[u8]| Some(format!(r#"{{"files": {{"installer.img": {{"size": {}, "sha256": "{}"}}}}}}"#, b.len(), hash(b)).into_bytes());
        let (old, new) = (b"old image".as_slice(), b"the new image".as_slice());
        let ask = |exists: bool, answers: Vec<Option<Vec<u8>>>| {
            let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
            let base = format!("http://{}/", l.local_addr().unwrap());
            std::thread::spawn(move || {
                for (n, mut c) in l.incoming().flatten().enumerate() {
                    let _ = c.read(&mut [0; 4096]);
                    let a = answers.get(n).unwrap_or(answers.last().unwrap());
                    let _ = match a {
                        Some(b) => c
                            .write_all(format!("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: {}\r\n\r\n", b.len()).as_bytes())
                            .and_then(|_| c.write_all(b)),
                        None => c.write_all(b"HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"),
                    };
                }
            });
            let out = std::env::temp_dir().join(format!("q1-replaced-{}-{}", std::process::id(), base.rsplit(':').next().unwrap().trim_end_matches('/')));
            let r = installer_at(&base, exists, &out, &Stop::default(), |_, _| {});
            let got = std::fs::read(&out).ok();
            let _ = std::fs::remove_file(out);
            (r, got)
        };
        let some = |b: &[u8]| Some(b.to_vec());
        let (r, got) = ask(true, vec![None, None, man(old), some(new), some(new), man(old), None, man(new), some(new)]);
        assert_eq!((r, got), (Ok(()), some(new)));
        assert_eq!(ask(true, vec![None]).0, Err(Fault::Told("err-net-files", vec!["HTTP 404".into()])));
        assert_eq!(ask(false, vec![None, man(new), some(new)]).0, Err(Fault::Told("err-no-release", Vec::new())), "no release yet");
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
        assert_eq!(out_beside(&me), None);
        std::fs::create_dir_all(d.join("tools")).unwrap();
        std::fs::write(d.join("tools/build-boot.sh"), "x").unwrap();
        assert_eq!(out_beside(&me), Some(d.join("out")));
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn a_version_built_here_is_offered_once_it_is_whole() {
        let d = std::env::temp_dir().join(format!("q1-pack-{}", std::process::id()));
        std::fs::create_dir_all(&d).unwrap();
        assert_eq!(read_pack(&d), None);
        let man = r#"{"commit": "0123456789abcdef", "files": {"installer.img": {"size": 3}, "tree.zip": {"size": 2}}}"#;
        std::fs::write(d.join("manifest.json"), man).unwrap();
        std::fs::write(d.join("installer.img"), "abc").unwrap();
        assert_eq!(read_pack(&d), None, "tree.zip is missing");
        std::fs::write(d.join("tree.zip"), "a").unwrap();
        assert_eq!(read_pack(&d), None, "tree.zip is being written");
        std::fs::write(d.join("tree.zip"), "ab").unwrap();
        let p = read_pack(&d).unwrap();
        assert_eq!((p.name.as_str(), p.files.len()), ("0123456", 3));
        std::fs::write(d.join("manifest.json"), r#"{"commit": "0123456789abcdef", "files": {"tree.zip": {"size": 2}}}"#).unwrap();
        assert_eq!(read_pack(&d), None, "no installer in it");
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
