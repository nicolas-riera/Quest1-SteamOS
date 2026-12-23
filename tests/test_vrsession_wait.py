"""quest1-wait-steam (device/holo-frame-mode.sh): vrcmd waits for Steam's current run to finish
startup before connecting, so vrserver's StartVRDashboard does not arrive while Steam is still
starting (#1, 2026-12-18): its UI's start after the login since 2026-12-21. The shell script is taken out of the installer heredoc and run against a
fake systemctl and log file, with its constants shortened. What only the headset confirms is the real
timing (docs/performance.md, 2026-12-18)."""
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

import pytest

from conftest import ROOT

SOURCE = Path(ROOT) / "device" / "holo-frame-mode.sh"
MARK = "System startup time: 8.90 seconds"
UI_MARK = "SteamUI: VERBOSE: SteamApp Init - After Login total time: 1255.84 ms"


def sh_or_skip():
    sh = shutil.which("sh")
    if not sh or sys.platform == "win32":
        pytest.skip("no POSIX sh on this PC")
    return sh


def linux_or_skip():
    # The script reads /proc/uptime and uses GNU stat -c: macOS CI has neither.
    if not Path("/proc/uptime").exists():
        pytest.skip("quest1-wait-steam needs Linux (/proc)")


def write_lf(path, text):
    # Path.write_text(newline=) needs Python 3.10; macOS CI has 3.9.
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


LOGGED_IN = '"users"\n{\n\t"1"\n\t{\n\t\t"AccountName"\t\t"someone"\n\t}\n}\n'


def script_for(tmp_path, min_ms=250, login_ms=400, max_ms=1200):
    text = SOURCE.read_text(encoding="utf-8")
    body = text.split("cat > /usr/local/sbin/quest1-wait-steam <<'EOF'\n", 1)[1].split("\nEOF\n", 1)[0]
    assert "LOGS=/home/steamos/.local/share/Steam/logs" in body
    body = body.replace("LOGS=/home/steamos/.local/share/Steam/logs", "LOGS=%s" % tmp_path)
    body = body.replace("MIN_MS=8000", "MIN_MS=%d" % min_ms)
    body = body.replace("LOGIN_MS=5000", "LOGIN_MS=%d" % login_ms)
    body = body.replace("MAX_MS=20000", "MAX_MS=%d" % max_ms)
    users = tmp_path / "loginusers.vdf"
    if not users.exists():
        users.write_text(LOGGED_IN)
    assert "USERS=/home/steamos/.local/share/Steam/config/loginusers.vdf\n" in body
    body = body.replace("USERS=/home/steamos/.local/share/Steam/config/loginusers.vdf", "USERS=%s" % users)
    p = tmp_path / "quest1-wait-steam"
    write_lf(p, body)
    return p


def fake_systemctl(tmp_path, epoch):
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir(exist_ok=True)
    p = bin_dir / "systemctl"
    write_lf(p, "#!/bin/sh\necho '%s'\n" % epoch)
    p.chmod(0o755)
    return str(bin_dir)


def run_script(script, bin_dir):
    env = dict(os.environ)
    env["PATH"] = "%s%s%s" % (bin_dir, os.pathsep, env.get("PATH", ""))
    return subprocess.Popen(["sh", str(script)], env=env)


def test_unit_uses_the_wait_not_a_fixed_sleep():
    text = SOURCE.read_text(encoding="utf-8")
    unit = text.split("cat > /etc/systemd/system/quest1-vrsession.service <<EOF\n", 1)[1].split("\nEOF\n", 1)[0]
    assert "ExecStartPre=/usr/local/sbin/quest1-wait-steam" in unit
    assert "ExecStartPre=/bin/sleep 8" not in unit
    for name in ("quest1-wait-steam", "chmod 755 /usr/local/sbin/quest1-wait-steam"):
        assert name in text
    assert "/usr/local/sbin/quest1-powerbutton /usr/local/sbin/quest1-wait-steam" in text


def stamp(epoch=None):
    return time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(epoch))


def test_waits_for_the_ui_of_the_current_run(tmp_path):
    """Steam quits when VR connects before its UI is done with the login, however long after its startup line."""
    sh_or_skip()
    linux_or_skip()
    now = int(time.time())
    log, ui = tmp_path / "console_log.txt", tmp_path / "webhelper_js.txt"
    # the old lines predate the current steam.service start: they are not this run's
    log.write_text("[%s] %s\n" % (stamp(now - 120), MARK))
    ui.write_text("[%s] %s\n" % (stamp(now - 119), UI_MARK))
    bin_dir = fake_systemctl(tmp_path, "@%d" % (now - 10))
    script = script_for(tmp_path, min_ms=250, login_ms=3000, max_ms=5000)
    p = run_script(script, bin_dir)
    time.sleep(0.35)
    with log.open("a") as f:
        f.write("[%s] STARTUP gamepad main window painted at +7925ms after launch\n[%s] %s\n" % (stamp(), stamp(), MARK))
    time.sleep(0.9)
    assert p.poll() is None, "Steam's startup time is too early for StartVRDashboard"
    written = time.monotonic()
    with ui.open("a") as f:
        f.write("[%s] %s\n" % (stamp(), UI_MARK))
    assert p.wait(timeout=5) == 0
    assert time.monotonic() - written < 1.0


