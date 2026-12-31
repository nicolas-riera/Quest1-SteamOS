"""The headset seen from its owner's PC (device/quest1-pc.py, holo-pc-access.sh, tools/q1pc.py): who gets in, what the disk is
made of. That Windows and Linux really open the disk, at what speed and for how much memory, only the
headset tells (docs/pc-access.md)."""
import base64
import importlib.util
import json
import os
import re
import select
import signal
import socket
import struct
import threading
import time

import pytest

from conftest import ROOT


def load(path, name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(ROOT, path))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


pc = load("device/quest1-pc.py", "quest1_pc")
app = load("tools/q1pc.py", "q1pc")
with open(os.path.join(ROOT, "device", "holo-pc-access.sh"), encoding="utf-8") as f:
    SCRIPT = f.read()


def key(fill=b"k", comment="quest1-app"):
    t = b"ssh-ed25519"
    blob = struct.pack(">I", len(t)) + t + struct.pack(">I", 32) + fill * 32
    return ("ssh-ed25519 %s %s" % (base64.b64encode(blob).decode(), comment)).strip()


# --- who gets in ----------------------------------------------------------------------------------------------------------
def test_a_key_is_a_key():
    assert pc.parse_key(key()) == ("ssh-ed25519", key().split()[1], "quest1-app")
    assert pc.parse_key(key() + "\n")
    assert pc.parse_key(key(comment=""))[2] == ""
    # a comment cannot carry anything into authorized_keys
    assert pc.parse_key(key(comment='a "b"\tc'))is None
    assert '"' not in pc.parse_key(key(comment='a "b"'))[2]


@pytest.mark.parametrize("line", [
    "", "GET / HTTP/1.1", "POST /pair HTTP/1.1", "ssh-ed25519", "ssh-ed25519 AAAA", "ssh-ed25519 !!!!",
    'command="sh" ' + key(), "ssh-rsa " + key().split()[1], key() + "\n" + key(b"z"), "ssh-dss " + key().split()[1]])
def test_what_is_not_a_key(line):
    assert pc.parse_key(line) is None


def test_pair_takes_the_first_line_only():
    added = []
    tell = lambda: {"name": "x"}
    assert pc.pair(key() + "\n", added.append, tell) == {"name": "x"} and len(added) == 1
    assert pc.pair("\n", added.append, tell) == {"name": "x"} and len(added) == 1  # only asks who it is
    assert "error" in pc.pair("POST / HTTP/1.1\r\n", added.append, tell) and len(added) == 1


def talk(listener, *messages):
    """What each connection gets back."""
    out = []
    for m in messages:
        with socket.create_connection(listener.getsockname(), timeout=10) as c:
            c.sendall(m.encode())
            out.append(c.makefile().readline())
    return out


@pytest.fixture
def listener():
    with socket.create_server(("127.0.0.1", 0)) as s:
        yield s


def test_the_pair_service(listener):
    added = []
    t = threading.Thread(target=pc.serve_pair, args=(listener, 1, lambda l: pc.pair(l, added.append, lambda: {"name": "x"})))
    t.start()
    # a web page's request holding a key in its body does nothing: one line of a connection is read
    a, b = talk(listener, "POST / HTTP/1.1\r\n\r\n" + key() + "\n", key() + "\n")
    assert json.loads(a) == {"error": "not a public key"} and json.loads(b) == {"name": "x"}
    assert added == [pc.parse_key(key())]
    t.join(10)
    assert not t.is_alive()  # nobody left: it ends, systemd listens again


@pytest.mark.skipif(not hasattr(os, "fork"), reason="fork")
def test_a_process_per_connection_and_none_without(listener):
    def start(conn):
        conn.sendall(b"%d\n" % os.getpid())
        conn.recv(1)
        os.kill(0, signal.SIGTERM)  # as smbd does when it ends

    pid = os.fork()
    if pid == 0:
        try:
            pc.serve_each(listener, start, linger=1)
            os._exit(0)
        finally:
            os._exit(1)
    with socket.create_connection(listener.getsockname(), timeout=10) as stays:
        a, b = talk(listener, "", "")
        assert a != b and int(a) != pid
        assert stays.makefile().readline() and not select.select([stays], [], [], 1)[0]
    end = time.time() + 10
    while os.waitpid(pid, os.WNOHANG) == (0, 0):
        assert time.time() < end, "it goes on without a connection"
        time.sleep(0.1)


