"""quest1-frame-settings, the SteamVR settings written before each start (device/holo-frame-mode.sh)."""
from pathlib import Path


def frame_settings(root):
    script = (Path(root) / "device/holo-frame-mode.sh").read_text(encoding="utf-8")
    start = script.index("cat > /usr/local/sbin/quest1-frame-settings <<")
    body = script[script.index("\n", start) + 1:script.index("\nEOF\n", start)]
    scope = {"__name__": "quest1_frame_settings"}
    exec(compile(body, "quest1-frame-settings", "exec"), scope)
    return scope["FRAME"], scope["PORT"]


def test_a_stream_does_not_change_the_refresh_rate(root):
    """SteamVR goes from its own preferred rate to Steam Link VR's as a stream starts, and back. The panels have one rate:
    two values there raised "SteamVR must be restarted" at each start and end of a stream (issue #157)."""
    frame, port = frame_settings(root)
    rate = frame["steamvr"]["preferredRefreshRate"]
    assert rate == frame["vrlink.client"]["preferredRefreshRate"]
    assert 71 < rate < 72.5
    assert "preferredRefreshRate" not in port.get("steamvr", {})


def test_steamvr_logs_to_memory(root, tmp_path):
    """vrcompositor's render thread writes to SteamVR's logs: not on the disk (2026-12-22, a line that took 425 ms)."""
    import json
    import os
    import types
    script = (Path(root) / "device/holo-frame-mode.sh").read_text(encoding="utf-8")
    start = script.index("cat > /usr/local/sbin/quest1-frame-settings <<")
    scope = {"__name__": "quest1_frame_settings"}
    exec(compile(script[script.index("\n", start) + 1:script.index("\nEOF\n", start)], "quest1-frame-settings", "exec"), scope)
    if not hasattr(os, "chown"):
        scope["os"] = types.SimpleNamespace(**{k: getattr(os, k) for k in dir(os)}, chown=lambda *a: None)
    paths = tmp_path / "openvrpaths.vrpath"
    paths.write_text(json.dumps({"config": ["c"], "log": ["/elsewhere/logs"], "runtime": ["/opt/steamvr"]}))
    logs = str(tmp_path / "steamvr" / "logs")
    for _ in range(2):
        scope["logs_in_memory"](str(paths), logs, os.stat(tmp_path))
        assert json.loads(paths.read_text()) == {"config": ["c"], "log": [logs], "runtime": ["/opt/steamvr"]}
        assert os.path.isdir(logs)
    paths.write_text("not json")  # left alone
    scope["logs_in_memory"](str(paths), logs, os.stat(tmp_path))
    assert paths.read_text() == "not json"
    assert scope["LOGS"].startswith("/tmp/") and script.count("rm -f /home/steamos/.local/share/Steam/logs/vr*.txt %s/vr*.txt" % scope["LOGS"]) == 1


def test_steamvr_logs_in_memory_have_a_limit(root, tmp_path):
    """In memory since 2026-12-22: the timer that drops old minidumps empties a log that grew over 8 MB."""
    import re
    import shutil
    import subprocess
    import sys
    import pytest
    text = (Path(root) / "device/holo-perf.sh").read_text(encoding="utf-8")
    line = re.search(r"^ExecStart=-/usr/bin/find (/tmp/steamvr/logs .*)$", text, re.M).group(1)
    if sys.platform == "win32" or not shutil.which("truncate"):
        pytest.skip("needs GNU find and truncate")
    (tmp_path / "small.txt").write_bytes(b"x" * 1000)
    with open(tmp_path / "big.txt", "wb") as big:
        big.write(b"x" * (9 << 20))
        big.flush()
        subprocess.run(["find"] + line.replace("/tmp/steamvr/logs", str(tmp_path)).split(), check=True)
        assert (tmp_path / "big.txt").stat().st_size == 0 and (tmp_path / "small.txt").stat().st_size == 1000
        big.write(b"y")  # its writer goes on: a hole, not 9 MB
        big.flush()
        assert (tmp_path / "big.txt").stat().st_blocks * 512 < 1 << 20


