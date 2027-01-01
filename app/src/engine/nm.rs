//! The headset's own network on a Linux PC that leaves it alone (issue #313). NetworkManager makes a profile for a new network interface only when
//! none of its own fits it. One that names no interface fits them all: while it is in use for the PC's own network, the headset's interface stays
//! "disconnected", without the address that the headset gives. The app then asks NetworkManager for that interface alone: with a profile that is
//! only in its memory, gives the PC no way to the internet and no name server, and goes with the headset. No other profile is touched
//! (`nmcli device connect` would take the PC's own one away from its network).
use crate::sys;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

const PROFILE: &str = "Quest1-SteamOS USB cable";

struct Pc {
    nmcli: PathBuf,
    /// /sys/class/net
    net: PathBuf,
    /// Does this PC have the address that a headset gives?
    addressed: fn() -> bool,
    /// How long an interface is left to NetworkManager: a new one is "disconnected" for a moment too.
    patience: Duration,
    look: Duration,
}

fn pc() -> Pc {
    Pc { nmcli: "nmcli".into(), net: "/sys/class/net".into(), addressed: super::cable::there, patience: Duration::from_secs(4), look: Duration::from_secs(1) }
}

/// A headset is at the end of the cable, and this PC took no address from it.
pub fn stranded() -> bool {
    let pc = pc();
    !cfg!(test) && !(pc.addressed)() && pc.cable().is_some()
}

/// Asked each time the headset is looked for and this PC has no address on its network. Returns at once.
pub fn see_to_it() {
    static BUSY: AtomicBool = AtomicBool::new(false);
    if cfg!(test) || BUSY.load(Ordering::Relaxed) {
        return;
    }
    let pc = pc();
    let Some(cable) = pc.cable() else { return };
    if !BUSY.swap(true, Ordering::Relaxed) {
        let run = move || {
            pc.see_to(&cable);
            BUSY.store(false, Ordering::Relaxed);
        };
        if std::thread::Builder::new().spawn(run).is_err() {
            BUSY.store(false, Ordering::Relaxed);
        }
    }
}

impl Pc {
    /// The network interface of a headset that runs one of our systems (initrd/init, installer/micro-init: they give this name). The numbers
    /// alone are those of any Linux device.
    fn cable(&self) -> Option<String> {
        let ours = |i: &Path| {
            // its "device" is one function of the USB device, which is the folder above
            let Ok(function) = i.join("device").canonicalize() else { return false };
            let says = |n: &str| function.parent().and_then(|d| std::fs::read_to_string(d.join(n)).ok()).unwrap_or_default().trim().to_string();
            says("idVendor") == "1d6b" && says("idProduct") == "0104" && says("manufacturer") == "Valve-on-Quest"
        };
        let all = std::fs::read_dir(&self.net).ok()?.flatten();
        all.filter(|e| ours(&e.path())).map(|e| e.file_name().to_string_lossy().into_owned()).max()
    }

    fn here(&self, cable: &str) -> bool {
        self.net.join(cable).exists()
    }

    /// From an interface without an address until it is gone, or has one that is not our doing.
    fn see_to(&self, cable: &str) {
        for _ in 0..3 {
            if !self.left_alone(cable) {
                return;
            }
            match self.take_up(cable) {
                Ok(()) => {
                    crate::logs::line("NetworkManager left the headset's network alone: it was asked to take it up, and did");
                    break;
                }
                Err(e) => crate::logs::line(&format!("NetworkManager does not take the headset's network up: {}", e.replace(cable, "(the cable)"))),
            }
        }
        while self.here(cable) {
            std::thread::sleep(self.look);
        }
        let _ = self.ask(&["connection", "delete", "id", PROFILE]);
    }

    /// Waits until NetworkManager has done nothing with it for a while. False: it is gone, or this PC has its address.
    fn left_alone(&self, cable: &str) -> bool {
        let (start, mut since, mut said) = (Instant::now(), None, false);
        while self.here(cable) && !(self.addressed)() {
            // "30 (disconnected)". Not 10, "unmanaged": that is somebody's choice
            let state = self.ask(&["-g", "GENERAL.STATE", "device", "show", cable]);
            if state.as_ref().is_ok_and(|s| s.starts_with("30")) {
                if since.get_or_insert_with(Instant::now).elapsed() >= self.patience {
                    return true;
                }
            } else {
                since = None;
            }
            if !said && start.elapsed() > self.patience * 4 {
                said = true;
                let state = state.unwrap_or_else(|e| e).replace(cable, "(the cable)");
                crate::logs::line(&format!("the headset's network is there, and this PC has no address on it; NetworkManager: {state}"));
            }
            std::thread::sleep(self.look);
        }
        false
    }

    fn take_up(&self, cable: &str) -> Result<(), String> {
        // (of a headset that was there before, when the app ended first)
        let _ = self.ask(&["connection", "delete", "id", PROFILE]);
        let mut add = vec!["connection", "add", "save", "no", "type", "ethernet", "ifname", cable, "con-name", PROFILE, "autoconnect", "no", "--"];
        add.extend(["ipv4.method", "auto", "ipv4.never-default", "yes", "ipv4.ignore-auto-dns", "yes", "ipv6.method", "ignore"]);
        // a profile of one's own takes no administrator, one for everybody may
        let own = std::env::var("USER").ok().filter(|u| !u.is_empty() && u != "root").map(|u| format!("user:{u}"));
        if let Some(own) = &own {
            add.extend(["connection.permissions", own]);
        }
        self.ask(&add)?;
        self.ask(&["--wait", "20", "connection", "up", "id", PROFILE]).map(|_| ())
    }

