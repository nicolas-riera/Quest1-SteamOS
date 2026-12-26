mod common;
use common::*;
use reports_server::config::Config;
use reports_server::report;
use reports_server::store::{Store, day_text, parse_day};
use std::io::{Read, Write};
use std::net::TcpStream;
use std::time::{Duration, Instant};

fn count(dir: &std::path::Path) -> u64 {
    Store::open(dir).unwrap().counts(0).unwrap().0
}

#[test]
fn a_report_is_taken_and_the_database_keeps_no_number_and_no_address() {
    let mut s = Running::start(config());
    assert_eq!(post(s.at, "/v1/report", "", &report(1, "com.example.game", 71.4, "closed")), 204);
    s.stop();
    assert_eq!(count(&s.dir), 1);
    let mut out = Vec::new();
    Store::open(&s.dir).unwrap().export(&mut out).unwrap();
    let out = String::from_utf8(out).unwrap();
    assert!(!out.contains(&headset(1)) && !out.contains("127.0.0.1"), "{out}");
    assert!(out.contains(&reports_server::digest(&headset(1))), "{out}");
}

/// The headset's test makes this very text (src/questgames/test/test_perf.cpp).
#[test]
fn the_headsets_own_report_is_taken() {
    let sample = include_str!("sample-report.json").trim_end();
    assert!(report::parse(sample.as_bytes()).is_some());
    let s = Running::start(config());
    assert_eq!(post(s.at, "/v1/report", "", sample), 204);
}

#[test]
fn every_shape_that_is_not_a_report_is_refused() {
    let good = report(1, "com.example.game", 71.4, "closed");
    assert!(report::parse(good.as_bytes()).is_some());
    let change = |a: &str, b: &str| {
        assert!(good.contains(a), "{a}");
        good.replacen(a, b, 1)
    };
    let bad = [
        change("\"format\":1", "\"format\":2"),
        change("\"format\":1", "\"format\":1,\"extra\":1"),
        change("\"format\":1", "\"format\":1,\"format\":1"),
        change("\"format\":1,", ""),
        change("\"stall_ms\":180,", ""),
        change("\"panel_hz\":72,", ""),
        change("\"panel_hz\":72", "\"panel_hz\":72,\"panel_hz\":72"),
        change("\"panel_hz\":72", "\"panel_hz\":72,\"x\":1"),
        change("\"panel_hz\":72", "\"panel_hz\":29"),
        change("\"panel_hz\":72", "\"panel_hz\":72.5"),
        change("\"eye_width\":1216", "\"eye_width\":-1"),
        change("\"dashboard_percent\":3", "\"dashboard_percent\":101"),
        change("\"controllers\"", "\"feet\""),
        change("\"spectator\":false", "\"spectator\":0"),
        change(&headset(1), "xyz"),
        change(&headset(1), &"A".repeat(32)),
        change("com.example.game", "game"),
        change("com.example.game", "com..game"),
        change("com.example.game", "com.example/../x"),
        change("com.example.game", "com.<script>"),
        change("com.example.game", "com.x' OR 1=1--"),
        change("com.example.game", &format!("com.{}", "a".repeat(100))),
        change("\"0.1.0\"", "\"\""),
        change("\"0.1.0\"", &format!("\"{}\"", "1".repeat(25))),
        change("\"0.3.3\"", "\"0 3\""),
        change("\"version_code\":42", "\"version_code\":3000000000"),
        change("\"version_code\":42", "\"version_code\":\"42\""),
        change("\"seconds\":1230", "\"seconds\":1231"),
        change("\"seconds\":1230", "\"seconds\":86410"),
        change("\"seconds\":1230", "\"seconds\":50"),
        change("\"fps_mean\":71.4", "\"fps_mean\":201"),
        change("\"fps_mean\":71.4", "\"fps_mean\":-1"),
        change("\"fps_mean\":71.4", "\"fps_mean\":NaN"),
        change("\"fps_mean\":71.4", "\"fps_mean\":Infinity"),
        change("\"fps_mean\":71.4", "\"fps_mean\":1e999"),
        change("\"stall_ms\":180", "\"stall_ms\":600001"),
        change("\"late_percent\":1.3", "\"late_percent\":100.1"),
        change("\"closed\"", "\"ok\""),
        format!("{good}x"),
        format!("[{good}]"),
        "[1,\"a\"]".into(),
        "[".repeat(2000),
        "{}".into(),
        "null".into(),
        String::new(),
    ];
    let s = Running::start(config());
    for body in &bad {
        assert_eq!(post(s.at, "/v1/report", "", body), 400, "{body}");
    }
    assert_eq!(post(s.at, "/v1/report", "", &format!("{good}{}", " ".repeat(2048))), 413);
    // a session under a minute that crashed, and unknown numbers, are reports
    let short = change("\"seconds\":1230", "\"seconds\":20").replacen("closed", "crash", 1).replacen("71.4", "null", 1);
    assert_eq!(post(s.at, "/v1/report", "", &short), 204);
}

