//! The listener, its limits and the public routes.
use crate::config::Config;
use crate::http::{self, DEADLINE, Request, Response};
use crate::limit::Limits;
use crate::report::{self, MAX_BYTES};
use crate::store::{Store, today};
use std::collections::HashMap;
use std::net::{IpAddr, SocketAddr, TcpListener, TcpStream};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};
use std::time::{Duration, Instant};

const MAX_CONNECTIONS: usize = 64;
/// Of one address that is not the proxy's.
const MAX_PER_PEER: usize = 8;
const SUMMARY_FOR: Duration = Duration::from_secs(60);

struct State {
    /// None once the server has stopped: the database is closed.
    store: Option<Store>,
    limits: Limits,
    reports: u64,
    day: i64,
    of_day: u32,
    counted: Instant,
    summary: Option<(Instant, Arc<String>)>,
}

/// A listening socket and who is on it.
pub(crate) struct Door {
    listener: TcpListener,
    open: Mutex<HashMap<IpAddr, usize>>,
}

impl Door {
    pub(crate) fn bind(address: IpAddr, port: u16) -> Result<Door, String> {
        let listener = TcpListener::bind((address, port)).map_err(|e| format!("{address}:{port}: {e}"))?;
        Ok(Door { listener, open: Mutex::new(HashMap::new()) })
    }

    pub(crate) fn address(&self) -> std::io::Result<SocketAddr> {
        self.listener.local_addr()
    }

    fn wake(&self) {
        if let Ok(mut a) = self.address() {
            if a.ip().is_unspecified() {
                a.set_ip(IpAddr::from([127, 0, 0, 1]));
            }
            let _ = TcpStream::connect_timeout(&a, Duration::from_secs(1));
        }
    }
}

pub struct Server {
    pub config: Config,
    pub dir: PathBuf,
    state: Mutex<State>,
    public: Arc<Door>,
    stopping: AtomicBool,
}

/// A thread that panicked has left nothing half done that matters: a count at most.
pub(crate) fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(std::sync::PoisonError::into_inner)
}

/// A connection's place among those open, given back however its thread ends.
struct Place(Arc<Server>, Arc<Door>, IpAddr);

impl Drop for Place {
    fn drop(&mut self) {
        let mut open = lock(&self.1.open);
        if let Some(n) = open.get_mut(&self.2) {
            *n -= 1;
            if *n == 0 {
                open.remove(&self.2);
            }
        }
    }
}

type Answer = fn(&Server, &Request, &mut TcpStream, IpAddr, Instant) -> Option<Response>;

impl Server {
    pub fn bind(config: Config, dir: PathBuf) -> Result<Arc<Server>, String> {
        std::fs::create_dir_all(dir.join("data")).map_err(|e| format!("data: {e}"))?;
        let store = Store::open(&dir).map_err(|e| format!("reports.db: {e}"))?;
        let day = today();
        let (reports, of_day) = store.counts(day).map_err(|e| format!("reports.db: {e}"))?;
        let public = Door::bind(config.listen, config.port)?;
        let state = State {
            store: Some(store),
            limits: Limits::new(config.clone()),
            reports,
            day,
            of_day,
            counted: Instant::now(),
            summary: None,
        };
        Ok(Arc::new(Server { config, dir, state: Mutex::new(state), public: Arc::new(public), stopping: AtomicBool::new(false) }))
    }

    pub fn address(&self) -> std::io::Result<SocketAddr> {
        self.public.address()
    }

    pub fn stop(&self) {
        self.stopping.store(true, Ordering::SeqCst);
        self.public.wake();
    }

    /// Until `stop`: then the requests under way are given their time, and the database is closed.
    pub fn run(self: &Arc<Server>) {
        let public = &self.public;
        self.accept(public, Server::public_answer);
        let until = Instant::now() + DEADLINE;
        while !lock(&public.open).is_empty() && Instant::now() < until {
            std::thread::sleep(Duration::from_millis(20));
        }
        // waits for a write under way, then closes: SQLite folds its journal into the file
        lock(&self.state).store = None;
    }