@pytest.mark.skipif(not hasattr(socket, "TCP_INFO") or not hasattr(os, "fork") or not os.path.isdir("/proc/self/fd"), reason="Linux")
def test_an_idle_connection_ends_but_not_with_a_file_open(listener, tmp_path, monkeypatch):
    monkeypatch.setattr(pc, "ROOT", str(tmp_path))
    (tmp_path / "file").write_text("x")

    def start(conn):
        what = conn.recv(1)
        kept = os.open(str(tmp_path / "file") if what == b"f" else str(tmp_path), os.O_RDONLY)
        conn.sendall(b"open\n")
        conn.recv(1)
        os.close(kept)

    pid = os.fork()
    if pid == 0:
        try:
            pc.serve_each(listener, start, linger=1, idle=1)
        finally:
            os._exit(1)
    try:
        with socket.create_connection(listener.getsockname()) as film, socket.create_connection(listener.getsockname()) as drive:
            film.sendall(b"f")
            drive.sendall(b"d")
            assert film.recv(9) and drive.recv(9)
            drive.settimeout(10)
            assert drive.recv(1) == b""  # ended
            assert not select.select([film], [], [], 1)[0]
    finally:
        os.kill(pid, signal.SIGKILL)
        os.waitpid(pid, 0)


def test_authorized_keys_keep_the_others(tmp_path):
    f = tmp_path / "ssh" / "authorized_keys"
    other = "# mine\n" + 'from="192.168.77.1" ' + key(b"o", "other") + "\n"
    pc.change_key(pc.parse_key(key()), path=str(f))
    assert f.read_text() == key() + "\n"
    f.write_text(other.rstrip("\n"))  # no newline at the end: the new key still gets a line of its own
    k = pc.parse_key(key())
    pc.change_key(k, path=str(f))
    pc.change_key(k, path=str(f))
    assert f.read_text() == other + key() + "\n"
    pc.change_key(k, add=False, path=str(f))
    assert f.read_text() == other
    if os.name == "posix":
        assert f.stat().st_mode & 0o777 == 0o600


def unit(name):
    return re.search(r"cat > \$U/%s <<'E'\n(.*?)\nE\n" % re.escape(name), SCRIPT, re.S).group(1)


@pytest.mark.parametrize("name", ["quest1-share.socket", "quest1-pair.socket", "quest1-usb-shell.socket"])
def test_the_cable_only(name):
    # an address is not enough: Linux takes a connection to usb0's address that comes in by the Wi-Fi
    u = unit(name)
    assert "BindToDevice=usb0" in u and re.search(r"^ListenStream=192\.168\.77\.1:\d+$", u, re.M)


@pytest.mark.parametrize("name", ["quest1-pair.socket", "quest1-usb-shell.socket"])
def test_the_start_does_not_wait_for_the_cable(name):
    # BindToDevice= waits for usb0's device unit. Wanted by sockets.target, the whole start waited with it (90 s, 2026-12-23), or
    # gave the socket up for good when usb0 came late (the first start of an installation): the device starts them instead
    assert re.findall(r"^WantedBy=(.*)$", unit(name), re.M) == ["sys-subsystem-net-devices-usb0.device"]
    assert "JobRunningTimeoutSec" not in SCRIPT


def test_the_share_is_closed_until_asked_for():
    enabled = re.search(r"^systemctl enable (.*)$", SCRIPT, re.M).group(1)
    assert "quest1-share" not in enabled and "[Install]" not in unit("quest1-share.socket")
    c = pc.SMB_CONF
    assert "server signing = mandatory" in c and "map to guest = never" in c and "server min protocol = SMB3_00" in c
    # nothing of it on the storage: a restart forgets the password
    assert pc.RUN.startswith("/run/")
    assert all(re.search(r"^\t%s = \{run\}" % d, c, re.M) for d in ("private dir", "state directory", "lock directory", "cache directory"))


def test_links_are_not_followed():
    # an Explorer that deletes a folder would delete what its links point to: a Proton prefix has one to /
    c = pc.SMB_CONF
    assert "\tfollow symlinks = no\n" in c and "wide links" not in c and "\tdelete veto files = yes\n" in c
    assert os.path.basename(pc.LINKS) in open(os.path.join(ROOT, "tools", "build-native.sh"), encoding="utf-8").read()


