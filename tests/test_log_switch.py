"""quest1-log (device/q1-log.py): one switch for our logs (#116).

No headset: the setting file and systemd's drop-in folder are replaced by temporary ones, and systemctl is not run.
The layer's side (its file capped, nothing logged when off) is src/vklayer-steamvr/test_logcap.c; what only the
headset shows (the services silent in the journal after a reboot) is in docs/rootfs-build.md, "Logs".
"""
import importlib.util
import re
import subprocess
from pathlib import Path
from unittest.mock import patch

import pytest

from conftest import ROOT

SOURCE = Path(ROOT) / "device" / "q1-log.py"


@pytest.fixture
def m(tmp_path):
    spec = importlib.util.spec_from_file_location("q1_log", SOURCE)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    mod.CONF = str(tmp_path / "etc" / "quest1" / "log.conf")
    mod.UNITS_DIR = str(tmp_path / "units")
    with patch.object(mod.subprocess, "run") as run:
        mod.run = run
        yield mod


def dropins(m):
    return sorted(p.parent.name for p in Path(m.UNITS_DIR).glob(f"*/{m.DROPIN}"))


def test_default_is_on_and_writes_nothing(m):
    assert m.read_state() == "on"
    assert m.main(["quest1-log", "apply"]) == 0
    assert Path(m.CONF).read_text(encoding="utf-8").strip().endswith("log=on")
    assert dropins(m) == []


def test_off_then_on(m, capsys):
    (Path(m.UNITS_DIR) / "monado.service.d").mkdir(parents=True)
    (Path(m.UNITS_DIR) / "monado.service.d" / "10-other.conf").write_text("[Service]\n")  # someone else's
    assert m.main(["quest1-log", "off"]) == 0
    assert m.read_state() == "off"
    assert dropins(m) == sorted(u + ".d" for u in m.UNITS)
    text = (Path(m.UNITS_DIR) / "steam.service.d" / m.DROPIN).read_text(encoding="utf-8")
    assert "LogLevelMax=notice" in text
    text = (Path(m.UNITS_DIR) / "q1-hangwatch.service.d" / m.DROPIN).read_text(encoding="utf-8")
    assert "[Unit]\nConditionPathExists=!/\n" in text  # it writes to /dev/kmsg, which LogLevelMax does not reach
    assert m.main(["quest1-log", "on"]) == 0
    assert m.read_state() == "on" and dropins(m) == []
    assert (Path(m.UNITS_DIR) / "monado.service.d" / "10-other.conf").exists()  # left alone
    assert not (Path(m.UNITS_DIR) / "steam.service.d").exists()  # ours, emptied: gone


def test_apply_keeps_the_setting_and_is_idempotent(m):
    m.main(["quest1-log", "off"])
    assert m.apply("off") is False  # nothing to write again
    Path(m.CONF).unlink()
    Path(m.CONF).write_text("log = off  # set by hand\n")
    m.main(["quest1-log", "apply"])
    assert m.read_state() == "off" and len(dropins(m)) == len(m.UNITS)


def test_ovrstub_never_switched(m):
    # holo-android-tracking.sh waits for a line of android-ovrstub's journal output
    assert "android-ovrstub.service" not in m.UNITS
    tracking = (Path(ROOT) / "device" / "holo-android-tracking.sh").read_text(encoding="utf-8")
    for unit in re.findall(r"journalctl -u (\S+)", tracking):
        assert unit + ".service" not in m.UNITS and unit not in m.UNITS


@pytest.mark.parametrize("text,state", [
    ("log=off\n", "off"), ("  log = off\r\n", "off"), ("log=on\n", "on"), ("log=offline\n", "on"),
    ("# log=off\n", "on"), ("logx=off\n", "on"), ("log=off\nlog=on\n", "on"), ("", "on"),
])
def test_reads_like_the_layer(m, text, state):
    # the same answers as q1_log_enabled in src/vklayer-steamvr/quest1_logcap.h (test_logcap.c)
    Path(m.CONF).parent.mkdir(parents=True, exist_ok=True)
    Path(m.CONF).write_text(text)
    assert m.read_state() == state


def test_installed_by_the_image():
    install = (Path(ROOT) / "device" / "install-image.sh").read_text(encoding="utf-8")
    assert "sh holo-logs.sh install" in install