#[test]
fn the_parser_bears_random_damage() {
    // no panic whatever the bytes: 200 000 damaged reports, from a fixed seed
    let good = report(1, "com.example.game", 71.4, "closed").into_bytes();
    let mut x = 0x9e37_79b9_7f4a_7c15u64;
    let mut next = move |n: usize| {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        (x % n as u64) as usize
    };
    for _ in 0..200_000 {
        let mut b = good.clone();
        for _ in 0..1 + next(6) {
            if b.is_empty() {
                break;
            }
            let at = next(b.len());
            match next(4) {
                0 => b[at] = next(256) as u8,
                1 => b.insert(at, b"{}[],:\"\\0919e-.n "[next(17)]),
                2 => {
                    b.remove(at);
                }
                _ => b.truncate(at.max(1)),
            }
        }
        if let Some(r) = report::parse(&b) {
            assert!(report::package(&r.package) && report::headset(&r.headset) && r.seconds <= 86_400);
        }
    }
}

#[test]
fn only_the_two_routes_and_only_clean_requests() {
    let s = Running::start(config());
    let st = |r: &str| status(&raw(s.at, r.as_bytes()));
    assert_eq!(st("GET / HTTP/1.1\r\n\r\n"), 404);
    assert_eq!(st("GET /config.json HTTP/1.1\r\n\r\n"), 404);
    assert_eq!(st("GET /data/reports.db HTTP/1.1\r\n\r\n"), 404);
    assert_eq!(st("GET /../config.json HTTP/1.1\r\n\r\n"), 404);
    assert_eq!(st("GET /admin HTTP/1.1\r\n\r\n"), 404);
    assert_eq!(st("GET /login HTTP/1.1\r\n\r\n"), 404);
    assert_eq!(st("GET /v1/report HTTP/1.1\r\n\r\n"), 405);
    assert_eq!(st("OPTIONS /v1/report HTTP/1.1\r\n\r\n"), 405);
    assert_eq!(st("DELETE /v1/summary HTTP/1.1\r\n\r\n"), 405);
    assert_eq!(st("GET /v1/summary HTTP/1.1\r\nContent-Length: 1\r\n\r\nx"), 400);
    let body = report(1, "com.example.game", 70.0, "closed");
    let n = body.len();
    let with = |headers: &str| st(&format!("POST /v1/report HTTP/1.1\r\n{headers}\r\n{body}"));
    assert_eq!(with(&format!("Content-Length: {n}\r\n")), 400, "no type");
    assert_eq!(with(&format!("Content-Type: text/plain\r\nContent-Length: {n}\r\n")), 400);
    assert_eq!(with("Content-Type: application/json\r\n"), 400, "no length");
    assert_eq!(with("Content-Type: application/json\r\nTransfer-Encoding: chunked\r\n"), 400);
    assert_eq!(with(&format!("Content-Type: application/json\r\nContent-Length: {n}\r\nContent-Length: {n}\r\n")), 400);
    assert_eq!(with("Content-Type: application/json\r\nContent-Length: +5\r\n"), 400);
    assert_eq!(with("Content-Type: application/json\r\nContent-Length: 99999999999\r\n"), 400);
    assert_eq!(with("Content-Type: application/json\r\nContent-Length: 999999\r\n"), 413, "refused before it is read");
    assert_eq!(st(&format!("GET /v1/summary HTTP/1.1\r\nX: {}\r\n\r\n", "a".repeat(9000))), 400);
    assert_eq!(st(&format!("GET /v1/summary HTTP/1.1\r\n{}\r\n", "X: a\r\n".repeat(60))), 400);
    assert_eq!(st("\x16\x03\x01\x00\x00\r\n\r\n"), 400);
    let answer = raw(s.at, b"GET /v1/summary HTTP/1.1\r\n\r\n");
    for header in ["X-Content-Type-Options: nosniff", "Content-Security-Policy: default-src 'none'", "Connection: close"] {
        assert!(answer.contains(header), "{answer}");
    }
    assert!(!answer.contains("Server:"), "{answer}");
}

