mod common;
use common::*;
use reports_server::admin::{label, save_password};
use reports_server::config::Config;
use std::net::SocketAddr;

const PASSWORD: &str = "a long test password";

struct Page {
    s: Running,
    at: SocketAddr,
    host: String,
}

fn start() -> Page {
    let s = Running::start(Config { admin_port: Some(0), ..config() });
    let at = s.server.admin_address().unwrap();
    assert!(at.ip().is_loopback());
    Page { s, at, host: format!("127.0.0.1:{}", at.port()) }
}

impl Page {
    fn send(&self, method: &str, path: &str, headers: &str, body: &str) -> String {
        let length = if method == "POST" { format!("Content-Length: {}\r\n", body.len()) } else { String::new() };
        raw(self.at, format!("{method} {path} HTTP/1.1\r\n{headers}{length}\r\n{body}").as_bytes())
    }

    fn get(&self, path: &str, cookie: &str) -> String {
        self.send("GET", path, &format!("Host: {}\r\nCookie: {cookie}\r\n", self.host), "")
    }

    fn post(&self, path: &str, cookie: &str, body: &str) -> String {
        let h = &self.host;
        self.send(
            "POST",
            path,
            &format!("Host: {h}\r\nOrigin: http://{h}\r\nContent-Type: application/x-www-form-urlencoded\r\nCookie: {cookie}\r\n"),
            body,
        )
    }

    /// (the cookie, the CSRF token)
    fn sign_in(&self) -> (String, String) {
        let a = self.post("/login", "", &format!("password={}", PASSWORD.replace(' ', "+")));
        assert_eq!(status(&a), 303, "{a}");
        assert!(a.contains("HttpOnly; SameSite=Strict") && a.contains("Max-Age=1800"), "{a}");
        let cookie = a.split("Set-Cookie: ").nth(1).unwrap().split(';').next().unwrap().to_string();
        let page = self.get("/", &cookie);
        let csrf = page.split("name=\"csrf\" value=\"").nth(1).unwrap()[..64].to_string();
        (cookie, csrf)
    }

    fn report(&self, n: u32, package: &str) {
        assert_eq!(post(self.s.at, "/v1/report", "", &report(n, package, 70.0, "closed")), 204);
    }
}

#[test]
fn without_a_password_nothing_opens_it() {
    let p = start();
    assert!(p.get("/", "").contains("No password is set"));
    assert_eq!(status(&p.post("/login", "", "password=")), 403);
    assert!(save_password(&p.s.dir, "short").is_err());
}

/// "no-referrer" makes a browser send the page's own forms with "Origin: null", which is refused as another site's
#[test]
fn a_browser_may_say_where_our_forms_come_from() {
    let p = start();
    assert!(p.get("/", "").contains("Referrer-Policy: same-origin\r\n"));
    let h = &p.host;
    let null = format!("Host: {h}\r\nOrigin: null\r\nContent-Type: application/x-www-form-urlencoded\r\n");
    assert_eq!(status(&p.send("POST", "/login", &null, "password=x")), 403);
}

#[test]
fn the_password_is_kept_as_argon2id_and_shown_nowhere() {
    let p = start();
    save_password(&p.s.dir, PASSWORD).unwrap();
    let hash = std::fs::read_to_string(p.s.dir.join("data/admin.hash")).unwrap();
    assert!(hash.starts_with("$argon2id$") && !hash.contains(PASSWORD), "{hash}");
    save_password(&p.s.dir, PASSWORD).unwrap();
    assert_ne!(hash, std::fs::read_to_string(p.s.dir.join("data/admin.hash")).unwrap(), "a new salt each time");
    let wrong = p.post("/login", "", "password=not+the+password");
    assert_eq!(status(&wrong), 401);
    assert!(!wrong.contains("not the password") && !wrong.contains("Set-Cookie"));
    // the delay: even the right one waits now
    assert_eq!(status(&p.post("/login", "", "password=a+long+test+password")), 429);
    std::thread::sleep(std::time::Duration::from_millis(1100));
    p.sign_in();
    assert!(!std::fs::read_to_string(p.s.dir.join("data/server.log")).unwrap().contains("not the password"));
}

