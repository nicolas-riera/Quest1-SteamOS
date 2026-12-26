"""installer/agent.py and its PC side (installer/remote.py): the job, its output, the wipe that must be accepted, the
tunnels the downloads go through. The work itself (update.py) is a stand-in here; tests/test_update.py runs the real one."""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import threading
import urllib.error
import urllib.request
from http.server import ThreadingHTTPServer

import pytest

import agent
import q1net
import remote
from httprange import Server


@pytest.fixture
def ag(tmp_path, monkeypatch):
    monkeypatch.setattr(agent, "LEDS", str(tmp_path))
    monkeypatch.setattr(agent, "LED_FADE_S", 0.2)
    monkeypatch.setattr(agent, "A", argparse.Namespace(userdata=str(tmp_path / "disk"), tunnel=True, args=""))
    (tmp_path / "disk").write_bytes(b"\0" * 4096)
    monkeypatch.setattr(agent, "mem_total", lambda: 1)
    monkeypatch.setattr(agent, "look", lambda: agent.system.update(system=(tmp_path / "is").read_text()))
    (tmp_path / "is").write_text("steamos")
    agent.look()
    agent.state.clear()
    agent.state.update(job=None, state="idle", rc=None)
    agent.lines.clear()
    # update.py: says what it was asked, downloads something the way the real one does, and reports
    (tmp_path / "update.py").write_text("""
import json, os, sys, urllib.request
print("args", " ".join(sys.argv[1:]))
u = os.environ.get("TEST_URL")
if u: print("got", urllib.request.urlopen(u).read().decode())
print('@progress {"step": "ours", "done": 1, "total": 2}')
if "rollback" in sys.argv: print('@error {"message": "no version before"}'); sys.exit(1)
print('@result {"id": "1-a", "commit": "a", "slot": "a", "boot": "x/boot.img"}')
""")
    monkeypatch.setattr(agent, "HERE", str(tmp_path))
    srv = ThreadingHTTPServer(("127.0.0.1", 0), agent.H)
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    a = remote.Agent("http://127.0.0.1:%d" % srv.server_port)
    a.tmp = tmp_path
    yield a
    srv.shutdown()
    srv.server_close()


def test_nothing_starts_without_the_users_yes(ag):
    for body in ({}, {"wipe": False}, {"wipe": "yes"}):
        with pytest.raises(RuntimeError, match="403"):
            ag.json("POST", "/install", body)
    assert ag.json("GET", "/info")["state"] == "idle"


def test_install_passes_its_output_and_result_on(ag, capsys):
    js = remote.follow(ag, "/install", {"wipe": True, "logs": "on"})
    assert js["state"] == "done" and js["result"]["slot"] == "a"
    out = capsys.readouterr().out
    assert "args fresh --accept-wipe --logs on --device %s --no-boot" % (ag.tmp / "disk") in out
    assert '@progress {"step": "ours", "done": 1, "total": 2}' in out


def test_a_version_built_on_the_pc_comes_from_the_pc_alone(ag, capsys):
    remote.follow(ag, "/install", {"wipe": True, "channel": "local", "base": "http://127.0.0.1:8123/"})
    assert "args fresh --accept-wipe --logs on --base http://127.0.0.1:8123/ --device" in capsys.readouterr().out
    for base in ("http://example.com/", "http://127.0.0.1:80/x", "http://127.0.0.1:80/\n--tree", "--tree", 5, None):
        remote.follow(ag, "/repair", {"base": base})
        assert "args install --again --whole --device" in capsys.readouterr().out


def test_update_only_where_there_is_a_system(ag):
    agent.system["system"] = None
    with pytest.raises(RuntimeError, match="409"):
        ag.json("POST", "/update", {})
    agent.system["system"] = "steamos"
    assert remote.follow(ag, "/update", {})["state"] == "done"
    assert remote.follow(ag, "/boot", {})["result"]["boot"] and any("args boot --device" in l for l in agent.lines)


