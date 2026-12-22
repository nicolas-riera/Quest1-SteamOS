"""installer/agent.py and its PC side (installer/remote.py): the job, its output, the wipe that must be accepted, the
tunnels the downloads go through. The work itself (update.py) is a stand-in here; tests/test_update.py runs the real one."""
import argparse
import hashlib
import json
import os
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
    monkeypatch.setattr(agent, "LED_BLINK_S", 0.02)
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


def test_a_web_page_starts_nothing(ag):
    """A page open in the PC's browser can post to the headset's address; the browser names the page in Origin."""
    r = urllib.request.Request("http://%s:%d/install" % (ag.host, ag.port), data=b'{"wipe": true}', headers={"Origin": "https://example.com"})
    with pytest.raises(urllib.error.HTTPError, match="403"):
        urllib.request.urlopen(r, timeout=10)
    assert ag.json("GET", "/info")["state"] == "idle"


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