#[test]
fn the_summary_counts_a_headset_once_and_shows_a_game_from_five_on() {
    let s = Running::start(config());
    // one headset that lies a hundred times
    for _ in 0..100 {
        assert_eq!(post(s.at, "/v1/report", "", &report(9, "com.example.game", 1.0, "crash")), 204);
    }
    for n in 1..4 {
        assert_eq!(post(s.at, "/v1/report", "", &report(n, "com.example.game", 70.0 + f64::from(n), "closed")), 204);
    }
    assert!(get_summary(s.at)["games"].as_object().unwrap().is_empty(), "four headsets are not five");
    let s = Running::start(config());
    for _ in 0..100 {
        assert_eq!(post(s.at, "/v1/report", "", &report(9, "com.example.game", 1.0, "crash")), 204);
    }
    for n in 1..5 {
        assert_eq!(post(s.at, "/v1/report", "", &report(n, "com.example.game", 70.0 + f64::from(n), "closed")), 204);
    }
    let v = get_summary(s.at);
    let game = &v["games"]["com.example.game"];
    assert_eq!(game["sessions"], 104);
    assert_eq!(game["fps_mean"], 72.0, "the median of 1, 71, 72, 73, 74");
    assert_eq!(game["crash_percent"], 20);
    let text = v.to_string();
    for n in [1, 9] {
        assert!(!text.contains(&headset(n)) && !text.contains(&reports_server::digest(&headset(n))));
    }
}