def test_a_failure_says_why(ag):
    js = remote.follow(ag, "/rollback", {})
    assert js["state"] == "failed" and js["error"]["message"] == "no version before"


def test_a_job_that_cannot_start_ends(ag, monkeypatch):
    """No memory for its process: the job stayed "running", and every later one was refused until the headset restarted."""
    popen = subprocess.Popen

    def none(*a, **kw):
        raise OSError(12, "Cannot allocate memory")
    monkeypatch.setattr(agent.subprocess, "Popen", none)
    # (a time limit of its own: such a job was followed for ever)
    seen = []
    t = threading.Thread(target=lambda: seen.append(remote.follow(ag, "/update", {})), daemon=True)
    t.start()
    t.join(20)
    assert seen and seen[0]["state"] == "failed" and "Cannot allocate memory" in seen[0]["error"]["message"]
    monkeypatch.setattr(agent.subprocess, "Popen", popen)
    assert remote.follow(ag, "/update", {})["state"] == "done"


def test_a_line_that_another_process_wrote_into(ag):
    (ag.tmp / "update.py").write_text("""print('@result {"id": "1-a", "comwarning: a hook')\nprint('@result {"id": "2-b"}')""")
    js = remote.follow(ag, "/update", {})
    assert js["state"] == "done" and js["result"] == {"id": "2-b"}


def test_a_web_page_starts_nothing(ag):
    """A page open in the PC's browser can post to the headset's address; the browser names the page in Origin."""
    r = urllib.request.Request("http://%s:%d/install" % (ag.host, ag.port), data=b'{"wipe": true}', headers={"Origin": "https://example.com"})
    with pytest.raises(urllib.error.HTTPError, match="403"):
        urllib.request.urlopen(r, timeout=10)
    # an <img> of it names no page, but says the browser's languages; a page whose name leads here asks for that name
    for path, headers in (("/chunk?part=boot_a&n=0", {"Accept-Language": "en"}), ("/info", {"Referer": "https://example.com/"}),
                          ("/tunnel", {"Sec-Fetch-Site": "cross-site"}), ("/info", {"Host": "example.com:8077"}), ("/info", {"Host": "1.example.com"})):
        r = urllib.request.Request("http://%s:%d%s" % (ag.host, ag.port, path), headers=headers)
        with pytest.raises(urllib.error.HTTPError, match="403"):
            urllib.request.urlopen(r, timeout=10)
    assert ag.json("GET", "/info")["state"] == "idle"
    for host in ("headset", "192.168.77.1:8077", "[::1]:8077", "localhost:8077"):  # (the app's tunnels say "headset")
        with urllib.request.urlopen(urllib.request.Request("http://%s:%d/info" % (ag.host, ag.port), headers={"Host": host}), timeout=10) as a:
            assert a.status == 200


@pytest.mark.skipif(sys.platform == "win32", reason="the micro Linux's sockets")
def test_downloads_go_through_the_pcs_tunnels(ag, monkeypatch):
    """The micro Linux has no way out of its own: plain and range requests, over connections the PC opens to it."""
    s = agent.socket.socket()
    s.bind(("127.0.0.1", 0))
    free = s.getsockname()[1]
    s.close()
    monkeypatch.setattr(agent, "PROXY", ("127.0.0.1", free))
    threading.Thread(target=agent.proxy_server, daemon=True).start()
    remote.tunnels(ag, 2)
    data = os.urandom(200000)
    with Server({"/f": data}) as web:
        env = dict(os.environ, http_proxy="http://127.0.0.1:%d" % free, no_proxy="", PYTHONPATH=os.path.dirname(q1net.__file__))
        host = web.url.replace("127.0.0.1", "localhost.")  # (a name q1net does not take for this machine)
        code = "import q1net,hashlib,sys; r=q1net.Remote(); d=b''.join(r.get(sys.argv[1]+'/f',i,50000) for i in range(0,200000,50000));" \
               "q1net.fetch(sys.argv[1]+'/f',sys.argv[2],hashlib.sha256(d).hexdigest()); print(hashlib.sha256(d).hexdigest())"
        r = subprocess.run([sys.executable, "-c", code, host, str(ag.tmp / "f")], env=env, capture_output=True, text=True, timeout=60)
        assert r.returncode == 0, r.stderr
        assert r.stdout.split()[-1] == hashlib.sha256(data).hexdigest()
        assert [json.loads(l.split(" ", 1)[1])["to"] for l in agent.lines if l.startswith("@tunnel")]


