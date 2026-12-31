//! Every page of the app with made-up contents, as pictures: `cargo run --example gallery -- FOLDER [WIDTHxHEIGHT] [language] [dark|light] [still] [page...]`.
//! To look at a change of the pages without a headset; nothing of the engine runs.
use q1app::engine::Event;
use q1app::engine::cable::Others;
use q1app::engine::meta::{self, Pad, Side, Versions};
use q1app::engine::saves::{Back, Sum};
use q1app::engine::work::{self, Course, Facts};
use q1app::lang::{self, bytes, t, tf};
use q1app::ui::{App, CheckLine, Choice, Device, Headset, Known, Main, Page, Stop};
use q1app::{film, gui};
use slint::{ComponentHandle, Image, ModelRc, VecModel};
use std::time::Duration;

fn model<X: Clone + 'static>(v: Vec<X>) -> ModelRc<X> {
    ModelRc::new(VecModel::from(v))
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let folder = std::path::PathBuf::from(args.first().expect("a folder"));
    std::fs::create_dir_all(&folder).unwrap();
    let (mut w, mut h, mut dark, mut only) = (1280, 800, 1, Vec::new());
    let mut less = false;
    lang::choose("fr");
    for a in &args[1..] {
        match a.as_str() {
            "dark" => dark = 1,
            "light" => dark = 2,
            "still" => less = true,
            a if lang::all().iter().any(|l| l.0 == a) => lang::choose(a),
            a => match a.split_once('x').map(|(x, y)| (x.parse(), y.parse())) {
                Some((Ok(x), Ok(y))) => (w, h) = (x, y),
                _ => only.push(a.to_string()),
            },
        }
    }
    let ui = Main::new().unwrap();
    gui::speak(&ui);
    gui::look(&ui, dark);
    gui::still(&ui, less);
    let a = ui.global::<App>();
    a.set_version("1.0.0".into());
    a.set_backup_dir("Documents\\Quest1-SteamOS".into());
    a.set_backup_size(tf("at-most", &[&bytes(23_400_000_000)]).into());
    a.set_backup_time(tf("minutes", &["7"]).into());
    if let Some(f) = film::still(film::FILM, 5.0) {
        a.set_clip(Image::from_rgba8(f));
    }
    a.set_wall(model((0..8).map(tiles).collect()));
    a.set_wall_gap(5.0 / 60.0);
    ui.window().set_size(slint::PhysicalSize::new(w, h));
    // (out of the screen: it takes its pictures by itself, and must not come before what one is doing)
    ui.window().set_position(slint::LogicalPosition::new(-6000.0, 0.0));
    ui.show().unwrap();

    let mut c = Course::new(work::INSTALL);
    for (n, _) in &work::INSTALL[..5] {
        c.event(&Event::Done(n.to_string()));
    }
    c.event(&Event::Start("frame".into()));
    c.event(&Event::Progress("frame".into(), 212_000_000, 592_000_000));
    let (running, value, percent) = (gui::parts(&c, true), c.value() as f32, format!("{} %", (c.value() * 100.0) as u32));
    let detail = format!("{} · {}", tf("of", &[&bytes(c.done), &bytes(c.total)]), lang::rate(7.1e6));
    a.set_parts(model(running.clone()));
    let still = gui::parts(&c, false);
    a.set_value(value);
    a.set_percent(percent.clone().into());
    a.set_remains(tf("remains", &["5"]).into());
    a.set_step_name(t("step-frame").into());
    a.set_step_detail(detail.clone().into());
    a.set_usb_out(lang::rate(7.1e6).into());
    a.set_usb_in(lang::rate(1.4e5).into());
    a.set_usb_out_on(true);
    a.set_usb_in_on(true);
    a.set_log("0:10  Fichiers de l'installateur : terminé\n0:30  Démarrage de l'installateur : terminé\n0:52  SteamOS : terminé".into());

    let ok = Facts { storage: 128, battery: Some(82), unlocked: Some(true), rates: &[60, 72, 80, 90, 104], meta: Some(Versions { build: meta::LAST.into(), name: meta::NAME.into(), ..Default::default() }), others: Default::default(), layout: String::new() };
    let bad = Facts { battery: Some(18), others: Others::Same, ..ok.clone() };
    let v7 = Versions { build: "oculus/vr_monterey/monterey:7.1.1/NGI77B/333700.3780.0:user/release-keys".into(), name: "v7".into(), ..Default::default() };
    let old = Facts { meta: Some(v7), ..ok.clone() };
    let checks = |f: &Facts, free, net| -> Vec<CheckLine> {
        work::checks(f, Some(free), Some(net))
            .iter()
            .map(|c| CheckLine {
                name: t(&format!("check-{}", c.id)).into(),
                value: c.value.clone().into(),
                help: c.help.clone().into(),
                ok: c.ok == Some(true),
                busy: false,
            })
            .collect()
    };
    let device = |name: &str, gb: u32, end: &str, ok: bool| Device {
        name: name.into(),
        detail: format!("{gb} {}, {}", t("unit-gb"), tf("serial-number", &[end])).into(),
        state: t(if ok { "compatible" } else { "incompatible" }).into(),
        ok,
    };
    a.set_devices(model(vec![
        device("Oculus Quest", 128, "1PEXAMPLE04F2A", true),
        device("Oculus Quest", 64, "1PEXAMPLE091C7", true),
        device("Meta Quest 2", 256, "1WEXAMPLE008D3", false),
        device("Pixel 8", 128, "EXAMPLE77B0", false),
    ]));
    a.set_wrong_name(tf("wrong-text", &["Meta Quest 2"]).into());
    a.set_model(format!("128 {}", t("unit-gb")).into());
    a.set_about(format!("{} · {}, Horizon OS v7", gui::capital(&tf("serial-number", &["1PEXAMPLE04F2A"])), tf("last-backup", &["2026-12-23"])).into());
    a.set_battery(tf("charging", &["82"]).into());
    a.set_battery_value(0.82);
    a.set_storage(tf("of", &[&bytes(41_000_000_000), &format!("128 {}", t("unit-gb"))]).into());
    a.set_storage_value(0.32);
    a.set_system(tf("version", &["1.0"]).into());
    a.set_update_news("•  Le streaming depuis le PC est plus réactif.\n•  Les mains tremblent moins quand les doigts bougent vite.\n•  La batterie tient plus longtemps en veille.".into());
    a.set_update_back(tf("update-keeps", &["1.0"]).into());
    a.set_previous("0.9".into());
    a.set_horizon_choices(model(vec![
        Choice { name: t("with-backup").into(), detail: format!("Horizon OS v7, Oculus Quest 1PEXAMPLE04F2A 2026-12-23, {}", bytes(18_200_000_000)).into() },
        Choice { name: t("as-new").into(), detail: "".into() },
    ]));

    type Set = Box<dyn Fn(&App)>;
    let step = |n: i32, v: f32, works: bool, failed: bool| {
        move |a: &App| {
            a.set_step(n);
            a.set_step_value(v);
            a.set_step_works(works);
            a.set_step_failed(failed);
        }
    };
    let home = |h: Headset, state: &'static str, message: String, next: &'static str| -> Set {
        Box::new(move |a: &App| {
            a.set_step(0);
            a.set_headset(h);
            a.set_headset_state(t(state).into());
            a.set_message(message.clone().into());
            a.set_system_next(if next.is_empty() { String::new() } else { tf("version-next", &[next]) }.into());
            a.set_update_title(tf("version-out", &["1.1"]).into());
            a.set_built("".into());
            a.set_can_keep(!matches!(h, Headset::Away | Headset::Horizon));
            a.set_backup_count("3".into());
            a.set_saves_count("12".into());
        })
    };
    let good = checks(&ok, 1 << 40, true);
    let wrong = checks(&bad, 120_000_000, false);
    let meta = checks(&old, 1 << 40, true);
    let usual = home(Headset::Usb, "state-usb", String::new(), "1.1");
    let mut pages: Vec<(&str, Page, Set)> = vec![
        (
            "app-update",
            Page::AppUpdate,
            Box::new(move |a| {
                step(0, 0.0, false, false)(a);
                a.set_job_state(tf("app-update-get", &["1.1"]).into());
                a.set_job_detail(tf("of", &[&bytes(6_300_000), &bytes(18_000_000)]).into());
                a.set_job_value(0.35);
                a.set_job_works(true);
            }),
        ),
        ("welcome", Page::Welcome, Box::new(step(0, 0.0, false, false))),
        (
            "driver",
            Page::Driver,
            Box::new(move |a| {
                step(1, 0.1, false, false)(a);
                a.set_job_state(t("driver-none").into());
                a.set_job_detail("".into());
                a.set_job_value(0.0);
                a.set_job_works(false);
            }),
        ),
        ("connect", Page::Connect, Box::new(step(1, 0.1, false, false))),
        ("choose", Page::Choose, Box::new(step(1, 0.35, false, false))),
        ("wrong", Page::Wrong, Box::new(step(1, 0.35, false, true))),
        (
            "checks",
            Page::Checks,
            Box::new(move |a| {
                step(1, 0.7, false, false)(a);
                a.set_checks(model(good.clone()));
                a.set_checks_ok(true);
            }),
        ),
        (
            "checks-failed",
            Page::Checks,
            Box::new(move |a| {
                step(1, 0.7, false, true)(a);
                a.set_checks(model(wrong.clone()));
                a.set_checks_ok(false);
            }),
        ),
        (
            "checks-meta",
            Page::Checks,
            Box::new(move |a| {
                step(1, 0.7, false, false)(a);
                a.set_checks(model(meta.clone()));
                a.set_checks_ok(true);
            }),
        ),
        ("locked", Page::Locked, Box::new(step(1, 0.8, false, true))),
        ("backup", Page::Backup, Box::new(step(2, 0.1, false, false))),
        (
            "backup-room",
            Page::Backup,
            Box::new(move |a| {
                step(2, 0.1, false, false)(a);
                a.set_backup_room(tf("room-low", &[&bytes(9_100_000_000), &bytes(23_400_000_000)]).into());
            }),
        ),
        (
            "backup-there",
            Page::Backup,
            Box::new(move |a| {
                step(2, 0.1, false, false)(a);
                a.set_backup_room("".into());
                a.set_backup_found(format!("Horizon OS v7, Oculus Quest 1PEXAMPLE04F2A 2026-12-23, {}", bytes(17_000_000_000)).into());
            }),
        ),
        (
            "backing-up",
            Page::BackingUp,
            Box::new(move |a| {
                step(2, 0.38, true, false)(a);
                a.set_wall_opacity(0.3);
                cable(a, less);
            }),
        ),
        (
            "backup-stopped",
            Page::BackupStopped,
            Box::new(move |a| {
                step(2, 0.38, false, true)(a);
                a.set_wall_opacity(0.0);
                a.set_backup_why(tf("backup-full", &["Documents"]).into());
                a.set_backup_help(tf("backup-full-help", &[&bytes(12_000_000_000)]).into());
            }),
        ),
        (
            "backup-unplugged",
            Page::BackupStopped,
            Box::new(move |a| {
                a.set_backup_unplugged(true);
                a.set_backup_why(t("backup-unplugged").into());
                a.set_backup_help(t("backup-unplugged-help").into());
            }),
        ),
        (
            "meta-offer",
            Page::MetaOffer,
            Box::new(move |a| {
                step(3, 0.05, false, false)(a);
                a.set_meta_versions("Horizon OS v7 → v50".into());
                a.set_meta_title(tf("meta-updating", &[meta::NAME]).into());
                a.set_meta_size(bytes(meta::SIZE).into());
                a.set_meta_time(tf("minutes", &[&gui::meta_minutes().to_string()]).into());
                a.set_meta_keeps(tf("meta-keeps", &["v7"]).into());
                a.set_meta_keeps_text(tf("meta-keeps-text", &["v7"]).into());
            }),
        ),
        (
            "meta-updating",
            Page::MetaUpdating,
            Box::new(move |a| {
                step(3, 0.2, true, false)(a);
                let mut c = Course::new(meta::STEPS);
                c.event(&Event::Start("send".into()));
                c.event(&Event::Progress("send".into(), 38, 100));
                a.set_parts(model(gui::parts(&c, true)));
                a.set_value(c.value() as f32);
                a.set_percent(format!("{} %", (c.value() * 100.0) as u32).into());
                a.set_remains(tf("remains", &["8"]).into());
                a.set_step_name(t("step-send").into());
                a.set_step_detail("".into());
            }),
        ),
        ("meta-asks", Page::MetaUpdating, Box::new(|a| a.set_meta_asks(true))),
        (
            "meta-stopped",
            Page::MetaStopped,
            Box::new(move |a| {
                a.set_meta_asks(false);
                step(3, 0.2, false, true)(a);
                a.set_meta_why(t("meta-refused").into());
                a.set_meta_help(t("meta-stopped-help").into());
            }),
        ),
        (
            "meta-closed",
            Page::MetaStopped,
            Box::new(move |a| {
                a.set_meta_why(t("err-updater").into());
                a.set_meta_help(t("err-updater-help").into());
            }),
        ),
        (
            "meta-unplugged",
            Page::MetaStopped,
            Box::new(|a| {
                a.set_meta_unplugged(true);
                a.set_meta_why(t("unplugged").into());
                a.set_meta_help(t("meta-unplugged-help").into());
            }),
        ),
        (
            "pads",
            Page::Pads,
            Box::new(move |a| {
                a.set_meta_unplugged(false);
                step(3, 0.45, true, false)(a);
                let pad = |side, f| Pad { side, firmware: Some(f) };
                a.set_pads(model(gui::pad_lines(&[pad(Side::Left, meta::PADS), pad(Side::Right, [1, 12, 1])])));
            }),
        ),
        (
            "pads-slow",
            Page::Pads,
            Box::new(|a| {
                a.set_pads_slow(true);
                a.set_pads(model(gui::pad_lines(&[])));
            }),
        ),
        (
            "confirm",
            Page::Confirm,
            Box::new(move |a| {
                step(3, 0.6, false, false)(a);
                a.set_backup_made(true);
            }),
        ),
        ("confirm-without", Page::Confirm, Box::new(|a| a.set_backup_made(false))),
        ("confirm-again", Page::Confirm, Box::new(|a| {
            a.set_again(true);
            a.set_local("2378d5e".into());
            a.set_installs(2);
        })),
        (
            "installing",
            Page::Installing,
            Box::new(move |a| {
                step(4, 0.45, true, false)(a);
                a.set_usb_out(lang::rate(7.1e6).into());
                a.set_usb_in(lang::rate(1.4e5).into());
                a.set_usb_out_on(true);
                a.set_cable_reads(false);
                a.set_parts(model(running.clone()));
                a.set_value(value);
                a.set_percent(percent.clone().into());
                a.set_remains(tf("remains", &["5"]).into());
                a.set_step_name(t("step-pkgs").into());
                a.set_step_more(format!("samba · {}", t("takes-long")).into());
                a.set_step_detail(detail.clone().into());
                a.set_again(false);
                a.set_local("".into());
                a.set_installs(0);
                a.set_wall_opacity(0.3);
                a.set_locked_open(true);
                // slow ones, all leaving now: spread along the cable once the picture is taken
                if !less {
                    a.set_dots_out(model(vec![3400, 4300, 5400, 7600, 12000]));
                    a.set_dots_in(model(vec![4200, 8000]));
                }
                // the longest tip of the language: the one that needs the most room
                let tips = lang::tips();
                a.set_tip((0..tips.len()).max_by_key(|i| tips[*i].chars().count()).unwrap_or(0) as i32);
            }),
        ),
        (
            "stopped",
            Page::Stopped,
            Box::new(move |a| {
                step(4, 0.45, false, true)(a);
                a.set_parts(model(still.clone()));
                a.set_wall_opacity(0.0);
                a.set_locked_open(false);
                a.set_remains("".into());
                a.set_stop(Stop::Failed);
                a.set_stop_why(tf("stopped-net", &["SteamVR"]).into());
                a.set_stop_help(t("stopped-net-help").into());
            }),
        ),
        (
            "waits-for-a-yes",
            Page::Stopped,
            Box::new(|a| {
                a.set_stop(Stop::Unplugged);
                a.set_meta_asks(true);
                a.set_stop_why("".into());
                a.set_stop_help(t("connect-2-text").into());
            }),
        ),
        (
            "unplugged",
            Page::Stopped,
            Box::new(|a| {
                a.set_stop(Stop::Unplugged);
                a.set_meta_asks(false);
                a.set_stop_why("".into());
                a.set_stop_help(t("unplugged-help").into());
            }),
        ),
        (
            "crashed",
            Page::Stopped,
            Box::new(|a| {
                a.set_stop(Stop::Crashed);
                a.set_stop_help(t("crashed-help").into());
            }),
        ),
        ("done", Page::Done, Box::new(step(4, 1.0, false, false))),
        ("headset", Page::Headset, home(Headset::Usb, "state-usb", String::new(), "1.1")),
        ("headset-current", Page::Headset, home(Headset::Usb, "state-usb", String::new(), "")), // (the website's)
        (
            "headset-built",
            Page::Headset,
            Box::new(|a| {
                a.set_system_next("".into());
                a.set_built(format!("{} 2378d5e", t("channel-dev")).into());
            }),
        ),
        ("headset-reverted", Page::Headset, home(Headset::Reverted, "state-usb", tf("reverted-help", &["1.1", "1.0"]), "1.1")),
        ("headset-away", Page::Headset, home(Headset::Away, "state-away", tf("away-seen", &["22:41"]), "")),
        ("headset-asleep", Page::Headset, home(Headset::Asleep, "state-asleep", t("asleep-help"), "")),
        ("headset-bootloader", Page::Headset, home(Headset::Bootloader, "state-bootloader", t("bootloader-help"), "")),
        ("headset-horizon", Page::Headset, home(Headset::Horizon, "state-horizon", t("horizon-help"), "")),
        (
            "headset-of-several",
            Page::Headset,
            Box::new(move |a| {
                usual(a);
                let one = |serial: &str, state: &str, there: bool, shown: bool, listed: bool| Known {
                    serial: serial.into(),
                    end: serial[serial.len() - 5..].into(),
                    state: t(state).into(),
                    there,
                    shown,
                    listed,
                };
                a.set_step(0);
                a.set_several(true);
                a.set_any_headset(true);
                a.set_serial("1PEXAMPLE04F2A".into());
                a.set_serial_end("04F2A".into());
                a.set_headsets(model(vec![
                    one("1PEXAMPLE04F2A", "state-usb", true, true, true),
                    one("1PEXAMPLE091C7", "state-away", false, false, true),
                    one("1PEXAMPLE0D3E8", "state-horizon", true, false, false),
                ]));
            }),
        ),
        ("help-of-several", Page::Help, Box::new(|_| {})),
        (
            "confirm-of-several",
            Page::Confirm,
            Box::new(|a| {
                a.set_step(3);
                a.set_backup_made(true);
                a.set_target(tf("serial-number", &["1PEXAMPLE04F2A"]).into());
            }),
        ),
        (
            "alone",
            Page::Headset,
            Box::new(|a| {
                a.set_step(0);
                a.set_several(false);
                a.set_serial("".into());
                a.set_target("".into());
            }),
        ),
        ("update", Page::Update, Box::new(|a| a.set_update_title("SteamOS 1.1".into()))),
        (
            "update-built",
            Page::Update,
            Box::new(|a| {
                a.set_update_built(true);
                a.set_update_news("".into());
                a.set_update_title(format!("SteamOS {} 2378d5e", t("channel-dev")).into());
            }),
        ),
        ("help-aside", Page::Help, Box::new(|a| a.set_aside(true))), // (opened from an installation that stopped)
        ("help", Page::Help, Box::new(|a| a.set_aside(false))),
        ("dead", Page::Dead, Box::new(|_| {})),
        ("horizon", Page::Horizon, Box::new(|a| {
            a.set_can_keep(true);
            a.set_keep_first(true);
            a.set_steamos_size(tf("at-most", &[&bytes(11_600_000_000)]).into());
            a.set_steamos_time(tf("minutes", &["9"]).into());
            a.set_keep_first_text(format!("{} ({}, {}) · {}", t("keep-first"), tf("at-most", &[&bytes(11_600_000_000)]), tf("minutes", &["9"]), tf("last-backup", &["2026-12-24 15:02"])).into());
        })),
        ("keep", Page::Keep, Box::new(|_| {})),
        ("keep-no-room", Page::Keep, Box::new(|a| a.set_steamos_room(tf("room-low", &[&bytes(5_200_000_000), &bytes(11_600_000_000)]).into()))),
        ("restore-none", Page::Restore, Box::new(|a| a.set_steamos_room("".into()))),
        ("restore", Page::Restore, Box::new(|a| {
            let one = |version: &str, day: &str, size: u64| Choice { name: format!("SteamOS {version}").into(), detail: format!("{day}, {}", bytes(size)).into() };
            a.set_steamos_choices(model(vec![one("1.1", "2026-12-24 15:02", 9_300_000_000), one("1.0", "2026-12-20 21:40", 7_800_000_000)]));
        })),
        ("confirm-restore", Page::Confirm, Box::new(|a| {
            a.set_step(3);
            a.set_step_value(0.6);
            a.set_backup_made(true);
            a.set_steamos_found(format!("SteamOS 1.1, 2026-12-24 15:02, {}", bytes(9_300_000_000)).into());
        })),
        ("keeping", Page::Operation, Box::new(move |a| {
            a.set_step(0);
            a.set_wall_opacity(0.0);
            let mut c = Course::new(&[("files", 5.0), ("boot", 45.0), ("copy", 330.0), ("check", 20.0), ("steamos", 45.0)]);
            c.event(&Event::Start("copy".into()));
            c.event(&Event::Progress("copy".into(), 5_400_000_000, 13_200_000_000));
            a.set_parts(model(gui::parts(&c, true)));
            a.set_value(c.value() as f32);
            a.set_percent(format!("{} %", (c.value() * 100.0) as u32).into());
            a.set_step_name(t("backup-copy").into());
            a.set_step_detail(tf("of", &[&bytes(c.done), &bytes(c.total)]).into());
            a.set_operation_title(t("keeping-steamos").into());
            a.set_remains(tf("remains", &["5"]).into());
            a.set_step_more("".into());
            a.set_operation_cancels(true);
            a.set_at_work(true);
            cable(a, less);
        })),
        // (the bar in the LED's colour, and the question before anything stops)
        ("keeping-led", Page::Operation, Box::new(|a| {
            gui::led_colours(a, [255, 128, 0]);
            a.set_led_live(true);
        })),
        ("keeping-cancel", Page::Operation, Box::new(|a| {
            a.set_led_live(false);
            a.set_cancel_asks(true);
        })),
        ("kept", Page::Operation, Box::new(|a| {
            a.set_cancel_asks(false);
            a.set_at_work(false);
            a.set_operation_title(t("steamos-kept").into());
            a.set_operation_end(format!("Oculus Quest 1PEXAMPLE04F2A 2026-12-24 SteamOS 1.1, {}", bytes(9_300_000_000)).into());
            a.set_operation_button(t("to-headset").into());
            a.set_operation_done(true);
            a.set_operation_folder(true);
        })),
        ("restored", Page::Operation, Box::new(|a| {
            a.set_operation_title(t("steamos-restored").into());
            a.set_operation_end(t("steamos-restored-end").into());
            a.set_operation_folder(false);
        })),
        (
            "operation",
            Page::Operation,
            Box::new(|a| {
                let mut c = Course::new(work::REPAIR);
                c.event(&Event::Start("system".into()));
                c.event(&Event::Progress("system".into(), 1, 4));
                a.set_parts(model(gui::parts(&c, true)));
                a.set_step_name(t("op-system-files").into());
                a.set_step_detail("".into());
                a.set_operation_title(t("repairing").into());
                a.set_operation_done(false);
                a.set_operation_cancels(false);
                a.set_remains(tf("remains", &["2"]).into());
            }),
        ),
        (
            "operation-done",
            Page::Operation,
            Box::new(|a| {
                a.set_operation_title(t("repaired").into());
                a.set_operation_end(t("repaired-end").into());
                a.set_operation_button(t("to-headset").into());
                a.set_operation_done(true);
            }),
        ),
        // --- the games' saves
        ("backup-saves", Page::Backup, Box::new(move |a| {
            step(2, 0.1, false, false)(a);
            a.set_backup_room("".into());
            a.set_backup_found("".into());
            a.set_saves_text(tf("saves-keep", &[&sum(12, 340_000_000).text()]).into());
        })),
        ("backing-up-saves", Page::BackingUp, Box::new(move |a| {
            a.set_cable(false);
            step(2, 0.2, true, false)(a);
            let mut c = Course::new(&[("saves", 40.0)]);
            c.event(&Event::Start("saves".into()));
            c.event(&Event::Progress("saves".into(), 120_000_000, 340_000_000));
            a.set_parts(model(gui::parts(&c, true)));
            a.set_value(c.value() as f32);
            a.set_percent(format!("{} %", (c.value() * 100.0) as u32).into());
            a.set_remains(t("remains-one").into());
            a.set_step_name(t("saves").into());
            a.set_step_detail(tf("of", &[&bytes(c.done), &bytes(c.total)]).into());
            a.set_saves_only(true);
        })),
        ("confirm-saves", Page::Confirm, Box::new(move |a| {
            step(3, 0.6, false, false)(a);
            a.set_steamos_found("".into());
            a.set_saves_made(format!("{}\n{}", gui::capital(&sum(12, 340_000_000).text()), t("saves-not-all")).into());
        })),
        ("done-saves", Page::Done, Box::new(move |a| {
            step(4, 1.0, false, false)(a);
            a.set_saves_back(gui::back_text(&Back { encore: true, partial: true, games: 12, ..Default::default() }).into());
        })),
        ("done-saves-failed", Page::Done, Box::new(|a| {
            a.set_saves_failed(true);
            a.set_saves_back(tf("saves-failed", &[&t("unplugged")]).into());
        })),
        ("headset-saves", Page::Headset, Box::new(|a| {
            a.set_step(0);
            a.set_can_saves(true);
        })),
        ("saves", Page::Saves, Box::new(|a| {
            let one = |of: &str, day: &str, n, size| Choice { name: format!("{of}, {day}").into(), detail: sum(n, size).text().into() };
            a.set_saves_choices(model(vec![one("SteamOS 1.1", "2026-12-24 15:02", 3, 12_000_000), one("Horizon OS v50", "2026-12-20 21:40", 12, 340_000_000)]));
        })),
        ("saves-none", Page::Saves, Box::new(|a| a.set_saves_choices(model(Vec::new())))),
        ("horizon-saves", Page::Horizon, Box::new(|a| a.set_saves_text(tf("saves-keep", &[&sum(3, 12_000_000).text()]).into()))),
        ("saves-back", Page::Operation, Box::new(|a| {
            a.set_operation_title(t("saves-back").into());
            let two = |n: usize| (0..n).map(|i| i.to_string()).collect::<Vec<_>>();
            a.set_operation_end(gui::back_text(&Back { games: 9, partly: two(4), missing: two(3), replaced: Some("x".into()), ..Default::default() }).into());
            a.set_operation_button(t("to-headset").into());
            a.set_operation_done(true);
            a.set_operation_folder(true);
        })),
        (
            "app-updated",
            Page::Headset,
            Box::new(|a| {
                a.set_app_updated(tf("app-updated", &["0.1.1"]).into());
                a.set_app_told(true);
            }),
        ),
        (
            "app-winget",
            Page::Headset,
            Box::new(|a| {
                a.set_app_updated(tf("app-update-winget", &["0.1.2", "winget upgrade nicolas-riera.Quest1-SteamOS"]).into());
                a.set_app_told(true);
            }),
        ),
        (
            "settings",
            Page::Headset,
            Box::new(|a| {
                a.set_app_told(false);
                a.set_settings_open(true);
            }),
        ),
        (
            "settings-winget",
            Page::Headset,
            Box::new(|a| {
                a.set_app_updated(tf("app-update-winget", &["0.1.2", "winget upgrade nicolas-riera.Quest1-SteamOS"]).into());
                a.set_app_by_winget(true);
                a.set_app_current(false);
            }),
        ),
    ];
    // the installing page as the headset's LED colours its bar (installer/agent.py): the two ends of the fade and half way,
    // its rainbow, and the end's green and red
    const LEDS: [(&str, [u8; 3]); 10] = [
        ("white", [255, 255, 255]),
        ("mid", [128, 164, 255]),
        ("blue", [0, 73, 255]),
        ("red", [255, 0, 0]),
        ("yellow", [255, 255, 0]),
        ("green", [0, 255, 0]),
        ("cyan", [0, 255, 255]),
        ("magenta", [255, 0, 255]),
        ("orange", [255, 128, 0]),
        ("lime", [128, 255, 0]),
    ];
    let after = pages.iter().position(|p| p.0 == "installing").unwrap() + 1;
    for (i, (name, rgb)) in LEDS.into_iter().enumerate() {
        let name: &'static str = Box::leak(format!("led-{name}").into_boxed_str());
        let set: Set = Box::new(move |a| {
            a.set_step(4);
            a.set_step_works(true);
            gui::led_colours(a, rgb);
            a.set_led_live(true);
        });
        pages.insert(after + i, (name, Page::Installing, set));
    }
    let weak = ui.as_weak();
    let mut at = 0;
    let mut waited = false;
    let timer = slint::Timer::default();
    timer.start(slint::TimerMode::Repeated, Duration::from_millis(120), move || {
        let ui = weak.unwrap();
        // the pages before one that is asked for still set their part of the state
        while let Some((n, p, set)) = pages.get(at) {
            let wanted = only.is_empty() || only.iter().any(|o| o == n);
            if !waited {
                set(&ui.global::<App>());
                if wanted {
                    ui.set_page_a(*p);
                    waited = true;
                    let long = ui.global::<App>().get_wall_opacity() > 0.0;
                    std::thread::sleep(Duration::from_millis(0));
                    WAIT.with(|w| w.set(if long { 24 } else { 5 }));
                    return;
                }
                at += 1;
                continue;
            }
            if WAIT.with(|w| w.replace(w.get().saturating_sub(1))) > 0 {
                return;
            }
            let s = ui.window().take_snapshot().unwrap();
            image::save_buffer(folder.join(format!("{n}.png")), s.as_bytes(), s.width(), s.height(), image::ColorType::Rgba8).unwrap();
            waited = false;
            at += 1;
        }
        let _ = slint::quit_event_loop();
    });
    ui.run().unwrap();
}