#[test]
fn nobody_deletes_anything_over_the_network() {
    let s = Running::start(config());
    assert_eq!(post(s.at, "/v1/report", "", &report(1, "com.example.game", 70.0, "closed")), 204);
    let its_own = format!("{{\"headset\":\"{}\"}}", headset(1));
    for path in ["/v1/forget", "/v1/delete", "/delete", "/v1/report/1"] {
        assert_eq!(post(s.at, path, "", &its_own), 404, "{path}");
    }
    assert_eq!(status(&raw(s.at, b"DELETE /v1/report HTTP/1.1
Host: x

")), 405);
    assert_eq!(count(&s.dir), 1);
}

#[test]
fn a_flood_is_refused_and_a_full_database_takes_nothing_more() {
    let s = Running::start(Config { port: 0, admin_port: None, ..Config::default() });
    let answers: Vec<u16> =
        (0..40).map(|i| post(s.at, "/v1/report", "", &report(i, &format!("com.example.g{i}"), 70.0, "closed"))).collect();
    assert_eq!(answers.iter().filter(|&&a| a == 204).count(), 20, "{answers:?}");
    assert!(answers[20..].iter().all(|&a| a == 429));
    let gets = (0..80).filter(|_| status(&raw(s.at, b"GET /v1/summary HTTP/1.1\r\n\r\n")) == 429).count();
    assert_eq!(gets, 20);

    let s = Running::start(config());
    let four = Running::start(Config { posts_per_client_game_day: 4, ..config() });
    let to = |at| post(at, "/v1/report", "", &report(1, "com.example.game", 70.0, "closed"));
    assert_eq!((0..6).map(|_| to(four.at)).collect::<Vec<_>>(), [204, 204, 204, 204, 429, 429]);
    drop(s);
    let small = Running::start(Config { max_reports: 3, ..config() });
    assert_eq!((0..5).map(|_| to(small.at)).collect::<Vec<_>>(), [204, 204, 204, 503, 503]);
}

#[test]
fn the_senders_header_is_believed_from_the_proxy_alone() {
    let body = |i| report(i, &format!("com.example.g{i}"), 70.0, "closed");
    let limits = |proxy: &str| Config {
        trusted_proxy: proxy.parse().ok(),
        posts_per_client_hour: 2,
        ..config()
    };
    // no proxy named: a made-up header buys nothing
    let s = Running::start(limits(""));
    let got: Vec<u16> =
        (0..4).map(|i| post(s.at, "/v1/report", &format!("X-Forwarded-For: 198.51.100.{i}\r\n"), &body(i))).collect();
    assert_eq!(got, [204, 204, 429, 429]);
    // the proxy named: its last value is the sender, whatever the sender itself put before it
    let s = Running::start(limits("127.0.0.1"));
    let got: Vec<u16> =
        (0..4).map(|i| post(s.at, "/v1/report", &format!("X-Forwarded-For: 198.51.100.{i}, 203.0.113.9\r\n"), &body(i))).collect();
    assert_eq!(got, [204, 204, 429, 429]);
    assert_eq!(post(s.at, "/v1/report", "X-Forwarded-For: 203.0.113.1\r\n", &body(7)), 204);
    // IIS writes the port too, another one at each connection: one sender all the same, and not everybody's
    let s = Running::start(limits("127.0.0.1"));
    let got: Vec<u16> = (0..3)
        .map(|i| post(s.at, "/v1/report", &format!("X-Forwarded-For: 203.0.113.9:{}\r\n", 50_000 + i), &body(i)))
        .collect();
    assert_eq!(got, [204, 204, 429]);
    assert_eq!(post(s.at, "/v1/report", "X-Forwarded-For: 203.0.113.1:50000\r\n", &body(7)), 204);
    let v6: Vec<u16> = (0..3)
        .map(|i| post(s.at, "/v1/report", &format!("X-Forwarded-For: [2001:db8::{i}]:{}\r\n", 50_000 + i), &body(i)))
        .collect();
    assert_eq!(v6, [204, 204, 429], "one /64 is one sender");
}

#[test]
fn slow_senders_are_cut_and_connections_are_capped() {
    let s = Running::start(config());
    let began = Instant::now();
    let mut held: Vec<TcpStream> = (0..8)
        .map(|_| {
            let mut c = TcpStream::connect(s.at).unwrap();
            c.write_all(b"POST /v1/report HTTP/1.1\r\n").unwrap();
            c
        })
        .collect();
    std::thread::sleep(Duration::from_millis(200));
    assert_eq!(raw(s.at, b"GET /v1/summary HTTP/1.1\r\n\r\n"), "", "a ninth of one address is closed");
    // one that drips is cut too: the time is the request's, not each byte's
    let c = &mut held[0];
    for _ in 0..7 {
        std::thread::sleep(Duration::from_secs(1));
        if c.write_all(b"X").is_err() {
            break;
        }
    }
    c.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
    assert!(!matches!(c.read(&mut [0; 16]), Ok(n) if n > 0));
    assert!(began.elapsed() < Duration::from_secs(12));
    assert_eq!(status(&raw(s.at, b"GET /v1/summary HTTP/1.1\r\n\r\n")), 200);
}

#[test]
fn a_stop_finishes_and_closes_the_database() {
    let mut s = Running::start(config());
    assert_eq!(post(s.at, "/v1/report", "", &report(1, "com.example.game", 70.0, "closed")), 204);
    assert!(s.dir.join("data/reports.db-wal").exists());
    s.stop();
    assert!(!s.dir.join("data/reports.db-wal").exists(), "a closed database leaves no journal");
    assert_eq!(count(&s.dir), 1);
}

#[test]
fn a_kill_in_the_middle_of_writes_leaves_a_good_database() {
    use std::process::{Command, Stdio};
    let dir = folder();
    let port = std::net::TcpListener::bind("127.0.0.1:0").unwrap().local_addr().unwrap().port();
    let at = std::net::SocketAddr::from(([127, 0, 0, 1], port));
    let cfg = Config { port, posts_per_minute: 1_000_000, posts_per_day: 1_000_000, ..config() };
    std::fs::write(dir.join("config.json"), serde_json::to_string(&cfg).unwrap()).unwrap();
    let exe = env!("CARGO_BIN_EXE_reports-server");
    let mut taken = 0;
    for round in 0..5 {
        let mut server = Command::new(exe).args(["run", "--dir"]).arg(&dir).stdout(Stdio::null()).spawn().unwrap();
        while TcpStream::connect(at).is_err() {
            std::thread::sleep(Duration::from_millis(20));
        }
        let senders: Vec<_> = (0..4)
            .map(|t| {
                std::thread::spawn(move || {
                    let mut ok = 0;
                    loop {
                        match post(at, "/v1/report", "", &report(t, "com.example.game", 70.0, "closed")) {
                            204 => ok += 1,
                            0 => return ok,
                            other => panic!("{other}"),
                        }
                    }
                })
            })
            .collect();
        std::thread::sleep(Duration::from_millis(150 + 73 * round));
        server.kill().unwrap();
        server.wait().unwrap();
        taken += senders.into_iter().map(|t| t.join().unwrap()).sum::<u64>();
        let store = Store::open(&dir).unwrap();
        assert_eq!(store.check().unwrap(), "ok");
        let kept = store.counts(0).unwrap().0;
        // every report that was answered 204 is there; up to four more were written and not yet answered
        assert!(kept >= taken && kept <= taken + 4 * (round + 1), "{kept} kept, {taken} answered");
    }
    assert!(taken > 20, "{taken}");
    let out = Command::new(exe).args(["stats", "--dir"]).arg(&dir).output().unwrap();
    assert!(String::from_utf8_lossy(&out.stdout).contains("database: ok"));
    std::fs::remove_dir_all(dir).unwrap();
}

#[test]
fn the_owners_commands_and_a_config_that_is_wrong() {
    use std::process::Command;
    let mut s = Running::start(config());
    for (n, game) in [(1, "com.example.a"), (2, "com.example.a"), (3, "com.example.b")] {
        assert_eq!(post(s.at, "/v1/report", "", &report(n, game, 70.0, "closed")), 204);
    }
    let dir = s.dir.clone();
    let run = |args: &[&str]| {
        let out = Command::new(env!("CARGO_BIN_EXE_reports-server")).args(args).arg("--dir").arg(&dir).output().unwrap();
        (out.status.success(), String::from_utf8_lossy(&out.stdout).into_owned())
    };
    // while the server runs
    let copy = dir.join("copy.db").display().to_string();
    assert!(run(&["backup", &copy]).0);
    assert!(!run(&["backup", &copy]).0, "a backup overwrites nothing");
    assert_eq!(run(&["delete", "--package", "com.example.a"]).1.trim(), "2 deleted");
    assert_eq!(run(&["export"]).1.lines().count(), 1);
    let today = day_text(reports_server::store::today());
    assert!(run(&["export"]).1.contains(&today));
    assert!(!run(&["delete", "--day", "2026-13-01"]).0);
    assert_eq!(run(&["delete", "--day", &today]).1.trim(), "1 deleted");
    s.stop();
    std::fs::write(dir.join("config.json"), "{\"admin_listen\":\"0.0.0.0\"}").unwrap();
    assert!(!run(&["run"]).0, "an unknown key stops the server");
    for d in ["1970-01-01", "2000-02-29", "2026-12-26", "2100-03-01"] {
        assert_eq!(day_text(parse_day(d).unwrap()), d);
    }
    assert!(parse_day("2025-02-29").is_none());
}