#[test]
fn the_pages_need_a_session_that_ends() {
    let p = start();
    save_password(&p.s.dir, PASSWORD).unwrap();
    p.report(1, "com.example.secretgame");
    for cookie in ["", "session=0000", "session="] {
        let a = p.get("/", cookie);
        assert!(a.contains("name=\"password\"") && !a.contains("secretgame"), "{a}");
        assert_eq!(status(&p.post("/delete", cookie, "what=package&value=com.example.secretgame&csrf=")), 403);
    }
    let (cookie, csrf) = p.sign_in();
    assert!(p.get("/", &cookie).contains("secretgame"));
    assert_eq!(status(&p.post("/logout", &cookie, &format!("csrf={csrf}"))), 303);
    assert!(!p.get("/", &cookie).contains("secretgame"), "signed out");
    let (cookie, _) = p.sign_in();
    save_password(&p.s.dir, "another password, longer").unwrap();
    assert!(!p.get("/", &cookie).contains("secretgame"), "a new password ends every session");
}

#[test]
fn a_change_needs_the_token_and_the_origin() {
    let p = start();
    save_password(&p.s.dir, PASSWORD).unwrap();
    p.report(1, "com.example.a");
    p.report(2, "com.example.b");
    p.report(2, "com.example.c");
    let (cookie, csrf) = p.sign_in();
    let body = format!("what=package&value=com.example.a&csrf={csrf}");
    assert_eq!(status(&p.post("/delete", &cookie, "what=package&value=com.example.a")), 403);
    assert_eq!(status(&p.post("/delete", &cookie, &format!("what=package&value=com.example.a&csrf={}", "0".repeat(64)))), 403);
    let elsewhere = format!(
        "Host: {}\r\nOrigin: http://evil.example\r\nContent-Type: application/x-www-form-urlencoded\r\nCookie: {cookie}\r\n",
        p.host
    );
    assert_eq!(status(&p.send("POST", "/delete", &elsewhere, &body)), 403);
    assert_eq!(status(&p.get("/delete?what=package&value=com.example.a", &cookie)), 404, "nothing changes by a GET");
    assert!(p.get("/", &cookie).contains("com.example.a"));
    assert_eq!(status(&p.post("/delete", &cookie, &body)), 303);
    assert!(!p.get("/", &cookie).contains("com.example.a"));
    // one report, then a headset
    let page = p.get("/", &cookie);
    let id = page.split("name=\"what\" value=\"report\"><input type=\"hidden\" name=\"value\" value=\"").nth(1).unwrap();
    let id = id.split('"').next().unwrap();
    assert_eq!(status(&p.post("/delete", &cookie, &format!("what=report&value={id}&csrf={csrf}"))), 303);
    assert!(p.get("/", &cookie).contains("1 reports"));
    let digest = reports_server::digest(&headset(2));
    assert_eq!(status(&p.post("/delete", &cookie, &format!("what=headset&value={digest}&csrf={csrf}"))), 303);
    assert!(p.get("/", &cookie).contains("0 reports"));
}

#[test]
fn reports_are_grouped_by_a_made_up_label_and_filtered() {
    let p = start();
    save_password(&p.s.dir, PASSWORD).unwrap();
    p.report(1, "com.example.a");
    p.report(1, "com.example.b");
    p.report(2, "com.example.a");
    let (cookie, _) = p.sign_in();
    let page = p.get("/", &cookie);
    let (one, two) = (label(&reports_server::digest(&headset(1))), label(&reports_server::digest(&headset(2))));
    assert_eq!(page.matches(&format!(">{one}</a>")).count(), 1, "one heading a headset");
    assert!(page.contains(&format!(">{two}</a>")) && !page.contains(&headset(1)));
    assert!(p.get("/?package=com.example.b", &cookie).contains("1 reports"));
    assert!(p.get("/?ending=crash", &cookie).contains("0 reports"));
    assert!(p.get("/?version_code=42&package=com.example.a", &cookie).contains("2 reports"));
}

