//! The PC app: installs SteamOS on an Oculus Quest and looks after it (docs/app.md).
pub mod engine;
pub mod lang;
pub mod logs;
pub mod settings;
pub mod sys;
pub mod ui {
    slint::include_modules!();
}

/// A release's number, or "dev" (build.sh sets it).
pub const VERSION: &str = match option_env!("Q1_VERSION") {
    Some(v) => v,
    None => "dev",
};