    fn accept(self: &Arc<Server>, door: &Arc<Door>, answer: Answer) {
        for stream in door.listener.incoming() {
            if self.stopping.load(Ordering::SeqCst) {
                break;
            }
            let Ok(mut stream) = stream else {
                std::thread::sleep(Duration::from_millis(50));
                continue;
            };
            let Ok(peer) = stream.peer_addr().map(|a| a.ip().to_canonical()) else { continue };
            {
                let mut open = lock(&door.open);
                let all: usize = open.values().sum();
                let mine = open.get(&peer).copied().unwrap_or(0);
                if all >= MAX_CONNECTIONS || (mine >= MAX_PER_PEER && Some(peer) != self.config.trusted_proxy) {
                    continue; // closed at once
                }
                *open.entry(peer).or_insert(0) += 1;
            }
            let place = Place(self.clone(), door.clone(), peer);
            // (without a thread the closure is dropped, and the place with it)
            let _ = std::thread::Builder::new().stack_size(1 << 20).spawn(move || {
                let server = &place.0;
                let served = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                    let until = Instant::now() + DEADLINE;
                    let response = match http::read(&mut stream, until) {
                        Ok(request) => answer(server, &request, &mut stream, peer, until),
                        Err(response) => response,
                    };
                    if let Some(response) = response {
                        // (the time of a slow password check is not the sender's)
                        http::write(&mut stream, &response, until.max(Instant::now() + Duration::from_secs(2)));
                    }
                }));
                if served.is_err() {
                    crate::log(&server.dir, "a request's thread panicked");
                }
            });
        }
    }

    /// The sender: the connection's address, or what the proxy wrote in its header.
    fn client(&self, request: &Request, peer: IpAddr) -> IpAddr {
        if Some(peer) != self.config.trusted_proxy {
            return peer;
        }
        // Without one, the proxy's own address: everybody shares one share, which is the strict side.
        request
            .header(&self.config.client_header)
            .and_then(|v| v.rsplit(',').next())
            .and_then(|v| v.trim().parse().ok())
            .unwrap_or(peer)
    }

    fn public_answer(&self, request: &Request, stream: &mut TcpStream, peer: IpAddr, until: Instant) -> Option<Response> {
        let client = self.client(request, peer);
        let now = Instant::now();
        let status = |s| Some(Response::new(s));
        match (request.method.as_str(), request.path.as_str()) {
            ("GET", "/v1/summary") => {
                if request.length != 0 {
                    status(400)
                } else if !lock(&self.state).limits.get(client, now) {
                    status(429)
                } else {
                    Some(self.summary(now))
                }
            }
            ("POST", path @ ("/v1/report" | "/v1/forget")) => {
                let allowed = {
                    let limits = &mut lock(&self.state).limits;
                    if path == "/v1/report" { limits.post(client, now) } else { limits.forget(client, now) }
                };
                if !allowed {
                    return status(429);
                }
                if !request.is("application/json") || !request.has_length {
                    return status(400);
                }
                if request.length > MAX_BYTES {
                    return status(413);
                }
                let body = request.body(stream, until)?;
                status(if path == "/v1/report" { self.take(client, &body, now) } else { self.forget(&body) })
            }
            (_, "/v1/summary" | "/v1/report" | "/v1/forget") => status(405),
            _ => status(404),
        }
    }

    fn take(&self, client: IpAddr, body: &[u8], now: Instant) -> u16 {
        let Some(report) = report::parse(body) else { return 400 };
        let state = &mut *lock(&self.state);
        if !state.limits.report(client, &report.package, now) {
            return 429;
        }
        let Some(store) = &state.store else { return 503 };
        let day = today();
        // counted again now and then: the owner's commands delete beside us
        if day != state.day || now.duration_since(state.counted) > SUMMARY_FOR {
            if let Ok((reports, of_day)) = store.counts(day) {
                (state.reports, state.of_day, state.day, state.counted) = (reports, of_day, day, now);
            }
        }
        if state.reports >= self.config.max_reports || state.of_day >= self.config.posts_per_day {
            return 503;
        }
        match store.add(&report, day) {
            Ok(()) => {
                state.reports += 1;
                state.of_day += 1;
                204
            }
            Err(e) => {
                crate::log(&self.dir, &format!("a report could not be written: {e}"));
                503
            }
        }
    }

    fn forget(&self, body: &[u8]) -> u16 {
        let Some(headset) = report::parse_forget(body) else { return 400 };
        match self.with_store(|s| s.delete_headset(&crate::digest(&headset))) {
            Some(Ok(_)) => 204,
            _ => 503,
        }
    }

    /// None: the server has stopped.
    pub(crate) fn with_store<T>(&self, f: impl FnOnce(&Store) -> T) -> Option<T> {
        lock(&self.state).store.as_ref().map(f)
    }

    fn summary(&self, now: Instant) -> Response {
        let ok = |text: &str| {
            let mut r = Response::new(200).with("Content-Type", "application/json").with("Cache-Control", "max-age=3600");
            r.body = text.as_bytes().to_vec();
            r
        };
        let state = &mut *lock(&self.state);
        if let Some((made, text)) = &state.summary
            && now.duration_since(*made) < SUMMARY_FOR
        {
            return ok(text);
        }
        match state.store.as_ref().map(|s| s.summary(self.config.min_headsets)) {
            Some(Ok(text)) => {
                let response = ok(&text);
                state.summary = Some((now, Arc::new(text)));
                response
            }
            Some(Err(e)) => {
                crate::log(&self.dir, &format!("no summary: {e}"));
                Response::new(503)
            }
            None => Response::new(503),
        }
    }
}
