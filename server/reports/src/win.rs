//! The Windows service. NOT TRIED: written against the documentation of the service control manager.
//! Account: a virtual account, `NT SERVICE\<name>`, which has no password and the rights of an ordinary user
//! (Microsoft, "Service accounts", virtual accounts).
use crate::config::Config;
use crate::server::Server;
use std::ffi::OsString;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::{OnceLock, mpsc};
use std::time::Duration;
use windows_service::service::{
    ServiceAccess, ServiceAction, ServiceActionType, ServiceControl, ServiceControlAccept, ServiceErrorControl,
    ServiceExitCode, ServiceFailureActions, ServiceFailureResetPeriod, ServiceInfo, ServiceSidType, ServiceStartType,
    ServiceState, ServiceStatus, ServiceType,
};
use windows_service::service_control_handler::{self, ServiceControlHandlerResult};
use windows_service::service_manager::{ServiceManager, ServiceManagerAccess};
use windows_service::{define_windows_service, service_dispatcher};

pub const NAME: &str = "Quest1Reports";
const ACCOUNT: &str = "NT SERVICE\\Quest1Reports";

type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;

/// What may lie in the folder. The rights of everything in it are set: another folder's files must not be touched.
const OURS: [&str; 4] = ["reports-server.exe", "config.json", "data", "README.md"];

fn icacls(args: &[&std::ffi::OsStr]) -> Result<()> {
    // by its whole path: nothing beside us is run in its place
    let root = std::env::var_os("SystemRoot").ok_or("no SystemRoot")?;
    let out = Command::new(Path::new(&root).join("System32").join("icacls.exe")).args(args).output()?;
    if !out.status.success() {
        return Err(format!("icacls failed: {}", String::from_utf8_lossy(&out.stdout)).into());
    }
    Ok(())
}

/// Administrators and the system: everything. The service: reads the folder, writes in data only.
fn protect(dir: &Path) -> Result<()> {
    let data = dir.join("data");
    let d = dir.as_os_str();
    let all = dir.join("*");
    let s = std::ffi::OsStr::new;
    // owned by the administrators: an owner can always give itself rights back
    icacls(&[d, s("/setowner"), s("*S-1-5-32-544"), s("/T"), s("/L")])?;
    icacls(&[d, s("/inheritance:r"), s("/grant:r"), s("*S-1-5-18:(OI)(CI)F"), s("*S-1-5-32-544:(OI)(CI)F"),
        s(&format!("{ACCOUNT}:(OI)(CI)RX"))])?;
    icacls(&[all.as_os_str(), s("/reset"), s("/T"), s("/L")])?;
    icacls(&[data.as_os_str(), s("/grant"), s(&format!("{ACCOUNT}:(OI)(CI)M"))])
}

pub fn install(dir: &Path) -> Result<()> {
    let exe = std::env::current_exe()?;
    if exe.parent() != Some(dir) {
        return Err("install uses the .exe's own folder: no --dir".into());
    }
    if exe.file_name() != Some(OURS[0].as_ref()) {
        return Err("the program must be named reports-server.exe".into());
    }
    for entry in std::fs::read_dir(dir)? {
        let entry = entry?;
        if !OURS.iter().any(|n| entry.file_name() == *n) || entry.file_type()?.is_symlink() {
            return Err(format!(
                "{} is not the server's: give the server a folder of its own ({})",
                entry.file_name().display(),
                OURS.join(", ")
            )
            .into());
        }
    }
    Config::load(dir)?;
    std::fs::create_dir_all(dir.join("data"))?;

    let manager = ServiceManager::local_computer(None::<&str>, ServiceManagerAccess::CONNECT | ServiceManagerAccess::CREATE_SERVICE)?;
    let info = ServiceInfo {
        name: NAME.into(),
        display_name: "Quest1-SteamOS performance reports".into(),
        service_type: ServiceType::OWN_PROCESS,
        start_type: ServiceStartType::AutoStart,
        error_control: ServiceErrorControl::Normal,
        executable_path: exe,
        launch_arguments: vec!["service".into()],
        dependencies: vec![],
        account_name: Some(ACCOUNT.into()),
        account_password: None,
    };
    let service = manager.create_service(&info, ServiceAccess::CHANGE_CONFIG | ServiceAccess::START)?;
    // (the account's name is known to Windows from here on: the rights can name it)
    let rest = || -> Result<()> {
        service.set_config_service_sid_info(ServiceSidType::Unrestricted)?;
        required_privileges(&service)?;
        service.set_description("Takes the performance reports of Quest games")?;
        service.update_failure_actions(ServiceFailureActions {
            reset_period: ServiceFailureResetPeriod::After(Duration::from_secs(86_400)),
            reboot_msg: None,
            command: None,
            actions: Some(vec![ServiceAction { action_type: ServiceActionType::Restart, delay: Duration::from_secs(60) }; 3]),
        })?;
        protect(dir)?;
        service.start::<OsString>(&[])?;
        Ok(())
    };
    rest().map_err(|e| format!("the service is made but not ready ({e}): run uninstall, then install again"))?;
    println!("{NAME} is installed and started, as {ACCOUNT}");
    Ok(())
}

