//! What differs between Windows, Linux and macOS.
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

pub use os::*;

/// The settings' folder: %APPDATA%\Quest1-SteamOS, ~/.config/quest1-steamos, or ~/Library/Application Support/Quest1-SteamOS.
pub fn config_dir() -> PathBuf {
    dir(os::config_base())
}

/// A moment as people say it: the time of today, or the day with it.
pub fn local_time(unix: u64) -> String {
    let now = local_stamp(crate::engine::work::now());
    let then = local_stamp(unix);
    match (then.split_once(' '), now.split_once(' ')) {
        (Some((a, time)), Some((b, _))) if a == b => time.into(),
        _ => then,
    }
}

/// adb, fastboot, the images of an installation, covers: nothing that matters if it goes.
pub fn cache_dir() -> PathBuf {
    dir(os::cache_base())
}

fn dir(base: PathBuf) -> PathBuf {
    // (the tests' own: never the settings or the logs of who runs them)
    let base = if cfg!(test) { std::env::temp_dir().join(format!("q1app-tests-{}", std::process::id())).join(base.file_name().unwrap_or_default()) } else { base };
    let d = base.join(if cfg!(any(windows, target_os = "macos")) { "Quest1-SteamOS" } else { "quest1-steamos" });
    let _ = std::fs::create_dir_all(&d);
    d
}

/// What the PC sees on USB that may be the headset, as "vendor:product": Meta's (its Android, its boot menu), our systems', and what
/// Windows could not read ("0000"). For the log; nothing else that is plugged in is named.
pub fn usb() -> String {
    #[cfg(test)]
    if true {
        return "?".into();
    }
    #[cfg(windows)]
    let seen = quiet("pnputil").args(["/enum-devices", "/connected"]).output().map(|o| headsets(&String::from_utf8_lossy(&o.stdout)));
    #[cfg(target_os = "macos")]
    let seen: std::io::Result<Vec<String>> = Err(std::io::ErrorKind::Unsupported.into());
    #[cfg(not(any(windows, target_os = "macos")))]
    let seen = std::fs::read_dir("/sys/bus/usb/devices").map(|d| {
        let id = |p: &std::path::Path, n: &str| std::fs::read_to_string(p.join(n)).unwrap_or_default().trim().to_uppercase();
        let all = d.flatten().map(|e| format!("VID_{}&PID_{}\n", id(&e.path(), "idVendor"), id(&e.path(), "idProduct")));
        headsets(&all.collect::<String>())
    });
    match seen {
        Ok(v) if v.is_empty() => "no headset".into(),
        Ok(v) => v.join(" "),
        Err(_) => "?".into(),
    }
}

/// Those of "USB\VID_2833&PID_0081\(its serial number)" that may be a headset, without their numbers.
#[cfg_attr(target_os = "macos", allow(dead_code))]
fn headsets(all: &str) -> Vec<String> {
    let id = |l: &str| {
        let l = l.to_uppercase();
        let (vendor, rest) = l.split_once("VID_")?.1.split_once("&PID_")?;
        let product = rest.get(..4)?;
        (matches!(vendor, "2833" | "18D1" | "0000") || (vendor, product) == ("1D6B", "0104")).then(|| format!("{vendor}:{product}"))
    };
    let mut v: Vec<_> = all.lines().filter_map(id).collect();
    v.sort();
    v.dedup();
    v
}

/// A program run without a window of its own, and without this one's input.
pub fn quiet(program: impl AsRef<std::ffi::OsStr>) -> Command {
    let mut c = Command::new(program);
    c.stdin(Stdio::null());
    hide(&mut c);
    own_env(&mut c);
    c
}

/// Without what an AppImage puts in the environment for itself. (ARGV0 above all: zsh gives it as its name to every program it starts, so a
/// terminal opened from here would have a shell where nothing works as it should.)
pub fn own_env(c: &mut Command) {
    if cfg!(target_os = "linux") {
        for k in ["APPIMAGE", "APPDIR", "ARGV0", "OWD"] {
            c.env_remove(k);
        }
    }
}

/// A shell script that runs this program with these arguments, each taken as it is (macOS' Terminal opens such a file).
/// The system is set to show less motion: "Animation effects" on Windows, "Reduce motion" on macOS, the desktop's setting on Linux.
pub fn less_motion() -> bool {
    #[cfg(windows)]
    {
        use windows_sys::Win32::UI::WindowsAndMessaging::{SPI_GETCLIENTAREAANIMATION, SystemParametersInfoW};
        let mut animated = 1i32;
        let read = unsafe { SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, (&raw mut animated).cast(), 0) };
        read != 0 && animated == 0
    }
    #[cfg(not(windows))]
    {
        let says = |program: &str, args: &[&str]| {
            quiet(program).args(args).output().map(|o| String::from_utf8_lossy(&o.stdout).trim().to_string()).unwrap_or_default()
        };
        if cfg!(target_os = "macos") {
            says("defaults", &["read", "com.apple.universalaccess", "reduceMotion"]) == "1"
        } else {
            // GNOME's and the desktops that follow it, then KDE's (its speed set to "instant")
            says("gsettings", &["get", "org.gnome.desktop.interface", "enable-animations"]) == "false"
                || says("kreadconfig6", &["--group", "KDE", "--key", "AnimationDurationFactor"]) == "0"
        }
    }
}

