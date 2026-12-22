"""Steam's settings and the system's updates (device/holo-update.sh): Steam's helper and the service that answers it
(installer/update.py serve-request), and the percentage made out of an update's progress lines."""
import os
import re
import subprocess
import sys
import threading
import time

import pytest

from conftest import ROOT

SCRIPT = os.path.join(ROOT, "device", "holo-update.sh")
posix = pytest.mark.skipif(sys.platform == "win32", reason="update.py is for Linux")


def helper(tmp):
    with open(SCRIPT, encoding="utf-8") as f:
        text = f.read()
    body = re.search(r"steamos-update <<'EOF'\n(.*?)\nEOF\n", text, re.S).group(1)
    p = tmp / "steamos-update"
    p.write_text(body.replace("/run/quest1-update", str(tmp)), encoding="utf-8")
    return str(p)


@posix
@pytest.mark.parametrize("op,rc,want", [("check", 0, 0), ("check", 7, 7), ("check", 1, 7), ("install", 0, 0), ("install", 7, 7),
                                        ("install", 1, 1)])
def test_steams_helper_and_the_service(tmp_path, monkeypatch, op, rc, want):
    import types
    import update
    fake = tmp_path / "fake.py"
    fake.write_text("""
import sys, time
print('@plan {"steps": {"pkgs": 50, "ours": 50}}')
for s in ("pkgs", "ours"):
    print('@step {"step": "%%s", "status": "start"}' %% s)
    print('@progress {"step": "%%s", "done": 1, "total": 2}' %% s, flush=True)
    time.sleep(1.2 if sys.argv[1] == "install" else 0)
    print('@step {"step": "%%s", "status": "done"}' %% s)
print("quest1-update: no room")
sys.exit(%d)
""" % rc)
    monkeypatch.setattr(update, "__file__", str(fake))
    monkeypatch.setattr(update, "REQUEST", str(tmp_path / "request"))
    monkeypatch.setattr(update, "STATUS", str(tmp_path / "status.json"))

    def service():  # quest1-update.path
        while not (tmp_path / "request").exists() or not (tmp_path / "request").read_text().endswith("\n"):
            time.sleep(0.05)
        update.serve_request(types.SimpleNamespace())
    threading.Thread(target=service, daemon=True).start()
    r = subprocess.run([sys.executable, helper(tmp_path)] + (["check"] if op == "check" else []), capture_output=True, text=True,
                       timeout=60)
    assert r.returncode == want, r.stdout + r.stderr
    if op == "install":
        assert "25.00% " in r.stdout or "75.00% " in r.stdout
        assert "no room" in r.stdout + r.stderr


@posix
def test_only_a_check_or_an_install_can_be_asked_for(tmp_path, monkeypatch):
    import types
    import update
    monkeypatch.setattr(update, "REQUEST", str(tmp_path / "request"))
    monkeypatch.setattr(update, "STATUS", str(tmp_path / "status.json"))
    for text in ("rollback 1-2\n", "install --top /tmp\n", "install 1;reboot\n", "\n"):
        (tmp_path / "request").write_text(text)
        update.serve_request(types.SimpleNamespace())
        assert not (tmp_path / "status.json").exists()


@posix
def test_percent():
    import update
    p = update.Percent()
    assert p.line('@plan {"steps": {"pkgs": 300, "ours": 100}}') and p.value() == 0
    p.line('@step {"step": "pkgs", "status": "start"}')
    p.line('@progress {"step": "pkgs", "done": 1, "total": 3}')
    assert p.value() == 25
    p.line('@step {"step": "pkgs", "status": "done"}')
    assert p.value() == 75 and not p.line("12:00 a log line")
    p.line('@step {"step": "ours", "status": "done"}')
    p.line('@step {"step": "finish", "status": "done"}')
    assert p.value() == 100


def test_units():
    with open(SCRIPT, encoding="utf-8") as f:
        text = f.read()
    # the trial's judge starts after the system is up, and only when there is something to judge
    c = text.split("quest1-update-confirm.service <<'EOF'")[1].split("EOF")[0]
    assert "After=multi-user.target" in c and "ConditionPathExists=|/sysroot/quest1/boot/try" in c
    # settings are carried over before anything reads them
    c = text.split("quest1-carry.service <<'EOF'")[1].split("EOF")[0]
    assert "Before=sysinit.target" in c and "DefaultDependencies=no" in c
    assert "sh holo-update.sh install" in open(os.path.join(ROOT, "device", "install-image.sh"), encoding="utf-8").read()