def test_goes_on_without_a_login(tmp_path):
    """The sign-in page (first start, no network): no line of the UI after a login."""
    sh_or_skip()
    linux_or_skip()
    log = tmp_path / "console_log.txt"
    log.write_text("")
    bin_dir = fake_systemctl(tmp_path, "@%d" % (time.time() - 5))
    script = script_for(tmp_path, min_ms=100, login_ms=600, max_ms=5000)
    p = run_script(script, bin_dir)
    time.sleep(0.3)
    written = time.monotonic()
    log.write_text("[%s] %s\n" % (stamp(), MARK))
    assert p.wait(timeout=4) == 0
    assert 0.5 <= time.monotonic() - written < 1.8


def test_accepts_a_marker_from_the_current_run_without_polling(tmp_path):
    sh_or_skip()
    linux_or_skip()
    now = int(time.time())
    log = tmp_path / "webhelper_js.txt"
    log.write_text("[%s] %s\n" % (time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(now - 3)), UI_MARK))
    bin_dir = fake_systemctl(tmp_path, "@%d" % (now - 10))
    script = script_for(tmp_path, min_ms=250, max_ms=2000)
    t0 = time.monotonic()
    r = subprocess.run(["sh", str(script)], env={**os.environ, "PATH": bin_dir + os.pathsep + os.environ["PATH"]},
                       timeout=5)
    elapsed = time.monotonic() - t0
    assert r.returncode == 0
    # ready at once: only the minimum
    assert 0.2 <= elapsed < 1.2, elapsed


def test_bounded_when_steam_never_finishes(tmp_path):
    sh_or_skip()
    linux_or_skip()
    now = int(time.time())
    log = tmp_path / "console_log.txt"
    log.write_text("")
    bin_dir = fake_systemctl(tmp_path, "@%d" % now)
    script = script_for(tmp_path, min_ms=250, max_ms=700)
    t0 = time.monotonic()
    r = subprocess.run(["sh", str(script)], env={**os.environ, "PATH": bin_dir + os.pathsep + os.environ["PATH"]},
                       timeout=5)
    elapsed = time.monotonic() - t0
    assert r.returncode == 0
    assert 0.6 <= elapsed < 1.8, elapsed


def test_bounded_when_steam_is_not_active(tmp_path):
    sh_or_skip()
    linux_or_skip()
    log = tmp_path / "console_log.txt"
    log.write_text("")
    bin_dir = fake_systemctl(tmp_path, "")
    script = script_for(tmp_path, min_ms=250, max_ms=400)
    t0 = time.monotonic()
    r = subprocess.run(["sh", str(script)], env={**os.environ, "PATH": bin_dir + os.pathsep + os.environ["PATH"]},
                       timeout=5)
    elapsed = time.monotonic() - t0
    assert r.returncode == 0
    assert elapsed < 1.2, elapsed


@pytest.mark.parametrize("initial", ["missing", "rotated", "truncated"])
def test_log_created_or_replaced_during_start(tmp_path, initial):
    sh_or_skip()
    linux_or_skip()
    log = tmp_path / "webhelper_js.txt"
    if initial != "missing":
        log.write_text("old run\n" * 100)
    bin_dir = fake_systemctl(tmp_path, "@%d" % (time.time() - 5))
    script = script_for(tmp_path, min_ms=100, max_ms=1800)
    p = run_script(script, bin_dir)
    try:
        time.sleep(0.35)
        assert p.poll() is None
        if initial == "rotated":
            log.rename(tmp_path / "previous")
        log.write_text("[%s] %s\n" % (time.strftime("%Y-%m-%d %H:%M:%S"), UI_MARK))
        assert p.wait(timeout=1.2) == 0
    finally:
        if p.poll() is None:
            p.kill()
            p.wait(timeout=2)


# Units started with SteamVR that may connect to vrserver before Steam's startup is over. A Utility client (pairing)
# does not start vrcompositor; quest1-vrsession is the wait itself.
EARLY_OK = {"q1-pairing", "quest1-vrsession"}


