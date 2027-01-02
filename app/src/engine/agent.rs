//! The installer on the headset (installer/agent.py, in the micro Linux) and the way out to the internet the app lends it.
use super::{Fault, Res, other};
use serde_json::Value;
use std::collections::HashMap;
use std::io::{self, Read, Write};
use std::net::{Shutdown, SocketAddr, TcpStream, ToSocketAddrs};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

const PORT: u16 = 8077;

/// Bytes that went through the cable, counted where they pass: the headset's downloads, the images, the backup.
#[derive(Default)]
pub struct Meter {
    pub out: AtomicU64,
    pub back: AtomicU64,
}

pub static CABLE: Meter = Meter { out: AtomicU64::new(0), back: AtomicU64::new(0) };

/// Asked for each connection: the way there changes with this PC's networks.
fn address() -> SocketAddr {
    #[cfg(test)]
    if true {
        return super::fake::address();
    }
    super::cable::way(PORT)
}

pub fn answers() -> bool {
    #[cfg(test)]
    if true {
        return super::fake::installer().is_some();
    }
    super::headset::open(PORT)
}

#[derive(Clone)]
pub struct Agent {
    /// None: the headset's, on the cable.
    address: Option<SocketAddr>,
    http: ureq::Agent,
    /// The serial number of the headset that is meant, "" for any. They all have the same address.
    who: String,
}

/// The longest that a request's body may take, 4 MB at most: a headset that hangs in the middle of a restore closes nothing.
const SEND: Duration = Duration::from_secs(60);

impl Default for Agent {
    fn default() -> Self {
        Agent::sending(None, SEND)
    }
}

impl Agent {
    pub fn at(address: SocketAddr) -> Agent {
        Agent::sending(Some(address), SEND)
    }