#[cfg(any(target_os = "macos", test))]
fn shell_script(command: &Command) -> String {
    let quoted = |s: &std::ffi::OsStr| format!("'{}'", s.to_string_lossy().replace('\'', r"'\''"));
    let words: Vec<_> = std::iter::once(command.get_program()).chain(command.get_args()).map(quoted).collect();
    format!("#!/bin/sh\nexec {}\n", words.join(" "))
}

/// The first folder of `path` that exists.
fn existing(path: &Path) -> &Path {
    path.ancestors().find(|p| p.exists()).unwrap_or(path)
}

#[cfg(windows)]
mod os {
    use super::*;
    use std::os::windows::{ffi::OsStrExt, process::CommandExt};
    use windows_sys::Win32::{
        Globalization::GetUserDefaultLocaleName,
        Storage::FileSystem::{GetDiskFreeSpaceExW, GetVolumeInformationW, GetVolumePathNameW},
        System::Power::{ES_CONTINUOUS, ES_SYSTEM_REQUIRED, SetThreadExecutionState},
        UI::Shell::ShellExecuteW,
    };

    pub fn wide(s: impl AsRef<std::ffi::OsStr>) -> Vec<u16> {
        s.as_ref().encode_wide().chain([0]).collect()
    }

    fn env(name: &str) -> PathBuf {
        std::env::var_os(name).map(PathBuf::from).unwrap_or_else(std::env::temp_dir)
    }

    pub fn config_base() -> PathBuf {
        env("APPDATA")
    }

    pub fn cache_base() -> PathBuf {
        env("LOCALAPPDATA")
    }

    pub fn documents() -> PathBuf {
        // the user may have moved it (OneDrive, another disk)
        let key = r"HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\User Shell Folders";
        reg(key, "Personal").map(|v| PathBuf::from(expand(&v))).unwrap_or_else(|| env("USERPROFILE").join("Documents"))
    }

    fn expand(s: &str) -> String {
        let mut out = String::new();
        for (i, part) in s.split('%').enumerate() {
            match (i % 2, std::env::var(part)) {
                (1, Ok(v)) => out += &v,
                _ => out += part,
            }
        }
        out
    }

    /// A string of the registry.
    pub fn reg(key: &str, name: &str) -> Option<String> {
        // (not from reg.exe: it writes in the console's code page, and an accent of a folder's name was lost)
        use windows_sys::Win32::System::Registry::{RRF_NOEXPAND, RRF_RT_REG_EXPAND_SZ, RRF_RT_REG_SZ, RegGetValueW};
        let (root, key) = hive(key)?;
        let name = wide(name);
        let mut b = vec![0u16; 4096];
        let mut size = (b.len() * 2) as u32;
        let flags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND;
        let e = unsafe {
            RegGetValueW(root, key.as_ptr(), name.as_ptr(), flags, std::ptr::null_mut(), b.as_mut_ptr().cast(), &mut size)
        };
        let n = b.iter().position(|c| *c == 0)?;
        (e == 0 && n > 0).then(|| String::from_utf16_lossy(&b[..n]))
    }

