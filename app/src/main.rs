// no console behind the window
#![cfg_attr(all(windows, not(debug_assertions)), windows_subsystem = "windows")]

use q1app::{WINDOW, gui, lang, logs, settings, sys, update};
use std::process::{Command, ExitCode};

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.first().map(String::as_str) == Some(WINDOW) {
        std::panic::set_hook(Box::new(|i| logs::line(&format!("crash: {i}"))));
        return match gui::run() {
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
fn watch() -> ExitCode {
    update::clean();
    let Ok(me) = std::env::current_exe() else { return ExitCode::FAILURE };
    for _ in 0..4 {
        let status = Command::new(&me).arg(WINDOW).status();
        match status {
            Ok(s) if s.success() || s.code() == Some(2) || settings::running().is_none() => {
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
