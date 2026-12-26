//! What is plugged into the PC, looked at all the time.
use super::{agent, headset, tools};
use std::collections::HashMap;
use std::time::{Duration, Instant};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Mode {
    /// Android, USB debugging allowed for this PC.
    Android,
    /// Android, which waits for the user's yes.
    Asking,
    /// Linux: this user has no right to open it.
    Denied,
    Bootloader,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Device {
    pub serial: String,
    pub mode: Mode,
    /// "monterey" for the Oculus Quest; "" when unknown.
    pub product: String,
    pub name: String,
    /// 64 or 128; 0 when unknown.
    pub storage: u32,
}

pub const PRODUCT: &str = "monterey";

impl Device {
    pub fn is_quest(&self) -> bool {
        self.product == PRODUCT
    }
}

#[derive(Debug, Clone, PartialEq, Default)]
pub struct Seen {
    pub devices: Vec<Device>,
    /// The installer's micro Linux answers.
    pub installer: bool,
    /// The serial number it says, "" when it does not.
    pub installer_serial: String,
    /// SteamOS on the USB cable.
    pub steamos: headset::Link,
}

impl Seen {
    pub fn quests(&self) -> impl Iterator<Item = &Device> {
        self.devices.iter().filter(|d| d.is_quest())
    }

    /// The headsets that are plugged in, by their serial numbers. `steamos`: that of the one that runs SteamOS, "" while it is not known.
    /// Two of them that run SteamOS or the installer have the same address: only one of them is seen.
    pub fn plugged(&self, steamos: &str) -> Vec<String> {
        let net = if self.installer { Some(self.installer_serial.as_str()) } else { (self.steamos != headset::Link::Nothing).then_some(steamos) };
        let mut all: Vec<String> = net.into_iter().map(str::to_string).chain(self.quests().map(|d| d.serial.clone())).collect();
        all.dedup();
        all
    }

    /// The serial number of the headset to work on, "" when there is one that does not say it. `chosen`: the one the page shows, "" when
    /// there was no choice to make: then the one that runs SteamOS or the installer, whatever is plugged in beside it.
    pub fn serial(&self, chosen: &str, steamos: &str) -> String {
        if chosen.is_empty() { self.plugged(steamos).into_iter().next().unwrap_or_default() } else { chosen.into() }
    }
}

/// What a headset runs.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Place {
    Android,
    /// Android, which waits for the user's yes.
    Asking,
    /// Meta's updater.
    Updater,
    Bootloader,
    Installer,
    SteamOS,
}

/// Where this headset is, by every way that there is to see one. Every step that waits for a headset asks it, and not only for what it
/// waits for: a cable that is pulled, or a button that is held, and it comes back somewhere else (2026-12-26).
pub fn place(serial: &str) -> Option<Place> {
    // (a phone, or another headset, is not taken for one whose number is not known)
    match if serial.is_empty() { String::new() } else { tools::adb_state(serial) }.as_str() {
        "device" => return Some(Place::Android),
        "unauthorized" => return Some(Place::Asking),
        "sideload" | "recovery" => return Some(Place::Updater),
        _ => {}
    }
    if tools::fastboot_devices().iter().any(|s| super::same(serial, s)) {
        return Some(Place::Bootloader);
    }
    if agent::answers() {
        return agent::Agent::of(serial).ours().then_some(Place::Installer);
    }
    (headset::link() == headset::Link::On && headset::run(serial, "true").is_ok()).then_some(Place::SteamOS)
}

/// A headset is still seen for a moment in what it leaves.
const STAYS: Duration = Duration::from_millis(if cfg!(test) { 150 } else { 10_000 });

/// Where a headset is, once it stays there.
#[derive(Default)]
pub struct Stay(Option<(Place, Instant)>);

impl Stay {
    pub fn at(&mut self, serial: &str) -> Option<Place> {
        let now = place(serial)?;
        let since = match self.0 {
            Some((p, t)) if p == now => t,
            _ => Instant::now(),
        };
        self.0 = Some((now, since));
        (since.elapsed() >= STAYS).then_some(now)
    }

    /// The same for one that must start the system it has: from its bootloader or the installer it is sent on.
    pub fn onward(&mut self, serial: &str) -> Option<Place> {
        let at = self.at(serial);
        match at {
            Some(Place::Bootloader) if !serial.is_empty() => _ = tools::fastboot(serial, &["reboot"], 30),
            Some(Place::Installer) => _ = agent::Agent::of(serial).post("/reboot", &serde_json::json!({"target": ""})),
            _ => return at,
        }
        crate::logs::line(&format!("the headset stayed in {:?}: it is told to start its system", at.unwrap()));
        self.0 = None;
        at
    }
}

/// What storage a headset was sold with, from the size of its userdata partition or of /data (bytes).
pub fn model(size: u64) -> u32 {
    match size {
        0 => 0,
        1..64_000_000_000 => 64,
        64_000_000_000..128_000_000_000 => 128,
        _ => (size / 1_000_000_000).next_power_of_two() as u32,
    }
}

#[derive(Default)]
pub struct Scanner {
    known: HashMap<(String, Mode), Device>,
    /// What the installer that is there said of itself.
    installer: Option<String>,
}

