"""device/holo-steam-session.sh: who may reach Steam's screen over VNC."""
import re
from pathlib import Path


def test_vnc_is_not_open_to_the_wifi(root):
    """Its password is the same on every headset and public (this repository): on the Wi-Fi anyone could drive Steam."""
    text = (Path(root) / "device/holo-steam-session.sh").read_text(encoding="utf-8")
    line = re.search(r"^ExecStart=/usr/local/bin/x11vnc .*$", text, re.M).group(0)
    assert re.search(r" -allow (\S+)", line).group(1).split(",") == ["127.0.0.1", "192.168.77."]