    /// "HKCU\..." or "HKLM\...", as Windows wants it.
    fn hive(key: &str) -> Option<(windows_sys::Win32::System::Registry::HKEY, Vec<u16>)> {
        use windows_sys::Win32::System::Registry::{HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
        let (root, rest) = key.split_once('\\')?;
        Some((if root == "HKLM" { HKEY_LOCAL_MACHINE } else { HKEY_CURRENT_USER }, wide(rest)))
    }

    /// The names of the keys in this one.
    fn keys(key: &str) -> Vec<String> {
        use windows_sys::Win32::System::Registry::{KEY_READ, RegCloseKey, RegEnumKeyExW, RegOpenKeyExW};
        let (Some((root, path)), mut out) = (hive(key), Vec::new()) else { return Vec::new() };
        let mut h = std::ptr::null_mut();
        use std::ptr::null_mut as nul;
        unsafe {
            if RegOpenKeyExW(root, path.as_ptr(), 0, KEY_READ, &mut h) != 0 {
                return out;
            }
            loop {
                let (mut b, mut n) = ([0u16; 256], 256);
                if RegEnumKeyExW(h, out.len() as u32, b.as_mut_ptr(), &mut n, nul(), nul(), nul(), nul()) != 0 {
                    break;
                }
                out.push(String::from_utf16_lossy(&b[..n as usize]));
            }
            RegCloseKey(h);
        }
        out
    }

    /// The programs of one file that winget installed, for this user or for all: their folder and their package. It keeps them in the list of
    /// what is installed (winget-cli, PortableARPEntry.cpp).
    pub fn winget_programs() -> Vec<(PathBuf, String)> {
        ["HKCU", "HKLM"].iter().flat_map(|h| winget_in(&format!(r"{h}\Software\Microsoft\Windows\CurrentVersion\Uninstall"))).collect()
    }

    pub fn winget_in(list: &str) -> Vec<(PathBuf, String)> {
        let of = |k: String| {
            let of = |name: &str| reg(&format!(r"{list}\{k}"), name);
            of("WinGetInstallerType").filter(|t| t == "portable")?;
            Some((of("InstallLocation")?.into(), of("WinGetPackageIdentifier")?))
        };
        keys(list).into_iter().filter_map(of).collect()
    }

    pub fn language() -> String {
        let mut b = [0u16; 85];
        let n = unsafe { GetUserDefaultLocaleName(b.as_mut_ptr(), b.len() as i32) };
        String::from_utf16_lossy(&b[..(n.max(1) - 1) as usize])
    }

    pub fn free_space(path: &Path) -> Option<u64> {
        let mut free = 0u64;
        let p = wide(existing(path));
        let ok = unsafe { GetDiskFreeSpaceExW(p.as_ptr(), &mut free, std::ptr::null_mut(), std::ptr::null_mut()) };
        (ok != 0).then_some(free)
    }

    /// The largest file that the drive of this folder takes, when it has such a limit: FAT32, as most USB sticks come.
    pub fn file_limit(path: &Path) -> Option<u64> {
        let (p, mut root, mut name) = (wide(existing(path)), [0u16; 1024], [0u16; 32]);
        use std::ptr::null_mut as nul;
        let ok = unsafe {
            GetVolumePathNameW(p.as_ptr(), root.as_mut_ptr(), root.len() as u32) != 0
                && GetVolumeInformationW(root.as_ptr(), nul(), 0, nul(), nul(), nul(), name.as_mut_ptr(), name.len() as u32) != 0
        };
        (ok && String::from_utf16_lossy(&name).starts_with("FAT")).then_some(u32::MAX as u64)
    }

    pub fn hide(c: &mut Command) {
        c.creation_flags(0x0800_0000); // CREATE_NO_WINDOW
    }

    /// A folder, a file or an address, in the program the user has for it.
    pub fn open(what: impl AsRef<std::ffi::OsStr>) {
        let (w, verb) = (wide(what), wide("open"));
        unsafe { ShellExecuteW(std::ptr::null_mut(), verb.as_ptr(), w.as_ptr(), std::ptr::null(), std::ptr::null(), 1) };
    }

    /// The PC does not go to sleep while this lives (its screens may turn off). Windows ties it to the thread that asks.
    pub struct Awake(std::sync::mpsc::Sender<()>);

    pub fn keep_awake() -> Awake {
        let (tx, rx) = std::sync::mpsc::channel::<()>();
        std::thread::spawn(move || {
            unsafe { SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED) };
            let _ = rx.recv();
            unsafe { SetThreadExecutionState(ES_CONTINUOUS) };
        });
        Awake(tx)
    }

    impl Drop for Awake {
        fn drop(&mut self) {
            let _ = self.0.send(());
        }
    }

    pub fn steam_dir() -> Option<PathBuf> {
        reg(r"HKCU\Software\Valve\Steam", "SteamPath").map(PathBuf::from).filter(|p| p.exists())
    }

    /// "22:41", in the PC's own time.
    /// "2026-12-23 09:41", in the PC's own time.
    pub fn local_stamp(unix: u64) -> String {
        use windows_sys::Win32::{
            Foundation::{FILETIME, SYSTEMTIME},
            Storage::FileSystem::FileTimeToLocalFileTime,
            System::Time::FileTimeToSystemTime,
        };
        let n = (unix + 11_644_473_600) * 10_000_000;
        let (mut l, mut s): (FILETIME, SYSTEMTIME) = unsafe { std::mem::zeroed() };
        let f = FILETIME { dwLowDateTime: n as u32, dwHighDateTime: (n >> 32) as u32 };
        unsafe {
            FileTimeToLocalFileTime(&f, &mut l);
            FileTimeToSystemTime(&l, &mut s);
        }
        format!("{}-{:02}-{:02} {:02}:{:02}", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute)
    }