#[test]
fn what_a_stranger_wrote_is_never_markup() {
    let p = start();
    save_password(&p.s.dir, PASSWORD).unwrap();
    p.report(1, "com.example.a");
    // the public route refuses markup; a row that got in all the same (a fault of the future) is still shown as text
    let db = rusqlite::Connection::open(p.s.dir.join("data/reports.db")).unwrap();
    db.execute("UPDATE reports SET package = '<script>alert(1)</script>', system = '\"><img src=x onerror=a>', headset = '\"><b>'", [])
        .unwrap();
    let (cookie, _) = p.sign_in();
    for path in ["/", "/?package=%3Cscript%3E&headset=%22%3E%3Csvg%3E&ending=%3Ci%3E&version_code=%27%3E"] {
        let a = p.get(path, &cookie);
        assert_eq!(status(&a), 200);
        for bad in ["<script", "<img", "<svg", "<b>", "<i>"] {
            assert!(!a.contains(bad), "{bad} in {a}");
        }
        assert!(a.contains("default-src 'none'; style-src 'self'; form-action 'self'"), "{a}");
    }
    assert!(p.get("/", &cookie).contains("&lt;script&gt;"));
}

#[test]
fn another_name_or_a_proxy_is_turned_away_and_the_public_port_has_no_page() {
    let p = start();
    save_password(&p.s.dir, PASSWORD).unwrap();
    let port = p.at.port();
    for host in ["evil.example", "127.0.0.1", "127.0.0.1:1", "[::1]:80", "localhost.evil.example"] {
        assert_eq!(status(&p.send("GET", "/", &format!("Host: {host}\r\n"), "")), 403, "{host}");
    }
    assert_eq!(status(&p.send("GET", "/", "", "")), 403);
    assert_eq!(status(&p.send("GET", "/", &format!("Host: {}\r\nHost: evil\r\n", p.host), "")), 403);
    assert_eq!(status(&p.send("GET", "/", &format!("Host: localhost:{port}\r\n"), "")), 200);
    for h in ["X-Forwarded-For: 1.2.3.4", "X-Forwarded-Host: a", "Forwarded: for=a", "X-Real-IP: a", "Via: 1.1 p"] {
        assert_eq!(status(&p.send("GET", "/", &format!("Host: {}\r\n{h}\r\n", p.host), "")), 403, "{h}");
    }
    for path in ["/", "/login", "/delete", "/style.css"] {
        let public = raw(p.s.at, format!("GET {path} HTTP/1.1\r\nHost: {}\r\n\r\n", p.host).as_bytes());
        assert_eq!(status(&public), 404, "{path}");
    }
    let same = Config { port: 40_111, admin_port: Some(40_111), ..config() };
    assert!(reports_server::server::Server::bind(same, folder()).is_err());
}

#[test]
fn the_id_that_encore_shows_finds_its_headset_and_no_other() {
    let p = start();
    save_password(&p.s.dir, PASSWORD).unwrap();
    p.report(0xabc, "com.example.a");
    p.report(2, "com.example.b");
    let (cookie, _) = p.sign_in();
    let groups = "0000-0000-0000-0000-0000-0000-0000-0ABC";
    for id in [headset(0xabc), groups.into(), groups.replace('-', "+")] {
        let page = p.get(&format!("/?headset={id}"), &cookie);
        assert!(page.contains("1 reports") && page.contains("com.example.a") && !page.contains("com.example.b"), "{id}");
    }
    for id in [headset(3), "abc".into(), format!("{}zz", headset(2))] {
        assert!(p.get(&format!("/?headset={id}"), &cookie).contains("0 reports"), "{id}");
    }
}
