//! What differs between Windows and Linux.
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

pub use os::*;

/// The settings' folder: %APPDATA%\Quest1-SteamOS, or ~/.config/quest1-steamos.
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
    let d = base.join(if cfg!(windows) { "Quest1-SteamOS" } else { "quest1-steamos" });
    let _ = std::fs::create_dir_all(&d);
    d
}

/// A program run without a window of its own, and without this one's input.
pub fn quiet(program: impl AsRef<std::ffi::OsStr>) -> Command {
    let mut c = Command::new(program);
    c.stdin(Stdio::null());
    hide(&mut c);
    c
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
        Storage::FileSystem::GetDiskFreeSpaceExW,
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
        let o = quiet("reg").args(["query", key, "/v", name]).output().ok()?;
        let s = String::from_utf8_lossy(&o.stdout).into_owned();
        let l = s.lines().find(|l| l.trim_start().starts_with(name))?;
        let at = l.find("REG_")?;
        Some(l[at..].split_once(char::is_whitespace)?.1.trim().to_string())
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

    /// Windows has one that knows the headset, in Android and in its bootloader (checked once a minute at most).
    pub fn has_driver() -> bool {
        use std::sync::Mutex;
        use std::time::{Duration, Instant};
        static LAST: Mutex<Option<(Instant, bool)>> = Mutex::new(None);
        let mut last = LAST.lock().unwrap();
        if let Some((at, yes)) = *last
            && (yes || at.elapsed() < Duration::from_secs(5))
        {
            return yes;
        }
        let store = env("SystemRoot").join(r"System32\DriverStore\FileRepository");
        let yes =
            std::fs::read_dir(store).into_iter().flatten().flatten().filter(|e| e.file_name().to_string_lossy().starts_with("android_winusb.inf_")).any(|e| {
                // (an .inf is ANSI or UTF-16: without its zeros, both read the same)
                let t: Vec<u8> = std::fs::read(e.path().join("android_winusb.inf")).unwrap_or_default().into_iter().filter(|b| *b != 0).collect();
                let t = String::from_utf8_lossy(&t).to_uppercase();
                t.contains("VID_2833&PID_0186") && t.contains("VID_2833&PID_0081")
            });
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
        let script = format!(
            "$p = Start-Process pnputil -Verb RunAs -WindowStyle Hidden -Wait -PassThru -ArgumentList '/add-driver \"{}\" /install'; exit $p.ExitCode",
            inf.display()
        );
        let s = quiet("powershell").args(["-NoProfile", "-Command", &script]).status().map_err(|e| crate::engine::plain(&e))?;
        // 259: it is there already; 3010: done, a restart of the PC would be welcome
        if matches!(s.code(), Some(0 | 259 | 3010)) { Ok(()) } else { Err(format!("pnputil: {s}")) }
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

#[cfg(not(windows))]
mod os {
    use super::*;

    fn home() -> PathBuf {
        std::env::var_os("HOME").map(PathBuf::from).unwrap_or_else(std::env::temp_dir)
    }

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

    pub fn free_space(path: &Path) -> Option<u64> {
        use std::os::unix::ffi::OsStrExt;
        let p = std::ffi::CString::new(existing(path).as_os_str().as_bytes()).ok()?;
        let mut s: libc::statvfs = unsafe { std::mem::zeroed() };
        (unsafe { libc::statvfs(p.as_ptr(), &mut s) } == 0).then_some(s.f_bavail as u64 * s.f_frsize as u64)
    }

    pub fn hide(_: &mut Command) {}

    pub fn open(what: impl AsRef<std::ffi::OsStr>) {
        let _ = quiet("xdg-open").arg(what).stdout(Stdio::null()).stderr(Stdio::null()).spawn();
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

    /// "2026-12-23 09:41", in the PC's own time.
    pub fn local_stamp(unix: u64) -> String {
        let t = unix as libc::time_t;
        let mut s: libc::tm = unsafe { std::mem::zeroed() };
        unsafe { libc::localtime_r(&t, &mut s) };
        format!("{}-{:02}-{:02} {:02}:{:02}", s.tm_year + 1900, s.tm_mon + 1, s.tm_mday, s.tm_hour, s.tm_min)
    }

    /// Linux needs none: only the right to open the device, which the udev rules of adb's packages and systemd's own give.
    pub fn has_driver() -> bool {
        true
    }

    pub fn install_driver(_: impl Fn(f32)) -> Result<(), String> {
        Ok(())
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

    pub fn notify(title: &str, text: &str) {
        let _ = quiet("notify-send").args(["-a", "Quest1-SteamOS", title, text]).status();
    }
}