    // --- the headset's USB driver: Meta's own, taken from Meta. It is not ours to ship -----------------------------------------
    const DRIVER: &str = "https://securecdn.oculus.com/binaries/download/?id=2987319634674616"; // "Oculus ADB Drivers 2.0"
    const DRIVER_SHA256: &str = "0b075f305bfc50ccd0a145c3247781a82aed12382a63f53bc00f0efd74ad7927";

    /// What was last found of it, and when.
    static FOUND: std::sync::Mutex<Option<(std::time::Instant, bool)>> = std::sync::Mutex::new(None);

    /// Does this .inf know the headset in its bootloader? The one below, of 2017, knows no more of a Quest than that; the one that comes with Meta's own programs
    /// also has Android's PID_0186. Asked for that too, the app never recognised what it had just installed, and went back to the driver's page
    /// for ever on a PC that had no other (2026-12-26, #266).
    pub fn knows_headset(inf: &[u8]) -> bool {
        // (ANSI or UTF-16: without its zeros, both read the same)
        let t: Vec<u8> = inf.iter().copied().filter(|b| *b != 0).collect();
        String::from_utf8_lossy(&t).to_uppercase().contains("VID_2833&PID_0081")
    }

    /// Windows has one that knows the headset (looked at every 5 s until it has).
    pub fn has_driver() -> bool {
        use std::time::{Duration, Instant};
        let mut last = FOUND.lock().unwrap();
        if let Some((at, yes)) = *last
            && (yes || at.elapsed() < Duration::from_secs(5))
        {
            return yes;
        }
        let store = env("SystemRoot").join(r"System32\DriverStore\FileRepository");
        let yes =
            std::fs::read_dir(store).into_iter().flatten().flatten().filter(|e| e.file_name().to_string_lossy().starts_with("android_winusb.inf_")).any(|e| knows_headset(&std::fs::read(e.path().join("android_winusb.inf")).unwrap_or_default()));
        *last = Some((Instant::now(), yes));
        yes
    }

    /// Fetched from Meta, checked, unpacked, handed to Windows, which asks the user itself.
    pub fn install_driver(told: impl Fn(f32)) -> Result<(), String> {
        let dir = cache_dir().join("driver");
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).map_err(|e| crate::engine::plain(&e))?;
        let zip = dir.join("driver.zip");
        crate::engine::web::download(DRIVER, &zip, DRIVER_SHA256, &Default::default(), |n| told(n as f32 / 8_677_774.0 * 0.75)).map_err(|e| e.english())?;
        told(0.8);
        // Windows' own tar reads zip files
        let o = quiet(env("SystemRoot").join(r"System32\tar.exe")).arg("-xf").arg(&zip).arg("-C").arg(&dir).output().map_err(|e| crate::engine::plain(&e))?;
        let inf = dir.join(r"oculus-go-adb-driver-2.0\usb_driver\android_winusb.inf");
        if !o.status.success() || !inf.exists() {
            return Err("the driver's archive could not be unpacked".into());
        }
        told(0.85);
        // as an administrator: Windows' question comes from here
        let s = quiet("powershell").args(["-NoProfile", "-Command", &driver_script(&inf)]).status().map_err(|e| crate::engine::plain(&e))?;
        // 259: it is there already; 3010: done, a restart of the PC would be welcome
        if !matches!(s.code(), Some(0 | 259 | 3010)) {
            return Err(format!("pnputil: {s}"));
        }
        // Windows took it: whatever the search finds, the page does not come back. (What the page found a moment ago, without it, is no answer.)
        *FOUND.lock().unwrap() = None;
        if !has_driver() {
            crate::logs::line(&format!("driver: installed ({s}), and not found in Windows' store"));
        }
        *FOUND.lock().unwrap() = Some((std::time::Instant::now(), true));
        Ok(())
    }

    /// The path is in a string of PowerShell's, which any of its quotes ends: O'Brien's folder.
    pub fn driver_script(inf: &Path) -> String {
        let mut path = String::new();
        for c in inf.to_string_lossy().chars() {
            path.push(c);
            if matches!(c, '\'' | '\u{2018}'..='\u{201b}') {
                path.push(c);
            }
        }
        format!("$p = Start-Process pnputil -Verb RunAs -WindowStyle Hidden -Wait -PassThru -ArgumentList '/add-driver \"{path}\" /install'; exit $p.ExitCode")
    }

    pub fn allow_usb() -> Result<(), String> {
        Ok(())
    }

    pub fn notify(title: &str, text: &str) {
        use tauri_winrt_notification::Toast;
        let id = app_id();
        // a silent one: the sound is the user's own business
        let _ = Toast::new(&id).title(title).text1(text).sound(None).show();
    }

    /// Windows shows a notification only from a name it knows: ours is written once, for this user.
    fn app_id() -> String {
        static ONCE: std::sync::Once = std::sync::Once::new();
        const ID: &str = "Quest1-SteamOS";
        ONCE.call_once(|| {
            let icon = cache_dir().join("icon.png");
            let _ = std::fs::write(&icon, include_bytes!("../assets/icon.png"));
            let key = format!(r"HKCU\Software\Classes\AppUserModelId\{ID}");
            for (n, v) in [("DisplayName", "Quest1-SteamOS"), ("IconUri", &icon.to_string_lossy())] {
                let _ = quiet("reg").args(["add", &key, "/v", n, "/d", v, "/f"]).output();
            }
        });
        ID.to_string()
    }
}

