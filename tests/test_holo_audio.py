"""holo-audio start (device/holo-audio.sh), with its ALSA and systemd commands replaced by stubs that log their calls.

quest1-standby runs `holo-audio start` again after each kernel suspend (the codec's mixer is reset). That call must
not restart PipeWire: Steam's web helper never reconnects its audio, and Steam stayed silent after the first real
suspend (2026-12-16). Only the call that makes the card (at boot) restarts PipeWire.
"""
import re
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

from conftest import ROOT

SOURCE = Path(ROOT) / "device" / "holo-audio.sh"


def function(text, name):
    """The shell function `name() { ... }`, up to its closing brace at the start of a line."""
    return name + "() {" + text.split(f"\n{name}() {{", 1)[1].split("\n}\n", 1)[0] + "\n}\n"


def run_start(tmp_path):
    bash = shutil.which("bash")
    if not bash or sys.platform == "win32":  # Windows' bash may be WSL's, which sees other paths
        pytest.skip("no POSIX bash on this PC")
    text = SOURCE.read_text(encoding="utf-8")
    log = tmp_path / "calls"
    script = f"""
L={tmp_path}/run UCMDIR={tmp_path}/ucm
log() {{ echo "$*" >> {log}; }}
card_index() {{ echo 0; }}  # the card exists: the call after a resume
amixer() {{ log amixer "$@"; }}
alsaucm() {{ log alsaucm "$@"; }}
systemctl() {{ log systemctl "$@"; }}
pgrep() {{ :; }}
chrt() {{ :; }}
{function(text, "output")}
{function(text, "start")}
start
"""
    r = subprocess.run([bash, "-c", script], stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=30)
    assert r.returncode == 0, r.stderr
    return log.read_text().splitlines()


def test_start_again_keeps_pipewire(tmp_path):
    calls = run_start(tmp_path)
    assert any(c.startswith("amixer") for c in calls)  # the mixer is set up again
    assert any(c.startswith("alsaucm") for c in calls)
    assert not [c for c in calls if "restart" in c and "quest1-jack" not in c], calls


def test_start_reads_the_headphone_jack_again(tmp_path):
    """The start routes the sound to the speakers; quest1-jack, which knows about the headphones, must look again
    after it, or they stay silent after a sleep."""
    calls = run_start(tmp_path)
    speaker = next(i for i, c in enumerate(calls) if c.startswith("alsaucm") and "_enadev Speaker" in c)
    jack = [i for i, c in enumerate(calls) if "restart" in c and "quest1-jack.service" in c]
    assert jack and jack[0] > speaker, calls


def test_soc_video_nodes_are_not_cameras():
    """WirePlumber opened the tracking cameras' sensors, the decoder and the rotator at each boot, and offered two of
    them to apps as cameras (2026-12-22). A USB webcam must still get through."""
    text = SOURCE.read_text(encoding="utf-8")
    conf = re.search(r"50-quest1-video\.conf <<'EOF'\n(.*?)\nEOF\n", text, re.S).group(1)
    rule = re.search(r'device\.name = "~([^"]+)"', conf).group(1)
    # WirePlumber's own names (monitors/v4l2/name-device.lua), as on the headset
    for name in ("platform-c900000.qcom_mdss_rotator", "platform-ca0c000.qcom_cci_oculus_camera_0",
                 "platform-caa0000.qcom_jpeg", "platform-cc00000.qcom_vidc", "platform-cc00000.qcom_vidc.2"):
        assert re.search(rule, "v4l2_device." + name), name
    assert not re.search(rule, "v4l2_device.platform-a800000.ssusb-usb-0_1_1.0")
