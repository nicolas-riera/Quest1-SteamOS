//! The owner's page: every report, grouped by headset, filtered and deleted. On 127.0.0.1 only, on a port of its own,
//! without a line of script. A report is written by strangers: every value goes through `escape`.
use crate::http::{Request, Response};
use crate::server::{Server, lock};
use crate::store::{COLUMNS, Filter, Row};
use argon2::password_hash::{PasswordHash, PasswordHasher, PasswordVerifier, SaltString};
use argon2::Argon2;
use sha2::{Digest, Sha256};
use std::collections::HashMap;
use std::net::TcpStream;
use std::path::Path;
use std::time::{Duration, Instant};

const SESSION_FOR: Duration = Duration::from_secs(1800);
const MAX_SESSIONS: usize = 8;
const MAX_BODY: usize = 4096;
const PAGE: u32 = 200;
pub const MIN_PASSWORD: usize = 12;
const MAX_PASSWORD: usize = 128;

struct Session {
    until: Instant,
    csrf: String,
}

#[derive(Default)]
pub(crate) struct Admin {
    /// By the token's SHA-256: the token itself is in the browser's cookie alone.
    sessions: HashMap<[u8; 32], Session>,
    /// The password's hash that the sessions were made under: another one ends them all.
    made_under: String,
    failures: u32,
    locked_until: Option<Instant>,
}

fn random() -> Option<String> {
    let mut bytes = [0u8; 32];
    getrandom::fill(&mut bytes).ok()?;
    Some(crate::hex(&bytes))
}

/// Argon2id with a salt of its own, in the standard text form.
pub fn save_password(dir: &Path, password: &str) -> Result<(), String> {
    let n = password.chars().count();
    if !(MIN_PASSWORD..=MAX_PASSWORD).contains(&n) {
        return Err(format!("the password needs {MIN_PASSWORD} to {MAX_PASSWORD} characters"));
    }
    let mut salt = [0u8; 16];
    getrandom::fill(&mut salt).map_err(|e| e.to_string())?;
    let salt = SaltString::encode_b64(&salt).map_err(|e| e.to_string())?;
    let hash = Argon2::default().hash_password(password.as_bytes(), &salt).map_err(|e| e.to_string())?.to_string();
    let data = dir.join("data");
    std::fs::create_dir_all(&data).map_err(|e| e.to_string())?;
    let part = data.join("admin.hash.new");
    std::fs::write(&part, hash).and_then(|()| std::fs::rename(&part, data.join("admin.hash"))).map_err(|e| e.to_string())
}

fn stored_hash(dir: &Path) -> Option<String> {
    let text = std::fs::read_to_string(dir.join("data").join("admin.hash")).ok()?;
    let text = text.trim();
    PasswordHash::new(text).is_ok().then(|| text.to_string())
}

fn verify(hash: &str, password: &str) -> bool {
    // (the comparison of the two hashes is in constant time, in the crate)
    PasswordHash::new(hash).is_ok_and(|h| Argon2::default().verify_password(password.as_bytes(), &h).is_ok())
}

pub fn escape(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    for c in text.chars() {
        match c {
            '&' => out += "&amp;",
            '<' => out += "&lt;",
            '>' => out += "&gt;",
            '"' => out += "&quot;",
            '\'' => out += "&#39;",
            c => out.push(c),
        }
    }
    out
}

/// `a=1&b=x+y%21`, of a form or a query.
fn form(text: &str) -> HashMap<String, String> {
    let decode = |s: &str| {
        let b = s.as_bytes();
        let mut out = Vec::with_capacity(b.len());
        let mut i = 0;
        while i < b.len() {
            let hex = |c: u8| (c as char).to_digit(16);
            match b[i] {
                b'+' => out.push(b' '),
                b'%' if i + 2 < b.len() && hex(b[i + 1]).is_some() && hex(b[i + 2]).is_some() => {
                    out.push((hex(b[i + 1]).unwrap_or(0) * 16 + hex(b[i + 2]).unwrap_or(0)) as u8);
                    i += 2;
                }
                c => out.push(c),
            }
            i += 1;
        }
        String::from_utf8_lossy(&out).into_owned()
    };
    text.split('&').filter_map(|p| p.split_once('=')).map(|(k, v)| (decode(k), decode(v))).collect()
}

