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


def helper(tmp, name="steamos-update"):
    with open(SCRIPT, encoding="utf-8") as f:
        text = f.read()
    body = re.search(name + r" <<'EOF'\n(.*?)\nEOF\n", text, re.S).group(1)
    p = tmp / name
    p.write_text(body.replace("/run/quest1-update", str(tmp)).replace("/etc/quest1/update.conf", str(tmp / "update.conf")),
                 encoding="utf-8")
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
def test_a_question_of_steams_is_not_an_install(tmp_path):
    """Steam asks once a start what the helper can do: it was taken for an install, which nobody had asked for (2026-12-27)."""
    p = helper(tmp_path)
    for args in (["--supports-duplicate-detection"], ["--enable-duplicate-detection", "--supports-duplicate-detection"], ["--help"],
                 ["check", "--else"]):
        r = subprocess.run([sys.executable, p] + args, capture_output=True, text=True, timeout=20)
        assert (r.returncode, r.stdout, r.stderr) == (1, "", ""), args
        assert not (tmp_path / "request").exists(), args


@posix
@pytest.mark.parametrize("args,op", [([], "install"), (["--enable-duplicate-detection"], "install"), (["check"], "check"),
                                     (["--enable-duplicate-detection", "check"], "check")])
def test_what_steam_asks_for(tmp_path, args, op):
    r = subprocess.Popen([sys.executable, helper(tmp_path)] + args, stdout=subprocess.DEVNULL)
    try:
        end, req = time.time() + 15, tmp_path / "request"
        while time.time() < end and not (req.exists() and req.read_text().endswith("\n")):
            time.sleep(0.05)
        assert req.read_text().split()[0] == op
    finally:
        r.kill()
        r.wait()


@posix
def test_the_channel_from_steams_settings(tmp_path, monkeypatch):
    """Steam's list of system channels had "stable" alone: the version being tested was out of its reach (2026-12-22)."""
    import types
    import update
    conf, req = tmp_path / "update.conf", tmp_path / "request"
    fake = tmp_path / "fake.py"  # update.py channel stable|test
    fake.write_text("import sys\nassert sys.argv[1] == 'channel'\n"
                    "open(%r, 'w').write('# which versions\\nchannel=%%s\\n' %% sys.argv[2])\n" % str(conf))
    monkeypatch.setattr(update, "__file__", str(fake))
    monkeypatch.setattr(update, "REQUEST", str(req))
    monkeypatch.setattr(update, "STATUS", str(tmp_path / "status.json"))
    sh = helper(tmp_path, "steamos-select-branch")

    def ask(*a):
        return subprocess.run(["sh", sh] + list(a), capture_output=True, text=True, timeout=60)

    def change(name, lost=0):
        def service():
            for i in range(lost + 1):  # the first ones are not seen: asked again
                while not req.exists() or not req.read_text().endswith("\n"):
                    time.sleep(0.02)
                if i < lost:
                    req.unlink()
            update.serve_request(types.SimpleNamespace())
        t = threading.Thread(target=service, daemon=True)
        t.start()
        r = ask(name)
        t.join(10)
        req.unlink()
        return r.returncode
    # the names Steam knows (its client on the headset, 2026-12-22): "rel" is its "Stable", "stable" is unknown to it
    assert ask("-l").stdout.split() == ["rel", "beta", "preview"]
    assert ask("-c").stdout.split() == ["rel"]
    assert change("preview") == 0 and ask("-c").stdout.split() == ["preview"]
    assert change("rel", lost=1) == 0 and ask("-c").stdout.split() == ["rel"]
    # Steam asks for "beta" by itself once its own client is on a beta, and its menu shows no choice until it gets it: a name for
    # the releases (2026-12-23)
    assert change("beta") == 0 and ask("-c").stdout.split() == ["beta"]
    monkeypatch.setattr(update, "CONF", str(conf))
    monkeypatch.setattr(update, "landed", lambda url: url.replace("/latest", "/tag/v9"))
    assert update.where()[1] == "v9"
    assert change("rel") == 0 and ask("-c").stdout.split() == ["rel"]
    for name in ("main", "rel", "stable", "x; reboot"):
        assert ask(name).returncode == 0 and not req.exists()
    assert ask("-c").stdout.split() == ["rel"]


