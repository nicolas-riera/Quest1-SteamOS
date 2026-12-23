//! A folder of this PC as an address, for the headset to take a version built here from (web::pack): read only, the files that were
//! named and no other, to this PC alone. The headset comes through the app's own connections (agent.rs, headset.rs).
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::net::{Ipv4Addr, TcpListener, TcpStream};
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Duration;

/// The port that is taken when it is free: an app that starts again in the middle of an installation is found at the same place.
const PORT: u16 = 8123;

/// It ends when this is dropped.
pub struct Server {
    pub port: u16,
    over: Arc<AtomicBool>,
}

impl Server {
    pub fn start(dir: &Path, names: Vec<String>) -> io::Result<Server> {
        let l = TcpListener::bind((Ipv4Addr::LOCALHOST, PORT)).or_else(|_| TcpListener::bind((Ipv4Addr::LOCALHOST, 0)))?;
        let port = l.local_addr()?.port();
        let over = Arc::new(AtomicBool::new(false));
        let (dir, names, ended) = (dir.to_path_buf(), Arc::new(names), over.clone());
        std::thread::spawn(move || {
            for c in l.incoming() {
                if ended.load(Ordering::Relaxed) {
                    return;
                }
                let (Ok(c), dir, names) = (c, dir.clone(), names.clone()) else { continue };
                std::thread::spawn(move || {
                    let _ = answer(c, &dir, &names);
                });
            }
        });
        Ok(Server { port, over })
    }

    pub fn base(&self) -> String {
        format!("http://127.0.0.1:{}/", self.port)
    }
}

impl Drop for Server {
    fn drop(&mut self) {
        self.over.store(true, Ordering::Relaxed);
        let _ = TcpStream::connect((Ipv4Addr::LOCALHOST, self.port)); // (it waits for the next one)
    }
}

fn answer(mut c: TcpStream, dir: &Path, names: &[String]) -> io::Result<()> {
    c.set_read_timeout(Some(Duration::from_secs(20)))?;
    c.set_write_timeout(Some(Duration::from_secs(120)))?;
    let (mut head, mut b) = (Vec::new(), [0u8; 1024]);
    while !head.windows(4).any(|w| w == b"\r\n\r\n") {
        match c.read(&mut b)? {
            0 => return Ok(()),
            n if head.len() < 16 << 10 => head.extend_from_slice(&b[..n]),
            _ => return Ok(()),
        }
    }
    let head = String::from_utf8_lossy(&head).into_owned();
    let mut words = head.split_whitespace();
    let (method, path) = (words.next().unwrap_or(""), words.next().unwrap_or(""));
    let name = path.trim_start_matches('/');
    // one of the names, as it is: nothing is made of what was asked
    let file: Option<PathBuf> = names.iter().find(|n| *n == name).map(|n| dir.join(n));
    let Some(mut f) = file.filter(|_| method == "GET" || method == "HEAD").and_then(|p| std::fs::File::open(p).ok()) else {
        return c.write_all(b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    };
    let size = f.metadata()?.len();
    match from(&head) {
        Some(n) if n >= size => {
            return c.write_all(format!("HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */{size}\r\nContent-Length: 0\r\nConnection: close\r\n\r\n").as_bytes());
        }
        Some(n) => {
            f.seek(SeekFrom::Start(n))?;
            let part = format!("HTTP/1.1 206 Partial Content\r\nContent-Range: bytes {n}-{}/{size}\r\nContent-Length: {}", size - 1, size - n);
            c.write_all(part.as_bytes())?;
        }
        None => c.write_all(format!("HTTP/1.1 200 OK\r\nContent-Length: {size}").as_bytes())?,
    }
    c.write_all(b"\r\nAccept-Ranges: bytes\r\nContent-Type: application/octet-stream\r\nConnection: close\r\n\r\n")?;
    if method == "GET" {
        io::copy(&mut f, &mut c)?;
    }
    Ok(())
}

/// Where a download that was cut goes on ("Range: bytes=N-"), the only range the installer asks for (installer/q1net.py).
fn from(head: &str) -> Option<u64> {
    let l = head.lines().find(|l| l.to_ascii_lowercase().starts_with("range:"))?;
    l.split_once("bytes=")?.1.trim().strip_suffix('-')?.parse().ok()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn ask(port: u16, request: &str) -> String {
        let mut c = TcpStream::connect((Ipv4Addr::LOCALHOST, port)).unwrap();
        c.write_all(format!("{request}\r\n\r\n").as_bytes()).unwrap();
        let mut s = String::new();
        c.read_to_string(&mut s).unwrap();
        s
    }

    #[test]
    fn the_named_files_and_no_other() {
        let d = std::env::temp_dir().join(format!("q1-serve-{}", std::process::id()));
        std::fs::create_dir_all(&d).unwrap();
        std::fs::write(d.join("manifest.json"), "0123456789").unwrap();
        std::fs::write(d.join("secret"), "x").unwrap();
        let s = Server::start(&d, vec!["manifest.json".into(), "gone".into()]).unwrap();
        let whole = ask(s.port, "GET /manifest.json HTTP/1.1");
        assert!(whole.starts_with("HTTP/1.1 200") && whole.ends_with("\r\n\r\n0123456789"), "{whole}");
        let rest = ask(s.port, "GET /manifest.json HTTP/1.1\r\nRange: bytes=7-");
        assert!(rest.starts_with("HTTP/1.1 206") && rest.contains("bytes 7-9/10") && rest.ends_with("\r\n\r\n789"), "{rest}");
        assert!(ask(s.port, "GET /manifest.json HTTP/1.1\r\nrange: bytes=10-").starts_with("HTTP/1.1 416"));
        assert!(ask(s.port, "HEAD /manifest.json HTTP/1.1").ends_with("\r\n\r\n"));
        for p in ["/secret", "/gone", "/", "/../secret", "//manifest.json/..", "/manifest.json?x"] {
            assert!(ask(s.port, &format!("GET {p} HTTP/1.1")).starts_with("HTTP/1.1 404"), "{p}");
        }
        assert!(ask(s.port, "POST /manifest.json HTTP/1.1").starts_with("HTTP/1.1 404"));
        // a second one beside it takes another port
        let other = Server::start(&d, Vec::new()).unwrap();
        assert_ne!(other.port, s.port);
        drop((s, other));
        std::fs::remove_dir_all(d).unwrap();
    }
}