class FakeBlocks:
    """installer/blocks.py's place: tests/test_installer_blocks.py has the real one."""
    Error = ValueError

    def __init__(self):
        self.yes, self.kept = False, {}

    def number(self):
        return "1PABC"

    def parts(self):
        return {"id": "x", "slot": "a", "chunk": 4, "parts": [{"name": "boot_a", "size": 4, "used": 4}]}

    def read(self, part, n):
        if part != "boot_a":
            raise ValueError("no such partition: %s" % part)
        return b"piece%d" % n

    def erase(self):
        self.yes = True

    def write(self, part, n, data):
        if not self.yes:
            raise ValueError("%s is not to be written" % part)
        self.kept[part, n] = data


def put(ag, path, data, **headers):
    r = urllib.request.Request("http://%s:%d%s" % (ag.host, ag.port, path), data=data, method="PUT", headers=headers)
    with urllib.request.urlopen(r, timeout=20) as a:
        return json.loads(a.read())


def test_a_backup_and_its_way_back(ag, monkeypatch):
    b = FakeBlocks()
    monkeypatch.setattr(agent, "B", b)
    monkeypatch.setattr(agent, "copying", None)
    assert ag.json("GET", "/parts")["id"] == "x"
    assert ag.req("GET", "/chunk?part=boot_a&n=3") == b"piece3"
    with pytest.raises(RuntimeError, match="no such partition"):
        ag.req("GET", "/chunk?part=xbl&n=0")
    # while the PC copies, the LED fades and no work starts; it ends when the PC says so
    info = ag.json("GET", "/info")
    assert info["state"] == "copying" and info["serial"] == "1PABC"  # every headset has this address: the app asks who answers
    with pytest.raises(RuntimeError, match="409"):
        ag.json("POST", "/install", {"wipe": True})
    ag.json("POST", "/copied", {})
    assert ag.json("GET", "/info")["state"] == "done"

    # nothing is written before the user's yes, nor for a web page
    with pytest.raises(urllib.error.HTTPError):
        put(ag, "/chunk?part=boot_a&n=0", b"data")
    for body in ({}, {"wipe": "yes"}):
        with pytest.raises(RuntimeError, match="403"):
            ag.json("POST", "/restore", body)
    ag.json("POST", "/restore", {"wipe": True})
    with pytest.raises(urllib.error.HTTPError, match="403"):
        put(ag, "/chunk?part=boot_a&n=0", b"data", Origin="https://example.com")
    assert put(ag, "/chunk?part=boot_a&n=0", b"data") == {"ok": True} and b.kept == {("boot_a", 0): b"data"}
    ag.json("POST", "/copied", {})


def test_what_is_only_read_is_never_put_back(ag, monkeypatch):
    """The headset's small partitions (installer/blocks.py, KEPT), asked for by name where a restore writes, once the user said yes."""
    import blocks
    import bootimg
    monkeypatch.setattr(bootimg, "PARTS", str(ag.tmp))
    b = blocks.Blocks(serial="S")
    b.Error, b.writable = blocks.Error, True
    monkeypatch.setattr(agent, "B", b)
    piece = b"\xff" * blocks.MAP + bytes(blocks.MAP) + b"x" * blocks.CHUNK
    for n in blocks.KEPT:
        (ag.tmp / n).write_bytes(b"its own")
        with pytest.raises(urllib.error.HTTPError, match="400") as e:
            put(ag, "/chunk?part=%s&n=0" % n, piece)
        assert "%s is not to be written" % n in e.value.read().decode()
        assert (ag.tmp / n).read_bytes() == b"its own"