# --- what the app's page shows ------------------------------------------------------------------------------------------------
class Versions:
    """A storage with versions side by side, as installer/sysroot.py keeps them."""

    def __init__(self, top):
        self.top, self.run = top, top / "running"

    def write(self, path, text=""):
        p = self.top / path
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def add(self, vid, release=None, complete=True):
        r = "quest1/roots/%s/" % vid
        self.write(r + "usr/lib/systemd/systemd")
        self.write(r + "usr/lib/quest1/components.json", json.dumps({"release": release}))
        if complete:
            self.write(r + ".complete")

    def state(self, running):
        self.run.write_text(running + "\n")
        return pc.versions(str(self.top), str(self.run))


def test_versions_of_an_installed_headset(tmp_path):
    v = Versions(tmp_path)
    v.add("1-aaaaaaa", "v1.0.0")
    v.write("quest1/boot/default", "1-aaaaaaa\n")
    assert v.state("1-aaaaaaa") == {"version": "1-aaaaaaa", "release": "1.0.0", "previous": "", "previous_release": "", "failed": "",
                                    "next": ""}
    v.add("2-bbbbbbb", "v1.1.0")
    v.write("quest1/boot/tried", "2-bbbbbbb v1.1.0\n")
    v.write("quest1/boot/try", "2-bbbbbbb 3 a\n")
    assert v.state("1-aaaaaaa")["next"] == "2-bbbbbbb"
    # it runs, on trial: it waits for nothing any more
    assert v.state("2-bbbbbbb")["next"] == "" and v.state("2-bbbbbbb")["release"] == "1.1.0"
    # kept
    (tmp_path / "quest1/boot/try").unlink()
    v.write("quest1/boot/previous", "1-aaaaaaa\n")
    s = v.state("2-bbbbbbb")
    assert (s["previous"], s["previous_release"]) == ("1-aaaaaaa", "1.0.0")


def test_a_version_that_was_not_kept(tmp_path):
    v = Versions(tmp_path)
    v.add("1-aaaaaaa")  # made before releases were written down, or from a folder
    v.write("quest1/boot/failed", "2-bbbbbbb did not run well: steam.service failed\n")
    s = v.state("1-aaaaaaa")
    assert s["release"] == "" and s["failed"] == "2-bbbbbbb"
    v.write("quest1/boot/tried", "2-bbbbbbb v1.1.0\n")  # its folder is gone by now
    assert v.state("1-aaaaaaa")["failed"] == "1.1.0"
    v.write("quest1/boot/tried", "2-bbbbbbb test\n")  # the test version is no release
    assert v.state("1-aaaaaaa")["failed"] == "2-bbbbbbb"
    v.write("quest1/boot/tried", "3-ccccccc v1.2.0\n")
    assert v.state("1-aaaaaaa")["failed"] == "2-bbbbbbb"


def test_half_made_versions_are_not_offered(tmp_path):
    v = Versions(tmp_path)
    v.add("1-aaaaaaa", "test")
    v.add("2-bbbbbbb", "v1.1.0", complete=False)
    v.write("quest1/boot/try", "2-bbbbbbb 3 -\n")
    v.write("quest1/boot/previous", "2-bbbbbbb\n")
    s = v.state("1-aaaaaaa")
    assert s["next"] == s["previous"] == s["previous_release"] == s["release"] == ""


def test_the_development_layout_has_no_versions(tmp_path):
    (tmp_path / "r").write_text("legacy")
    assert set(pc.versions(str(tmp_path), str(tmp_path / "r")).values()) == {""}


@pytest.mark.skipif(os.name == "nt", reason="statvfs")
def test_state(tmp_path):
    for n, t in (("battery/capacity", "57"), ("battery/status", "Discharging"), ("usb/online", "0")):
        (tmp_path / n).parent.mkdir(exist_ok=True)
        (tmp_path / n).write_text(t + "\n")
    s = pc.state(str(tmp_path))
    assert s["battery"] == 57 and s["charging"] is False and 0 < s["used"] <= s["size"]
    assert set(s) == {"battery", "charging", "used", "size", "version", "release", "previous", "previous_release", "asleep", "failed", "next", "old_pads", "layout"}
    (tmp_path / "usb/online").write_text("1\n")  # full, or slower than it is used: the power still comes in
    assert pc.state(str(tmp_path))["charging"] is True


# --- the disk ---------------------------------------------------------------------------------------------------------------
def mountinfo(*lines):
    return pc.parse_mounts("\n".join("%d 1 %s %s %s rw - ext4 /dev/x rw" % (n, d, s, m) for n, (d, s, m) in enumerate(lines)))