@posix
def test_only_a_check_an_install_or_a_channel_can_be_asked_for(tmp_path, monkeypatch):
    import types
    import update
    monkeypatch.setattr(update, "REQUEST", str(tmp_path / "request"))
    monkeypatch.setattr(update, "STATUS", str(tmp_path / "status.json"))
    for text in ("rollback 1-2\n", "install --top /tmp\n", "install 1;reboot\n", "\n", "channel 1-2\n", "channel-main 1-2\n"):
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
    # the trial's judge starts after the system is up, at every start: it also tells the bootloader that this one runs. With the
    # condition of a trial a new installation never said so, and would have stopped after its 7th start (read from the owner's
    # headset, 2026-12-23; test_update.py calls the command itself and could not see it)
    c = text.split("quest1-update-confirm.service <<'EOF'")[1].split("\nEOF")[0]
    assert "After=multi-user.target" in c and "WantedBy=multi-user.target" in c
    assert [l for l in c.splitlines() if l.startswith(("Condition", "Assert"))] == ["ConditionPathIsDirectory=/sysroot/quest1/boot"]
    # settings are carried over before anything reads them
    c = text.split("quest1-carry.service <<'EOF'")[1].split("EOF")[0]
    assert "Before=sysinit.target" in c and "DefaultDependencies=no" in c
    # what an install went on without: looked for while one of parts.py's LATER is missing, and only then
    c = text.split("quest1-complete.service <<'EOF'")[1].split("\nEOF")[0]
    with open(os.path.join(ROOT, "installer", "parts.py"), encoding="utf-8") as f:
        later = re.search(r"^LATER = (.*)$", f.read(), re.M).group(1).replace('SENSE + "', '"usr/lib/quest1/rendermodels')
    assert re.findall(r"^ConditionPathExists=\|!/(.*)$", c, re.M) == re.findall(r'"(usr/[^"]*)"', later) and "quest1-update complete" in c
    assert "OnUnitInactiveSec=" in text.split("quest1-complete.timer <<'EOF'")[1].split("\nEOF")[0]
    assert re.search(r"^systemctl enable .*quest1-complete\.timer", text, re.M)
    assert "sh holo-update.sh install" in open(os.path.join(ROOT, "device", "install-image.sh"), encoding="utf-8").read()


@posix
@pytest.mark.parametrize("release,said", [("test", "8b76d8d"), ("v0.1.0", "v0.1.0")])
def test_steam_is_told_the_version_alone(tmp_path, monkeypatch, release, said):
    """Steam takes the last word of a check's answer for the version; there was none: "version parse error" (2026-12-26)."""
    import json
    import types
    import update
    fake = tmp_path / "fake.py"
    fake.write_text("print('12:00 a log line')\nprint(%r)\n" % json.dumps({"installed": "86f3a2fb04", "available": "8b76d8df4c", "release": release,
                                                                         "update": True, "ready": False}))
    monkeypatch.setattr(update, "__file__", str(fake))
    monkeypatch.setattr(update, "REQUEST", str(tmp_path / "request"))
    monkeypatch.setattr(update, "STATUS", str(tmp_path / "status.json"))

    def service():
        while not (tmp_path / "request").exists() or not (tmp_path / "request").read_text().endswith("\n"):
            time.sleep(0.05)
        update.serve_request(types.SimpleNamespace())
    threading.Thread(target=service, daemon=True).start()
    r = subprocess.run([sys.executable, helper(tmp_path), "check"], capture_output=True, text=True, timeout=60)
    assert (r.returncode, r.stdout, r.stderr) == (0, said + "\n", "")


@posix
def test_there_is_no_bios_to_update(tmp_path):
    """Without the helper Steam said that its check for updates had failed, everything being up to date (2026-12-26). And 7, which says
    "up to date" of the system, is an update when Steam asks for a BIOS: v0.1.0 answered it, and Steam always found one."""
    p = helper(tmp_path, "jupiter-biosupdate")
    assert subprocess.run(["sh", p, "check"], timeout=20).returncode == 0
    assert subprocess.run(["sh", p], timeout=20).returncode == 0