/// What Linux and macOS share.
#[cfg(unix)]
mod unix {
    use super::*;

    pub fn home() -> PathBuf {
        std::env::var_os("HOME").map(PathBuf::from).unwrap_or_else(std::env::temp_dir)
    }

    pub fn free_space(path: &Path) -> Option<u64> {
        use std::os::unix::ffi::OsStrExt;
        let p = std::ffi::CString::new(existing(path).as_os_str().as_bytes()).ok()?;
        let mut s: libc::statvfs = unsafe { std::mem::zeroed() };
        // (the two are not of the same width on every system)
        #[allow(clippy::unnecessary_cast)]
        (unsafe { libc::statvfs(p.as_ptr(), &mut s) } == 0).then_some(s.f_bavail as u64 * s.f_frsize as u64)
    }

    /// The largest file that the drive of this folder takes, when it has such a limit: FAT32, as most USB sticks come.
    pub fn file_limit(path: &Path) -> Option<u64> {
        use std::os::unix::ffi::OsStrExt;
        let p = std::ffi::CString::new(existing(path).as_os_str().as_bytes()).ok()?;
        let mut s: libc::statfs = unsafe { std::mem::zeroed() };
        let ok = unsafe { libc::statfs(p.as_ptr(), &mut s) } == 0;
        #[cfg(target_os = "macos")]
        let fat = s.f_fstypename.iter().zip(b"msdos").all(|(a, b)| *a as u8 == *b);
        #[cfg(not(target_os = "macos"))]
        let fat = s.f_type as i64 == 0x4d44; // MSDOS_SUPER_MAGIC: exFAT has another one
        (ok && fat).then_some(u32::MAX as u64)
    }

    pub fn hide(_: &mut Command) {}

    /// Files and connections that this program may have open at once. macOS gives an app 256: the headset's downloads went through them all,
    /// and an installation then stopped in the middle ("No tunnel from the PC", 2026-12-27, 0.1.1). Its own ceiling is 10240.
    pub fn more_files() {
        let mut r: libc::rlimit = unsafe { std::mem::zeroed() };
        if unsafe { libc::getrlimit(libc::RLIMIT_NOFILE, &mut r) } == 0 && r.rlim_cur < 8192 {
            r.rlim_cur = r.rlim_max.min(8192);
            unsafe { libc::setrlimit(libc::RLIMIT_NOFILE, &r) };
        }
    }

    /// "2026-12-23 09:41", in the PC's own time.
    pub fn local_stamp(unix: u64) -> String {
        let t = unix as libc::time_t;
        let mut s: libc::tm = unsafe { std::mem::zeroed() };
        unsafe { libc::localtime_r(&t, &mut s) };
        format!("{}-{:02}-{:02} {:02}:{:02}", s.tm_year + 1900, s.tm_mon + 1, s.tm_mday, s.tm_hour, s.tm_min)
    }

    /// Only Windows needs a driver for the headset.
    pub fn has_driver() -> bool {
        true
    }

    pub fn install_driver(_: impl Fn(f32)) -> Result<(), String> {
        Ok(())
    }
}

#[cfg(not(any(windows, target_os = "macos")))]
mod os {
    use super::*;
    pub use super::unix::*;

    fn xdg(name: &str, or: &str) -> PathBuf {
        std::env::var_os(name).map(PathBuf::from).filter(|p| p.is_absolute()).unwrap_or_else(|| home().join(or))
    }

    pub fn config_base() -> PathBuf {
        xdg("XDG_CONFIG_HOME", ".config")
    }

    pub fn cache_base() -> PathBuf {
        xdg("XDG_CACHE_HOME", ".cache")
    }

    pub fn documents() -> PathBuf {
        let o = quiet("xdg-user-dir").arg("DOCUMENTS").output().ok();
        let d = o.map(|o| PathBuf::from(String::from_utf8_lossy(&o.stdout).trim())).filter(|p| p.is_dir());
        d.unwrap_or_else(home)
    }

