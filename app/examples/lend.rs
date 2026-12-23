//! Lends an installer's agent its way to the internet, as the app does during an installation: `cargo run --example lend -- ADDRESS:PORT
//! [SECONDS]`. For measurements on `installer/` (the headset's address is 192.168.77.1:8077).
use q1app::engine::agent::{Agent, CABLE, Tunnels};
use std::sync::atomic::Ordering;

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let agent = Agent::at(args[1].parse().expect("an address and a port"));
    let _tunnels = Tunnels::lend(&agent, 4);
    let mut last = 0;
    for _ in 0..args.get(2).map_or(3600, |s| s.parse().unwrap()) {
        std::thread::sleep(std::time::Duration::from_secs(1));
        let now = CABLE.out.load(Ordering::Relaxed);
        println!("{:.1} MB/s", (now - last) as f64 / 1e6);
        last = now;
    }
}
