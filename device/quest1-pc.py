#!/usr/bin/python3
"""The headset's side of "My headset" in the PC app (docs/pc-access.md). Installed by holo-pc-access.sh.

    quest1-pc info                    who this headset is, as JSON: its name, its ssh host keys...
    quest1-pc state                   its battery, storage and versions, as JSON, for the app's page
    quest1-pc key add "ssh-..."       lets the owner of that key in (root, by ssh); key remove "ssh-...", key list
    quest1-pc share open              its files, as a disk of the PC: JSON with the share's name, user and password
    quest1-pc share close | status
    quest1-pc serve pair | share | shell      (the services, started by systemd's sockets on the USB cable)

A PC that has no key yet sends one line to port 8078, its public key (or nothing), and gets one line back: info.

Over the USB cable only. The share is SMB, which Windows and Linux desktops open by themselves. Nothing of it runs and its port is
closed until the app asks over ssh; systemd then listens on usb0 and starts this program at the first connection, which gives
each one an smbd of its own and ends with the last. Its password is made here, for this boot, and lives in memory (/run) only.

At the disk's root: home, system (the running one), storage (the whole userdata partition) and each other partition that holds
a file system. All of it can be written, on purpose: the headset is its owner's (2026-12-23). Two exceptions: Meta's firmware and
calibration partitions, which the kernel keeps read-only (holo-android-modem.sh, 2026-12-24), and, next to an Android that is still
installed (the development layout, started by `fastboot boot`), that Android's partitions stay read-only.
"""
import base64
import glob
import json
import os
import re
import secrets
import select
import signal
import socket
import struct
import subprocess
import sys

RUN = "/run/quest1-share"          # the share's password file, configuration and state: root's, in memory
ROOT = "/var/lib/quest1-share"     # the disk's root: empty folders on the real storage, so that Windows shows its free space
CONF = RUN + "/smb.conf"
LINKS = "/usr/local/lib/libquest1_smblinks.so"
KEYS = "/root/.ssh/authorized_keys"
SHARE = "Oculus Quest"
USER = "steamos"
KEY_TYPES = ("ssh-ed25519", "ecdsa-sha2-nistp256", "ssh-rsa")

SMB_CONF = """[global]
	server role = standalone server
	server string = Oculus Quest
	disable netbios = yes
	smb ports = 445
	server min protocol = SMB3_00
	server signing = mandatory
	server smb encrypt = off
	map to guest = never
	restrict anonymous = 2
	passdb backend = tdbsam:{run}/passdb.tdb
	private dir = {run}
	lock directory = {run}
	state directory = {run}
	cache directory = {run}
	pid directory = {run}
	ncalrpc dir = {run}/ncalrpc
	logging = syslog@1
	log level = 0
	load printers = no
	printcap name = /dev/null
	disable spoolss = yes
	# a PC that left: its connection ends, and smbd with it (one that does nothing: serve_each)
	socket options = TCP_NODELAY SO_KEEPALIVE TCP_KEEPIDLE=60 TCP_KEEPINTVL=15 TCP_KEEPCNT=4
	server multi channel support = no
	# the headset writes the same files: the PC must not answer from what it remembers of them
	smb2 leases = no
	oplocks = no

[{share}]
	path = {root}
	valid users = {user}
	read only = no
	# everything can be written, and a new file belongs to whom its folder belongs: Steam's user in home, root in system
	admin users = {user}
	inherit owner = yes
	create mask = 0644
	directory mask = 0755
	nt acl support = no
	store dos attributes = no
	map archive = no
	hide dot files = no
	# links are not followed, and so not shown: deleting a folder in the Explorer would delete what they point to, and each
	# Proton prefix has one to /. They go with their folder (src/smblinks)
	follow symlinks = no
	delete veto files = yes
	# names Windows does not allow, readable and the same after a copy there and back
	vfs objects = catia
	catia:mappings = 0x22:0xf022,0x2a:0xf02a,0x3a:0xf03a,0x3c:0xf03c,0x3e:0xf03e,0x3f:0xf03f,0x5c:0xf05c,0x7c:0xf07c
"""


