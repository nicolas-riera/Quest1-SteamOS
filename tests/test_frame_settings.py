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
