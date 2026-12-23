//! The app replaces itself by a newer one.
use crate::engine::web::{self, Release};
use crate::engine::{Res, Stop, other};
use std::path::{Path, PathBuf};

/// The program that runs: an AppImage runs from a mounted copy of itself, and tells where it really is.
fn program() -> std::io::Result<PathBuf> {
    match std::env::var_os("APPIMAGE") {
        Some(p) => Ok(p.into()),
        None => std::env::current_exe(),
    }
}

/// What a new version takes the place of: that program, or on macOS the whole bundle around it.
fn own() -> std::io::Result<PathBuf> {
    let p = program()?;
    #[cfg(target_os = "macos")]
    let p = bundle_of(&p).unwrap_or(p);
    Ok(p)
}

/// X.app of X.app/Contents/MacOS/program.
#[cfg(any(target_os = "macos", test))]
fn bundle_of(program: &Path) -> Option<PathBuf> {
    program.ancestors().nth(3).filter(|p| p.extension().is_some_and(|e| e == "app")).map(Path::to_path_buf)
}

/// Fetches the release's app beside this one and takes its place. The old one stays as .old until the next start: Windows does not
/// let a running program go.
pub fn replace(r: &Release, told: impl Fn(u64, u64)) -> Res<()> {
    replace_at(&own()?, r, told)
}

fn replace_at(me: &Path, r: &Release, told: impl Fn(u64, u64)) -> Res<()> {
    let (url, size, sum) = r.app.clone().ok_or_else(|| other("no app in this release"))?;
    let new = me.with_extension("new");
    web::download(&url, &new, &sum, &Stop::default(), |d| told(d, size))?;
    // (macOS: what came is a disk image with the bundle in it)
    #[cfg(target_os = "macos")]
    if me.is_dir() {
        return Ok(crate::sys::install_bundle(&new, me)?);
    }
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        std::fs::set_permissions(&new, std::fs::Permissions::from_mode(0o755))?;
    }
    let old = me.with_extension("old");
    let _ = std::fs::remove_file(&old);
    std::fs::rename(me, &old)?;
    if let Err(e) = std::fs::rename(&new, me) {
        let _ = std::fs::rename(&old, me);
        return Err(e.into());
    }
    Ok(())
}

/// The window's process ends with this status when a new version is in place: the one that watches it starts that one (main.rs).
pub const RESTART: u8 = 77;
/// Set by the window when it ends for that.
pub static AGAIN: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

pub fn restart() {
    if let Ok(me) = program() {
        let _ = std::process::Command::new(me).args(std::env::args_os().skip(1).filter(|a| a != crate::WINDOW)).spawn();
    }
}

/// What the last update left.
pub fn clean() {
    if let Ok(me) = own() {
        let old = me.with_extension("old");
        // a bundle is a folder: only where it was one that got replaced
        if cfg!(target_os = "macos") && me.is_dir() {
            let _ = std::fs::remove_dir_all(old);
        } else {
            let _ = std::fs::remove_file(old);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use sha2::{Digest, Sha256};
    use std::io::{Read, Write};

    /// A server that gives `body` to whoever asks, as long as the test runs.
    fn serve(body: &'static [u8]) -> String {
        let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let url = format!("http://{}/app", l.local_addr().unwrap());
        std::thread::spawn(move || {
            for c in l.incoming().flatten() {
                let mut c = c;
                let _ = c.read(&mut [0; 4096]);
                let _ = write!(c, "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", body.len());
                let _ = c.write_all(body);
            }
        });
        url
    }

    #[test]
    fn a_bundle_is_replaced_whole() {
        let app = Path::new("/Applications/Quest1-SteamOS.app");
        assert_eq!(bundle_of(&app.join("Contents/MacOS/quest1-steamos")).as_deref(), Some(app));
        assert_eq!(bundle_of(Path::new("/opt/build/target/debug/quest1-steamos")), None);
    }

    #[test]
    fn the_new_one_takes_the_place_only_when_it_is_whole() {
        let d = std::env::temp_dir().join(format!("q1app-test-update-{}", std::process::id()));
        std::fs::create_dir_all(&d).unwrap();
        let me = d.join("app.exe");
        std::fs::write(&me, "old").unwrap();
        let url = serve(b"new version");
        let of = |sum: &str| Release { app: Some((url.clone(), 11, sum.into())), ..Default::default() };
        assert!(replace_at(&me, &of("00"), |_, _| {}).is_err());
        assert_eq!(std::fs::read(&me).unwrap(), b"old");
        replace_at(&me, &of(&web::hex(&Sha256::digest(b"new version"))), |_, _| {}).unwrap();
        assert_eq!(std::fs::read(&me).unwrap(), b"new version");
        assert_eq!(std::fs::read(d.join("app.old")).unwrap(), b"old");
        std::fs::remove_dir_all(d).unwrap();
    }
}