    pub fn language() -> String {
        ["LC_ALL", "LC_MESSAGES", "LANG"].iter().filter_map(|k| std::env::var(k).ok()).find(|v| !v.is_empty()).unwrap_or_default()
    }

    pub fn open(what: impl AsRef<std::ffi::OsStr>) {
        if let Ok(mut c) = quiet("xdg-open").arg(what).stdout(Stdio::null()).stderr(Stdio::null()).spawn() {
            std::thread::spawn(move || c.wait());
        }
    }

    /// systemd-inhibit holds the PC awake as long as its own command lives, which ends with our end of the pipe.
    pub struct Awake(Option<std::process::Child>);

    pub fn keep_awake() -> Awake {
        let c = Command::new("systemd-inhibit")
            .args(["--what=sleep:idle", "--who=Quest1-SteamOS", "--why=An Oculus Quest is being written", "cat"])
            .stdin(Stdio::piped())
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn();
        Awake(c.ok())
    }

    impl Drop for Awake {
        fn drop(&mut self) {
            if let Some(mut c) = self.0.take() {
                drop(c.stdin.take());
                let _ = c.wait();
            }
        }
    }

    pub fn steam_dir() -> Option<PathBuf> {
        let h = home();
        [".local/share/Steam", ".steam/steam", ".var/app/com.valvesoftware.Steam/.local/share/Steam"]
            .iter()
            .map(|d| h.join(d))
            .find(|p| p.join("steamapps").exists())
    }

    /// The right to open the headset over USB, for whoever sits at this PC (`uaccess`): one udev rule, written as an administrator.
    /// Most distributions have such a rule for Android devices already.
    pub fn allow_usb() -> Result<(), String> {
        const RULE: &str = r#"SUBSYSTEM==\"usb\", ATTR{idVendor}==\"2833\", MODE=\"0660\", TAG+=\"uaccess\""#;
        let script = format!(
            "echo '{}' > /etc/udev/rules.d/70-oculus-quest.rules && udevadm control --reload && udevadm trigger --subsystem-match=usb --action=add",
            RULE.replace("\\\"", "\"")
        );
        let s = quiet("pkexec").args(["sh", "-c", &script]).status().map_err(|e| format!("pkexec: {}", crate::engine::plain(&e)))?;
        if s.success() { Ok(()) } else { Err(format!("pkexec: {s}")) }
    }

    /// What plays a WAV file, the first that is there.
    pub const PLAYERS: &[&str] = &["pw-play", "paplay", "aplay"];

    pub fn notify(title: &str, text: &str) {
        let _ = quiet("notify-send").args(["-a", "Quest1-SteamOS", title, text]).status();
    }
}

#[cfg(target_os = "macos")]
mod os {
    use super::*;
    pub use super::unix::*;
    use std::os::unix::{ffi::OsStrExt, fs::PermissionsExt};

    pub fn config_base() -> PathBuf {
        home().join("Library/Application Support")
    }

    pub fn cache_base() -> PathBuf {
        home().join("Library/Caches")
    }

    pub fn documents() -> PathBuf {
        home().join("Documents")
    }

    /// "fr_FR". (A program started from the Finder has no LANG.)
    pub fn language() -> String {
        let o = quiet("defaults").args(["read", "-g", "AppleLocale"]).output().ok();
        o.map(|o| String::from_utf8_lossy(&o.stdout).trim().to_string()).unwrap_or_default()
    }

    pub fn open(what: impl AsRef<std::ffi::OsStr>) {
        let _ = quiet("open").arg(what).stdout(Stdio::null()).stderr(Stdio::null()).spawn();
    }

    /// caffeinate holds the Mac awake until it is ended, or until this process is gone.
    pub struct Awake(Option<std::process::Child>);

    pub fn keep_awake() -> Awake {
        Awake(quiet("caffeinate").args(["-i", "-w", &std::process::id().to_string()]).stdout(Stdio::null()).stderr(Stdio::null()).spawn().ok())
    }

    impl Drop for Awake {
        fn drop(&mut self) {
            if let Some(mut c) = self.0.take() {
                let _ = c.kill();
                let _ = c.wait();
            }
        }
    }

    pub fn steam_dir() -> Option<PathBuf> {
        Some(home().join("Library/Application Support/Steam")).filter(|p| p.join("steamapps").exists())
    }

    /// macOS asks for no right to open a USB device.
    pub fn allow_usb() -> Result<(), String> {
        Ok(())
    }

    /// What plays a WAV file.
    pub const PLAYERS: &[&str] = &["afplay"];

