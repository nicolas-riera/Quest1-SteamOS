//! The PC app: installs SteamOS on an Oculus Quest and looks after it (docs/app.md).
#[cfg(target_os = "linux")]
pub mod cli;
pub mod covers;
pub mod engine;
pub mod film;
pub mod flow;
pub mod gui;
pub mod lang;
pub mod logs;
pub mod settings;
pub mod sound;
pub mod sys;
pub mod tips;
pub mod update;
pub mod ui {
    slint::include_modules!();
}

/// A release's number, or "dev" (build.sh sets it).
pub const VERSION: &str = match option_env!("Q1_VERSION") {
    Some(v) => v,
    None => "dev",
};

/// The licences of what the app is made of (licences.py, by build.sh).
pub fn licences() -> Vec<u8> {
    zstd::decode_all(&include_bytes!(concat!(env!("OUT_DIR"), "/licences.zst"))[..]).unwrap_or_default()
}

/// Tells the program that it is the one with the window, watched by the one that started it (main.rs).
pub const WINDOW: &str = "--window";
