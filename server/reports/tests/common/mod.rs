#![allow(dead_code)]
use reports_server::config::Config;
use reports_server::server::Server;
use std::io::{Read, Write};
use std::net::{SocketAddr, TcpStream};
use std::path::PathBuf;
use std::sync::Arc;
use std::sync::atomic::{AtomicU32, Ordering};
use std::time::Duration;

/// A folder of this test's own, under the target folder's temporary one.
pub fn folder() -> PathBuf {
    static N: AtomicU32 = AtomicU32::new(0);
    let dir = std::env::temp_dir().join(format!("reports-test-{}-{}", std::process::id(), N.fetch_add(1, Ordering::Relaxed)));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(dir.join("data")).unwrap();
    dir
}

pub fn config() -> Config {
    Config { port: 0, admin_port: None, posts_per_client_hour: 100_000, posts_per_client_game_day: 100_000, ..Config::default() }
}

pub struct Running {
    pub server: Arc<Server>,
    pub dir: PathBuf,
    pub at: SocketAddr,
    thread: Option<std::thread::JoinHandle<()>>,
}

impl Running {
    pub fn start(config: Config) -> Running {
        Running::start_in(config, folder())
    }

    pub fn start_in(config: Config, dir: PathBuf) -> Running {
        let server = Server::bind(config, dir.clone()).unwrap();
        let at = server.address().unwrap();
        let thread = {
            let server = server.clone();
            std::thread::spawn(move || server.run())
        };
        Running { server, dir, at, thread: Some(thread) }
    }

    pub fn stop(&mut self) {
        if let Some(t) = self.thread.take() {
            self.server.stop();
            t.join().unwrap();
        }
    }
}

impl Drop for Running {
    fn drop(&mut self) {
        self.stop();
        let _ = std::fs::remove_dir_all(&self.dir);
    }
}

/// Sends the bytes, reads to the end. Empty: the connection was closed without an answer.
pub fn raw(at: SocketAddr, bytes: &[u8]) -> String {
    let Ok(mut s) = TcpStream::connect_timeout(&at, Duration::from_secs(5)) else { return String::new() };
    s.set_read_timeout(Some(Duration::from_secs(10))).unwrap();
    if s.write_all(bytes).is_err() {
        return String::new();
    }
    let mut out = Vec::new();
    let _ = s.read_to_end(&mut out);
    String::from_utf8_lossy(&out).into_owned()
}

pub fn status(answer: &str) -> u16 {
    answer.get(9..12).and_then(|s| s.parse().ok()).unwrap_or(0)
}

pub fn post(at: SocketAddr, path: &str, extra: &str, body: &str) -> u16 {
    let head = format!(
        "POST {path} HTTP/1.1\r\nHost: x\r\nContent-Type: application/json\r\nContent-Length: {}\r\n{extra}\r\n",
        body.len()
    );
    status(&raw(at, format!("{head}{body}").as_bytes()))
}

pub fn headset(n: u32) -> String {
    format!("{n:032x}")
}

pub fn report(n: u32, package: &str, fps: f64, end: &str) -> String {
    format!(
        "{{\"format\":1,\"headset\":\"{}\",\"package\":\"{package}\",\"version_code\":42,\"system\":\"0.1.0\",\
         \"engine\":\"0.3.3\",\"seconds\":1230,\"fps_mean\":{fps},\"fps_low1\":52.0,\"fps_low01\":31.0,\"stall_ms\":180,\
         \"late_percent\":1.3,\"end\":\"{end}\",\"settings\":{{\"panel_hz\":72,\"eye_width\":1216,\"eye_height\":1344,\
         \"spectator\":false,\"room_view\":false,\"dashboard_percent\":3,\"input\":\"controllers\"}}}}",
        headset(n)
    )
}

pub fn get_summary(at: SocketAddr) -> serde_json::Value {
    let a = raw(at, b"GET /v1/summary HTTP/1.1\r\nHost: x\r\n\r\n");
    assert_eq!(status(&a), 200, "{a}");
    serde_json::from_str(a.split_once("\r\n\r\n").unwrap().1).unwrap()
}
