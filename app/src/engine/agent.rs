//! The installer on the headset (installer/agent.py, in the micro Linux) and the way out to the internet the app lends it.
use super::{Fault, Res, other};
use serde_json::Value;
use std::collections::HashMap;
use std::io::{self, Read, Write};
use std::net::{Shutdown, SocketAddr, TcpStream, ToSocketAddrs};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

pub const ADDRESS: &str = "192.168.77.1:8077";

/// Bytes that went through the cable, counted where they pass: the headset's downloads, the images, the backup.
#[derive(Default)]
pub struct Meter {
    pub out: AtomicU64,
    pub back: AtomicU64,
}

pub static CABLE: Meter = Meter { out: AtomicU64::new(0), back: AtomicU64::new(0) };

fn address() -> SocketAddr {
    #[cfg(test)]
    if true {
        return super::fake::address();
    }
    ADDRESS.parse().unwrap()
}

pub fn answers() -> bool {
    #[cfg(test)]
    if true {
        return super::fake::installer().is_some();
    }
    TcpStream::connect_timeout(&ADDRESS.parse().unwrap(), Duration::from_millis(300)).is_ok()
}

#[derive(Clone)]
pub struct Agent {
    address: SocketAddr,
    http: ureq::Agent,
    /// The serial number of the headset that is meant, "" for any. They all have the same address.
    who: String,
}

impl Default for Agent {
    fn default() -> Self {
        Agent::at(address())
    }
}

impl Agent {
    pub fn at(address: SocketAddr) -> Agent {
        Agent::sending(address, Duration::from_secs(60))
    }

    /// `send`: the longest that a request's body may take, 4 MB at most: a headset that hangs in the middle of a restore closes nothing.
    fn sending(address: SocketAddr, send: Duration) -> Agent {
        let http = ureq::Agent::config_builder()
            .timeout_connect(Some(Duration::from_secs(4)))
            .timeout_send_body(Some(send))
            .timeout_recv_response(Some(Duration::from_secs(60)))
            .timeout_recv_body(Some(Duration::from_secs(600)))
            .http_status_as_error(false)
            .proxy(None) // the cable, whatever the PC goes through for the internet
            .build()
            .into();
        Agent { address, http, who: String::new() }
    }

    /// The installer of this very headset.
    pub fn of(serial: &str) -> Agent {
        Agent { who: serial.into(), ..Agent::default() }
    }

    #[cfg(test)]
    pub fn address(&self) -> SocketAddr {
        self.address
    }

    pub fn who(&self) -> &str {
        &self.who
    }

    /// The serial number that the installer there says; None when nothing answers, "" from an installer that does not say it.
    pub fn serial(&self) -> Option<String> {
        Some(self.get("/info").ok()?["serial"].as_str().unwrap_or("").to_string())
    }

    /// Is the headset that answers the one that is meant? Asked each time it did not answer for a moment: another one may have been
    /// plugged in instead.
    pub fn ours(&self) -> bool {
        self.serial().is_some_and(|s| super::same(&self.who, &s))
    }

    fn url(&self, path: &str) -> String {
        format!("http://{}{path}", self.address)
    }

    fn read(r: Result<ureq::http::Response<ureq::Body>, ureq::Error>, path: &str) -> Res<Vec<u8>> {
        let mut r = r.map_err(|e| other(format!("{path}: {}", super::plain(&e))))?;
        let data = r.body_mut().with_config().limit(256 << 20).read_to_vec().map_err(|e| other(format!("{path}: {}", super::plain(&e))))?;
        CABLE.back.fetch_add(data.len() as u64, Ordering::Relaxed);
        if r.status().as_u16() >= 300 {
            let said = serde_json::from_slice::<Value>(&data).ok().and_then(|v| v["error"].as_str().map(str::to_string));
            return Err(Fault::Other(said.unwrap_or_else(|| format!("{path}: {}", r.status()))));
        }
        Ok(data)
    }

    pub fn bytes(&self, path: &str) -> Res<Vec<u8>> {
        Self::read(self.http.get(self.url(path)).call(), path)
    }

    /// The same for what can be done without: no longer than that.
    pub fn bytes_within(&self, path: &str, time: Duration) -> Res<Vec<u8>> {
        Self::read(self.http.get(self.url(path)).config().timeout_global(Some(time)).build().call(), path)
    }

    pub fn get(&self, path: &str) -> Res<Value> {
        serde_json::from_slice(&self.bytes(path)?).map_err(other)
    }

    pub fn post(&self, path: &str, body: &Value) -> Res<Value> {
        let sent = body.to_string();
        CABLE.out.fetch_add(sent.len() as u64, Ordering::Relaxed);
        let r = self.http.post(self.url(path)).header("content-type", "application/json").send(sent);
        serde_json::from_slice(&Self::read(r, path)?).map_err(other)
    }

    pub fn put(&self, path: &str, data: &[u8]) -> Res<Value> {
        let r = self.http.put(self.url(path)).header("content-type", "application/octet-stream").send(data);
        CABLE.out.fetch_add(data.len() as u64, Ordering::Relaxed);
        serde_json::from_slice(&Self::read(r, path)?).map_err(other)
    }
}

/// Connections lent to the headset for its downloads (GET /tunnel): it says "host:port\n", we connect there, answer "OK\n" and
/// carry the bytes. Outgoing connections only, so the PC's firewall asks nothing. They end when this is dropped.
pub struct Tunnels(Arc<Mutex<Option<Waiting>>>);

/// The tunnels that wait for the headset, to be closed at the end. None: it is over.
type Waiting = HashMap<u64, TcpStream>;

