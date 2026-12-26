//! config.json, beside the .exe. A key that is not known stops the server: a misspelt one would be a limit that is not there.
use serde::{Deserialize, Serialize};
use std::net::IpAddr;
use std::path::Path;

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(default, deny_unknown_fields)]
pub struct Config {
    pub listen: IpAddr,
    pub port: u16,
    /// The reverse proxy's address as this server sees it. Only from there is `client_header` believed.
    pub trusted_proxy: Option<IpAddr>,
    /// The header whose last value is the sender's address, as the proxy appends it.
    pub client_header: String,
    /// The admin page's port, on 127.0.0.1: there is no key for its address. null: no page.
    pub admin_port: Option<u16>,
    pub min_headsets: usize,
    pub posts_per_client_hour: u32,
    pub posts_per_client_game_day: u32,
    pub gets_per_client_hour: u32,
    pub forgets_per_client_hour: u32,
    pub posts_per_minute: u32,
    pub posts_per_day: u32,
    pub max_reports: u64,
}

impl Default for Config {
    fn default() -> Self {
        Config {
            listen: IpAddr::from([127, 0, 0, 1]),
            port: 8787,
            trusted_proxy: None,
            client_header: "X-Forwarded-For".into(),
            admin_port: Some(8788),
            min_headsets: 5,
            posts_per_client_hour: 20,
            posts_per_client_game_day: 4,
            gets_per_client_hour: 60,
            forgets_per_client_hour: 5,
            posts_per_minute: 120,
            posts_per_day: 5000,
            max_reports: 200_000,
        }
    }
}

impl Config {
    /// Reads dir/config.json; without one, writes the defaults there.
    pub fn load(dir: &Path) -> Result<Config, String> {
        let file = dir.join("config.json");
        match std::fs::read_to_string(&file) {
            Ok(text) => serde_json::from_str(text.trim_start_matches('\u{feff}')).map_err(|e| format!("config.json: {e}")),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
                let c = Config::default();
                let text = serde_json::to_string_pretty(&c).map_err(|e| e.to_string())?;
                std::fs::write(&file, text + "\n").map_err(|e| format!("config.json: {e}"))?;
                Ok(c)
            }
            Err(e) => Err(format!("config.json: {e}")),
        }
    }
}
