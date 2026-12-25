"""quest1-frame-dashboard and quest1-apps: the dashboard opens as soon as Steam's VR page has its overlay
(vrdash show --wait, ported from the fork 2026-12-10), the compositor poll checks twice a second, and the
dashboard watcher reads /proc with the shell builtin. Wiring assertions plus a run of the watcher's alive()
against a real process; the boot-to-panel time and the panel's content need the headset (docs/frame-mode.md)."""
import re
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

from conftest import ROOT

FRAME = Path(ROOT) / "device" / "holo-frame-mode.sh"
DESKTOP = Path(ROOT) / "device" / "holo-desktop.sh"


def sh_or_skip():
    sh = shutil.which("sh")
    if not sh or sys.platform == "win32":
        pytest.skip("no POSIX sh on this PC")
    return sh


def unit(text, name):
    for marker in ("<<EOF\n", "<<'EOF'\n"):
        head = "cat > /etc/systemd/system/%s %s" % (name, marker)
        if head in text:
            return text.split(head, 1)[1].split("\nEOF\n", 1)[0]
    raise AssertionError("no heredoc for %s" % name)


def vrdashboard_run(text):
    return text.split("cat > /usr/local/lib/holo/vrdashboard-run <<'EOW'\n", 1)[1].split("\nEOW\n", 1)[0]


def test_dashboard_opens_on_the_overlay_not_after_a_fixed_wait():
    frame = FRAME.read_text(encoding="utf-8")
    dashboard = unit(frame, "quest1-frame-dashboard.service")
    # the 60 s compositor wait and 45 s overlay wait must fit on a slow boot
    assert "TimeoutStartSec=120" in dashboard
    post = next(line for line in dashboard.splitlines() if line.startswith("ExecStartPost="))
    assert "--wait 40" in post and "timeout 45" in post and "sleep 25" not in post
    # no fixed wait before vrdashboard (5 s at each boot until 2026-12-21)
    assert not [line for line in dashboard.splitlines() if line.startswith("ExecStart") and re.search(r"[/=]sleep \d", line)]
    poll = next(line for line in dashboard.splitlines() if "vrcompositor" in line and "seq" in line)
    assert "seq 1 120" in poll and "sleep 0.5" in poll  # same 60 s bound, finer steps
    watcher = vrdashboard_run(frame)
    # /proc is read with the shell builtin: no cat fork each poll
    assert 'alive() { [ -n "$1" ] && read -r comm 2>/dev/null < "/proc/$1/comm" && [ "$comm" = "$2" ]; }' in watcher
    restart = next(line for line in watcher.splitlines() if "vrdash show" in line)
    assert "sleep 3;" in restart and "timeout 50" in restart and "--wait 45" in restart
    # kill -9 only when vrdashboard is still up after the TERM
    assert 'kill "$d"; sleep 3; alive "$d" vrdashboard && kill -9 "$d" 2>/dev/null' in watcher
    apps = unit(DESKTOP.read_text(encoding="utf-8"), "quest1-apps.service")
    poll = next(line for line in apps.splitlines() if "vrcompositor" in line and "seq" in line)
    assert "seq 1 120" in poll and "sleep 0.5" in poll


@pytest.mark.skipif(sys.platform == "win32", reason="POSIX shell")
def test_alive_reads_comm_without_forking():
    sh_or_skip()
    if not Path("/proc/uptime").exists():
        pytest.skip("alive() reads /proc: needs Linux")
    watcher = vrdashboard_run(FRAME.read_text(encoding="utf-8"))
    alive = next(line for line in watcher.splitlines() if line.startswith("alive()"))
    script = """
%s
sleep 5 &
pid=$!
comm=; while [ "$comm" != sleep ]; do read -r comm < /proc/$pid/comm; done # (the shell's own copy until it has become sleep: a busy PC)
alive "$pid" "$comm" || { echo "own comm did not match"; exit 1; }
alive "$pid" nosuchname && { echo "a wrong name matched"; exit 1; }
alive "" nosuchname && { echo "an empty pid matched"; exit 1; }
kill "$pid"; wait "$pid" 2>/dev/null || true
alive "$pid" "$comm" && { echo "a reaped pid read as alive"; exit 1; }
echo ok
""" % alive
    r = subprocess.run(["sh", "-c", script], capture_output=True, text=True, timeout=10)
    assert r.returncode == 0 and r.stdout.strip() == "ok", r.stderr