# --- keys ---------------------------------------------------------------------------------------------------------------------
def parse_key(line):
    """(type, base64, comment) of a public key's line; None for anything else (options, several lines, a web page's request)."""
    line = line.strip()
    w = line.split(None, 2)
    if len(w) < 2 or w[0] not in KEY_TYPES or not line.isprintable():
        return None
    try:
        blob = base64.b64decode(w[1], validate=True)
    except ValueError:
        return None
    n = int.from_bytes(blob[:4], "big")
    if blob[4:4 + n] != w[0].encode() or len(blob) < 4 + n + 32:
        return None
    return w[0], w[1], re.sub(r"[^\w.@ -]", "", w[2]) if len(w) > 2 else ""


def edit_keys(text, key, add=True):
    """authorized_keys with the key added once (or taken out), every other line as it was."""
    lines = [l for l in text.splitlines() if add or key[1] not in l.split()]
    if add and not any(key[1] in l.split() for l in lines if not l.lstrip().startswith("#")):
        lines.append(" ".join(key).strip())
    return "".join(l + "\n" for l in lines)


def change_key(key, add=True, path=KEYS):
    old = read(path)
    new = edit_keys(old, key, add)
    if new == old:
        return
    os.makedirs(os.path.dirname(path), mode=0o700, exist_ok=True)
    # beside it, then renamed over it: never half a file, which would lock everyone out
    fd = os.open(path + ".new", os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w") as f:
        f.write(new)
        f.flush()
        os.fsync(f.fileno())
    os.replace(path + ".new", path)


def read(path):
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return ""


def run(*cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def info():
    return {
        "name": read("/etc/hostname").strip(),
        "version": versions()["version"],
        "hostkeys": sorted(" ".join(read(p).split()[:2]) for p in glob.glob("/etc/ssh/ssh_host_*_key.pub")),
        "asleep": os.path.exists("/run/quest1-standby"),
    }


def words(path):
    return read(path).split()


def versions(top="/sysroot", running="/run/quest1-root"):
    """The versions of the system, from the files of installer/sysroot.py (its Sysroot reads them the same way; importing it takes
    longer than this). Empty where versions are not kept side by side: the development layout."""
    boot, now = top + "/quest1/boot/", (words(running) + [""])[0]

    def there(v):
        # as rootsel.sh's q1_valid
        d = top if v == "legacy" else "%s/quest1/roots/%s" % (top, v)
        return bool(re.fullmatch("[0-9a-z-]+", v)) and os.path.isfile(d + "/usr/lib/systemd/systemd") and \
            (v == "legacy" or os.path.isfile(d + "/.complete"))

    def release(v):
        try:
            tag = json.loads(read("%s/quest1/roots/%s/usr/lib/quest1/components.json" % (top, v))).get("release")
        except ValueError:
            tag = None
        return number(tag)

    def number(tag):
        # a release's tag is v1.2.3; the test version's is "test", which is no release
        return tag[1:] if re.fullmatch(r"v\d[\w.-]*", tag or "") else ""

    if not os.path.isdir(top + "/quest1/roots"):
        return dict.fromkeys(("version", "release", "previous", "previous_release", "failed", "next"), "")
    before, trial, failed, tried = ((words(boot + n) + ["", ""])[:2] for n in ("previous", "try", "failed", "tried"))
    before = before[0] if there(before[0]) else ""
    return {
        "version": now, "release": release(now), "previous": before, "previous_release": release(before) if before else "",
        "failed": number(tried[1]) if failed[0] and tried[0] == failed[0] and number(tried[1]) else failed[0],
        "next": trial[0] if trial[0] != now and there(trial[0]) else "",
    }


def layout():
    """How SteamOS is installed: "file" beside Horizon OS, "whole" alone, or "" when nothing says."""
    if os.path.isfile("/userdata/steamos/layout.json") and os.path.isfile("/userdata/steamos/holo.img"):
        return "file"
    if os.path.isdir("/sysroot/quest1") or os.path.isfile("/sysroot/quest1/boot/default"):
        return "whole"
    return ""


def old_pads(folder="/run/q1track"):
    """The connected Touch controllers that do nothing because their firmware is too old (issue #267, fakelogd's lists): [hand, version]."""
    old = dict(line.split() for line in read(folder + "/ctlfirmware").splitlines() if len(line.split()) == 2)
    pads = (line.split() for line in read(folder + "/controllers").splitlines())
    return [["left" if p[1] == "1" else "right", old[p[0][:8]]] for p in pads if len(p) >= 3 and p[2] == "1" and p[0][:8] in old]


def state(psy="/sys/class/power_supply"):
    level = read(psy + "/battery/capacity").strip()
    s = os.statvfs(next((p for p in ("/sysroot", "/userdata") if os.path.ismount(p)), "/"))
    return dict({
        "battery": int(level) if level.isdigit() else -1,
        "charging": any(read("%s/%s/online" % (psy, n)).strip() == "1" for n in ("usb", "dc"))
        or read(psy + "/battery/status").strip() in ("Charging", "Full"),
        "used": (s.f_blocks - s.f_bfree) * s.f_frsize, "size": s.f_blocks * s.f_frsize,
        "asleep": os.path.exists("/run/quest1-standby"),
        "old_pads": old_pads(),
        "layout": layout(),
    }, **versions())


def pair(line, add=change_key, tell=info):
    """The answer to what came over the USB cable. Only the first line counts, and only a key does something: a web page of the PC
    can make its browser connect here, but its first line is then an HTTP request's."""
    if line.strip():
        key = parse_key(line)
        if not key:
            return {"error": "not a public key"}
        add(key)
    return tell()


# --- the disk --------------------------------------------------------------------------------------------------------------------
def parse_mounts(text):
    """[(device number, folder in its file system, mount point)] of /proc/self/mountinfo."""
    out = []
    for l in text.splitlines():
        f = l.split()
        out.append((f[2], unescape(f[3]), unescape(f[4])))
    return out


def unescape(s):
    return re.sub(r"\\([0-7]{3})", lambda m: chr(int(m.group(1), 8)), s)


def plan(mounts, partitions):
    """What the disk's root is made of: [(folder, source, how)], in the order to mount it.
    partitions: [(label, device, device number, type of file system, locked: the kernel lets nobody write it)]. how: "bind", "bind-ro", or mount's type and options."""
    points = {mp: dev for dev, _, mp in mounts}
    out = [("home", "/home", "bind"), ("system", "/", "bind")]
    # the folders all versions share (home, var...) are mounts of their own in the running system; /proc, /sys, /dev and
    # /run are not files of the headset, and stay out
    for dev, _, mp in mounts:
        if mp != "/" and dev == points["/"] and not mp.startswith(("/sysroot", "/run/", ROOT)):
            out.append(("system" + mp, mp, "bind"))
    android = "/userdata" in points
    storage = next((p for p in ("/sysroot", "/userdata") if p in points), None)
    if storage:
        out.append(("storage", storage, "bind"))
    for label, dev, num, fs, locked in sorted(partitions):
        ro = android or locked
        if label == "userdata":
            continue
        at = next((mp for d, sub, mp in mounts if d == num and sub == "/"), None)
        if at:
            out.append((label, at, "bind-ro" if ro else "bind"))
        elif fs == "ext4":
            out.append((label, dev, "ext4:ro,noload" if ro else "ext4:rw,nosuid,nodev"))
        else:
            out.append((label, dev, fs + (":ro" if ro else ":rw") + ",shortname=mixed,utf8"))
    return out


def partitions():
    out = []
    for u in glob.glob("/sys/class/block/sd*/uevent"):
        label = re.search(r"^PARTNAME=(.+)$", read(u), re.M)
        if not label:
            continue
        d = os.path.dirname(u)
        dev = "/dev/" + os.path.basename(d)
        fs = run("blkid", "-p", "-o", "value", "-s", "TYPE", dev).stdout.strip()
        if fs in ("ext4", "vfat"):
            out.append((label.group(1), dev, read(d + "/dev").strip(), fs, read(d + "/ro").strip() == "1"))
    return out


def mount(*args):
    r = run("mount", *args)
    if r.returncode:
        print("quest1-pc: mount %s: %s" % (" ".join(args), r.stderr.strip()), file=sys.stderr)
    return r.returncode == 0


def assemble(todo, root=ROOT):
    """The disk's root, in the mount namespace of this process alone."""
    names = {n for n, _, _ in todo if "/" not in n}
    for n in names:
        os.makedirs("%s/%s" % (root, n), exist_ok=True)
    for n in set(os.listdir(root)) - names:
        try:
            os.rmdir("%s/%s" % (root, n))
        except OSError:
            pass
    # nothing is written beside the folders: it would be on none of the headset's partitions
    mount("--bind", root, root) and mount("-o", "remount,bind,ro", root)
    for name, src, how in todo:
        at = "%s/%s" % (root, name)
        if how == "bind":
            if mount("--bind", src, at) and not os.access(at, os.W_OK):
                # one of our services has it read-only: its file system becomes writable, but by this mount alone
                mount("-o", "remount,rw", at)
        elif how == "bind-ro":
            mount("--bind", src, at) and mount("-o", "remount,bind,ro", at)
        else:
            fs, opts = how.split(":")
            mount("-t", fs, "-o", opts, src, at)


def smbd(conn):
    """This process becomes the server of one connection."""
    os.unshare(os.CLONE_NEWNS)
    mount("--make-rprivate", "/")
    assemble(plan(parse_mounts(read("/proc/self/mountinfo")), partitions()))
    os.dup2(conn.fileno(), 0)
    os.execve("/usr/bin/smbd", ["smbd", "--configfile=" + CONF], dict(os.environ, LD_PRELOAD=LINKS))


def shell(conn):
    """The rescue shell: the initramfs's busybox."""
    for fd in (0, 1, 2):
        os.dup2(conn.fileno(), fd)
    os.execv("/run/holo-init/busybox", ["busybox", "telnetd", "-i", "-l", "/run/holo-init/sh"])


def silent_for(conn):
    """Seconds since anything went either way: tcp_info's last_data_sent and last_data_recv."""
    v = struct.unpack("4I", conn.getsockopt(socket.IPPROTO_TCP, socket.TCP_INFO, 60)[44:60])
    return min(v[0], v[2]) / 1000


def has_file_open(pid):
    """A file of the disk, not a folder: Windows keeps the root of a drive open as long as the drive is there."""
    for fd in glob.glob("/proc/%d/fd/*" % pid):
        try:
            if os.readlink(fd).startswith(ROOT + "/") and not os.path.isdir(fd):
                return True
        except OSError:
            pass
    return False


def serve_each(listener, start, linger=10, idle=None):
    """A process per connection, until none is left; systemd listens again then. (Its own Accept=yes needs SO_COOKIE: kernel
    4.12.) idle: a connection silent for that many seconds, with no file open, is ended; Windows makes a new one at the next
    use of the drive."""
    awake, woken = socket.socketpair()
    awake.setblocking(False)
    signal.set_wakeup_fd(awake.fileno())
    signal.signal(signal.SIGCHLD, lambda *_: None)
    children = {}
    while True:
        ready, _, _ = select.select([listener, woken], [], [], (idle and idle / 5) if children else linger)
        if not ready and not children:
            return
        if woken in ready:
            woken.recv(4096)
        for pid, conn in list(children.items()):
            if os.waitpid(pid, os.WNOHANG)[0]:
                children.pop(pid).close()
            elif idle and silent_for(conn) > idle and not has_file_open(pid):
                os.kill(pid, signal.SIGTERM)
        if listener in ready:
            conn, _ = listener.accept()
            if len(children) >= 8:
                conn.close()
                continue
            pid = os.fork()
            if pid == 0:
                try:
                    signal.set_wakeup_fd(-1)
                    signal.signal(signal.SIGCHLD, signal.SIG_DFL)
                    # an smbd that ends sends SIGTERM to its whole group: not to the other connections, nor to us
                    os.setsid()
                    for c in children.values():
                        c.close()
                    start(conn)
                finally:
                    os._exit(1)
            children[pid] = conn


def serve_pair(listener, linger=3, answer=pair):
    while select.select([listener], [], [], linger)[0]:
        conn, _ = listener.accept()
        try:
            with conn, conn.makefile("rwb") as f:
                conn.settimeout(10)
                f.write(json.dumps(answer(f.readline(4096).decode("ascii", "replace"))).encode() + b"\n")
        except OSError:
            pass  # it left


def share_open():
    os.makedirs(RUN + "/ncalrpc", mode=0o700, exist_ok=True)
    os.chmod(RUN, 0o700)
    # one password per boot: a second PC, or the app opened again, does not cut the first one's drive
    pw = read(RUN + "/password").strip()
    if not pw:
        pw = secrets.token_hex(16)
        with open(CONF, "w") as f:
            f.write(SMB_CONF.format(run=RUN, root=ROOT, share=SHARE, user=USER))
        r = run("smbpasswd", "-c", CONF, "-L", "-a", "-s", USER, input="%s\n%s\n" % (pw, pw))
        if r.returncode:
            sys.exit("quest1-pc: smbpasswd: " + (r.stderr or r.stdout).strip())
        with open(os.open(RUN + "/password", os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f:
            f.write(pw + "\n")
    os.makedirs(ROOT, exist_ok=True)
    r = run("systemctl", "start", "quest1-share.socket")
    if r.returncode:
        sys.exit("quest1-pc: " + r.stderr.strip())
    return {"share": SHARE, "user": USER, "password": pw}


def share_close():
    run("systemctl", "stop", "quest1-share.socket", "quest1-share.service")
    run("rm", "-rf", RUN)
    return {"open": False}


def share_status():
    pid = run("systemctl", "show", "-P", "MainPID", "quest1-share.service").stdout.strip()
    n = run("pgrep", "-c", "-P", pid).stdout.strip() if pid not in ("", "0") else ""
    return {"open": run("systemctl", "is-active", "quest1-share.socket").stdout.strip() in ("active", "listening"),
            "connections": int(n or 0)}


def main(a):
    if a == ["info"]:
        print(json.dumps(info()))
    elif a == ["state"]:
        print(json.dumps(state()))
    elif a == ["key", "list"]:
        sys.stdout.write(read(KEYS))
    elif len(a) == 3 and a[0] == "key" and a[1] in ("add", "remove"):
        key = parse_key(a[2])
        if not key:
            sys.exit("quest1-pc: not a public key")
        change_key(key, a[1] == "add")
    elif len(a) == 2 and a[0] == "serve" and a[1] in ("pair", "share", "shell"):
        # (StandardInput=socket: the listening socket)
        {"pair": serve_pair, "share": lambda s: serve_each(s, smbd, idle=300), "shell": lambda s: serve_each(s, shell)}[a[1]](
            socket.socket(fileno=os.dup(0)))
    elif len(a) == 2 and a[0] == "share" and a[1] in ("open", "close", "status"):
        print(json.dumps({"open": share_open, "close": share_close, "status": share_status}[a[1]]()))
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