def test_settings_cut_short_do_not_keep_steamvr_from_starting(root, tmp_path):
    """The unit starts SteamVR after this script, for ever again when it fails: a steamvr.vrsettings that a power loss had
    cut short kept the headset black."""
    import json
    import os
    import types
    script = (Path(root) / "device/holo-frame-mode.sh").read_text(encoding="utf-8")
    start = script.index("cat > /usr/local/sbin/quest1-frame-settings <<")
    scope = {"__name__": "quest1_frame_settings"}
    exec(compile(script[script.index("\n", start) + 1:script.index("\nEOF\n", start)], "quest1-frame-settings", "exec"), scope)
    if not hasattr(os, "chown"):
        scope["os"] = types.SimpleNamespace(**{k: getattr(os, k) for k in dir(os)}, chown=lambda *a: None)
    settings = tmp_path / "steamvr.vrsettings"
    scope.update(P=str(settings), PATHS=str(tmp_path / "none"), LOGS=str(tmp_path / "steamvr" / "logs"))
    for broken in ('{"steamvr": {"forcedDri', "", "[]"):
        settings.write_text(broken)
        scope["main"]()
        assert json.loads(settings.read_text())["steamvr"]["forcedDriver"] == "quest1"
        assert (tmp_path / "steamvr.vrsettings.bad").read_text() == broken
    settings.write_text('{"steamvr": {"overlayMips": 3}}')
    scope["main"]()
    assert json.loads(settings.read_text())["steamvr"]["overlayMips"] == 3  # the user's own value stays


def test_a_new_installation_shows_the_room(root, tmp_path):
    """On, opaque video, but only the first time: SteamVR leaves out of its file a value that is its own default, so a room view
    turned off must not come back at the next start (2026-12-23)."""
    import json
    import os
    import types
    script = (Path(root) / "device/holo-frame-mode.sh").read_text(encoding="utf-8")
    start = script.index("cat > /usr/local/sbin/quest1-frame-settings <<")
    scope = {"__name__": "quest1_frame_settings"}
    exec(compile(script[script.index("\n", start) + 1:script.index("\nEOF\n", start)], "quest1-frame-settings", "exec"), scope)
    if not hasattr(os, "chown"):
        scope["os"] = types.SimpleNamespace(**{k: getattr(os, k) for k in dir(os)}, chown=lambda *a: None)
    p = tmp_path / "steamvr.vrsettings"
    scope.update(P=str(p), LOGS=str(tmp_path / "logs"), PATHS=str(tmp_path / "none"))
    scope["main"]()
    d = json.loads(p.read_text())
    assert (d["camera"]["roomView"], d["camera"]["roomViewStyle"]) == (2, 4)
    assert d["steamvr"]["forceFadeOnBadTracking"] is False  # no flash of SteamVR's grey as it starts
    del d["camera"]["roomView"], d["steamvr"]["forceFadeOnBadTracking"]
    p.write_text(json.dumps(d))
    scope["main"]()
    d = json.loads(p.read_text())
    assert "roomView" not in d["camera"] and "forceFadeOnBadTracking" not in d["steamvr"]


def test_the_very_first_start_has_the_settings(root, tmp_path):
    """SteamVR can start before Steam made its config folder: without these three, the power menu of the first setup is empty (#272)."""
    import json
    import os
    import types
    script = (Path(root) / "device/holo-frame-mode.sh").read_text(encoding="utf-8")
    start = script.index("cat > /usr/local/sbin/quest1-frame-settings <<")
    scope = {"__name__": "quest1_frame_settings"}
    exec(compile(script[script.index("\n", start) + 1:script.index("\nEOF\n", start)], "quest1-frame-settings", "exec"), scope)
    if not hasattr(os, "chown"):
        scope["os"] = types.SimpleNamespace(**{k: getattr(os, k) for k in dir(os)}, chown=lambda *a: None)
    p = tmp_path / "Steam" / "config" / "steamvr.vrsettings"
    scope.update(P=str(p), LOGS=str(tmp_path / "logs"), PATHS=str(tmp_path / "none"))
    scope["main"]()
    dashboard = json.loads(p.read_text())["dashboard"]
    assert dashboard["allowSystemSleep"] and dashboard["allowSystemShutdown"] and dashboard["allowSystemRestart"]