    pub fn notify(title: &str, text: &str) {
        // the two are arguments of the script, never a part of it
        let _ = quiet("osascript")
            .args(["-e", "on run argv", "-e", "display notification (item 2 of argv) with title (item 1 of argv)", "-e", "end run", title, text])
            .output();
    }

    /// A share of the headset, mounted by macOS itself: where it is. The password goes by the environment, which other users cannot
    /// read, never by the command line.
    pub fn mount_share(url: &str, user: &str, password: &str) -> Result<String, String> {
        const SCRIPT: &str = r#"POSIX path of (mount volume (system attribute "Q1_URL") as user name (system attribute "Q1_USER") with password (system attribute "Q1_PASSWORD"))"#;
        let o = quiet("osascript")
            .args(["-e", SCRIPT])
            .envs([("Q1_URL", url), ("Q1_USER", user), ("Q1_PASSWORD", password)])
            .output()
            .map_err(|e| crate::engine::plain(&e))?;
        if o.status.success() { Ok(String::from_utf8_lossy(&o.stdout).trim().to_string()) } else { Err(String::from_utf8_lossy(&o.stderr).trim().into()) }
    }

    /// Forced only when the headset is gone, else a file open on it keeps it. One that is gone already is fine.
    pub fn unmount_share(at: &str, gone: bool) -> bool {
        let args: &[&str] = if gone { &["unmount", "force", at] } else { &["unmount", at] };
        quiet("diskutil").args(args).output().is_ok_and(|o| o.status.success()) || !Path::new(at).exists()
    }

    /// This command in a window of Terminal. (A file it opens, not AppleScript: that would ask for the right to drive Terminal.)
    pub fn terminal(command: &Command) -> std::io::Result<()> {
        let file = cache_dir().join("headset.command");
        std::fs::write(&file, shell_script(command))?;
        std::fs::set_permissions(&file, std::fs::Permissions::from_mode(0o700))?;
        let s = quiet("open").args(["-a", "Terminal"]).arg(&file).status()?;
        if s.success() { Ok(()) } else { Err(std::io::Error::other(format!("open: {s}"))) }
    }

    /// The app in this disk image takes the place of the bundle `app`, in one exchange. The one that was there stays beside it,
    /// as .old, until the next start.
    pub fn install_bundle(image: &Path, app: &Path) -> std::io::Result<()> {
        let run = |program: &str, args: &[&std::ffi::OsStr]| -> std::io::Result<()> {
            let o = quiet(program).args(args).output()?;
            if o.status.success() { Ok(()) } else { Err(std::io::Error::other(format!("{program}: {}", String::from_utf8_lossy(&o.stderr).trim()))) }
        };
        let (mounted, staged) = (cache_dir().join("update"), app.with_extension("old"));
        let _ = std::fs::remove_dir_all(&staged);
        run("hdiutil", &["attach".as_ref(), "-nobrowse".as_ref(), "-readonly".as_ref(), "-mountpoint".as_ref(), mounted.as_ref(), image.as_ref()])?;
        // ditto keeps the signature and the rights
        let copied = run("ditto", &[mounted.join("Quest1-SteamOS.app").as_ref(), staged.as_ref()]);
        let _ = run("hdiutil", &["detach".as_ref(), mounted.as_ref()]);
        let _ = std::fs::remove_file(image);
        let swapped = copied.and_then(|()| {
            let c = |p: &Path| std::ffi::CString::new(p.as_os_str().as_bytes()).map_err(std::io::Error::other);
            let (a, b) = (c(&staged)?, c(app)?);
            match unsafe { libc::renamex_np(a.as_ptr(), b.as_ptr(), libc::RENAME_SWAP) } {
                0 => Ok(()),
                _ => Err(std::io::Error::last_os_error()),
            }
        });
        if swapped.is_err() {
            let _ = std::fs::remove_dir_all(&staged);
        }
        swapped
    }