/// A made-up name for a headset's digest: easier to tell apart than 32 digits, and it says nothing.
pub fn label(digest: &str) -> String {
    const FIRST: [&str; 16] = ["amber", "azure", "coral", "crimson", "golden", "green", "indigo", "ivory", "jade", "lilac",
        "olive", "pearl", "plum", "rusty", "silver", "teal"];
    const THEN: [&str; 16] = ["badger", "crane", "dolphin", "falcon", "fox", "gecko", "heron", "lynx", "marten", "otter",
        "owl", "panda", "puffin", "raven", "seal", "wolf"];
    let b = |i: usize| digest.get(i..i + 1).and_then(|c| usize::from_str_radix(c, 16).ok()).unwrap_or(0);
    format!("{}-{}-{}", FIRST[b(0)], THEN[b(1)], digest.get(2..6).unwrap_or(""))
}

fn page(status: u16, body: &str) -> Response {
    let mut r = Response::new(status)
        .with("Content-Type", "text/html; charset=utf-8")
        .with("Content-Security-Policy", "default-src 'none'; style-src 'self'; form-action 'self'; base-uri 'none'; frame-ancestors 'none'")
        .with("Cross-Origin-Opener-Policy", "same-origin")
        .with("Cross-Origin-Resource-Policy", "same-origin");
    r.body = format!(
        "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><title>Reports</title>\
         <link rel=\"stylesheet\" href=\"/style.css\"><body>{body}</body></html>"
    )
    .into_bytes();
    r
}

const STYLE: &str = "body{font:14px system-ui,sans-serif;margin:1.5em}table{border-collapse:collapse}\
td,th{border:1px solid #ccc;padding:2px 6px;text-align:right}th{background:#eee}tr.who td{background:#f6f6ff;text-align:left}\
form.line{display:inline}input,select,button{margin:2px}";

fn login_page(status: u16, note: &str) -> Response {
    page(
        status,
        &format!(
            "<h1>Performance reports</h1><p>{}</p><form method=\"post\" action=\"/login\">\
             <label>Password <input type=\"password\" name=\"password\" maxlength=\"{MAX_PASSWORD}\" autofocus \
             autocomplete=\"current-password\"></label><button>Sign in</button></form>",
            escape(note)
        ),
    )
}

fn home(status: u16) -> Response {
    Response::new(status).with("Location", "/")
}

fn hidden(name: &str, value: &str) -> String {
    format!("<input type=\"hidden\" name=\"{name}\" value=\"{}\">", escape(value))
}

fn delete_button(csrf: &str, what: &str, value: &str, words: &str) -> String {
    format!(
        "<form class=\"line\" method=\"post\" action=\"/delete\">{}{}{}<button>{}</button></form>",
        hidden("csrf", csrf),
        hidden("what", what),
        hidden("value", value),
        escape(words)
    )
}

