//! The app replaces itself by a newer one.
use crate::engine::web::{self, Release};
use crate::engine::{Res, Stop, other};
use std::path::PathBuf;

/// The file to replace: an AppImage runs from a mounted copy of itself, and tells where it really is.
fn own() -> std::io::Result<PathBuf> {
    match std::env::var_os("APPIMAGE") {
        Some(p) => Ok(p.into()),
        None => std::env::current_exe(),
    }
}

/// Fetches the release's app beside this one and takes its place. The old one stays as .old until the next start: Windows does not
/// let a running program go.
pub fn replace(r: &Release, told: impl Fn(u64, u64)) -> Res<()> {
    let (url, size, sum) = r.app.clone().ok_or_else(|| other("no app in this release"))?;
    let me = own()?;
    let new = me.with_extension("new");
    web::download(&url, &new, &sum, &Stop::default(), |d| told(d, size))?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        std::fs::set_permissions(&new, std::fs::Permissions::from_mode(0o755))?;
    }
    let old = me.with_extension("old");
    let _ = std::fs::remove_file(&old);
    std::fs::rename(&me, &old)?;
    if let Err(e) = std::fs::rename(&new, &me) {
        let _ = std::fs::rename(&old, &me);
        return Err(e.into());
    }
    Ok(())
}

pub fn restart() {
    if let Ok(me) = own() {
        let _ = std::process::Command::new(me).args(std::env::args_os().skip(1).filter(|a| a != crate::WINDOW)).spawn();
    }
}

/// What the last update left.
pub fn clean() {
    if let Ok(me) = own() {
        let _ = std::fs::remove_file(me.with_extension("old"));
    }
}