impl Scanner {
    pub fn look(&mut self) -> Seen {
        let (adb, fast) = std::thread::scope(|s| {
            let f = s.spawn(tools::fastboot_devices);
            (tools::adb_devices(), f.join().unwrap_or_default())
        });
        let mut devices = Vec::new();
        for (serial, state) in adb {
            match state.as_str() {
                "device" => devices.push(self.ask(serial, Mode::Android)),
                s if s.starts_with("no permissions") => {
                    devices.push(Device { serial, mode: Mode::Denied, product: String::new(), name: String::new(), storage: 0 })
                }
                "unauthorized" => devices.push(Device { serial, mode: Mode::Asking, product: String::new(), name: String::new(), storage: 0 }),
                _ => {}
            }
        }
        for serial in fast {
            devices.push(self.ask(serial, Mode::Bootloader));
        }
        self.known.retain(|k, _| devices.iter().any(|d| d.serial == k.0 && d.mode == k.1));
        // a phone in the PC says nothing of the headset's network, so both are always asked
        let installer = agent::answers();
        if !installer {
            self.installer = None;
        } else if self.installer.is_none() {
            self.installer = agent::Agent::default().serial();
        }
        Seen { devices, installer, installer_serial: self.installer.clone().unwrap_or_default(), steamos: if installer { headset::Link::Nothing } else { headset::link() } }
    }

    fn ask(&mut self, serial: String, mode: Mode) -> Device {
        if let Some(d) = self.known.get(&(serial.clone(), mode)) {
            return d.clone();
        }
        let d = match mode {
            Mode::Bootloader => {
                let product = tools::getvar(&serial, "product").unwrap_or_default();
                let size = tools::getvar(&serial, "partition-size:userdata").and_then(|v| hex(&v)).unwrap_or(0);
                Device { name: product.clone(), storage: if product == PRODUCT { model(size) } else { 0 }, product, serial, mode }
            }
            _ => {
                let product = tools::getprop(&serial, "ro.product.device");
                let name = tools::getprop(&serial, "ro.product.model");
                let df = tools::adb(&serial, &["shell", "df", "-k", "/data"], 8).unwrap_or_default();
                Device { product, name, storage: model(df_size(&df)), serial, mode }
            }
        };
        // one that did not answer yet (it has just started) is asked again next time
        if !d.product.is_empty() {
            self.known.insert((d.serial.clone(), mode), d.clone());
        }
        d
    }
}

pub fn hex(s: &str) -> Option<u64> {
    u64::from_str_radix(s.trim().trim_start_matches("0x").trim_start_matches("0X"), 16).ok()
}

fn df_size(df: &str) -> u64 {
    df.lines().nth(1).and_then(|l| l.split_whitespace().nth(1)).and_then(|v| v.parse::<u64>().ok()).unwrap_or(0) * 1024
}

/// The name people know a device by.
pub fn title(d: &Device) -> String {
    if d.is_quest() {
        return "Oculus Quest".into();
    }
    match d.product.as_str() {
        "pacific" => "Oculus Go".into(),
        "hollywood" => "Meta Quest 2".into(),
        "seacliff" => "Meta Quest Pro".into(),
        "eureka" => "Meta Quest 3".into(),
        "panther" if d.name.contains("Quest") => "Meta Quest 3S".into(),
        _ if !d.name.is_empty() => d.name.clone(),
        _ => crate::lang::t("android-device"),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sizes() {
        assert_eq!(model(56_092_471_296), 64);
        assert_eq!(model(118_000_000_000), 128);
        assert_eq!(model(0), 0);
        assert_eq!(hex("0xD0F600000"), Some(0xD0F600000));
        assert_eq!(df_size("Filesystem 1K-blocks Used\n/dev/block/dm-0 53776940 1 2 1% /data\n"), 53776940 * 1024);
    }

    #[test]
    fn the_headset_in_hand() {
        let quest = Device { serial: "A".into(), mode: Mode::Android, product: PRODUCT.into(), name: "Quest".into(), storage: 64 };
        let phone = Device { serial: "P".into(), product: "shiba".into(), ..quest.clone() };
        let seen = |steamos, installer: &str| Seen {
            devices: vec![phone.clone(), quest.clone()],
            installer: !installer.is_empty(),
            installer_serial: installer.into(),
            steamos,
        };
        assert_eq!(seen(headset::Link::Nothing, "").serial("", ""), "A");
        assert_eq!(seen(headset::Link::On, "").serial("", ""), "", "the page shows the one with SteamOS: A is not to be erased");
        assert_eq!(seen(headset::Link::On, "").serial("", "B"), "B");
        assert_eq!(seen(headset::Link::Nothing, "C").serial("", ""), "C");
        assert_eq!(seen(headset::Link::On, "").serial("A", "B"), "A", "chosen on the page");
        assert_eq!(seen(headset::Link::On, "").plugged("B"), ["B", "A"]);
        assert!(Seen::default().plugged("").is_empty());
    }

    #[test]
    fn names() {
        let d = |p: &str, n: &str| Device { serial: "x".into(), mode: Mode::Android, product: p.into(), name: n.into(), storage: 0 };
        assert_eq!(title(&d("monterey", "Quest")), "Oculus Quest");
        assert_eq!(title(&d("hollywood", "Quest 2")), "Meta Quest 2");
        assert_eq!(title(&d("shiba", "Pixel 8")), "Pixel 8");
    }
}
