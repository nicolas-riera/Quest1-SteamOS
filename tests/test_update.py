"""The versions of the system on userdata (installer/sysroot.py, installer/update.py, initrd/rootsel.sh): a first install,
updates that keep what the user did, interruptions at every point, a version that does not start, the way back.

The machinery is the real one (overlays, chroots, hard links, the boot selector run by sh); what comes from Valve's and
Meta's servers is replaced by a few files. Needs Linux and root (mounts); CI runs it with sudo."""
import json
import os
import shutil
import subprocess
import sys
import types

import pytest

from conftest import ROOT

pytestmark = pytest.mark.skipif(sys.platform != "linux" or os.geteuid() != 0, reason="needs Linux and root (mounts)")

INSTALLER = os.path.join(ROOT, "installer")
sys.path.insert(0, INSTALLER)
BINS = ["sh", "bash", "env", "cat", "mkdir", "rm", "ln", "cp", "mv", "sed", "touch", "chmod", "grep", "ls", "tr"]


def write(path, text, mode=0o644):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if os.path.lexists(path):
        os.remove(path)
    with open(path, "w") as f:
        f.write(text)
    os.chmod(path, mode)


def read(path):
    with open(path) as f:
        return f.read()


def base_system(d):
    """A root small enough for a test in which scripts run: this machine's shell and a few tools."""
    for b in BINS:
        src = os.path.realpath(shutil.which(b))
        dst = os.path.join(d, "usr/bin", b)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy2(src, dst)
        for w in subprocess.run(["ldd", src], capture_output=True, text=True).stdout.split():
            if w.startswith("/"):
                t = os.path.join(d, "usr/lib", os.path.basename(w))
                if not os.path.exists(t):
                    os.makedirs(os.path.dirname(t), exist_ok=True)
                    shutil.copy2(os.path.realpath(w), t)
    for a, b in (("bin", "usr/bin"), ("sbin", "usr/bin"), ("lib", "usr/lib"), ("lib64", "usr/lib")):
        if not os.path.lexists(os.path.join(d, a)):
            os.symlink(b, os.path.join(d, a))
    write(os.path.join(d, "usr/lib/systemd/systemd"), "init", 0o755)
    write(os.path.join(d, "etc/passwd"), "root:x:0:0::/root:/bin/sh\n")
    write(os.path.join(d, "etc/hostname"), "holo\n")
    write(os.path.join(d, "etc/unchanged.conf"), "as Holo has it\n")
    write(os.path.join(d, "etc/daemon.conf"), "[General]\n")
    write(os.path.join(d, "etc/daemon2.conf"), "[General]\n")
    write(os.path.join(d, "usr/lib/os-release"), "NAME=Holo\n")
    write(os.path.join(d, "opt/steamvr/launcher.sh"), "valve 1\n", 0o755)


SCRIPTS = {
    "native-setup.sh": "mkdir -p /etc/net; echo usb0 v$V > /etc/net/usb0.conf\n",
    "holo-steamvr.sh": """grep -q quest1 /opt/steamvr/launcher.sh || echo "quest1 edit v$V" >> /opt/steamvr/launcher.sh\n""",
    # in place on purpose (cat >, >>, sed -i): what our real scripts do
    "install-image.sh": """
mkdir -p /home/steamos/.config
grep -q '^steamos:' /etc/passwd || echo 'steamos:x:1000:1000::/home/steamos:/bin/sh' >> /etc/passwd
cat > /etc/hostname <<X
oculus-quest
X
cat > /etc/ours.conf <<X
ours v$V
X
[ -e /etc/choice ] || echo default > /etc/choice
mkdir -p /etc/quest1; [ -e /etc/quest1/log.conf ] || echo log=on > /etc/quest1/log.conf
cat > /usr/lib/os-release <<X
NAME=SteamOS v$V
X
[ -f /etc/daemon.orig ] || cp /etc/daemon.conf /etc/daemon.orig
mkdir -p /etc/pipewire/pipewire.conf.d; cd /etc/pipewire/pipewire.conf.d
printf '{ node.name = "quest1-output"\\n node.description = "Quest 1" }\\n{ node.name = "quest1-mic"\\n node.description = "Quest 1 microphone" v = %s }\\n' $V > 50-quest1-audio.conf
printf '{ node.name = "quest1-mic-aec"\\n node.description = "Microphone (echo cancelled)" v = %s }\\n' $V > 51-quest1-mic-aec.conf
printf '{ node.description = "Microphone"\\n media.name = "Microphone"\\n v = %s }\\n' $V > 52-quest1-mic-denoise.conf
cd /
echo "ours v$V" >> /etc/daemon.conf
echo "ours v$V" >> /etc/daemon2.conf
grep -q edit /etc/xdg/look2 || echo "our edit" >> /etc/xdg/look2
mkdir -p /etc/systemd/system/multi-user.target.wants /usr/local/sbin /data/local/tmp /var/cache/logo
echo unit > /etc/systemd/system/a.service
ln -sf /etc/systemd/system/a.service /etc/systemd/system/multi-user.target.wants/a.service
echo "tool v$V" > /usr/local/sbin/tool
[ "$V" != 1 ] || echo old > /usr/local/sbin/only-in-1
[ "$V" = 1 ] || echo new > /usr/local/sbin/only-from-2
[ -e /home/steamos/.config/openvr ] || echo "openvr v$V" > /home/steamos/.config/openvr
echo "logo v$V" > /var/cache/logo/first
test -w /proc/sys/kernel/hostname && exit 9
exit 0
""",
}