fn table(f: &Filter, at: u32, all: u64, rows: &[Row], csrf: &str) -> String {
    let input = |name: &str, value: &str| format!("<label>{name} <input name=\"{name}\" value=\"{}\"></label>", escape(value));
    let mut out = format!(
        "<h1>Performance reports</h1><form class=\"line\" method=\"post\" action=\"/logout\">{}<button>Sign out</button></form>\
         <form method=\"get\" action=\"/\">{}{}{}<label>ending <select name=\"ending\">",
        hidden("csrf", csrf),
        hidden("headset", &f.headset),
        input("package", &f.package),
        input("version_code", &f.version_code)
    );
    for e in ["", "closed", "crash", "memory", "still"] {
        let chosen = if e == f.ending { " selected" } else { "" };
        out += &format!("<option value=\"{e}\"{chosen}>{e}</option>");
    }
    out += "</select></label><button>Filter</button> <a href=\"/\">all</a></form>";
    out += &format!("<p>{all} reports, page {} of {}</p>", at + 1, all.div_ceil(u64::from(PAGE)).max(1));
    if !f.package.is_empty() {
        out += &delete_button(csrf, "package", &f.package, "Delete all reports of this game");
    }
    out += "<table><tr><th>day</th>";
    for c in COLUMNS {
        out += &format!("<th>{}</th>", c.replace('_', " "));
    }
    out += "<th></th></tr>";
    let mut who = "";
    for r in rows {
        if r.headset != who {
            who = &r.headset;
            out += &format!(
                "<tr class=\"who\"><td colspan=\"{}\"><a href=\"/?headset={}\">{}</a> {}</td></tr>",
                COLUMNS.len() + 2,
                escape(who),
                escape(&label(who)),
                delete_button(csrf, "headset", who, "Delete this headset's reports")
            );
        }
        out += &format!("<tr><td>{}</td>", escape(&r.day));
        for v in &r.values {
            out += &format!("<td>{}</td>", escape(v));
        }
        out += &format!("<td>{}</td></tr>", delete_button(csrf, "report", &r.id.to_string(), "Delete"));
    }
    out += "</table><p>";
    let link = |to: u32, words: &str| {
        // (filters are letters, digits, dots and underscores; anything else is escaped and matches nothing)
        format!(
            "<a href=\"/?headset={}&amp;package={}&amp;version_code={}&amp;ending={}&amp;page={to}\">{words}</a> ",
            escape(&f.headset),
            escape(&f.package),
            escape(&f.version_code),
            escape(&f.ending)
        )
    };
    if at > 0 {
        out += &link(at - 1, "previous");
    }
    if u64::from(at + 1) * u64::from(PAGE) < all {
        out += &link(at + 1, "next");
    }
    out + "</p>"
}

/// Only a browser of this machine that was given our address: not a page of another site under a name that resolves here
/// (DNS rebinding), and not the reverse proxy.
fn local(request: &Request, port: u16) -> bool {
    let hosts: Vec<_> = request.headers.iter().filter(|h| h.0 == "host").collect();
    let ours = [format!("127.0.0.1:{port}"), format!("localhost:{port}")];
    let proxied = request.headers.iter().any(|h| {
        h.0.starts_with("x-forwarded") || ["forwarded", "x-real-ip", "via", "cf-connecting-ip", "true-client-ip"].contains(&h.0.as_str())
    });
    hosts.len() == 1 && ours.iter().any(|o| o.as_bytes() == hosts[0].1) && !proxied
}

impl Server {
    pub(crate) fn admin_answer(&self, request: &Request, stream: &mut TcpStream, port: u16, until: Instant) -> Option<Response> {
        if !local(request, port) {
            return Some(Response::new(403));
        }
        let now = Instant::now();
        let token: Option<[u8; 32]> = request
            .header("cookie")
            .and_then(|c| c.split(';').find_map(|p| p.trim().strip_prefix("session=")))
            .map(|t| Sha256::digest(t.as_bytes()).into());
        match (request.method.as_str(), request.path.as_str()) {
            ("GET", "/style.css") => {
                let mut r = Response::new(200).with("Content-Type", "text/css");
                r.body = STYLE.into();
                Some(r)
            }
            ("GET", "/") => Some(self.list_page(request, token, now)),
            ("POST", path @ ("/login" | "/logout" | "/delete")) => {
                // a browser says where a form was sent from
                let origin = request.header("origin").unwrap_or_default();
                if origin != format!("http://127.0.0.1:{port}") && origin != format!("http://localhost:{port}") {
                    return Some(Response::new(403));
                }
                if !request.is("application/x-www-form-urlencoded") || !request.has_length {
                    return Some(Response::new(400));
                }
                if request.length > MAX_BODY {
                    return Some(Response::new(413));
                }
                let body = request.body(stream, until)?;
                let fields = form(&String::from_utf8_lossy(&body));
                let field = |k: &str| fields.get(k).map_or("", String::as_str);
                if path == "/login" {
                    return Some(self.login(field("password"), now));
                }
                let Some(token) = token.filter(|t| self.session(t, now).is_some_and(|csrf| same(&csrf, field("csrf")))) else {
                    return Some(Response::new(403));
                };
                if path == "/logout" {
                    lock(&self.admin).sessions.remove(&token);
                    return Some(home(303).with("Set-Cookie", "session=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict"));
                }
                let value = field("value");
                let done = self.with_store(|s| match field("what") {
                    "report" => value.parse().ok().map(|id| s.delete_id(id)),
                    "headset" => Some(s.delete_headset(value)),
                    "package" => Some(s.delete_package(value)),
                    _ => None,
                });
                Some(match done {
                    Some(Some(Ok(_))) => {
                        self.forget_summary();
                        home(303)
                    }
                    Some(None) => Response::new(400),
                    _ => Response::new(503),
                })
            }
            _ => Some(Response::new(404)),
        }
    }

