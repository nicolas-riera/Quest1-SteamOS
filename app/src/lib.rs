//! The PC app: installs SteamOS on an Oculus Quest and looks after it (docs/app.md).
//! Without the feature "window" (Linux), the command line alone: nothing of a screen in it, so that it runs on a server too.
#[cfg(not(any(feature = "window", target_os = "linux")))]
compile_error!("the command line alone is for Linux");

#[cfg(target_os = "linux")]
pub mod cli;
#[cfg(feature = "window")]
pub mod covers;
pub mod engine;
#[cfg(feature = "window")]
pub mod film;
#[cfg(feature = "window")]
pub mod flow;
#[cfg(feature = "window")]
pub mod gui;
pub mod lang;
pub mod logs;
pub mod settings;
#[cfg(feature = "window")]
pub mod sound;
pub mod sys;
#[cfg(feature = "window")]
pub mod tips;
pub mod update;
pub mod words;
#[cfg(feature = "window")]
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