    fn sending(address: Option<SocketAddr>, send: Duration) -> Agent {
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

    pub fn address(&self) -> SocketAddr {
        self.address.unwrap_or_else(address)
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
        format!("http://{}{path}", self.address())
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
pub struct Tunnels(Arc<Lent>);

/// Both ends of every tunnel, those that wait for the headset and those at work, to be closed at the end. None: it is over.
#[derive(Default)]
struct Lent(Mutex<Option<HashMap<u64, Arc<TcpStream>>>>);

impl Lent {
    /// Keeps it until what comes back is dropped. An error once it is over.
    fn keep(self: &Arc<Self>, s: TcpStream) -> io::Result<Kept> {
        static LAST: AtomicU64 = AtomicU64::new(0);
        let (me, s) = (LAST.fetch_add(1, Ordering::Relaxed), Arc::new(s));
        match self.0.lock().unwrap().as_mut() {
            Some(all) => all.insert(me, s.clone()),
            None => return Err(io::ErrorKind::Interrupted.into()),
        };
        Ok(Kept(self.clone(), me, s))
    }

    fn over(&self) -> bool {
        self.0.lock().unwrap().is_none()
    }
}

/// One end of a tunnel: one file for the system, however many threads use it. macOS lets an app have 256 of them (sys::more_files).
struct Kept(Arc<Lent>, u64, Arc<TcpStream>);

/// Both ways, for whoever waits on it in another thread too: on Windows that one waits on until its own call is cancelled.
pub(super) fn close(s: &TcpStream) {
    let _ = s.shutdown(Shutdown::Both);
    #[cfg(windows)]
    unsafe {
        use std::os::windows::io::AsRawSocket;
        windows_sys::Win32::System::IO::CancelIoEx(s.as_raw_socket() as _, std::ptr::null());
    }
}

impl Drop for Kept {
    fn drop(&mut self) {
        close(&self.2);
        if let Some(all) = self.0.0.lock().unwrap().as_mut() {
            all.remove(&self.1);
        }
    }
}

impl Tunnels {
    pub fn lend(agent: &Agent, n: usize) -> Tunnels {
        let lent = Arc::new(Lent(Mutex::new(Some(HashMap::new()))));
        for _ in 0..n {
            let (lent, agent) = (lent.clone(), agent.clone());
            std::thread::spawn(move || {
                let mut said = String::new();
                while !lent.over() {
                    match offer(agent.address(), &lent) {
                        // the connection to the server is made beside: it can take long, and the headset may want the next tunnel meanwhile
                        Ok((s, target)) => {
                            let lent = lent.clone();
                            let carrying = std::thread::Builder::new().spawn(move || carry(s, &target, &lent));
                            said = carrying.err().map(|e| e.to_string()).unwrap_or_default();
                        }
                        Err(e) => {
                            // (said once: a report that only had the headset's side of it, "No tunnel from the PC", told nothing, 2026-12-27)
                            if !lent.over() && e.to_string() != said {
                                said = e.to_string();
                                crate::logs::line(&format!("no tunnel to the headset: {said}"));
                            }
                            std::thread::sleep(Duration::from_secs(1));
                        }
                    }
                }
            });
        }
        Tunnels(lent)
    }

    #[cfg(test)]
    fn open(&self) -> usize {
        self.0.0.lock().unwrap().as_ref().map_or(0, HashMap::len)
    }
}

impl Drop for Tunnels {
    fn drop(&mut self) {
        for (_, s) in self.0.0.lock().unwrap().take().into_iter().flatten() {
            close(&s);
        }
    }
}

fn line(mut s: &TcpStream) -> io::Result<String> {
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

/// Offers one connection to the headset; where it wants it to lead, once it wants something. It waits for that without a time limit: Windows
/// may lose what arrives as a read times out. The end of the work closes it.
fn offer(address: SocketAddr, lent: &Arc<Lent>) -> io::Result<(Kept, String)> {
    let s = TcpStream::connect_timeout(&address, Duration::from_secs(10))?;
    s.set_nodelay(true)?;
    let s = lent.keep(s)?;
    (&*s.2).write_all(b"GET /tunnel HTTP/1.1\r\nHost: headset\r\nUpgrade: q1tunnel\r\nConnection: Upgrade\r\n\r\n")?;
    if !line(&s.2)?.contains(" 101 ") {
        return Err(io::ErrorKind::ConnectionRefused.into());
    }
    while line(&s.2)? != "\r" {}
    let target = line(&s.2)?;
    Ok((s, target))
}

/// To the server and back, until one of the two ends it.
fn carry(s: Kept, target: &str, lent: &Arc<Lent>) {
    let (t, why) = match reach(target.trim()).and_then(|t| lent.keep(t)) {
        Ok(t) => (Some(t), String::new()),
        Err(e) => (None, e.to_string()),
    };
    let Some(t) = t else {
        if !lent.over() {
            crate::logs::line(&format!("{}: {why}", target.trim()));
        }
        let _ = (&*s.2).write_all(b"NO\n");
        return;
    };
    let _ = t.2.set_nodelay(true);
    if (&*s.2).write_all(b"OK\n").is_err() {
        return;
    }
    let (s2, t2) = (s.2.clone(), t.2.clone());
    let up = std::thread::Builder::new().spawn(move || {
        pump(&s2, &t2, &CABLE.out);
        // the headset closes both ways at once: nobody is left to hear the server, which may keep its side open for minutes
        close(&t2);
    });
    if up.is_ok() {
        pump(&t.2, &s.2, &CABLE.back);
        let _ = s.2.shutdown(Shutdown::Write); // (what was sent still arrives; the headset then closes its side)
        let _ = up.map(|u| u.join());
    }
}

/// The first of the server's addresses that answers.
fn reach(target: &str) -> io::Result<TcpStream> {
    first_of(target.to_socket_addrs()?.collect(), |a| TcpStream::connect_timeout(&a, ANSWERS))
}

/// The headset gives a download up after 20 s without a byte (installer/q1net.py, SILENCE): what does not answer is known before that.
const ANSWERS: Duration = Duration::from_secs(12);
/// How long an address has for itself before the next one is asked too.
const NEXT: Duration = Duration::from_millis(300);

/// One address after the other, IPv6 and IPv4 in turn, without waiting for the one before to give up; the first that answers is taken. They were
/// asked one by one, 15 s each: on a network whose IPv6 leads nowhere, Valve's server (two IPv6 addresses before its IPv4 ones) was never
/// reached before the headset gave up, and GitHub, which has none, was (issue #301, 2026-12-30).
fn first_of<T: Send + 'static>(addresses: Vec<SocketAddr>, connect: impl Fn(SocketAddr) -> io::Result<T> + Clone + Send + 'static) -> io::Result<T> {
    let (six, four): (Vec<_>, Vec<_>) = addresses.into_iter().partition(SocketAddr::is_ipv6);
    let (mut six, mut four) = (six.into_iter(), four.into_iter());
    let mut turns = std::iter::from_fn(move || Some([six.next(), four.next()])).take_while(|t| t.iter().any(Option::is_some)).flatten().flatten().peekable();
    let (tell, told) = std::sync::mpsc::channel();
    let end = Instant::now() + ANSWERS;
    let (mut asked, mut why) = (0, io::Error::from(io::ErrorKind::NotFound));
    loop {
        if let Some(a) = turns.next() {
            let (tell, connect) = (tell.clone(), connect.clone());
            std::thread::Builder::new().spawn(move || tell.send(connect(a)))?;
            asked += 1;
        }
        if asked == 0 {
            return Err(why);
        }
        let left = end.saturating_duration_since(Instant::now());
        match told.recv_timeout(if turns.peek().is_some() { left.min(NEXT) } else { left }) {
            Ok(Ok(t)) => return Ok(t),
            Ok(Err(e)) => (asked, why) = (asked - 1, e),
            Err(_) if left.is_zero() || turns.peek().is_none() => return Err(io::ErrorKind::TimedOut.into()),
            Err(_) => {}
        }
    }
}

fn pump(mut from: &TcpStream, mut to: &TcpStream, count: &AtomicU64) {
    let mut b = vec![0u8; 1 << 16];
    while let Ok(n @ 1..) = from.read(&mut b) {
        if to.write_all(&b[..n]).is_err() {
            break;
        }
        count.fetch_add(n as u64, Ordering::Relaxed);
    }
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

    #[test]
    fn a_headset_that_takes_nothing_any_more_ends_the_request() {
        let l = std::net::TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let agent = Agent::sending(Some(l.local_addr().unwrap()), Duration::from_secs(1));
        let (tx, rx) = std::sync::mpsc::channel();
        std::thread::spawn(move || {
            let start = Instant::now();
            let _ = tx.send((agent.put("/chunk", &vec![0; 64 << 20]).is_err(), start.elapsed()));
        });
        let _open = l.accept().unwrap(); // and never read
        let (failed, after) = rx.recv_timeout(Duration::from_secs(20)).expect("it still waits");
        assert!(failed && after < Duration::from_secs(15), "{after:?}");
    }

    /// A headset that takes tunnels and a server that never closes anything.
    fn cable() -> (Tunnels, std::sync::mpsc::Receiver<TcpStream>, String) {
        let far = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let to = format!("{}\n", far.local_addr().unwrap());
        std::thread::spawn(move || {
            let mut open = Vec::new();
            for mut c in far.incoming().flatten() {
                let _ = c.write_all(b"hello");
                open.push(c);
            }
        });
        let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let agent = Agent::at(l.local_addr().unwrap());
        let (tx, rx) = std::sync::mpsc::channel();
        std::thread::spawn(move || {
            for mut c in l.incoming().flatten() {
                while line(&c).is_ok_and(|l| l != "\r") {}
                let _ = c.write_all(b"HTTP/1.1 101 x\r\n\r\n");
                let _ = tx.send(c);
            }
        });
        (Tunnels::lend(&agent, 4), rx, to)
    }

    fn take(rx: &std::sync::mpsc::Receiver<TcpStream>, to: &str) -> TcpStream {
        let mut c = rx.recv_timeout(Duration::from_secs(20)).expect("no tunnel from the PC");
        c.write_all(to.as_bytes()).unwrap();
        c.set_read_timeout(Some(Duration::from_secs(20))).unwrap();
        c
    }

    fn until(what: &str, mut done: impl FnMut() -> bool) {
        let start = Instant::now();
        while !done() {
            assert!(start.elapsed() < Duration::from_secs(20), "{what}");
            std::thread::sleep(Duration::from_millis(20));
        }
    }

    #[test]
    fn a_download_that_ended_leaves_nothing_open() {
        let (tunnels, rx, to) = cable();
        for _ in 0..30 {
            let mut c = take(&rx, &to);
            let mut b = [0; 8];
            c.read_exact(&mut b).unwrap();
            assert_eq!(&b, b"OK\nhello");
        } // (the headset closed it; the server did not)
        until("tunnels stay open", || tunnels.open() <= 4);
    }

    #[test]
    fn the_end_of_the_work_closes_the_tunnels_in_use_too() {
        let (tunnels, rx, to) = cable();
        let mut c = take(&rx, &to);
        let mut b = [0; 8];
        c.read_exact(&mut b).unwrap();
        drop(tunnels);
        let e = c.read(&mut b);
        assert!(!matches!(&e, Ok(1..)) && !e.is_err_and(|e| matches!(e.kind(), io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut)), "still open");
    }

    /// Issue #301: a network whose IPv6 leads nowhere, and a server with two IPv6 addresses before its IPv4 one.
    #[test]
    fn addresses_that_never_answer_do_not_keep_the_others_waiting() {
        let six = |n: u16| SocketAddr::from(([0x2001, 0xdb8, 0, 0, 0, 0, 0, n], 443));
        let four = SocketAddr::from(([192, 0, 2, 1], 443));
        let answers = move |a: SocketAddr| {
            if a.is_ipv6() {
                std::thread::sleep(Duration::from_secs(5));
                return Err(io::ErrorKind::TimedOut.into());
            }
            Ok(a)
        };
        let start = Instant::now();
        assert_eq!(first_of(vec![six(1), six(2), four], answers).unwrap(), four);
        assert!(start.elapsed() < Duration::from_secs(2));
        // one that is refused at once is followed at once, and the last one's reason is said
        assert_eq!(first_of(vec![six(1), four], |a| if a.is_ipv6() { Err(io::ErrorKind::ConnectionRefused.into()) } else { Ok(a) }).unwrap(), four);
        let refused = first_of(vec![six(1), four], |_| Err::<(), _>(io::ErrorKind::ConnectionRefused.into()));
        assert_eq!(refused.unwrap_err().kind(), io::ErrorKind::ConnectionRefused);
        assert_eq!(first_of(vec![], |_| Ok(())).unwrap_err().kind(), io::ErrorKind::NotFound);
    }

    #[test]
    fn a_server_that_is_not_there_is_said_and_the_next_tunnel_comes() {
        let (_tunnels, rx, to) = cable();
        let nobody = format!("{}\n", std::net::TcpListener::bind("127.0.0.1:0").unwrap().local_addr().unwrap());
        for _ in 0..3 {
            let mut b = [0; 3];
            take(&rx, &nobody).read_exact(&mut b).unwrap();
            assert_eq!(&b, b"NO\n");
        }
        let mut b = [0; 3];
        take(&rx, &to).read_exact(&mut b).unwrap();
        assert_eq!(&b, b"OK\n");
    }
}