def steamvr_units():
    """{unit name: its [Unit] text} for every unit the device scripts hang on quest1-steamvr.service."""
    units = {}
    for script in sorted((Path(ROOT) / "device").glob("*.sh")):
        text = script.read_text(encoding="utf-8")
        wanted = set(re.findall(r"add-wants quest1-steamvr\.service ([\w@.-]+)\.service", text))
        for m in re.finditer(r"cat > /etc/systemd/system/([\w@.-]+)\.service <<'?(\w+)'?\n(.*?)\n\2\n", text, re.S):
            name, body = m.group(1), m.group(3)
            if name in wanted or "WantedBy=quest1-steamvr.service" in body:
                units[name] = body.split("[Service]", 1)[0]
    return units


def test_steamvr_clients_start_after_the_steam_wait():
    # 2026-12-21 (#156): q1-handviz's VR_Init started vrcompositor at Steam's paint, its StartVRDashboard reached Steam
    # ~2 s before "System startup time", and Steam quit once at every boot though vrcmd waited.
    units = steamvr_units()
    for name in ("q1-handviz", "q1-camoverlay", "q1-ptprovider", "quest1-apps", "q1-perfhud", "quest1-frame-dashboard"):
        assert name in units, name
    for name, head in units.items():
        if name in EARLY_OK:
            continue
        after = " ".join(l.split("=", 1)[1] for l in head.splitlines() if l.startswith("After="))
        assert "quest1-vrsession.service" in after.split(), "%s starts before Steam's startup is over" % name


def test_the_first_boot_setup_does_not_wait_for_steam(tmp_path):
    """Nobody is logged in: neither line comes, the wait ran out and SteamVR met Steam in the middle of its start (2026-12-23)."""
    sh_or_skip()
    linux_or_skip()
    setup = tmp_path / "steamos-oobe-image"
    setup.write_text("")
    script = script_for(tmp_path, min_ms=250, max_ms=9000)
    text = script.read_text(encoding="utf-8")
    assert "SETUP=/etc/steamos-oobe-image\n" in text
    write_lf(script, text.replace("SETUP=/etc/steamos-oobe-image", "SETUP=%s" % setup))
    t0 = time.monotonic()
    assert run_script(script, fake_systemctl(tmp_path, "@%d" % time.time())).wait(timeout=5) == 0
    assert 0.2 < time.monotonic() - t0 < 3


@pytest.mark.parametrize("users", [None, '"users"\n{\n}\n'])
def test_nor_does_a_later_start_without_a_login(tmp_path, users):
    """The setup restarts the headset before the login, the file of the first boot gone: Steam quit once again (2026-12-23)."""
    sh_or_skip()
    linux_or_skip()
    script = script_for(tmp_path, min_ms=250, max_ms=9000)
    (tmp_path / "loginusers.vdf").unlink()
    if users is not None:
        (tmp_path / "loginusers.vdf").write_text(users)
    t0 = time.monotonic()
    assert run_script(script, fake_systemctl(tmp_path, "@%d" % time.time())).wait(timeout=5) == 0
    assert 0.2 < time.monotonic() - t0 < 3


def test_steam_waits_for_steamvr_during_the_setup(tmp_path):
    sh = sh_or_skip()
    text = (Path(ROOT) / "device" / "holo-steam-session.sh").read_text(encoding="utf-8")
    steam = text.split("cat > /usr/local/bin/steam-q1 <<'EOF'\n", 1)[1].split("\nEOF\n", 1)[0]
    start = steam.index("users=/home/steamos/.local/share/Steam/config/loginusers.vdf\n")
    wait = steam[start:steam.index("\nfi\n", start) + 4]
    assert start < steam.index("$S/steamrtarm64/steam \"${args[@]}\"")
    # SteamVR is there at the third look; with a login and without the setup nothing is waited for
    for setup, login, looks in ((True, False, 3), (False, False, 3), (True, True, 3), (False, True, 0)):
        f, u, count = (tmp_path / ("%s-%s-%s" % (n, setup, login)) for n in ("setup", "users", "count"))
        f.write_text("") if setup else None
        u.write_text(LOGGED_IN) if login else None
        fake = 'pgrep() { echo >> "%s"; [ "$(wc -l < "%s")" -ge 3 ]; }\nsleep() { :; }\n' % (count.as_posix(), count.as_posix())
        r = subprocess.run([sh, "-c", fake + wait.replace("/etc/steamos-oobe-image", f.as_posix())
                            .replace("/home/steamos/.local/share/Steam/config/loginusers.vdf", u.as_posix())], timeout=10)
        assert r.returncode == 0
        assert (len(count.read_text().splitlines()) if count.exists() else 0) == looks
