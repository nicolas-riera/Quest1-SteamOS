"""q1-wifipower: when the Wi-Fi's chip may sleep between beacons. device/holo-wifi.sh writes it, this test runs it.

A sleeping chip gets what the PC sends at the next beacon only (95 ms, 1 ms awake: measured on a headset, 2026-12-25), so it must
not sleep while a stream's program runs, however quiet the link is. The script runs here with a clock and a byte counter made up.
"""
import os
import re
import shutil
import subprocess
from pathlib import Path

import pytest

from conftest import ROOT

TEXT = (Path(ROOT) / "device" / "holo-wifi.sh").read_text(encoding="utf-8")

# Each "sleep 2" is one turn: the next rate of the list goes on the counter; behind the list's end the script is stopped.
SLEEP = """#!/bin/sh
n=$(cat "$T/turn"); n=$((n + 1)); echo $n > "$T/turn"
[ -e "$T/joined$n" ] && echo $n > "$T/carrier_changes"
r=$(sed -n "${n}p" "$T/rates"); [ -n "$r" ] || { kill -9 $PPID; exit; }
echo $(($(cat "$T/statistics/rx_bytes") + r * 2)) > "$T/statistics/rx_bytes"
"""
IW = '#!/bin/sh\necho "$(cat "$T/turn") $5" >> "$T/told"\n'
# As pgrep does: a pattern over 15 characters finds nothing (seen on the headset), and the kernel cuts a program's name there.
PGREP = '#!/bin/sh\necho x >> "$T/looked"\n[ ${#1} -le 15 ] && [ -e "$T/stream" ] && grep -qE -- "$1" "$T/stream"\n'

def states(tmp_path, rates, stream="", joined=()):
    """What the chip was told, once for each change: [(turn, "on" or "off")], and how often programs were looked for."""
    if os.name == "nt" or not shutil.which("sh"):
        pytest.skip("no sh")
    m = re.search(r"cat > /usr/local/sbin/q1-wifipower <<'EOF2'\n(.*?)\nEOF2\n", TEXT, re.S)
    text = m.group(1).replace("/sys/class/net/$D", "$T").replace("/sys/class/net/wlan0", "$T")
    assert "/sys/" not in text
    (tmp_path / "statistics").mkdir()
    for name, body in (("sleep", SLEEP), ("iw", IW), ("pgrep", PGREP), ("run", text + "\n")):
        (tmp_path / name).write_text(body)
        (tmp_path / name).chmod(0o755)
    for name, body in (("turn", "0"), ("rates", "\n".join(map(str, rates))), ("statistics/rx_bytes", "0"), ("statistics/tx_bytes", "0")):
        (tmp_path / name).write_text(body + "\n")
    (tmp_path / "carrier_changes").write_text("0\n")
    for turn in joined:
        (tmp_path / f"joined{turn}").write_text("")
    if stream:
        (tmp_path / "stream").write_text(stream[:15] + "\n")
    env = dict(os.environ, PATH=f"{tmp_path}:{os.environ['PATH']}", T=str(tmp_path))
    subprocess.run(["sh", str(tmp_path / "run")], env=env, capture_output=True, timeout=30)
    out = []
    for ln in (tmp_path / "told").read_text().splitlines():
        turn, state = ln.split()
        if not out or out[-1][1] != state:
            out.append((int(turn), state))
    looked = tmp_path / "looked"
    return out, len(looked.read_text().splitlines()) if looked.exists() else 0

def test_sleeps_when_quiet(tmp_path):
    assert states(tmp_path, [0] * 40)[0] == [(0, "on")]

def test_awake_with_traffic_then_asleep_30_s_after(tmp_path):
    out, _ = states(tmp_path, [0] * 3 + [5_000_000] * 5 + [1000] * 30)
    assert [s for _, s in out] == ["on", "off", "on"]
    assert out[1][0] == 4 and 22 <= out[2][0] <= 24

def test_a_connection_s_first_small_packets_wake_it(tmp_path):
    assert states(tmp_path, [0, 200_000, 0])[0][-1] == (2, "off")

@pytest.mark.parametrize("program", ["vrlinkrunthread", "streaming_client"])
def test_awake_for_the_whole_of_a_quiet_stream(tmp_path, program):
    out, looked = states(tmp_path, [5_000_000] * 3 + [1000] * 90, stream=program)
    assert [s for _, s in out] == ["on", "off"]
    assert looked <= 7  # every 30 s: one look costs 60 ms of CPU on the headset

def test_a_new_association_is_told_again(tmp_path):
    """The driver goes back to power saving at each association, and the kernel drops an "off" that it believes already said."""
    states(tmp_path, [5_000_000] * 30, joined=[20])
    told = [(int(t), s) for t, s in (ln.split() for ln in (tmp_path / "told").read_text().splitlines()) if int(t) >= 20]
    assert [s for _, s in told[:2]] == ["on", "off"] and told[0][0] == told[1][0] <= 22
    assert all(s == "off" for _, s in told[2:])

def test_a_new_association_of_a_quiet_link_changes_nothing(tmp_path):
    assert states(tmp_path, [0] * 40, joined=[20])[0] == [(0, "on")]
