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
