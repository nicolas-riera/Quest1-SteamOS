//! HTTP/1.1, the little of it that is needed, on the standard library's sockets and `httparse`.
//! One request a connection and no chunked body: there is nothing two parsers could read differently.
use std::io::{Read, Write};
use std::net::{Shutdown, TcpStream};
use std::time::{Duration, Instant};

pub const MAX_HEAD: usize = 8192;
/// The whole of a request and of its answer: a sender that is slower is cut.
pub const DEADLINE: Duration = Duration::from_secs(5);

pub struct Request {
    pub method: String,
    /// Without what follows a `?`, which is `query`.
    pub path: String,
    pub query: String,
    /// Names in lower case, in their order.
    pub headers: Vec<(String, Vec<u8>)>,
    pub length: usize,
    /// Whether a Content-Length was given.
    pub has_length: bool,
    start: Vec<u8>,
}

impl Request {
    /// The last header of that name, as text.
    pub fn header(&self, name: &str) -> Option<&str> {
        let h = self.headers.iter().rev().find(|h| h.0.eq_ignore_ascii_case(name))?;
        std::str::from_utf8(&h.1).ok()
    }

    pub fn is(&self, content_type: &str) -> bool {
        self.header("content-type").is_some_and(|v| {
            v.eq_ignore_ascii_case(content_type) || v.eq_ignore_ascii_case(&format!("{content_type}; charset=utf-8"))
        })
    }

    /// The body, which the caller has found not too long.
    pub fn body(&self, stream: &mut TcpStream, until: Instant) -> Option<Vec<u8>> {
        let mut body = self.start[..self.start.len().min(self.length)].to_vec();
        let mut more = [0u8; 2048];
        while body.len() < self.length {
            let want = (self.length - body.len()).min(more.len());
            match read_by(stream, &mut more[..want], until)? {
                0 => return None,
                n => body.extend_from_slice(&more[..n]),
            }
        }
        Some(body)
    }
}

pub struct Response {
    pub status: u16,
    pub headers: Vec<(&'static str, String)>,
    pub body: Vec<u8>,
}

impl Response {
    pub fn new(status: u16) -> Response {
        Response { status, headers: Vec::new(), body: Vec::new() }
    }

    pub fn with(mut self, name: &'static str, value: impl Into<String>) -> Response {
        self.headers.push((name, value.into()));
        self
    }
}

/// The request's head. Err(Some): answer that; Err(None): the sender went away or was too slow.
pub fn read(stream: &mut TcpStream, until: Instant) -> Result<Request, Option<Response>> {
    let bad = || Some(Response::new(400));
    let mut buf = [0u8; MAX_HEAD];
    let mut have = 0;
    loop {
        if have == buf.len() {
            return Err(bad());
        }
        match read_by(stream, &mut buf[have..], until).ok_or(None)? {
            0 => return Err(None),
            n => have += n,
        }
        let mut headers = [httparse::EMPTY_HEADER; 48];
        let mut req = httparse::Request::new(&mut headers);
        let head = match req.parse(&buf[..have]) {
            Ok(httparse::Status::Complete(n)) => n,
            Ok(httparse::Status::Partial) => continue,
            Err(_) => return Err(bad()),
        };
        let (mut length, mut lengths) = (0usize, 0);
        for h in req.headers.iter() {
            if h.name.eq_ignore_ascii_case("transfer-encoding") {
                return Err(bad());
            }
            if h.name.eq_ignore_ascii_case("content-length") {
                lengths += 1;
                let digits = !h.value.is_empty() && h.value.len() <= 9 && h.value.iter().all(u8::is_ascii_digit);
                if !digits || lengths > 1 {
                    return Err(bad());
                }
                length = std::str::from_utf8(h.value).ok().and_then(|v| v.parse().ok()).ok_or_else(bad)?;
            }
        }
        let target = req.path.unwrap_or_default();
        let (path, query) = target.split_once('?').unwrap_or((target, ""));
        return Ok(Request {
            method: req.method.unwrap_or_default().into(),
            path: path.into(),
            query: query.into(),
            headers: req.headers.iter().map(|h| (h.name.to_ascii_lowercase(), h.value.to_vec())).collect(),
            length,
            has_length: lengths == 1,
            start: buf[head..have].to_vec(),
        });
    }
}

pub fn write(stream: &mut TcpStream, response: &Response, until: Instant) {
    let reason = match response.status {
        200 => "OK",
        204 => "No Content",
        303 => "See Other",
        400 => "Bad Request",
        401 => "Unauthorized",
        403 => "Forbidden",
        404 => "Not Found",
        405 => "Method Not Allowed",
        413 => "Content Too Large",
        429 => "Too Many Requests",
        _ => "Service Unavailable",
    };
    // same-origin, not no-referrer: with that one a browser sends the admin page's own forms with "Origin: null", and the
    // sign-in was refused (Edge, 2026-12-26)
    let mut head = format!(
        "HTTP/1.1 {} {reason}\r\nContent-Length: {}\r\nConnection: close\r\nX-Content-Type-Options: nosniff\r\n\
         X-Frame-Options: DENY\r\nReferrer-Policy: same-origin\r\n",
        response.status,
        response.body.len()
    );
    let has = |name: &str| response.headers.iter().any(|h| h.0 == name);
    if !has("Cache-Control") {
        head += "Cache-Control: no-store\r\n";
    }
    if !has("Content-Security-Policy") {
        head += "Content-Security-Policy: default-src 'none'; frame-ancestors 'none'\r\n";
    }
    for (name, value) in &response.headers {
        head += &format!("{name}: {value}\r\n");
    }
    head += "\r\n";
    if write_by(stream, head.as_bytes(), until) && write_by(stream, &response.body, until) {
        // What was not read is read and thrown away: closing on it would reset the connection, and the answer with it.
        let _ = stream.shutdown(Shutdown::Write);
        let until = until.min(Instant::now() + Duration::from_millis(500));
        let mut sink = [0u8; 4096];
        for _ in 0..8 {
            if !matches!(read_by(stream, &mut sink, until), Some(n) if n > 0) {
                break;
            }
        }
    }
}

fn left(until: Instant) -> Option<Duration> {
    until.checked_duration_since(Instant::now()).filter(|d| *d >= Duration::from_millis(1))
}

fn read_by(stream: &mut TcpStream, buf: &mut [u8], until: Instant) -> Option<usize> {
    stream.set_read_timeout(Some(left(until)?)).ok()?;
    stream.read(buf).ok()
}

fn write_by(stream: &mut TcpStream, mut data: &[u8], until: Instant) -> bool {
    while !data.is_empty() {
        let Some(time) = left(until) else { return false };
        if stream.set_write_timeout(Some(time)).is_err() {
            return false;
        }
        match stream.write(&data[..data.len().min(16 << 10)]) {
            Ok(n) if n > 0 => data = &data[n..],
            _ => return false,
        }
    }
    true
}
