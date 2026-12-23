"""holo-audio start (device/holo-audio.sh), with its ALSA and systemd commands replaced by stubs that log their calls.

quest1-standby runs `holo-audio start` again after each kernel suspend (the codec's mixer is reset). That call must
not restart PipeWire: Steam's web helper never reconnects its audio, and Steam stayed silent after the first real
suspend (2026-12-16). Only the call that makes the card (at boot) restarts PipeWire.
"""
import os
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


def run_start(tmp_path, **env):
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
    r = subprocess.run([bash, "-c", script], stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=30,
                       env={**os.environ, **env})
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


def test_start_from_quest1_jack_does_not_restart_it(tmp_path):
    """quest1-jack runs it to bring the sound back after an ADSP crash, and has more to do after it."""
    assert not [c for c in run_start(tmp_path, QUEST1_JACK="1") if "restart" in c]


def test_bluetooth_audio_without_a_seat():
    """WirePlumber waits for its user to have the active seat before it offers Bluetooth audio; Steam is a system service, so it
    never did, and a paired speaker stayed silent (2026-12-23)."""
    text = SOURCE.read_text(encoding="utf-8")
    conf = re.search(r"50-quest1-bluetooth\.conf <<'EOF'\n(.*?)\nEOF\n", text, re.S).group(1)
    lines = [line for line in conf.splitlines() if not line.startswith("#")]
    assert " ".join(" ".join(lines).split()).startswith(
        "wireplumber.profiles = { main = { monitor.bluez.seat-monitoring = disabled } }")


def rules(conf):
    """[(property, pattern, {property: value})] of a WirePlumber configuration, in its order: a later one wins."""
    found = re.findall(r'matches = \[ \{ ([\w.]+) = "~([^"]+)" \} \]\s*actions = \{ update-props = \{ ([\w.-]+) = (\S+) \} \}', conf)
    return [(prop, pattern, {k: v}) for prop, pattern, k, v in found]


def after_rules(conf, prop, name):
    out = {}
    for p, pattern, props in rules(conf):
        if p == prop and re.search(pattern, name):
            out.update(props)
    return out


def test_what_is_connected_becomes_the_output():
    """A Bluetooth speaker or a USB headset passes before the headset's own output (2000): the owner had to choose the speaker by
    hand (2026-12-23). The headset's own card must never be probed (an oops at the start), and a USB one was off with it."""
    text = SOURCE.read_text(encoding="utf-8")
    own = int(re.search(r'node\.name = "?quest1-output"?.*?priority\.session = (\d+)', text, re.S)[1])
    audio, bluetooth = (re.search(r"wireplumber\.conf\.d/50-quest1-%s\.conf <<'EOF'\n(.*?)\nEOF\n" % n, text, re.S)[1]
                        for n in ("audio", "bluetooth"))
    assert int(after_rules(bluetooth, "node.name", "bluez_output.00_00_00_00_00_00.1")["priority.session"]) > own
    assert not after_rules(bluetooth, "node.name", "bluez_input.00_00_00_00_00_00.0")   # the microphone stays the headset's
    assert after_rules(audio, "device.name", "alsa_card.platform-soc_sound-9335")["device.disabled"] == "true"
    assert after_rules(audio, "device.name", "alsa_card.usb-Some_DAC-00")["device.disabled"] == "false"
    assert int(after_rules(audio, "node.name", "alsa_output.usb-Some_DAC-00.analog-stereo")["priority.session"]) > own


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