/// Every privilege but the one every service needs is taken from its token (SERVICE_REQUIRED_PRIVILEGES_INFO).
fn required_privileges(service: &windows_service::service::Service) -> Result<()> {
    use windows_sys::Win32::System::Services::{
        ChangeServiceConfig2W, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, SERVICE_REQUIRED_PRIVILEGES_INFOW,
    };
    // a list of names, each ended by a zero, and one more zero
    let mut names: Vec<u16> = "SeChangeNotifyPrivilege\0\0".encode_utf16().collect();
    let info = SERVICE_REQUIRED_PRIVILEGES_INFOW { pmszRequiredPrivileges: names.as_mut_ptr() };
    // SAFETY: the handle is the open service's, and `info` and its names live through the call.
    let ok = unsafe {
        ChangeServiceConfig2W(service.raw_handle() as _, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, (&raw const info).cast())
    };
    if ok == 0 {
        return Err(std::io::Error::last_os_error().into());
    }
    Ok(())
}

pub fn uninstall() -> Result<()> {
    let manager = ServiceManager::local_computer(None::<&str>, ServiceManagerAccess::CONNECT)?;
    let service = manager.open_service(NAME, ServiceAccess::STOP | ServiceAccess::DELETE | ServiceAccess::QUERY_STATUS)?;
    if service.query_status()?.current_state != ServiceState::Stopped {
        let _ = service.stop();
        for _ in 0..100 {
            if service.query_status()?.current_state == ServiceState::Stopped {
                break;
            }
            std::thread::sleep(Duration::from_millis(200));
        }
    }
    service.delete()?;
    println!("{NAME} is removed; its folder and reports stay");
    Ok(())
}

static DIR: OnceLock<PathBuf> = OnceLock::new();

define_windows_service!(ffi_main, service_main);

/// What the service control manager starts.
pub fn service(dir: PathBuf) -> Result<()> {
    let _ = DIR.set(dir);
    service_dispatcher::start(NAME, ffi_main)?;
    Ok(())
}

fn service_main(_arguments: Vec<OsString>) {
    let Some(dir) = DIR.get() else { return };
    if let Err(e) = serve(dir) {
        crate::log(dir, &format!("the service ended: {e}"));
    }
}

fn serve(dir: &Path) -> Result<()> {
    let (told, stop) = mpsc::channel();
    let status = service_control_handler::register(NAME, move |control| match control {
        // PRESHUTDOWN comes before a shutdown or a restart of Windows ends the services, with time to finish
        ServiceControl::Stop | ServiceControl::Preshutdown | ServiceControl::Shutdown => {
            let _ = told.send(());
            ServiceControlHandlerResult::NoError
        }
        ServiceControl::Interrogate => ServiceControlHandlerResult::NoError,
        _ => ServiceControlHandlerResult::NotImplemented,
    })?;
    let say = |state, accept, code, wait| {
        status.set_service_status(ServiceStatus {
            service_type: ServiceType::OWN_PROCESS,
            current_state: state,
            controls_accepted: accept,
            exit_code: ServiceExitCode::Win32(code),
            checkpoint: 0,
            wait_hint: wait,
            process_id: None,
        })
    };
    let server = match Config::load(dir).and_then(|c| Server::bind(c, dir.to_path_buf())) {
        Ok(s) => s,
        Err(e) => {
            say(ServiceState::Stopped, ServiceControlAccept::empty(), 1, Duration::ZERO)?;
            return Err(e.into());
        }
    };
    say(ServiceState::Running, ServiceControlAccept::STOP | ServiceControlAccept::PRESHUTDOWN, 0, Duration::ZERO)?;
    let running = {
        let server = server.clone();
        std::thread::spawn(move || server.run())
    };
    let _ = stop.recv();
    say(ServiceState::StopPending, ServiceControlAccept::empty(), 0, Duration::from_secs(15))?;
    server.stop();
    let _ = running.join();
    say(ServiceState::Stopped, ServiceControlAccept::empty(), 0, Duration::ZERO)?;
    Ok(())
}