def test_follows_the_settings_page(m, tmp_path):
    m.FROM_PAGE = str(tmp_path / "quest1-logs")
    m.main(["quest1-log", "on"])
    assert m.main(["quest1-log", "follow"]) == 0 and m.read_state() == "on"  # no file yet: nothing
    Path(m.FROM_PAGE).write_text("off\n")
    m.main(["quest1-log", "follow"])
    assert m.read_state() == "off" and len(dropins(m)) == len(m.UNITS)
    Path(m.FROM_PAGE).write_text("maybe; reboot\n")  # written by user steamos: only on or off is taken
    m.main(["quest1-log", "follow"])
    assert m.read_state() == "off"
    Path(m.FROM_PAGE).write_text("on")
    m.main(["quest1-log", "follow"])
    assert m.read_state() == "on" and dropins(m) == []


def test_the_install_chooses(tmp_path):
    import importlib
    import sys
    sys.path.insert(0, str(Path(ROOT) / "installer"))
    try:
        parts = importlib.import_module("parts")
    finally:
        sys.path.pop(0)
    root = tmp_path / "root"
    parts.write_log_conf(str(root), "off")
    spec = importlib.util.spec_from_file_location("q1_log_b", SOURCE)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    mod.CONF = str(root / "etc" / "quest1" / "log.conf")
    assert mod.read_state() == "off"  # holo-logs.sh's apply then keeps it
    parts.write_log_conf(str(root), "on")
    assert mod.read_state() == "on"
    agent = (Path(ROOT) / "installer" / "agent.py").read_text(encoding="utf-8")
    assert '"--logs", "off" if b.get("logs") == "off" else "on"' in agent  # anything but "off" from the app: on
    for name in ("gui.rs", "cli.rs"):
        app = (Path(ROOT) / "app" / "src" / name).read_text(encoding="utf-8")
        assert "logs: true, tell" in app and "logs: false" not in app, name
    for name in ("update.py", "remote.py"):
        text = (Path(ROOT) / "installer" / name).read_text(encoding="utf-8")
        assert re.search(r'"--logs", choices=\("on", "off"\), default="on"', text), name
    assert 'logs="on"' in (Path(ROOT) / "installer" / "parts.py").read_text(encoding="utf-8")


def _walk(node):
    if isinstance(node, dict):
        yield node
        for v in node.values():
            yield from _walk(v)
    elif isinstance(node, list):
        for v in node:
            yield from _walk(v)


def test_page_and_driver_agree():
    import json
    res = Path(ROOT) / "src" / "steamvr-quest1" / "quest1" / "resources" / "settings"
    schema = json.loads((res / "quest1_settingsschema.json").read_text(encoding="utf-8"))
    assert "/settings/driver_quest1/logs" in [n.get("name") for n in _walk(schema)]
    defaults = json.loads((res / "default.vrsettings").read_text(encoding="utf-8"))
    assert defaults["driver_quest1"]["logs"] is True
    driver = (Path(ROOT) / "src" / "steamvr-quest1" / "driver_quest1.cpp").read_text(encoding="utf-8")
    assert '"/tmp/quest1-logs"' in driver
    assert 'FROM_PAGE = "/tmp/quest1-logs"' in SOURCE.read_text(encoding="utf-8")
    units = (Path(ROOT) / "device" / "holo-logs.sh").read_text(encoding="utf-8")
    assert "PathChanged=/tmp/quest1-logs" in units and "systemctl enable q1-log.path" in units


def installed_units():
    """The services our install scripts write: a heredoc into a .service file, or tracking's unit() and the HALs' hal()."""
    names = set()
    for f in [*Path(ROOT, "device").glob("*.sh"), *Path(ROOT, "src").rglob("*.sh"), *Path(ROOT, "installer").glob("*.py")]:
        text = f.read_text(encoding="utf-8")
        names |= set(re.findall(r'cat\s*>\s*"?(?:\$\{?\w+\}?|/etc/systemd/(?:system|user))/([\w@-]+)\.service"?\s*<<', text))
        if f.name in ("holo-android-tracking.sh", "holo-android-hals.sh"):
            names |= {"android-" + n for n in re.findall(r'^\s*(?:unit|hal) ([\w-]+) "', text, re.M)}
    return {n + ".service" for n in names}