    /// Slint's backend without the menu bar it would make: that one's "Quit" ends the process at once, in the middle of an
    /// installation too. Without it Command+Q comes to the window as a key (gui.rs).
    pub fn select_backend(plain: bool) -> Result<(), slint::PlatformError> {
        let mut b = i_slint_backend_winit::Backend::builder().with_default_menu_bar(false);
        if plain {
            b = b.with_renderer_name("software");
        }
        slint::platform::set_platform(Box::new(b.build()?)).map_err(|e| slint::PlatformError::Other(e.to_string()))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_appimage_keeps_its_environment_to_itself() {
        let mut c = Command::new("x");
        own_env(&mut c);
        let gone: Vec<_> = c.get_envs().filter(|(_, v)| v.is_none()).map(|(k, _)| k.to_string_lossy().into_owned()).collect();
        assert_eq!(gone, if cfg!(target_os = "linux") { vec!["APPDIR", "APPIMAGE", "ARGV0", "OWD"] } else { vec![] });
    }

    #[test]
    fn the_log_names_a_headset_on_usb_and_nothing_else() {
        let pnputil = "Instance ID:    USB\\VID_2833&PID_0081\\1SERIAL\r\nInstance ID:  USB\\VID_045E&PID_02D9\\5\r\n\
            Instance ID: USB\\VID_0000&PID_0002\\6&2\r\nInstance ID: USB\\VID_1D6B&PID_0104&MI_00\\7\r\nInstance ID: USB\\VID_1D6B&PID_0104\\7\r\n";
        assert_eq!(headsets(pnputil), ["0000:0002", "1D6B:0104", "2833:0081"]);
        assert!(headsets("USB\\VID_28\r\nHID\\VID_1D6B&PID_0002").is_empty());
    }

    #[test]
    fn a_terminal_takes_each_argument_as_it_is() {
        let mut c = Command::new("ssh");
        c.args(["-o", "UserKnownHostsFile \"/a b/hosts\"", "it's $HOME"]);
        assert_eq!(shell_script(&c), "#!/bin/sh\nexec 'ssh' '-o' 'UserKnownHostsFile \"/a b/hosts\"' 'it'\\''s $HOME'\n");
    }

    #[cfg(windows)]
    #[test]
    fn the_registry_keeps_its_accents() {
        let key = format!(r"HKCU\Software\Quest1-SteamOS-test-{}", std::process::id());
        let run = |args: &[&str]| assert!(quiet("reg").args(args).output().unwrap().status.success());
        run(&["add", &key, "/v", "Personal", "/t", "REG_EXPAND_SZ", "/d", r"%USERPROFILE%\Données d'été", "/f"]);
        let got = (os::reg(&key, "Personal"), os::reg(&key, "Other"));
        run(&["delete", &key, "/f"]);
        assert_eq!(got, (Some(r"%USERPROFILE%\Données d'été".into()), None));
    }

    #[cfg(windows)]
    #[test]
    fn what_winget_installed_is_in_its_list() {
        let list = format!(r"HKCU\Software\Quest1-SteamOS-test-winget-{}", std::process::id());
        let run = |args: &[&str]| assert!(quiet("reg").args(args).output().unwrap().status.success());
        let add = |key: &str, name: &str, value: &str| run(&["add", &format!(r"{list}\{key}"), "/v", name, "/d", value, "/f"]);
        // as it writes them, and one that an installer of its own put there
        for (key, kind, id) in [("a.b_source", "portable", "a.b"), ("c.d_source", "portable", "c.d"), ("{0F}", "msi", "e.f")] {
            add(key, "WinGetInstallerType", kind);
            add(key, "WinGetPackageIdentifier", id);
            add(key, "InstallLocation", &format!(r"C:\é\{key}"));
        }
        add("other", "InstallLocation", r"C:\other");
        let got = os::winget_in(&list);
        run(&["delete", &list, "/f"]);
        assert_eq!(got, [(r"C:\é\a.b_source".into(), "a.b".to_string()), (r"C:\é\c.d_source".into(), "c.d".into())]);
        assert!(os::winget_in(&list).is_empty());
    }

    #[cfg(windows)]
    #[test]
    fn the_program_needs_nothing_that_windows_lacks() {
        // Visual C++'s runtime is not in Windows: 0.1.1 asked for VCRUNTIME140.dll, and does not start on a PC without it (.cargo/config.toml)
        const { assert!(cfg!(target_feature = "crt-static")) };
    }

    #[cfg(windows)]
    #[test]
    fn the_driver_that_is_installed_is_recognised() {
        // the lines of Meta's two drivers: the one the app installs, and the later one of Meta's programs
        let (v2, later) = ("USB\\VID_2833&PID_0083&MI_01\nUSB\\VID_2833&PID_0081", "USB\\Vid_2833&Pid_0186&MI_01\nUSB\\Vid_2833&Pid_0081");
        let wide: Vec<u8> = v2.encode_utf16().flat_map(u16::to_le_bytes).collect();
        assert!(os::knows_headset(v2.as_bytes()) && os::knows_headset(later.as_bytes()) && os::knows_headset(&wide));
        assert!(!os::knows_headset(b"USB\\VID_18D1&PID_4EE7") && !os::knows_headset(b""), "Google's own, or none");
    }

    #[cfg(windows)]
    #[test]
    fn a_quote_in_the_users_name_does_not_end_the_drivers_path() {
        let s = os::driver_script(Path::new(r"D:\O'Brien\a.inf"));
        assert!(s.contains(r#"-ArgumentList '/add-driver "D:\O''Brien\a.inf" /install';"#), "{s}");
    }
}