    /// The session's CSRF token, if there is one that holds.
    fn session(&self, token: &[u8; 32], now: Instant) -> Option<String> {
        let hash = stored_hash(&self.dir).unwrap_or_default();
        let admin = &mut *lock(&self.admin);
        if hash != admin.made_under {
            admin.sessions.clear();
        }
        admin.sessions.retain(|_, s| s.until > now);
        admin.sessions.get(token).map(|s| s.csrf.clone())
    }

    fn login(&self, password: &str, now: Instant) -> Response {
        let Some(hash) = stored_hash(&self.dir) else {
            return login_page(403, "No password is set: run reports-server set-password on this machine.");
        };
        // (held through the check: one password at a time is tried, and one Argon2's memory is taken)
        let admin = &mut *lock(&self.admin);
        if admin.locked_until.is_some_and(|t| now < t) {
            return login_page(429, "Too many wrong passwords: wait, then try again.");
        }
        if password.len() > MAX_PASSWORD * 4 || !verify(&hash, password) {
            admin.failures = admin.failures.saturating_add(1);
            // 1 s, 2 s, 4 s ... 15 minutes
            let wait = Duration::from_secs((1u64 << (admin.failures - 1).min(10)).min(900));
            admin.locked_until = Some(Instant::now() + wait);
            crate::log(&self.dir, "admin: a wrong password");
            return login_page(401, "Wrong password.");
        }
        (admin.failures, admin.locked_until) = (0, None);
        let (Some(token), Some(csrf)) = (random(), random()) else { return Response::new(503) };
        if admin.made_under != hash {
            admin.sessions.clear();
            admin.made_under = hash;
        }
        admin.sessions.retain(|_, s| s.until > now);
        if admin.sessions.len() >= MAX_SESSIONS
            && let Some(oldest) = admin.sessions.iter().min_by_key(|s| s.1.until).map(|s| *s.0)
        {
            admin.sessions.remove(&oldest);
        }
        admin.sessions.insert(Sha256::digest(token.as_bytes()).into(), Session { until: now + SESSION_FOR, csrf });
        home(303).with(
            "Set-Cookie",
            format!("session={token}; Path=/; Max-Age={}; HttpOnly; SameSite=Strict", SESSION_FOR.as_secs()),
        )
    }

    fn list_page(&self, request: &Request, token: Option<[u8; 32]>, now: Instant) -> Response {
        let Some(csrf) = token.and_then(|t| self.session(&t, now)) else {
            let note = if stored_hash(&self.dir).is_some() {
                ""
            } else {
                "No password is set: run reports-server set-password on this machine."
            };
            return login_page(200, note);
        };
        let q = form(&request.query);
        let field = |k: &str| q.get(k).cloned().unwrap_or_default();
        let filter = Filter {
            headset: field("headset"),
            package: field("package"),
            version_code: field("version_code"),
            ending: field("ending"),
        };
        let at: u32 = field("page").parse().unwrap_or(0).min(1_000_000);
        match self.with_store(|s| s.list(&filter, u64::from(at) * u64::from(PAGE), PAGE)) {
            Some(Ok((all, rows))) => page(200, &table(&filter, at, all, &rows, &csrf)),
            _ => Response::new(503),
        }
    }
}

/// In a time that does not depend on where two texts differ.
fn same(a: &str, b: &str) -> bool {
    let (a, b) = (Sha256::digest(a.as_bytes()), Sha256::digest(b.as_bytes()));
    a.iter().zip(b.iter()).fold(0, |d, (x, y)| d | (x ^ y)) == 0
}