def test_steam_can_set_the_time_zone_and_the_name(root):
    """Steam calls SteamOS's helpers for them: without the first, the zone picked in the setup was lost (2026-12-23)."""
    text = (Path(root) / "device/holo-identity.sh").read_text(encoding="utf-8")
    rules = (Path(root) / "device/holo-frame-mode.sh").read_text(encoding="utf-8")
    for tool, verb, bus in (("timedatectl", "set-timezone", "timedate1"), ("hostnamectl", "set-hostname", "hostname1")):
        assert 'exec /usr/bin/%s %s "$1"' % (tool, verb) in text
        assert "> /usr/bin/steamos-polkit-helpers/steamos-%s\n" % verb in text
        assert bus in rules


def test_a_full_storage_does_not_keep_steamvr_from_starting(root, tmp_path, monkeypatch, capsys):
    """The settings of the last start stay, whole; the script ended with an error, and SteamVR's unit with it, for ever."""
    import builtins
    import errno
    import json
    import os
    script = (Path(root) / "device/holo-frame-mode.sh").read_text(encoding="utf-8")
    start = script.index("cat > /usr/local/sbin/quest1-frame-settings <<")
    scope = {"__name__": "quest1_frame_settings"}
    exec(compile(script[script.index("\n", start) + 1:script.index("\nEOF\n", start)], "quest1-frame-settings", "exec"), scope)
    p = tmp_path / "steamvr.vrsettings"
    p.write_text(json.dumps({"steamvr": {"mine": 1}}))
    monkeypatch.setattr(os, "chown", lambda *a: None, raising=False)
    scope.update(P=str(p), PATHS=str(tmp_path / "none"), LOGS=str(tmp_path / "logs"))
    real = builtins.open
    full = []

    def no_room(path, mode="r", *a, **k):
        f = real(path, mode, *a, **k)
        if "w" in mode and str(path).startswith(str(p)):
            full.append(path)

            def write(_):
                raise OSError(errno.ENOSPC, "No space left on device")
            return type("Full", (), {"__enter__": lambda s: s, "__exit__": lambda s, *e: f.close(), "write": lambda s, t: write(t)})()
        return f
    monkeypatch.setattr(builtins, "open", no_room)
    assert not scope["main"]() and full
    assert json.loads(p.read_text()) == {"steamvr": {"mine": 1}} and not os.path.exists(str(p) + ".tmp")
    assert "stay as they were" in capsys.readouterr().err
    monkeypatch.setattr(builtins, "open", real)
    # with room: written, once; the next start has nothing to change
    assert not scope["main"]()
    got = json.loads(p.read_text())
    assert got["steamvr"]["mine"] == 1 and got["driver_quest1"]["blocked_by_safe_mode"] is False
    before = os.stat(p).st_mtime_ns, p.read_text()
    monkeypatch.setattr(os, "replace", lambda *a: (_ for _ in ()).throw(AssertionError("written again")))
    scope["main"]()
    assert (os.stat(p).st_mtime_ns, p.read_text()) == before


def test_the_laser_works_on_undocked_windows(root):
    """On by default here whatever SteamVR's default, and the user's own choice stays: only an absent key is written (issue #209)."""
    frame, port = frame_settings(root)
    assert port["dashboard"]["inputCaptureEnabled"] is True
    assert "inputCaptureEnabled" not in frame["dashboard"]
