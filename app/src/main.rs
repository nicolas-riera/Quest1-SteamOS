// no console behind the window
#![cfg_attr(all(windows, not(debug_assertions)), windows_subsystem = "windows")]

use std::process::ExitCode;
#[cfg(feature = "window")]
use {
    q1app::{WINDOW, gui, lang, logs, settings, sys, update},
    std::process::Command,
    std::time::{Duration, Instant},
};

/// The command line alone (q1steamos).
#[cfg(not(feature = "window"))]
fn main() -> ExitCode {
    q1app::cli::run(&std::env::args().skip(1).collect::<Vec<_>>())
}

/// The window drawn without the graphics card.
#[cfg(feature = "window")]
const PLAIN: &str = "--plain";

#[cfg(feature = "window")]
fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.first().map(String::as_str) == Some(WINDOW) {
        std::panic::set_hook(Box::new(|i| logs::line(&format!("crash: {i}"))));
        #[cfg(unix)]
        sys::more_files();
        return match gui::run(args.iter().any(|a| a == PLAIN)) {
            Ok(()) if update::AGAIN.load(std::sync::atomic::Ordering::Relaxed) => ExitCode::from(update::RESTART),
            Ok(()) => ExitCode::SUCCESS,
            Err(e) => {
                logs::line(&format!("no window: {e}"));
                eprintln!("{e}");
                ExitCode::from(2)
            }
        };
    }
    #[cfg(target_os = "linux")]
    // (an AppImage keeps the name it was run by in ARGV0)
    if !args.is_empty() || std::env::var("ARGV0").ok().or(std::env::args().next()).is_some_and(|a| a.ends_with("q1steamos")) {
        return q1app::cli::run(&args);
    }
    watch()
}

/// This small process only waits for the one with the window. If that one ends by a crash in the middle of an installation, it is
/// started again and says so; the installation goes on from where it was.
#[cfg(feature = "window")]
fn watch() -> ExitCode {
    // one at a time: two of them would write the same headset. A second start brings the first one's window to the front
    let Ok(lock) = std::fs::File::create(sys::cache_dir().join("open.lock")) else { return ExitCode::FAILURE };
    if lock.try_lock().is_err() {
        let _ = std::fs::write(gui::show_file(), "");
        return ExitCode::SUCCESS;
    }
    update::clean();
    let Ok(me) = std::env::current_exe() else { return ExitCode::FAILURE };
    let mut plain = false;
    for _ in 0..5 {
        let start = Instant::now();
        let status = Command::new(&me).arg(WINDOW).args(plain.then_some(PLAIN)).status();
        match status {
            Ok(s) if s.code() == Some(update::RESTART as i32) => {
                drop(lock);
                update::restart();
                return ExitCode::SUCCESS;
            }
            // it ended as it opened: a graphics driver that cannot draw it (a virtual machine, a remote desktop, an old PC)
            Ok(s) if !s.success() && !plain && start.elapsed() < Duration::from_secs(10) => plain = true,
            Ok(s) if s.success() || s.code() == Some(2) || settings::running().is_none() && settings::updating().is_none() => {
                return if s.success() { ExitCode::SUCCESS } else { ExitCode::FAILURE };
            }
            Err(_) => return ExitCode::FAILURE,
            _ => {
                lang::choose(&settings::load().language);
                sys::notify(&lang::t("crashed"), &lang::t("note-crashed"));
            }
        }
    }
    ExitCode::FAILURE
}