impl Tunnels {
    pub fn lend(agent: &Agent, n: usize) -> Tunnels {
        let waiting = Arc::new(Mutex::new(Some(Waiting::new())));
        for _ in 0..n {
            let (waiting, address) = (waiting.clone(), agent.address);
            std::thread::spawn(move || {
                while waiting.lock().unwrap().is_some() {
                    if tunnel(address, &waiting).is_err() {
                        std::thread::sleep(Duration::from_secs(1));
                    }
                }
            });
        }
        Tunnels(waiting)
    }
}

impl Drop for Tunnels {
    fn drop(&mut self) {
        for (_, s) in self.0.lock().unwrap().take().into_iter().flatten() {
            let _ = s.shutdown(Shutdown::Both);
        }
    }
}

fn line(s: &mut TcpStream) -> io::Result<String> {
    let (mut out, mut b) = (Vec::new(), [0u8; 1]);
    loop {
        match s.read(&mut b) {
            Ok(0) => return Err(io::ErrorKind::UnexpectedEof.into()),
            Ok(_) if b[0] == b'\n' => return String::from_utf8(out).map_err(|_| io::ErrorKind::InvalidData.into()),
            Ok(_) if out.len() < 4096 => out.push(b[0]),
            Ok(_) => return Err(io::ErrorKind::InvalidData.into()),
            Err(e) => return Err(e),
        }
    }
}

fn tunnel(address: SocketAddr, waiting: &Mutex<Option<Waiting>>) -> io::Result<()> {
    static LAST: AtomicU64 = AtomicU64::new(0);
    let mut s = TcpStream::connect_timeout(&address, Duration::from_secs(10))?;
    s.set_nodelay(true)?;
    // It waits here until the headset needs it, without a time limit: Windows may lose what arrives as a read times out. The end of
    // the work closes it.
    let me = LAST.fetch_add(1, Ordering::Relaxed);
    match waiting.lock().unwrap().as_mut() {
        Some(w) => w.insert(me, s.try_clone()?),
        None => return Ok(()),
    };
    let target = asked(&mut s);
    if let Some(w) = waiting.lock().unwrap().as_mut() {
        w.remove(&me);
    }
    let target = target?;
    let addresses = target.trim().to_socket_addrs().map(|a| a.collect::<Vec<_>>()).unwrap_or_default();
    let Some(t) = addresses.iter().find_map(|a| TcpStream::connect_timeout(a, Duration::from_secs(15)).ok()) else {
        return s.write_all(b"NO\n");
    };
    let _ = t.set_nodelay(true);
    s.write_all(b"OK\n")?;
    let (s2, t2) = (s.try_clone()?, t.try_clone()?);
    std::thread::spawn(move || pump(s2, t2, &CABLE.back));
    std::thread::spawn(move || pump(t, s, &CABLE.out));
    Ok(())
}

/// Offers the connection to the headset; what it wants to be connected to, once it wants something.
fn asked(s: &mut TcpStream) -> io::Result<String> {
    s.write_all(b"GET /tunnel HTTP/1.1\r\nHost: headset\r\nUpgrade: q1tunnel\r\nConnection: Upgrade\r\n\r\n")?;
    if !line(s)?.contains(" 101 ") {
        return Err(io::ErrorKind::ConnectionRefused.into());
    }
    while line(s)? != "\r" {}
    line(s)
}

fn pump(mut from: TcpStream, mut to: TcpStream, count: &AtomicU64) {
    let mut b = vec![0u8; 1 << 16];
    while let Ok(n @ 1..) = from.read(&mut b) {
        if to.write_all(&b[..n]).is_err() {
            break;
        }
        count.fetch_add(n as u64, Ordering::Relaxed);
    }
    let _ = to.shutdown(Shutdown::Write);
}

/// An installer for the tests: `answer(method and path, body)` gives the status and the body.
#[cfg(test)]
pub fn fake(mut answer: impl FnMut(&str, &[u8]) -> (u16, Vec<u8>) + Send + 'static) -> Agent {
    let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
    let agent = Agent::at(l.local_addr().unwrap());
    std::thread::spawn(move || {
        for mut c in l.incoming().flatten() {
            let (mut b, mut one) = (Vec::new(), [0; 4096]);
            while let Ok(n @ 1..) = c.read(&mut one) {
                b.extend_from_slice(&one[..n]);
                let Some(at) = b.windows(4).position(|w| w == b"\r\n\r\n") else { continue };
                let head = String::from_utf8_lossy(&b[..at]).to_lowercase();
                let len = head.lines().find_map(|l| l.strip_prefix("content-length:")?.trim().parse().ok()).unwrap_or(0);
                if b.len() - at - 4 >= len {
                    let first = String::from_utf8_lossy(&b[..at]).into_owned();
                    let (code, said) = answer(&first.split_whitespace().take(2).collect::<Vec<_>>().join(" "), &b[at + 4..]);
                    if code == 0 {
                        break; // nobody is there
                    }
                    let _ = write!(c, "HTTP/1.1 {code} x\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", said.len());
                    let _ = c.write_all(&said);
                    break;
                }
            }
        }
    });
    agent
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Instant;

    #[test]
    fn a_headset_that_takes_nothing_any_more_ends_the_request() {
        let l = std::net::TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let agent = Agent::sending(l.local_addr().unwrap(), Duration::from_secs(1));
        let (tx, rx) = std::sync::mpsc::channel();
        std::thread::spawn(move || {
            let start = Instant::now();
            let _ = tx.send((agent.put("/chunk", &vec![0; 64 << 20]).is_err(), start.elapsed()));
        });
        let _open = l.accept().unwrap(); // and never read
        let (failed, after) = rx.recv_timeout(Duration::from_secs(20)).expect("it still waits");
        assert!(failed && after < Duration::from_secs(15), "{after:?}");
    }
}