    fn ask(&self, args: &[&str]) -> Result<String, String> {
        let o = sys::quiet(&self.nmcli).args(args).env("LC_ALL", "C").output().map_err(|e| e.to_string())?;
        let said = |b: &[u8]| String::from_utf8_lossy(b).trim().to_string();
        if o.status.success() { Ok(said(&o.stdout)) } else { Err(said(&o.stderr)) }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use std::os::unix::fs::{PermissionsExt, symlink};

    /// A PC with its own network card, somebody else's USB network device and a headset. Its nmcli notes what it is asked, and says `state`.
    fn made_up(name: &str, state: &str, up: &str) -> (PathBuf, Pc) {
        let d = std::env::temp_dir().join(format!("q1nm-{}-{name}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(d.join("net")).unwrap();
        for (interface, product, maker) in [("eno1", "", ""), ("enx1", "0104", "Somebody"), ("enx2", "0104", "Valve-on-Quest")] {
            let usb = d.join("devices").join(interface);
            fs::create_dir_all(usb.join("1-1:1.0")).unwrap();
            if !product.is_empty() {
                for (file, says) in [("idVendor", "1d6b"), ("idProduct", product), ("manufacturer", maker)] {
                    fs::write(usb.join(file), format!("{says}\n")).unwrap();
                }
            }
            fs::create_dir_all(d.join("net").join(interface)).unwrap();
            symlink(usb.join("1-1:1.0"), d.join("net").join(interface).join("device")).unwrap();
        }
        let nmcli = d.join("nmcli");
        // the headset goes away once it was taken up, or given up
        let script = format!(
            "#!/bin/sh\ncd '{}'\ncase \"$*\" in\n*STATE*) echo '{state}'; echo >> looks; [ $(wc -l < looks) -lt 40 ] || rm -rf net/enx2 ;;\n\
             *) echo \"$*\" >> asked ;;\nesac\ncase \"$*\" in\n*' up '*) {up} ;;\nesac\n",
            d.display()
        );
        fs::write(&nmcli, script).unwrap();
        fs::set_permissions(&nmcli, fs::Permissions::from_mode(0o755)).unwrap();
        // (a program that another test starts at this moment holds the file open for writing for an instant: "text file busy")
        while std::process::Command::new(&nmcli).arg("STATE").output().is_err() {
            std::thread::sleep(Duration::from_millis(5));
        }
        let pc = Pc { nmcli, net: d.join("net"), addressed: || false, patience: Duration::from_millis(50), look: Duration::from_millis(5) };
        (d, pc)
    }

    fn asked(d: &Path) -> Vec<String> {
        fs::read_to_string(d.join("asked")).unwrap_or_default().lines().map(String::from).collect()
    }

    #[test]
    fn a_headset_that_networkmanager_leaves_alone_is_taken_up_by_a_profile_of_its_own() {
        let (d, pc) = made_up("alone", "30 (disconnected)", "rm -rf net/enx2");
        assert_eq!(pc.cable().as_deref(), Some("enx2"));
        pc.see_to("enx2");
        let a = asked(&d);
        assert_eq!(a.len(), 4, "{a:?}");
        assert!(a[1].starts_with("connection add save no type ethernet ifname enx2 ") && a[1].contains("ipv4.never-default yes"), "{a:?}");
        assert!(a[2].contains("connection up id"), "{a:?}");
        // nothing stays, and nothing but ours was named
        assert!(a[0].starts_with("connection delete") && a[3] == a[0] && a.iter().all(|l| l.contains(PROFILE)), "{a:?}");
        assert_eq!(pc.cable(), None);
        fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn a_refusal_is_not_asked_for_ever() {
        let (d, pc) = made_up("refused", "30 (disconnected)", "[ $(grep -c ' up ' asked) -lt 3 ] || rm -rf net/enx2; exit 4");
        pc.see_to("enx2");
        assert!(asked(&d).iter().filter(|l| l.contains(" up ")).count() <= 3);
        fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn what_networkmanager_sees_to_or_was_told_to_leave_is_not_touched() {
        for (name, state) in [("busy", "70 (connecting (getting IP configuration))"), ("unmanaged", "10 (unmanaged)")] {
            let (d, pc) = made_up(name, state, ":");
            pc.see_to("enx2");
            assert!(asked(&d).is_empty(), "{state}: {:?}", asked(&d));
            fs::remove_dir_all(d).unwrap();
        }
        let (d, mut pc) = made_up("addressed", "30 (disconnected)", ":");
        pc.addressed = || true;
        pc.see_to("enx2");
        assert!(asked(&d).is_empty());
        fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn the_headsets_systems_say_the_name_it_is_known_by() {
        for file in [include_str!("../../../initrd/init"), include_str!("../../../installer/micro-init")] {
            for line in ["echo 0x1d6b > idVendor; echo 0x0104 > idProduct;", "echo \"Valve-on-Quest\" > strings/0x409/manufacturer"] {
                assert!(file.contains(line), "{line}");
            }
        }
    }
}