class World:
    """A file system for the versions, a source tree and binaries per release, and the boot partitions."""

    def __init__(self, tmp):
        self.tmp, self.top, self.parts = str(tmp), str(tmp / "top"), str(tmp / "parts")
        self.img = str(tmp / "disk.img")
        with open(self.img, "wb") as f:
            f.truncate(2 << 30)  # (sparse)
        subprocess.run(["mkfs.ext4", "-q", "-F", self.img], check=True)
        os.makedirs(self.top)
        subprocess.run(["mount", "-o", "loop", self.img, self.top], check=True)
        os.makedirs(self.parts)
        base_system(str(tmp / "base"))
        self.user = {}

    def close(self):
        for _ in range(5):
            m = [l.split()[4] for l in open("/proc/self/mountinfo") if l.split()[4].startswith(self.tmp)]
            if not m:
                break
            for p in sorted(m, reverse=True):
                subprocess.run(["umount", "-l", p], stderr=subprocess.DEVNULL)

    def boot_image(self, name):
        """What bootimg.is_ours() takes for one of ours."""
        import gzip
        import struct
        rd = gzip.compress(b"070701 etc/holo-mode " + name.encode())
        k = b"kernel " + name.encode()
        head = struct.pack("<8s8I", b"ANDROID!", len(k), 0, len(rd), 0, 0, 0, 0, 4096).ljust(4096, b"\0")
        return head + k.ljust(4096, b"\0") + rd.ljust(4096, b"\0")

    def release(self, v, recipe=None, scripts=None):
        """Version v of our sources and binaries; returns the arguments update.py takes."""
        t = os.path.join(self.tmp, "tree%s" % v)
        if not os.path.exists(t):
            shutil.copytree(INSTALLER, os.path.join(t, "installer"), ignore=shutil.ignore_patterns("__pycache__"))
            with open(os.path.join(INSTALLER, "sources.json"), encoding="utf-8") as f:
                src = json.load(f)
            src["sizes"] = dict.fromkeys(src["sizes"], 1 << 20)
            write(os.path.join(t, "installer", "sources.json"), json.dumps(src))
            for n, text in (scripts or SCRIPTS).items():
                write(os.path.join(t, "device", n), "set -e\nV=%s\n%s" % (v, text))
            write(os.path.join(t, "device/packages.txt"), "a b\n")
            write(os.path.join(t, "AGENTS.md"), "x\n")
            p = os.path.join(self.tmp, "pre%s" % v)
            n = os.path.join(self.tmp, "native%s" % v)
            write(os.path.join(n, "usr/local/lib/libours.so"), "lib v%s" % v)
            write(os.path.join(n, "data/local/tmp/tap.so"), "tap v%s" % v)
            os.makedirs(p)
            subprocess.run("tar -C %s -c . | zstd -q -o %s/native-arm64.tar.zst" % (n, p), shell=True, check=True)
            with open(os.path.join(p, "boot-native-holo.img"), "wb") as f:
                f.write(self.boot_image("v%s" % v))
        return t, os.path.join(self.tmp, "pre%s" % v), ("%x" % (0xa0 + v)) * 20

    def sr(self):
        import sysroot
        return sysroot.Sysroot(self.top)

    def path(self, *p):
        return os.path.join(self.top, *p)

    def root(self, *p):
        """A path in the version in use."""
        return os.path.join(self.sr().path(self.sr().current()), *p)

    def args(self, v, **kw):
        tree, pre, commit = self.release(v)
        d = dict(top=self.top, device=None, tree=tree, prebuilt=pre, commit=commit, logs="off", no_boot=False,
                 parts=self.parts, live=False, base=None, again=False, reboot=False, fresh=False,
                 manifest=None, whole=False)
        return types.SimpleNamespace(**dict(d, **kw))

    def make(self, v, fresh=False, valve=1, die=None, whole=False):
        """An install or update to release v, in a child process; die: the number of the file operation at which it is
        killed (as a power cut would, but for what was not on the disk yet). Returns its exit status."""
        import bootimg
        import update
        a = self.args(v, fresh=fresh, whole=whole)
        pid = os.fork()
        if pid == 0:
            rc = 1
            try:
                out = os.open(os.path.join(self.tmp, "log"), os.O_WRONLY | os.O_CREAT | os.O_APPEND)
                os.dup2(out, 1)
                os.dup2(out, 2)
                sys.stdout = sys.stderr = os.fdopen(1, "w", buffering=1)
                bootimg.PARTS = self.parts
                update.Context = fake_context(self, valve)
                man = update.local_manifest(a.prebuilt, a.commit)
                a.manifest = os.path.join(self.tmp, "manifest.json")
                write(a.manifest, json.dumps(man))
                if die:
                    kill_at(die)
                update.build(a)
                rc = 0
            except BaseException:
                import traceback
                traceback.print_exc()
            finally:
                sys.stdout.flush()
                os._exit(rc)
        return os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1])

    def boot(self, slot="a"):
        """The selector as initrd/init runs it, with the root put together in a private mount namespace; gives the
        version, why, and what a few files of the assembled root hold."""
        sh = """
. %s/initrd/rootsel.sh
sync() { :; }
mkdir -p %s/T %s/N; mount --bind %s %s/T
q1_select %s/T "x androidboot.slot_suffix=_%s y" || { echo NONE; exit 0; }
echo "$Q1_ID|$Q1_WHY"
q1_mount %s/T "$Q1_ID" %s/N || exit 3
cat %s/N/usr/local/sbin/tool; cat %s/N/data/local/tmp/tap.so; echo; cat %s/N/var/cache/logo/first
ls %s/N/var/lib/pacman/local | tr '\\n' ' '; echo
""" % (ROOT, self.tmp, self.tmp, self.top, self.tmp, self.tmp, slot, *[self.tmp] * 6)
        # (mount --bind instead of --move: the test's file system stays)
        sh = sh.replace(". %s/initrd/rootsel.sh" % ROOT, "eval \"$(sed 's/mount --move/mount --rbind/' %s/initrd/rootsel.sh)\"" % ROOT)
        r = subprocess.run(["unshare", "-m", "sh", "-c", sh], capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + r.stderr
        lines = r.stdout.splitlines()
        if lines[0] == "NONE":
            return None
        return types.SimpleNamespace(id=lines[0].split("|")[0], why=lines[0].split("|")[1], tool=lines[1], tap=lines[2],
                                     logo=lines[3], packages=lines[4].split())

    def keep(self, vid):
        """The version on trial confirmed itself (update.keep), as seen from inside it."""
        import bootimg
        import update
        bootimg.PARTS = self.parts
        update.keep(self.sr(), vid)

    def slot(self, s):
        with open(os.path.join(self.parts, "boot_" + s), "rb") as f:
            return f.read().split(b"kernel ")[1].split(b"\0")[0].decode()

    def flash(self, v):
        for s in ("a", "b"):
            with open(os.path.join(self.parts, "boot_" + s), "wb") as f:
                f.write(self.boot_image("v%s" % v).ljust(1 << 20, b"\0"))


def fake_context(world, valve):
    """The real Context, with Valve's and Meta's parts made of a few files. valve: the version of those."""
    import parts

    class Fake(parts.Context):
        def keys(self):
            k = super().keys()
            k.update({c: "%s-%d" % (c, valve) for c in ("pkgs", "frame", "meta", "hands")})
            return k

        def holo(self, prog):
            d = self.sr.begin(self.vid)
            subprocess.run("cp -a %s/base/. %s/" % (world.tmp, d), shell=True, check=True)
            write(os.path.join(d, parts.sysroot.PACMAN, "local", "holo-1", "desc"), "x")

        def pkgs(self, prog):
            with self.sr.root(self.vid, layer=not self.fresh) as m:
                self.originals(m, self.ours_record())
                parts.enter(m, "/bin/sh", "-e", "-c", """
rm -rf /var/lib/pacman/local/pkg-*; mkdir -p /var/lib/pacman/local/pkg-%d; echo x > /var/lib/pacman/local/pkg-%d/desc
echo "NAME=Holo %d" > /usr/lib/os-release; echo 'lib %d' > /usr/lib/libpkg.so; rm -f /usr/lib/gone-in-2; [ %d != 1 ] || echo x > /usr/lib/gone-in-2
grep -q "ours v" /etc/daemon.conf && echo SEEN > /usr/share/our-edit-was-there; echo "[General]" > /etc/daemon.conf
rm -rf /usr/share/dir; mkdir -p /usr/share/dir; echo %d > /usr/share/dir/only-%d""" % ((valve,) * 7))

        def frame(self, prog):
            p = os.path.join(self.dir, "opt/steamvr/launcher.sh")
            write(p, "valve %d\n" % valve, 0o755)
            files = {"etc/xdg/look%d" % n: "look %d of %d\n" % (n, valve) for n in (1, 2, 3, 4)}
            files["etc/xdg/only%d" % valve] = "x"
            self.place("frame", files, lambda text, dst: write(dst, text))

        def steam(self, prog):
            write(self.sr.p("home/steamos/.local/share/Steam/steam.sh"), "steam")

        def meta(self, prog):
            write(os.path.join(self.dir, "usr/lib/quest1/meta/modem.img"), "modem %d" % valve)

        hands = meta
    return Fake


def kill_at(n):
    """The process dies at its n-th change of the file system."""
    count = [0]

    def wrap(f):
        def g(*a, **kw):
            count[0] += 1
            if count[0] == n:
                os._exit(99)
            return f(*a, **kw)
        return g
    for name in ("replace", "rename", "remove", "mkdir", "rmdir", "link", "symlink", "removexattr", "unlink"):
        setattr(os, name, wrap(getattr(os, name)))


def tree(top, results=False):
    """Everything under a folder but the files' times. results: to compare two runs, without the update's own notes of when
    and from what."""
    import sysroot
    out = {}
    for r, dirs, files in os.walk(top):
        for n in dirs + files:
            p = os.path.join(r, n)
            rel = os.path.relpath(p, top)
            if results and rel.endswith(("carry.json", ".complete", "quest1/version", "components.json")):
                out[rel] = "there"
                continue
            st = os.lstat(p)
            out[rel] = (sysroot.signature(p), st.st_uid, st.st_gid)
    return out


@pytest.fixture
def world(tmp_path):
    w = World(tmp_path)
    try:
        w.flash(1)
        assert w.make(1, fresh=True) == 0, read(str(tmp_path / "log"))
        yield w
    finally:
        w.close()


def test_first_install(world):
    v = world.sr().current()
    assert v == "1-a1a1a1a"
    b = world.boot()
    assert (b.id, b.why, b.tool, b.tap, b.logo) == (v, "default", "tool v1", "tap v1", "logo v1")
    assert b.packages == ["holo-1", "pkg-1"]
    # the user's folder is shared, the version holds none of it
    assert os.path.exists(world.path("home/steamos/.local/share/Steam/steam.sh"))
    assert os.listdir(world.root("home")) == []
    assert not os.path.exists(world.path("quest1/update"))
    assert "log=off" in read(world.root("etc/quest1/log.conf"))
    assert read(world.root("usr/lib/os-release")) == "NAME=SteamOS v1\n"


def users_things(w):
    """What a user does to a system, everywhere an update could break it."""
    r = w.root
    write(w.path("home/steamos/save.dat"), "my save")
    write(w.path("home/steamos/.config/openvr"), "my openvr")
    write(w.path("var/lib/bluetooth/pair"), "paired")
    write(r("etc/NetworkManager/system-connections/home.nmconnection"), "wifi", 0o600)
    write(r("etc/hostname"), "my-quest\n")
    write(r("etc/choice"), "mine\n")
    write(r("etc/daemon2.conf"), "[General]\nours v1\nmine too\n")
    write(r("etc/xdg/look3"), "my look\n")
    os.remove(r("etc/xdg/look4"))
    with open(r("etc/passwd"), "a") as f:
        f.write("me:x:1001:1001::/home/me:/bin/sh\n")
    os.remove(r("etc/systemd/system/multi-user.target.wants/a.service"))  # systemctl disable
    write(r("usr/lib/quest1/pacman/local/mine-3/desc"), "x")
    write(r("usr/bin/mine"), "a package of mine", 0o755)
    write(r("usr/local/bin/by-hand"), "a script of mine", 0o755)


def check_users_things(w, v):
    r = w.root
    assert read(w.path("home/steamos/save.dat")) == "my save"
    assert read(w.path("home/steamos/.config/openvr")) == "my openvr"
    assert read(w.path("var/lib/bluetooth/pair")) == "paired"
    assert read(r("etc/NetworkManager/system-connections/home.nmconnection")) == "wifi"
    assert os.stat(r("etc/NetworkManager/system-connections/home.nmconnection")).st_mode & 0o777 == 0o600
    assert read(r("etc/hostname")) == "my-quest\n"
    assert read(r("etc/choice")) == "mine\n"
    assert read(r("etc/daemon2.conf")) == "[General]\nours v1\nmine too\n"
    assert read(r("etc/xdg/look3")) == "my look\n" and not os.path.exists(r("etc/xdg/look4"))
    assert "me:x:1001" in read(r("etc/passwd")) and read(r("etc/passwd")).count("steamos:x:") == 1
    assert not os.path.lexists(r("etc/systemd/system/multi-user.target.wants/a.service"))
    assert read(r("usr/bin/mine")) == "a package of mine" and read(r("usr/local/bin/by-hand")) == "a script of mine"
    assert read(r("etc/ours.conf")) == "ours v%d\n" % v


def test_update_keeps_the_users_things_and_the_old_version(world):
    users_things(world)
    old = world.sr().current()
    before = tree(world.sr().path(old))
    assert world.make(2, valve=2) == 0, read(world.tmp + "/log")
    # the version in use has not changed by one byte, although the scripts write in place; nor has the user's folder
    assert tree(world.sr().path(old)) == before
    assert world.sr().current() == old
    assert (world.slot("a"), world.slot("b")) == ("v2", "v1")
    b = world.boot()
    assert b.id == "2-a2a2a2a" and "try" in b.why
    assert (b.tool, b.tap, b.logo) == ("tool v2", "tap v2", "logo v2")
    assert b.packages == ["holo-1", "mine-3", "pkg-2"]
    world.keep(b.id)
    assert (world.slot("a"), world.slot("b")) == ("v2", "v2")
    assert world.sr().get("previous") == [old]
    check_users_things(world, 2)
    r = world.root
    # what the old version had from us and the new one has not is gone, and the packages' changes went through
    assert not os.path.exists(r("usr/local/sbin/only-in-1")) and os.path.exists(r("usr/local/sbin/only-from-2"))
    assert not os.path.exists(r("usr/lib/gone-in-2")) and os.listdir(r("usr/share/dir")) == ["only-2"]
    # our edit of SteamVR's file is made on Valve's new file, once
    assert read(r("opt/steamvr/launcher.sh")) == "valve 2\nquest1 edit v2\n"
    assert read(r("usr/lib/os-release")) == "NAME=SteamOS v2\n"
    assert "log=off" in read(r("etc/quest1/log.conf"))  # chosen at the install, not our scripts' default
    # a file nobody touched is stored once
    assert os.path.samefile(r("usr/lib/systemd/systemd"), os.path.join(world.sr().path(old), "usr/lib/systemd/systemd"))
    assert read(r("etc/hostname.q1new")) == "oculus-quest\n"
    # the files a component puts in /etc: the new ones, with our edit made again on them
    assert read(r("etc/xdg/look1")) == "look 1 of 2\n" and read(r("etc/xdg/look2")) == "look 2 of 2\nour edit\n"
    assert not os.path.exists(r("etc/xdg/only1")) and os.path.exists(r("etc/xdg/only2"))
    # a package's file of /etc that our scripts edit: again from the package's own, which it finds without our edit
    assert not os.path.exists(r("usr/share/our-edit-was-there"))
    assert read(r("etc/daemon.conf")) == "[General]\nours v2\n" and read(r("etc/daemon.orig")) == "[General]\n"


def test_microphones_named_in_the_headsets_language_are_not_the_users(world):
    """Until 2026-12-24 `q1lang.py audio-names` wrote the headset's language into three files of ours at each start. An update then
    took them for the user's, and what was new in them came beside them, as .q1new, at each update from then on."""
    d = "etc/pipewire/pipewire.conf.d/"
    files = {"50-quest1-audio.conf": ("Quest 1 microphone", "Microphone du Quest 1"), "51-quest1-mic-aec.conf":
             ("Microphone (echo cancelled)", "Microphone (\u00e9cho supprim\u00e9)"), "52-quest1-mic-denoise.conf": ("Microphone", "\u30de\u30a4\u30af")}

    def translate():
        for n, (english, ours) in files.items():
            with open(world.root(d + n), encoding="utf-8") as f:
                text = f.read()
            assert '"%s"' % english in text
            write(world.root(d + n), text.replace('"%s"' % english, '"%s"' % ours))
    translate()
    # one update of before left these already
    write(world.root(d + "50-quest1-audio.conf.q1new"), "new, unread")
    # and this one is the user's all the same: a period of their own
    write(world.root(d + "51-quest1-mic-aec.conf"), read(world.root(d + "51-quest1-mic-aec.conf")) + "mine\n")
    assert world.make(2) == 0, read(world.tmp + "/log")
    world.keep(world.boot().id)
    assert sorted(os.listdir(world.root(d))) == sorted([*files, "51-quest1-mic-aec.conf.q1new"])
    for n, (english, _) in files.items():
        text = read(world.root(d + n))
        assert ("v = 2" in text and '"%s"' % english in text) == (n[:2] != "51"), text
    assert "mine" in read(world.root(d + "51-quest1-mic-aec.conf")) and "v = 2" in read(world.root(d + "51-quest1-mic-aec.conf.q1new"))
    assert "Quest 1\"" in read(world.root(d + "50-quest1-audio.conf"))
    # what the next one compares with is what was written now
    os.remove(world.root(d + "51-quest1-mic-aec.conf"))
    os.remove(world.root(d + "51-quest1-mic-aec.conf.q1new"))
    assert world.make(3) == 0, read(world.tmp + "/log")
    world.keep(world.boot().id)
    assert sorted(os.listdir(world.root(d))) == ["50-quest1-audio.conf", "52-quest1-mic-denoise.conf"]
    assert "v = 3" in read(world.root(d + "50-quest1-audio.conf"))


def test_an_update_leaves_out_what_slim_newly_lists(world):
    """A headset installed before a line of slim.txt has the file: its update's version does not, the one in use keeps it."""
    old = world.sr().current()
    for rel in ("usr/share/locale/ca/LC_MESSAGES/a.mo", "usr/share/locale/fr/LC_MESSAGES/a.mo"):
        write(world.root(rel), "words")
    assert world.make(2) == 0, read(world.tmp + "/log")
    new = world.sr().get("try")[0]
    assert os.path.exists(os.path.join(world.sr().path(old), "usr/share/locale/ca/LC_MESSAGES/a.mo"))
    assert not os.path.exists(os.path.join(world.sr().path(new), "usr/share/locale/ca"))
    assert read(os.path.join(world.sr().path(new), "usr/share/locale/fr/LC_MESSAGES/a.mo")) == "words"


def test_a_repair_makes_every_component_again(world):
    """The PC app's repair (update.py install --again --whole): the same release, all of its components made again and not only those
    that changed (none did), the user's files kept."""
    import update
    w = world
    assert w.make(1, fresh=True) == 0
    old = w.sr().current()
    tool = w.root("usr/local/sbin/tool")
    good = read(tool)
    os.remove(tool)
    write(tool, "broken")  # (a new file: the version's own, not the one of a tree it came from)
    write(w.path("home/steamos/save"), "game")
    assert w.make(1) == 0 and read(os.path.join(w.sr().path(w.sr().get("try")[0]), "usr/local/sbin/tool")) == "broken"
    update.cancel(w.sr(), no_boot=True)
    assert w.make(1, whole=True) == 0
    new = w.sr().get("try")[0]
    assert new != old and read(os.path.join(w.sr().path(new), "usr/local/sbin/tool")) == good
    assert read(w.path("home/steamos/save")) == "game"


def test_a_repair_begins_with_the_file_system(tmp_path, capsys):
    import q1net
    import update
    img = tmp_path / "disk.img"
    with open(img, "wb") as f:
        f.truncate(64 << 20)
    subprocess.run([*update.MKFS, str(img)], check=True)
    update.check_storage(str(img))
    assert "no error" in capsys.readouterr().out
    subprocess.run(["debugfs", "-w", "-R", "clri <2>", str(img)], check=True, capture_output=True)  # the root folder's inode is gone
    update.check_storage(str(img))
    assert "errors were corrected" in capsys.readouterr().out
    update.check_storage(str(img))
    assert "no error" in capsys.readouterr().out
    img.write_bytes(bytes(64 << 20))
    with pytest.raises(q1net.Error, match="cannot be repaired"):
        update.check_storage(str(img))


def test_our_edits_start_from_the_original_when_only_ours_changes(world):
    assert world.make(2) == 0, read(world.tmp + "/log")
    world.boot()
    world.keep("2-a2a2a2a")
    assert read(world.root("opt/steamvr/launcher.sh")) == "valve 1\nquest1 edit v2\n"
    assert world.make(3) == 0, read(world.tmp + "/log")
    # a third update: the first version is gone, two are left
    assert world.sr().versions() == ["2-a2a2a2a", "3-a3a3a3a"]


def test_a_version_that_does_not_start(world):
    old = world.sr().current()
    assert world.make(2) == 0
    for left in (2, 1, 0):
        b = world.boot()
        assert b.id == "2-a2a2a2a" and world.sr().get("try") == [b.id, str(left), "a"]
    b = world.boot()
    # its files in the shared folders went back too
    assert (b.id, b.tool, b.tap, b.logo) == (old, "tool v1", "tap v1", "logo v1")
    assert world.sr().get("failed")[0] == "2-a2a2a2a" and world.sr().get("try") == []
    assert world.sr().get("tried") == ["2-a2a2a2a", "-"]  # made from a folder: no release
    assert world.boot().id == old


def test_a_boot_image_that_does_not_start(world):
    """The bootloader took the other slot: the new version is not tried with the old image."""
    old = world.sr().current()
    assert world.make(2) == 0
    b = world.boot(slot="b")
    assert b.id == old and "does not start" in " ".join(world.sr().get("failed"))
    import bootimg
    import update
    bootimg.PARTS = world.parts
    update.restore_boot(world.sr(), "a")
    assert world.slot("a") == "v1"


def test_go_back(world):
    old = world.sr().current()
    assert world.make(2) == 0
    world.keep(world.boot().id)
    import bootimg
    import update
    bootimg.PARTS = world.parts
    update.rollback(world.args(2))
    assert (world.slot("a"), world.slot("b")) == ("v1", "v1")
    b = world.boot()
    assert (b.id, b.tool, b.tap) == (old, "tool v1", "tap v1")
    update.rollback(world.args(2))
    assert world.boot().id == "2-a2a2a2a"


def test_going_back_on_a_full_disk_breaks_no_file(world):
    assert world.make(2) == 0
    world.boot()
    fill(world, 0)
    b = world.boot()  # the starts left cannot be counted down: not tried. Its files in the shared folders may not fit
    assert b.id == "1-a1a1a1a" and b.tap in ("tap v1", "tap v2") and b.logo in ("logo v1", "logo v2")
    os.remove(world.path("home/steamos/fill"))
    for want in ("2-a2a2a2a", "2-a2a2a2a", "1-a1a1a1a"):  # with room again: the two starts left, then back
        b = world.boot()
        assert (b.id, b.tap, b.logo) == (want, "tap v" + want[0], "logo v" + want[0])


def test_the_users_copy_of_a_file_we_made_is_never_replaced(world):
    world.boot()
    write(world.path("home/steamos/.config/openvr"), "edited by SteamVR")
    assert world.make(2) == 0
    world.keep(world.boot().id)
    import update
    update.rollback(world.args(1))
    world.boot()
    assert read(world.path("home/steamos/.config/openvr")) == "edited by SteamVR"


def test_settings_changed_while_an_update_waits(world):
    assert world.make(2) == 0
    write(world.root("etc/NetworkManager/system-connections/late.nmconnection"), "late wifi", 0o600)
    write(world.root("usr/local/bin/late"), "late script", 0o755)
    os.remove(world.root("etc/unchanged.conf"))
    world.keep(world.boot().id)
    done = world.sr().carry(world.sr().current())
    assert sorted(done) == ["etc/NetworkManager/system-connections/late.nmconnection", "etc/unchanged.conf", "usr/local/bin/late"]
    assert read(world.root("etc/NetworkManager/system-connections/late.nmconnection")) == "late wifi"
    assert read(world.root("usr/local/bin/late")) == "late script"
    assert not os.path.exists(world.root("etc/unchanged.conf"))
    assert world.sr().carry(world.sr().current()) == []


def legacy(w):
    """The file system as the first installer left it: the system at the top, no record of anything."""
    sr = w.sr()
    d = sr.path(sr.current())
    b = w.boot()  # its files in the shared folders are put in place
    assert b
    import sysroot
    sysroot.rmtree(w.path("var/lib/pacman"))
    os.rename(os.path.join(d, sysroot.PACMAN), w.path("var/lib/pacman"))
    sysroot.rmtree(os.path.join(d, sysroot.OWN))
    for n in ("usr", "etc", "opt", "bin", "sbin", "lib", "lib64"):
        os.rename(os.path.join(d, n), w.path(n))
    sysroot.rmtree(w.path("quest1"))
    write(w.path("usr/lib/quest1/version"), '{"repo": {"ref": "main"}}')
    write(w.path("games-of-mine/big"), "kept")
    return sysroot.LEGACY


def test_a_system_of_the_first_installer_is_taken_over(world):
    old = legacy(world)
    assert world.sr().current() == old and world.boot().id == old
    write(world.path("etc/hostname"), "my-quest\n")
    assert world.make(2) == 0, read(world.tmp + "/log")
    # still what starts if the new one does not
    assert world.sr().current() == old
    b = world.boot()
    assert (b.id, b.tool, b.tap) == ("1-a2a2a2a", "tool v2", "tap v2")
    world.boot(), world.boot()
    b = world.boot()
    assert (b.id, b.tool, b.tap, b.logo) == (old, "tool v1", "tap v1", "logo v1")
    # and again, this time it runs well
    assert world.make(2) == 0, read(world.tmp + "/log")
    b = world.boot()
    world.keep(b.id)
    assert read(world.root("etc/hostname")) == "oculus-quest\n"  # (nothing told the user's from ours there)
    assert read(world.root("etc/hostname.q1old")) == "my-quest\n"
    assert read(world.root("etc/xdg/look1")) == "look 1 of 1\n"
    # a file only gets a copy when it really changed
    old_copies = [n for r, _, fs in os.walk(world.root("etc")) for n in fs if n.endswith(".q1old")]
    assert sorted(old_copies) == ["50-quest1-audio.conf.q1old", "51-quest1-mic-aec.conf.q1old", "52-quest1-mic-denoise.conf.q1old",
                                  "daemon.conf.q1old", "daemon2.conf.q1old", "hostname.q1old", "ours.conf.q1old", "usb0.conf.q1old"]
    assert "games-of-mine" in world.sr().shared(b.id) and b.packages == ["holo-1", "pkg-1"]
    # the next update removes the first installer's files, and only those
    assert world.make(3) == 0, read(world.tmp + "/log")
    assert not os.path.exists(world.path("usr")) and not os.path.exists(world.path("etc"))
    assert read(world.path("games-of-mine/big")) == "kept"
    assert os.path.exists(world.path("home/steamos/.local/share/Steam/steam.sh"))
    b = world.boot()
    assert (b.id, b.tool, b.packages) == ("2-a3a3a3a", "tool v3", ["holo-1", "pkg-1"])


def operations(w, **kw):
    """How many changes of the file system a run makes: found by doubling, then the run is undone by the next one."""
    n = 64
    while w.make(die=n, **kw) == 99:
        n *= 2
        if n > 1 << 17:
            raise AssertionError("never ends")
    return n


@pytest.mark.parametrize("fresh", [False, True])
def test_interrupted_anywhere(tmp_path, fresh):
    """Killed at many points, each time started again: the result is the one of a run that was not disturbed, and until
    then the old version starts."""
    w = World(tmp_path)
    try:
        w.flash(1)
        if not fresh:
            assert w.make(1, fresh=True) == 0, read(w.tmp + "/log")
            users_things(w)
            old = w.sr().current()
            before = tree(w.sr().path(old))
        kw = dict(v=1, fresh=True) if fresh else dict(v=2, valve=2)
        new = "1-a1a1a1a" if fresh else "2-a2a2a2a"
        import sysroot

        def again():
            subprocess.run(["umount", "-R", w.path("quest1/update/mnt")], stderr=subprocess.DEVNULL)
            for x in ("quest1/update", "quest1/roots/" + new):
                sysroot.rmtree(w.path(x))
            for x in ("try", "failed", "last") + (("default",) if fresh else ()):
                w.sr().unset(x)
            if fresh:
                for x in sysroot.SHARED:
                    sysroot.rmtree(w.path(x))
            w.flash(1)
        assert w.make(**kw) == 0, read(w.tmp + "/log")
        want = tree(w.sr().path(new), results=True)
        again()
        total = operations(w, **kw)
        again()
        step = max(total // 40, 1)
        points = list(range(1, total, step))
        for k in points:
            rc = w.make(die=k, **kw)
            if rc == 0:
                break
            assert rc == 99, read(w.tmp + "/log")
            if w.sr().get("try") or (fresh and w.sr().current()):  # it was finished, only the cleaning was left
                assert tree(w.sr().path(new), results=True) == want and w.boot().id == new
                again()
                continue
            if not fresh:
                assert w.boot().id == old and tree(w.sr().path(old)) == before
            # once more, killed again a little later: an interrupted recovery
            assert w.make(die=max(k // 2, 1), **kw) in (0, 99)
            assert w.make(**kw) == 0, read(w.tmp + "/log")
            assert tree(w.sr().path(new), results=True) == want, "killed at %d" % k
            again()
    finally:
        w.close()


def fill(w, leave):
    """A file of the user that leaves this many bytes free, the ones kept for root included."""
    with open(w.path("home/steamos/fill"), "wb") as f:
        size = 0
        while True:
            s = os.statvfs(w.top)
            more = s.f_bfree * s.f_frsize - leave
            if more <= 0:
                return
            while more >= 4096:
                try:
                    os.posix_fallocate(f.fileno(), size, more)
                    size += more
                    break
                except OSError:
                    more //= 2
            else:
                return


def test_not_enough_room(world):
    old = world.sr().current()
    before = tree(world.sr().path(old))
    fill(world, 200 << 20)
    import update
    assert world.make(2, valve=2) == 1
    assert "not enough free space" in read(world.tmp + "/log")
    assert world.sr().versions() == [old]  # nothing half made is left to take the little room there is
    assert world.boot().id == old and tree(world.sr().path(old)) == before
    os.remove(world.path("home/steamos/fill"))
    assert update.State(world.sr()).d.get("fresh") is not True
    assert world.make(2, valve=2) == 0


def test_the_disk_fills_up_on_the_way(world):
    """The room went away after the check: the version in use is untouched, and it goes on once there is room."""
    old = world.boot().id
    before = tree(world.sr().path(old))
    import parts
    margin = parts.MARGIN
    fill(world, 300 << 10)
    parts.MARGIN = -1 << 40
    try:
        assert world.make(2, valve=2) == 1
    finally:
        parts.MARGIN = margin
    assert "No space left" in read(world.tmp + "/log")
    assert world.boot().id == old and tree(world.sr().path(old)) == before
    os.remove(world.path("home/steamos/fill"))
    assert world.make(2, valve=2) == 0, read(world.tmp + "/log")


def test_a_package_added_meanwhile_makes_the_update_start_again(world):
    assert world.make(2, die=200) == 99
    write(world.root("usr/lib/quest1/pacman/local/late-1/desc"), "x")
    write(world.root("usr/bin/late"), "late", 0o755)
    assert world.make(2) == 0, read(world.tmp + "/log")
    assert "late-1" in world.boot().packages


def test_a_package_added_while_the_update_is_made(world):
    """Not at an interruption: during the run itself. The new version would come without it, and say nothing."""
    import parts
    ours = parts.Context.ours

    def late(ctx, prog):
        ours(ctx, prog)
        write(os.path.join(ctx.sr.path(ctx.sr.current()), "usr/lib/quest1/pacman/local/late-1/desc"), "x")
    parts.Context.ours = late
    try:
        assert world.make(2) == 1
    finally:
        parts.Context.ours = ours
    assert "during the update" in read(world.tmp + "/log")
    assert world.sr().get("try") == [] and world.boot().id == "1-a1a1a1a"
    assert world.make(2) == 0, read(world.tmp + "/log")
    assert "late-1" in world.boot().packages


def test_an_install_without_network_can_go_on(tmp_path, monkeypatch):
    """userdata is formatted, then the first download fails: the app must find an install to go on with there, Android is
    gone and it can't start again from it."""
    import update
    w = World(tmp_path)
    try:
        def no_network(*a):
            raise update.Error("no network")
        monkeypatch.setattr(update, "get_manifest", no_network)
        with pytest.raises(update.Error):
            update.start(w.args(1, prebuilt=None, channel=None), fresh=True)
        assert update.State(w.sr()).d.get("fresh") is True and w.sr().current() is None  # look(): "partial"
        w.flash(1)
        assert w.make(1, fresh=True) == 0, read(w.tmp + "/log")
        assert w.boot().id == "1-a1a1a1a"
    finally:
        w.close()


def test_an_update_started_again_gives_its_slot_again(world, monkeypatch):
    """The PC was stopped before it wrote the boot image: started again, it is told the slot to write."""
    import bootimg
    import update
    bootimg.PARTS = world.parts
    assert world.make(2) == 0
    got = []
    monkeypatch.setattr(update, "event", lambda kind, **kw: got.append((kind, kw)))
    update.start(world.args(2), fresh=False)
    assert [(k, v["id"], v["slot"]) for k, v in got] == [("result", "2-a2a2a2a", "a")]


def test_going_back_during_the_trial(world, monkeypatch):
    """The version in use is still the one before: that one comes back, not the one before it, and the trial's end does
    not keep the new one."""
    import bootimg
    import sysroot
    import update
    old = world.sr().current()
    assert world.make(2) == 0
    new = world.boot().id
    assert new == "2-a2a2a2a" and world.slot("a") == "v2"
    bootimg.PARTS = world.parts
    monkeypatch.setattr(sysroot.Sysroot, "running", lambda self: new)
    update.rollback(world.args(2))
    assert world.sr().get("try") == [] and world.sr().current() == old and world.slot("a") == "v1"
    update.keep(world.sr(), new)
    assert world.sr().current() == old
    assert world.boot().id == old


def test_the_bootloader_knows_which_slot_runs_well(world, monkeypatch, tmp_path):
    """Its count of starts (gpt.py), as an installed headset has it: 7 for each slot after the PC's set_active, less one at each start.
    Without a word from us the 7th start of a headset was its last (2026-12-23)."""
    from pathlib import Path

    import bootimg
    import gpt
    import test_gpt
    import update
    slot = ["a"]
    monkeypatch.setattr(bootimg, "PARTS", world.parts)
    monkeypatch.setattr(bootimg, "cmdline_slot", lambda: slot[0])
    disk = test_gpt.make(Path(world.parts) / "gpt", flags={"boot_a": 0x3F, "boot_b": 0x3A})
    flags = lambda s: gpt.slot_flags(s, disk)

    def start():
        """The bootloader's part of a start: False when it gives the slot up and takes the other one."""
        name, f = "boot_" + slot[0], flags(slot[0])
        with open(disk[0], "r+b", buffering=0) as d:
            if not f & gpt.GOOD:
                if not gpt.starts(f):
                    gpt.Table(d, 4096).put(name, f | gpt.UNBOOTABLE)
                    slot[0] = "b" if slot[0] == "a" else "a"
                    return False
                gpt.Table(d, 4096).put(name, gpt.with_starts(f, gpt.starts(f) - 1))
        return True
    here = world.args(1, timeout=0, steady=0)
    for _ in range(20):
        assert start()
        update.confirm(here)
    assert flags("a") & gpt.GOOD and not flags("b") & gpt.GOOD and gpt.starts(flags("b")) == 7
    with open(disk[0], "r+b", buffering=0) as d:  # a count that only ran is left alone, as Android leaves it
        gpt.Table(d, 4096).put("boot_b", 0x22)
    update.confirm(here)
    assert flags("b") == 0x22

    # a new boot image: on trial, the slot with the image that works is good
    assert world.make(2) == 0
    assert gpt.starts(flags("a")) == gpt.STARTS and not flags("a") & gpt.GOOD and flags("b") & gpt.GOOD
    # ...that does not start at all: the bootloader itself comes back to the other slot, whose system puts everything in order
    assert [start() for _ in range(gpt.STARTS + 1)] == [True] * gpt.STARTS + [False]
    assert slot == ["b"] and start() and world.boot(slot="b").id == "1-a1a1a1a"
    update.confirm(here)
    assert (world.slot("a"), world.slot("b")) == ("v1", "v1") and flags("b") & gpt.GOOD
    assert flags("a") == 0x3F  # as Android's boot control makes a slot active again

    # ...and one that runs well is kept, on both slots
    assert world.make(2) == 0
    assert start()
    world.keep(world.boot(slot="b").id)
    assert flags("a") & gpt.GOOD and flags("b") & gpt.GOOD and world.slot("a") == "v2"


def test_never_deletes_through_a_mount(world, tmp_path):
    import q1net
    import sysroot
    d = world.path("quest1/update/mnt/home")
    os.makedirs(d)
    subprocess.run(["mount", "--bind", world.path("home"), d], check=True)
    assert sysroot.is_mount(d) and not sysroot.is_mount(world.path("home"))  # (os.path.ismount says no to both)
    with pytest.raises(q1net.Error):
        sysroot.rmtree(world.path("quest1/update"))
    assert os.path.exists(world.path("home/steamos/.local/share/Steam/steam.sh"))


def test_looking_at_a_disk_does_not_write_to_it(world, tmp_path):
    """The micro Linux looks at userdata before the user accepted anything: Android's, with an unclean journal here."""
    import hashlib

    import update
    img = str(tmp_path / "android.img")
    with open(img, "wb") as f:
        f.truncate(64 << 20)
    subprocess.run(["mkfs.ext4", "-q", "-F", "-L", "data", img], check=True)
    d = tmp_path / "data"
    d.mkdir()
    subprocess.run(["mount", "-o", "loop", img, str(d)], check=True)
    write(str(d / "media/photo"), "x")
    subprocess.run(["sync"])
    dirty = str(tmp_path / "dirty.img")
    shutil.copyfile(img, dirty)
    subprocess.run(["umount", str(d)], check=True)

    def sha():
        with open(dirty, "rb") as f:
            return hashlib.sha256(f.read()).hexdigest()
    loop = subprocess.run(["losetup", "-f", "--show", dirty], capture_output=True, text=True, check=True).stdout.strip()
    try:
        before = sha()
        assert update.look(loop) == (None, {}) and not update.half_made(loop)
        subprocess.run(["sync"])
        assert sha() == before
    finally:
        subprocess.run(["losetup", "-d", loop])
    loop = subprocess.run(["losetup", "-f", "--show", world.img], capture_output=True, text=True, check=True).stdout.strip()
    try:
        kind, more = update.look(loop)
        assert kind == "steamos" and more["version"] == world.sr().current()
    finally:
        subprocess.run(["losetup", "-d", loop])


def test_metas_boot_image_is_never_overwritten(world):
    """The development layout: Android's boot image in the slot, SteamOS started from the PC."""
    for s in ("a", "b"):
        with open(os.path.join(world.parts, "boot_" + s), "wb") as f:
            f.write(b"ANDROID!" + b"\1" * 8192)
    assert world.make(2) == 0, read(world.tmp + "/log")
    for s in ("a", "b"):
        assert open(os.path.join(world.parts, "boot_" + s), "rb").read() == b"ANDROID!" + b"\1" * 8192
    assert world.boot().id == "2-a2a2a2a"
