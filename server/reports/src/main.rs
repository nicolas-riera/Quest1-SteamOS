use reports_server::{admin, config::Config, server::Server, store};
use std::path::PathBuf;

const USAGE: &str = "reports-server COMMAND [--dir FOLDER]
  install | uninstall        the Windows service (from an administrator's prompt)
  run                        the server, in this window
  set-password               the admin page's password, asked here and not shown
  stats                      how many reports, and the database's check
  delete --package NAME      a game's reports
  delete --day YYYY-MM-DD    a day's reports (UTC)
  delete --headset ID        the reports of the headset whose Encore shows this ID
  export                     every report, one JSON object a line
  backup FILE                a copy of the database, also while the server runs";

fn main() {
    if let Err(e) = command(std::env::args().skip(1).collect()) {
        eprintln!("{e}");
        std::process::exit(1);
    }
}

fn command(mut args: Vec<String>) -> Result<(), Box<dyn std::error::Error>> {
    // the files are in the .exe's own folder, unless another is named
    let dir = match args.iter().position(|a| a == "--dir") {
        Some(i) if i + 1 < args.len() => {
            let d = PathBuf::from(args.remove(i + 1));
            args.remove(i);
            d
        }
        _ => std::env::current_exe()?.parent().ok_or("no folder")?.to_path_buf(),
    };
    let words: Vec<&str> = args.iter().map(String::as_str).collect();
    let open = || -> Result<store::Store, Box<dyn std::error::Error>> {
        if !dir.join("data").join("reports.db").is_file() {
            return Err("there is no data/reports.db here".into());
        }
        Ok(store::Store::open(&dir)?)
    };
    match words[..] {
        ["run"] => {
            let server = Server::bind(Config::load(&dir)?, dir.clone())?;
            println!("listening on {}", server.address()?);
            server.run();
        }
        #[cfg(windows)]
        ["install"] => reports_server::win::install(&dir)?,
        #[cfg(windows)]
        ["uninstall"] => reports_server::win::uninstall()?,
        #[cfg(windows)]
        ["service"] => reports_server::win::service(dir.clone())?,
        ["set-password"] => {
            let first = rpassword::prompt_password("New password (12 characters or more, not shown): ")?;
            if rpassword::prompt_password("Once more: ")? != first {
                return Err("the two differ: nothing changed".into());
            }
            admin::save_password(&dir, &first)?;
            println!("The password is set; every session is ended.");
        }
        ["stats"] => {
            let s = open()?;
            let (all, today) = s.counts(store::today())?;
            println!("{all} reports, {today} today; database: {}", s.check()?);
        }
        ["delete", "--package", name] => println!("{} deleted", open()?.delete_package(name)?),
        ["delete", "--day", day] => {
            let day = store::parse_day(day).ok_or("a day is YYYY-MM-DD")?;
            println!("{} deleted", open()?.delete_day(day)?);
        }
        ["delete", "--headset", id] => {
            let digest = store::digest_of_id(id);
            if digest.is_empty() {
                return Err("an ID is 32 digits, 0 to 9 and a to f".into());
            }
            println!("{} deleted", open()?.delete_headset(&digest)?);
        }
        ["export"] => open()?.export(&mut std::io::stdout().lock())?,
        ["backup", file] => open()?.backup(file)?,
        _ => return Err(USAGE.into()),
    }
    Ok(())
}