thread_local!(static WAIT: std::cell::Cell<u32> = const { std::cell::Cell::new(0) });

/// The cable of a backup: what is read from the headset, and next to nothing the other way.
fn cable(a: &App, less: bool) {
    a.set_cable(true);
    a.set_cable_reads(true);
    a.set_usb_out(lang::rate(0.0).into());
    a.set_usb_in(lang::rate(3.1e7).into());
    a.set_usb_out_on(false);
    a.set_dots_out(model(Vec::new()));
    if !less {
        a.set_dots_in(model(vec![2900, 3400, 4300, 5400, 7600, 12000]));
    }
}

fn sum(games: usize, bytes: u64) -> Sum {
    Sum { games, bytes }
}

/// Plain tiles in place of covers.
fn tiles(column: u32) -> Image {
    const COLOURS: [u32; 7] = [0x5b7fa6, 0x7a5ba6, 0xa65b7f, 0xa67f5b, 0x5ba68a, 0x5b9aa6, 0x6a6fb0];
    let mut p = slint::SharedPixelBuffer::<slint::Rgba8Pixel>::new(60, 95 * 6);
    for (i, px) in p.make_mut_slice().iter_mut().enumerate() {
        let (y, c) = (i as u32 / 60, COLOURS[((i as u32 / 60 / 95 * 3 + column * 2) % 7) as usize]);
        *px = slint::Rgba8Pixel { r: (c >> 16) as u8, g: (c >> 8) as u8, b: c as u8, a: if y % 95 < 90 { 255 } else { 0 } };
    }
    Image::from_rgba8(p)
}