@pytest.fixture
def adsp(tmp_path, monkeypatch):
    """quest1-jack's Adsp on a made-up DSP, with the commands it runs in .calls."""
    pytest.importorskip("fcntl")  # not on Windows
    code = re.search(r"/usr/local/bin/quest1-jack <<'EOF'\n(.*?)\nEOF\n", SOURCE.read_text(encoding="utf-8"), re.S).group(1)
    mod = {"__name__": "quest1_jack"}
    exec(compile(code, "quest1-jack", "exec"), mod)
    for name, value in (("state", "ONLINE"), ("crash_count", "0"), ("pcm", "state: RUNNING")):
        (tmp_path / name).write_text(value + "\n")
    calls = []

    def run(cmd, env=None, **_):
        calls.append(" ".join(cmd[-3:]))
        assert cmd[-1] != "start" or env["QUEST1_JACK"] == "1"  # else it would restart quest1-jack, the caller
        out = "[1.0] adsp subsystem failure reason: test.\n" if cmd == ["dmesg"] else ""
        return subprocess.CompletedProcess(cmd, 0, out, "")

    monkeypatch.setattr(mod["subprocess"], "run", run)
    monkeypatch.setattr(mod["time"], "sleep", lambda s: None)
    a = mod["Adsp"](str(tmp_path))
    a.PCM, a.LOG = str(tmp_path / "pcm"), str(tmp_path / "log")
    a.LOG_CONF = str(tmp_path / "log.conf")  # none: logs on
    a.calls, a.dir = calls, tmp_path
    return a


def test_adsp_crash_closes_the_sound_and_opens_it_again(adsp):
    """2026-12-22: PipeWire kept the PCM of a crashed ADSP and tried it 40 000 times a second for 7 minutes."""
    assert not adsp.step() and not adsp.calls  # nothing to do while it runs
    (adsp.dir / "crash_count").write_text("1\n")
    (adsp.dir / "state").write_text("OFFLINING\n")
    assert not adsp.step()
    assert adsp.calls[0] == "suspend-sink quest1-output 1"  # first of all
    assert "failure reason: test" in (adsp.dir / "log").read_text()
    n = len(adsp.calls)
    assert not adsp.step() and len(adsp.calls) == n  # still away: closed once
    (adsp.dir / "state").write_text("ONLINE\n")
    assert adsp.step()
    assert "pacat --raw --device=quest1-output" in adsp.calls[n:]
    assert not [c for c in adsp.calls if "systemctl" in c or "pipewire" in c]
    n = len(adsp.calls)
    assert not adsp.step() and len(adsp.calls) == n


def test_adsp_back_before_it_was_seen_away(adsp):
    """The reload takes under a second: only the count tells that it happened."""
    (adsp.dir / "crash_count").write_text("1\n")
    assert adsp.step()
    assert adsp.calls[0] == "suspend-sink quest1-output 1" and adsp.calls[-1] == "pacat --raw --device=quest1-output"


def test_adsp_crash_not_written_with_the_logs_off(adsp):
    """quest1-log off: the sound still comes back, and nothing goes to /var/log."""
    (adsp.dir / "log.conf").write_text("# set by the install\nlog = off\n")
    (adsp.dir / "crash_count").write_text("1\n")
    assert adsp.step() and adsp.calls[-1] == "pacat --raw --device=quest1-output"
    assert not (adsp.dir / "log").exists()


def test_periods_of_the_card_and_the_echo_canceller_agree():
    # one quantum for the output, the microphone and WebRTC's 480-sample blocks (crackle at 1024, 2026-11-17), and as much
    # sound ahead of the ADSP as 960 samples give it (docs/audio.md, 2026-12-23)
    text = SOURCE.read_text(encoding="utf-8")
    conf = text[text.index("pipewire.conf.d/50-quest1-audio.conf <<'EOF'"):]
    conf = conf[:conf.index("\nEOF\n")]
    sink, source = conf.split("factory.name = api.alsa.pcm.source")
    period = [int(re.search(r"^ *api\.alsa\.period-size = (\d+)", c, re.M).group(1)) for c in (sink, source)]
    assert period[0] == period[1] and period[0] % 480 == 0
    assert re.search(r"node\.latency = %d/48000" % period[0], text)
    headroom = re.search(r"^ *api\.alsa\.headroom = (\d+)", sink, re.M)
    assert period[0] + (int(headroom.group(1)) if headroom else 0) >= 960