def test_every_service_we_install_follows_the_switch(m):
    units = installed_units()
    assert {"monado.service", "android-sensors-hal.service", "android-gralloc.service", "q1-wmr.service"} <= units
    assert sorted(units - set(m.UNITS) - set(m.EXEMPT)) == []
    assert not set(m.UNITS) & set(m.EXEMPT)


def test_pairing_logs_no_serial():
    text = (Path(ROOT) / "src" / "q1pairing" / "q1pairing.cpp").read_text(encoding="utf-8")
    logged = [l for l in text.splitlines() if re.search(r"\bLog\(", l) and re.search(r"serial\.c_str|Serial\(\)", l)]
    assert logged == []


def test_stall_records_follow_the_switch():
    # vrlink's stall records (~/.local/share/quest1/stalls) went on being written with the logs off (2026-12-23)
    c = (Path(ROOT) / "src" / "v4l2shim" / "quest1_vrlink.c").read_text(encoding="utf-8")
    start = c[c.index("static void rec_start(void)"):]
    start = start[:start.index("\n}\n")]
    assert start.index("q1_log_enabled(Q1_LOG_CONF)") < start.index("pthread_create")
    assert c.count("rec_thread,") == 1


def shipped():
    """Our sources that reach a headset: (path from the root, text). Not Venture's code, tests, benches."""
    for top in ("device", "src", "initrd"):
        for f in Path(ROOT, top).rglob("*"):
            name = f.relative_to(ROOT).as_posix()
            if f.is_file() and f.suffix in ("", ".sh", ".py", ".c", ".cpp", ".h") and "test" not in name and "/." not in name:
                yield name, f.read_text(encoding="utf-8", errors="replace")


def test_what_writes_to_the_kernels_log_knows_the_switch(m):
    """2026-12-25: q1-hangwatch and q1-memguard went on writing to /dev/kmsg with the logs off: no drop-in reaches that."""
    writers = {n for n, text in shipped() if re.search(r'(open\(|>\s*|:-)"?/dev/kmsg', text)}
    look = {"device/holo-perf.sh", "src/memguard/q1_memguard.c", "src/q1led/q1led.c"}
    never_started = {"src/hangwatch/q1_hangwatch.c"}
    # no system runs there, so no setting: the start before the root is mounted, a charge with the headset off. A few lines, in RAM
    before_or_after = {"initrd/init", "initrd/q1bootmenu.c", "initrd/q1charger.c", "device/q1-charge-poweroff.sh"}
    assert writers - {"device/q1-log.py"} == look | never_started | before_or_after
    for name in look:
        assert re.search(r"q1_log_enabled|/etc/quest1/log\.conf", Path(ROOT, name).read_text(encoding="utf-8")), name
    assert m.ONLY_LOGS == ("q1-hangwatch.service",)


def test_what_systemd_run_starts_follows_the_switch(m):
    """Such a service is written nowhere, so installed_units() does not see it."""
    found = {}
    for name, text in shipped():
        for call in re.findall(r"^.*systemd-run.*$", text, re.M):
            unit = re.search(r"--unit[= ]([\w-]+)", call)
            if unit and not call.lstrip().startswith("#"):
                found[unit[1] + ".service"] = name
    assert {"q1-hands-repair.service", "quest1-sleep-wake-.service"} <= set(found)
    assert {u: n for u, n in found.items() if u not in m.UNITS} == {}


def test_encores_log_knows_the_switch(build_native, tmp_path):
    exe = build_native('#include "encore/logs.h"\nint main(int, char** v) { return encore::logs_wanted(v[1]) ? 0 : 1; }',
                       lang="c++", flags=["-std=c++20", "-I" + str(Path(ROOT, "src/questgames/files/src"))])
    conf = tmp_path / "log.conf"
    assert subprocess.run([exe, conf]).returncode == 0  # no setting
    for text, off in (("log=off\n", 1), ("  log = off\r\n", 1), ("log=on\n", 0), ("log=offline\n", 0), ("# log=off\n", 0),
                      ("log=off\nlog=on\n", 0), ("logx=off\n", 0)):
        conf.write_text(text)
        assert subprocess.run([exe, conf]).returncode == off, text
    cli = Path(ROOT, "src/questgames/files/src/encore/cli.cpp").read_text(encoding="utf-8")
    assert cli.index("if (encore::logs_wanted())") < cli.index("log::set_file(")