def test_a_restore_that_fails_leaves_no_steamos_to_keep(ag, monkeypatch):
    """The app keeps the SteamOS that is there first, when asked to: after a restore that was cut there is none, and what is there must not
    be started."""
    b = FakeBlocks()
    monkeypatch.setattr(agent, "B", b)
    monkeypatch.setattr(agent, "copying", None)
    assert ag.json("GET", "/info")["system"] == "steamos"

    def cut():
        raise ValueError("the storage does not answer")
    b.erase = cut
    with pytest.raises(RuntimeError, match="does not answer"):
        ag.json("POST", "/restore", {"wipe": True})
    assert ag.json("GET", "/info")["system"] == "partial"
    ag.json("POST", "/copied", {})


def test_the_led_as_it_is(ag):
    agent.led_set((1, 2, 3))
    assert ag.json("GET", "/led") == {"rgb": [1, 2, 3]}


def test_repair_and_stock(ag, capsys):
    remote.follow(ag, "/repair", {})
    assert "args install --again --whole --device" in capsys.readouterr().out
    with pytest.raises(RuntimeError, match="403"):
        ag.json("POST", "/stock", {})
    (ag.tmp / "blocks.py").write_text("import sys\nprint('blocks', ' '.join(sys.argv[1:]))\n")
    remote.follow(ag, "/stock", {"wipe": True})
    assert "blocks stock --accept-wipe --device" in capsys.readouterr().out


def test_the_installer_says_which_horizon_os_is_there(tmp_path, monkeypatch):
    """Read in Meta's own system, of the slot in use: a headset that came from its boot menu never said it under Android (#261)."""
    v7 = tmp_path / "v7"
    (v7 / "system").mkdir(parents=True)
    (v7 / "system/build.prop").write_text("# x\nro.build.date.utc=1564600671\nro.build.fingerprint=oculus/vr_monterey/monterey:7.1.1/A/1.2.3:user/release-keys\n")
    v50 = tmp_path / "v50"
    v50.mkdir()
    (v50 / "build.prop").write_text("ro.system.build.date.utc=1722416542\nro.system.build.fingerprint=oculus/vr_monterey/monterey:10/B/4:user/release-keys\n")
    assert agent.build_of(str(v50 / "build.prop")) == {"build": "oculus/vr_monterey/monterey:10/B/4:user/release-keys", "date": "1722416542"}
    assert agent.build_of(str(tmp_path / "none")) == {}
    asked = []

    class Parts:
        def dev(self, name):
            asked.append(name)
            return name

    def run(cmd, **kw):
        # the mount: what it would show is copied there; nothing is written, and the journal is left alone
        if cmd[0] == "mount":
            assert cmd[1:5] == ["-t", "ext4", "-o", "ro,noload"]
            if cmd[5] == "system_b":
                shutil.copytree(v7, cmd[6], dirs_exist_ok=True)
                return subprocess.CompletedProcess(cmd, 0)
            return subprocess.CompletedProcess(cmd, 32)
        shutil.rmtree(cmd[1])
        os.mkdir(cmd[1])
        return subprocess.CompletedProcess(cmd, 0)

    import bootimg
    monkeypatch.setattr(agent, "B", Parts())
    monkeypatch.setattr(agent.subprocess, "run", run)
    monkeypatch.setattr(bootimg, "cmdline_slot", lambda: "b")
    assert agent.horizon() == {"build": "oculus/vr_monterey/monterey:7.1.1/A/1.2.3:user/release-keys", "date": "1564600671"}
    monkeypatch.setattr(bootimg, "cmdline_slot", lambda: None)
    assert agent.horizon() == {} and asked == ["system_b", "system_a"]  # erased: SteamOS was there