PARTS = [("userdata", "/dev/sda10", "8:10", "ext4", False), ("private", "/dev/sda8", "8:8", "ext4", True),
         ("vision", "/dev/sda9", "8:9", "ext4", True), ("modem_a", "/dev/sde5", "8:69", "vfat", True),
         ("logfs", "/dev/sde36", "8:100", "vfat", False)]


def test_plan_of_an_installed_headset():
    r = "/quest1/roots/2-abc"
    m = mountinfo(("8:10", r, "/"), ("0:4", "/", "/proc"), ("0:5", "/", "/run"), ("8:10", "/home", "/home"), ("8:10", "/var", "/var"),
                  ("8:10", r + "/usr/lib/quest1/pacman", "/var/lib/pacman"), ("8:10", "/", "/sysroot"), ("8:8", "/", "/persist"),
                  ("8:8", "/", "/mnt/vendor/persist"))
    p = pc.plan(m, PARTS)
    # home and what the versions share are inside the running system too, each after the folder it is in
    assert p[:5] == [("home", "/home", "bind"), ("system", "/", "bind"), ("system/home", "/home", "bind"),
                     ("system/var", "/var", "bind"), ("system/var/lib/pacman", "/var/lib/pacman", "bind")]
    assert ("storage", "/sysroot", "bind") in p
    assert ("private", "/persist", "bind-ro") in p  # mounted already: that one, not a second mount with other options
    assert ("vision", "/dev/sda9", "ext4:ro,noload") in p  # the kernel has it read-only: no other mount would work
    assert {n: h for n, _, h in p if n in ("modem_a", "logfs")} == {"modem_a": "vfat:ro,shortname=mixed,utf8",
                                                                     "logfs": "vfat:rw,shortname=mixed,utf8"}
    assert not [n for n, _, _ in p if n in ("userdata", "system/proc", "system/run", "system/sysroot")]


def test_plan_next_to_android_never_writes_its_partitions():
    m = mountinfo(("7:0", "/", "/"), ("8:10", "/", "/userdata"), ("8:8", "/", "/persist"), ("8:6", "/", "/android"),
                  ("8:6", "/system", "/system"))
    p = {n: (s, h) for n, s, h in pc.plan(m, PARTS + [("system_a", "/dev/sda6", "8:6", "ext4", False)])}
    assert p["storage"] == ("/userdata", "bind") and p["home"] == ("/home", "bind")
    assert p["private"] == ("/persist", "bind-ro") and p["system_a"] == ("/android", "bind-ro")
    assert p["vision"][1] == "ext4:ro,noload" and p["modem_a"][1].startswith("vfat:ro")


def test_plan_of_the_first_installers_system():
    p = pc.plan(mountinfo(("8:10", "/", "/"), ("0:4", "/", "/proc")), PARTS)
    assert p[:2] == [("home", "/home", "bind"), ("system", "/", "bind")]  # the system is the whole storage there
    assert "storage" not in [n for n, _, _ in p]


def test_mount_points_with_spaces():
    assert pc.parse_mounts("1 1 8:1 /a\\040b /c\\040d rw - ext4 x rw") == [("8:1", "/a b", "/c d")]


# --- the PC ------------------------------------------------------------------------------------------------------------------
def test_the_app_calls_the_port_that_listens():
    assert "%s:%d" % (app.USB, app.PAIR_PORT) in unit("quest1-pair.socket")


def test_ssh_leaves_the_users_settings_alone(tmp_path):
    a = app.Headset(str(tmp_path / "a b")).ssh_args("192.168.77.1", "-T")
    o = " ".join(a)
    assert a[:3] == [app.SSH, "-F", "none"] and a[-1] == "root@192.168.77.1"
    assert "StrictHostKeyChecking=yes" in o and "GlobalKnownHostsFile=none" in o and "HostKeyAlias=quest1" in o
    assert ' "' in next(x for x in a if x.startswith("UserKnownHostsFile"))


def test_a_connected_controller_with_an_old_firmware_is_told(tmp_path):
    """It does nothing in SteamOS, without a word until 2026-12-28 (issue #267)."""
    assert pc.old_pads(str(tmp_path)) == []
    (tmp_path / "ctlfirmware").write_text("11111111 1.14.2\n33333333 1.14.2\n")
    (tmp_path / "controllers").write_text("1111111111111111 1 1 2\n2222222222222222 2 1 2\n3333333333333333 2 0 2\n")
    assert pc.old_pads(str(tmp_path)) == [["left", "1.14.2"]]  # (the right one that is off may never come back)
