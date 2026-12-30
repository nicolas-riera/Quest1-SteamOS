"""The versions of the system on userdata (installer/sysroot.py, installer/update.py, initrd/rootsel.sh): a first install,
updates that keep what the user did, interruptions at every point, a version that does not start, the way back.

The machinery is the real one (overlays, chroots, hard links, the boot selector run by sh); what comes from Valve's and
Meta's servers is replaced by a few files. Needs Linux and root (mounts); CI runs it with sudo."""
import contextlib
import json
import os
import shutil
import subprocess
import sys
import types

import pytest

from conftest import ROOT, unmount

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
echo "nameserver v$V" > /etc/resolv.conf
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
        import parts
        self.frame_image, parts.frame_image = parts.frame_image, lambda *a, **kw: contextlib.nullcontext((FrameImage, None))

    def close(self):
        import parts
        parts.frame_image = self.frame_image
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

    def no_network(self, src):
        """What the installer fetches and goes on without (parts.py, LATER): files of ours. From their real servers each of
        these tests downloaded 8.5 MB again and again, and a slow answer left them out of one of two installs that must be the same (2026-12-28)."""
        import hashlib
        import zipfile
        font, models = os.path.join(self.tmp, "font.ttf"), os.path.join(self.tmp, "models.zip")
        if not os.path.exists(models):
            write(font, "a font")
            with zipfile.ZipFile(models, "w") as z:
                for side in ("left", "right"):
                    z.writestr(zipfile.ZipInfo("m/playstation_vr2_sense_%s/playstation_vr2_sense_%s.json" % (side, side)), "{}")
        for key, f in (("charger_font", font), ("sense_models", models)):
            with open(f, "rb") as g:
                data = g.read()
            src[key].update(url="file://" + f, mirrors=[], size=len(data), sha256=hashlib.sha256(data).hexdigest())
        for f in src["frame_hud"]["files"]:
            data = FrameImage.read_file("/" + f["from"])
            f.update(size=len(data), sha256=hashlib.sha256(data).hexdigest())

    def release(self, v, recipe=None, scripts=None):
        """Version v of our sources and binaries; returns the arguments update.py takes."""
        t = os.path.join(self.tmp, "tree%s" % v)
        if not os.path.exists(t):
            shutil.copytree(INSTALLER, os.path.join(t, "installer"), ignore=shutil.ignore_patterns("__pycache__"))
            with open(os.path.join(INSTALLER, "sources.json"), encoding="utf-8") as f:
                src = json.load(f)
            src["sizes"] = dict.fromkeys(src["sizes"], 1 << 20)
            self.no_network(src)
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

    def make(self, v, fresh=False, valve=1, die=None, whole=False, fail=None):
        """An install or update to release v, in a child process; die: the number of the file operation at which it is
        killed (as a power cut would, but for what was not on the disk yet); fail: the component that fails once its files
        are there. Returns its exit status."""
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
                update.Context = fake_context(self, valve, fail)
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


class FrameImage:
    """The Steam Frame's system, for the files that the installer takes out of it one by one."""

    @staticmethod
    def read_file(path):
        return path.encode()


def fake_context(world, valve, fail=None):
    """The real Context, with Valve's and Meta's parts made of a few files. valve: the version of those, or {component: its
    version} (1 for the others)."""
    import parts
    of = valve if isinstance(valve, dict) else dict.fromkeys(("pkgs", "frame", "meta", "hands"), valve)

    def failing(c, f):
        def g(self, prog):
            f(self, prog)
            if c == fail:
                raise parts.Error("%s failed" % c)
        return g

    class Fake(parts.Context):
        def keys(self):
            k = super().keys()
            k.update({c: "%s-%d" % (c, of.get(c, 1)) for c in ("pkgs", "frame", "meta", "hands")})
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
rm -rf /usr/share/dir; mkdir -p /usr/share/dir; echo %d > /usr/share/dir/only-%d""" % ((of.get("pkgs", 1),) * 7))

        def frame(self, prog):
            valve = of.get("frame", 1)
            p = os.path.join(self.dir, "opt/steamvr/launcher.sh")
            write(p, "valve %d\n" % valve, 0o755)
            files = {"etc/xdg/look%d" % n: "look %d of %d\n" % (n, valve) for n in (1, 2, 3, 4)}
            files["etc/xdg/only%d" % valve] = "x"
            self.place("frame", files, lambda text, dst: write(dst, text))

        def steam(self, prog):
            write(self.sr.p("home/steamos/.local/share/Steam/steam.sh"), "steam")

        def meta(self, prog):
            write(os.path.join(self.dir, "usr/lib/quest1/meta/modem.img"), "modem %d" % of.get("meta", 1))

        def hands(self, prog):
            p = os.path.join(self.dir, "usr/lib/quest1/hands-v72/model")
            if os.path.exists(p) and "hands" not in self.sr.info(self.vid).get("components", {}):
                return  # (as hands_there() does)
            write(p, "hands %d" % of.get("hands", 1))
    for c in parts.ORDER:
        setattr(Fake, c, failing(c, getattr(Fake, c)))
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
    write(r("etc/resolv.conf"), "# Generated by NetworkManager\n")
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
    # NetworkManager's file is nobody's choice: every headset was told at each update that it was its owner's (2026-12-28)
    assert not os.path.exists(r("etc/resolv.conf.q1new"))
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


def test_what_an_install_went_on_without_comes_later(world, monkeypatch):
    """A server that did not answer during the install: `quest1-update complete` gets its files afterwards, and never holds an update up
    while it downloads (2026-12-28)."""
    import parts
    import update
    r, old = world.root, world.sr().current()
    models, link = "usr/lib/quest1/rendermodels", "opt/quest1-steamvr/quest1/resources/rendermodels/playstation_vr2_sense_left"
    assert os.path.isfile(r(models, "models.zip")) and parts.missing(r()) == []
    shutil.rmtree(r(models))
    os.remove(r("usr/lib/quest1/charger.ttf"))
    os.makedirs(os.path.dirname(r(link)), exist_ok=True)
    if os.path.lexists(r(link)):
        os.remove(r(link))
    os.symlink("/home/steamos/rendermodels/playstation_vr2_sense_left", r(link))  # as holo-steamvr.sh leaves it then
    a = world.args(1)
    real = parts.fetch_any

    def one_is_away(urls, dest, *rest):
        with update.lock(world.sr()):  # an update could start now
            pass
        if dest.endswith("sense_models"):
            raise parts.Error("503")
        return real(urls, dest, *rest)
    monkeypatch.setattr(parts, "fetch_any", one_is_away)
    hud = "usr/lib/quest1/mangoapp"
    shutil.rmtree(r(hud))
    with pytest.raises(parts.Error, match="still missing: sense_models"):
        update.complete(a)
    assert read(r(hud, "mangoapp")) == "/usr/bin/mangoapp" and read(r(hud, "lib/libfmt.so.12")) == "/usr/lib/libfmt.so.12.1.0"
    assert os.stat(r(hud, "mangoapp")).st_mode & 0o777 == os.stat(r(hud, "lib/ld-linux-aarch64.so.1")).st_mode & 0o777 == 0o755
    assert read(r("usr/lib/quest1/charger.ttf")) == "a font" and not os.path.exists(r(models))
    monkeypatch.setattr(parts, "fetch_any", real)
    update.complete(a)
    assert parts.missing(r()) == [] and read(r(models, "playstation_vr2_sense_left/playstation_vr2_sense_left.json")) == "{}"
    assert os.readlink(r(link)) == "/usr/lib/quest1/rendermodels/playstation_vr2_sense_left"
    assert not os.path.exists(world.path("quest1/later")) and world.sr().current() == old
    # nothing is asked for once all is there, and the next update takes them along
    monkeypatch.setattr(parts, "fetch_any", lambda *x: pytest.fail("downloaded again"))
    update.complete(a)
    monkeypatch.setattr(parts, "fetch_any", real)
    assert world.make(2) == 0, read(world.tmp + "/log")
    world.keep(world.boot().id)
    assert world.sr().current() != old and parts.missing(world.root()) == []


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


def test_the_way_back_asked_again_is_the_same_one(world):
    """From the PC, which writes the boot image itself: when that failed, the user presses the button again."""
    import argparse

    import bootimg
    import update
    bootimg.PARTS = world.parts
    seed, old = world.path("var/lib/systemd/random-seed"), world.sr().current()

    def back(version):
        update.rollback(argparse.Namespace(**{**vars(world.args(version)), "no_boot": True}))
        return world.sr().current()

    def start():  # (what systemd does at each start)
        write(seed, "x")
        os.utime(seed, ns=(start.n, start.n))
        start.n += 1
        return world.boot().id
    start.n = 1
    # an update that waits is forgotten, once
    start()
    assert world.make(2) == 0
    assert [back(2), back(2)] == [old, old] and world.sr().get("try") == []
    # one in use
    assert world.make(2) == 0
    start()
    world.keep("2-a2a2a2a")
    assert [back(2), back(2)] == [old, old]
    assert start() == old
    # it ran: this is another way back, to the newer one
    assert back(2) == "2-a2a2a2a"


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

    # a new boot image: on trial, the slot with the image that works, which has started this system before, is good
    assert world.sr().get("started") == ["a"]
    world.sr().set("started", "a", "b")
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


@pytest.mark.parametrize("other", [0x80, 0xBF, 0x3F, 0x00])
def test_a_slot_that_never_started_is_not_offered_to_the_bootloader(world, monkeypatch, other):
    """Meta's updater, its cable pulled, leaves half of a bootloader in the slot it was writing and marks it. The headset runs on the other
    slot, and SteamOS goes there: no start, no update and no way back of ours may clear that mark, or the bootloader takes that slot one day."""
    from pathlib import Path

    import bootimg
    import gpt
    import test_gpt
    import update
    monkeypatch.setattr(bootimg, "PARTS", world.parts)
    monkeypatch.setattr(bootimg, "cmdline_slot", lambda: "a")
    disk = test_gpt.make(Path(world.parts) / "gpt", flags={"boot_a": 0x3F, "boot_b": other})
    flags = lambda s: gpt.slot_flags(s, disk)
    here = world.args(1, timeout=0, steady=0)
    update.confirm(here)
    assert flags("a") & gpt.GOOD and flags("b") == other
    assert world.make(2) == 0  # a new boot image: this slot stays the one that starts
    assert flags("a") & gpt.GOOD and flags("b") == other and world.slot("a") == "v2"
    world.keep(world.boot().id)
    update.confirm(world.args(2, timeout=0, steady=0))
    assert flags("a") & gpt.GOOD and flags("b") == other
    # one that Android said runs well is a way back, as before
    bootimg_b = test_gpt.make(Path(world.parts) / "gpt", flags={"boot_a": 0x7F, "boot_b": 0x7A})
    assert bootimg.whole("b", []) and gpt.slot_flags("b", bootimg_b) == 0x7A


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
    subprocess.run(["sync", "-f", str(d)], check=True)
    dirty = str(tmp_path / "dirty.img")
    shutil.copyfile(img, dirty)
    unmount(d)

    def sha():
        with open(dirty, "rb") as f:
            return hashlib.sha256(f.read()).hexdigest()
    loop = subprocess.run(["losetup", "-f", "--show", dirty], capture_output=True, text=True, check=True).stdout.strip()
    try:
        before = sha()
        assert update.look(loop) == (None, {}) and not update.half_made(loop)
        subprocess.run(["sync", "-f", dirty], check=True)
        assert sha() == before
    finally:
        subprocess.run(["losetup", "-d", loop])
    loop = subprocess.run(["losetup", "-f", "--show", world.img], capture_output=True, text=True, check=True).stdout.strip()
    try:
        kind, more = update.look(loop)
        assert kind == "steamos" and more["version"] == world.sr().current()
    finally:
        subprocess.run(["losetup", "-d", loop])


@pytest.mark.parametrize("android", ["", "all", "version"])
def test_a_half_made_install_that_android_started_on_begins_again(tmp_path, android):
    """Meta's Android labels its userdata when it starts, and the headset's kernel cannot copy a labelled folder up: going
    on with such an install failed with errno 95 at every Resume (2026-12-27). Without the label it goes on as before."""
    import update
    img, d = str(tmp_path / "userdata.img"), tmp_path / "top"
    d.mkdir()
    with open(img, "wb") as f:
        f.truncate(64 << 20)
    loop = subprocess.run(["losetup", "-f", "--show", img], capture_output=True, text=True, check=True).stdout.strip()
    try:
        update.format_device(loop)
        subprocess.run(["mount", loop, str(d)], check=True)
        write(str(d / "quest1/update/state.json"), json.dumps({"fresh": True}))
        write(str(d / "quest1/roots/1-a1a1a1a/etc/hostname"), "holo\n")
        if android:  # restorecon: the top folder and all that is in it
            for p in ([d, d / "quest1"] if android == "all" else []) + [d / "quest1/roots/1-a1a1a1a/etc"]:
                os.setxattr(str(p), "security.selinux", b"u:object_r:system_data_file:s0\0")
        unmount(d)
        update.format_device(loop)
        subprocess.run(["mount", loop, str(d)], check=True)
        assert os.path.exists(str(d / "quest1/roots/1-a1a1a1a/etc/hostname")) == (not android)
        assert "security.selinux" not in os.listxattr(str(d))
        unmount(d)
    finally:
        subprocess.run(["umount", str(d)], stderr=subprocess.DEVNULL)
        subprocess.run(["losetup", "-d", loop])


@pytest.mark.parametrize("started", [None, "started", "seed", "legacy"])
def test_a_whole_install_that_android_started_on_is_installed_again(tmp_path, started):
    """Its boot image was never written: with that image alone it would start, and no update of it would pass "ours"
    (errno 95). One that has run is the user's: it stays "steamos", so that nothing offers to erase it."""
    import update
    from sysroot import Sysroot
    img, d = str(tmp_path / "userdata.img"), tmp_path / "top"
    d.mkdir()
    with open(img, "wb") as f:
        f.truncate(64 << 20)
    loop = subprocess.run(["losetup", "-f", "--show", img], capture_output=True, text=True, check=True).stdout.strip()
    try:
        update.format_device(loop)
        subprocess.run(["mount", loop, str(d)], check=True)
        sr = Sysroot(str(d))
        write(sr.path("1-a1a1a1a") + "/usr/lib/systemd/systemd", "")
        sr.complete("1-a1a1a1a")
        sr.set("default", "1-a1a1a1a")
        if started == "started":
            sr.set("started", "a")
        elif started:  # (from before that mark: it has run too)
            write(str(d) + {"seed": "/var/lib/systemd/random-seed", "legacy": "/usr/lib/systemd/systemd"}[started], "")
        unmount(d)
        assert update.look(loop)[0] == "steamos"
        subprocess.run(["mount", loop, str(d)], check=True)
        os.setxattr(str(d), "security.selinux", b"u:object_r:system_data_file:s0\0")
        unmount(d)
        assert update.look(loop)[0] == ("steamos" if started else "partial")
    finally:
        subprocess.run(["umount", str(d)], stderr=subprocess.DEVNULL)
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


def test_a_trial_that_failed_is_put_in_order_beside_metas_boot_image(world, monkeypatch):
    """The same layout, and the new version does not start: each start after it ended in an error, and the version stayed."""
    import bootimg
    import update
    old, metas = world.sr().current(), b"ANDROID!" + b"\1" * 8192
    for s in ("a", "b"):
        with open(os.path.join(world.parts, "boot_" + s), "wb") as f:
            f.write(metas)
    assert world.make(2) == 0, read(world.tmp + "/log")
    for _ in range(4):
        b = world.boot()
    assert b.id == old and world.sr().get("failed")[0] == "2-a2a2a2a"
    monkeypatch.setattr(bootimg, "PARTS", world.parts)
    monkeypatch.setattr(bootimg, "cmdline_slot", lambda: "a")
    monkeypatch.setattr(update.Sysroot, "running", lambda self: old)
    update.confirm(types.SimpleNamespace(top=world.top, device=None, timeout=1, steady=0))
    assert not world.sr().valid("2-a2a2a2a") and world.sr().current() == old
    for s in ("a", "b"):
        with open(os.path.join(world.parts, "boot_" + s), "rb") as f:
            assert f.read() == metas


# --- a release that is replaced while it is installed (issue #171) -----------------------------------------------------

def everything(w, vid):
    """A version and the folders it shares, to compare two ways to it."""
    import sysroot
    d = w.sr().path(vid)
    return tree(d, results=True), w.sr().info(vid)["components"], w.sr().info(vid)["commit"], w.sr().info(vid)["boot"], \
        [tree(w.path(n)) for n in sysroot.SHARED], w.slot("a"), w.slot("b")


def apart(a, b, at=""):
    """Where two of those differ, in a few lines: pytest's own message leaves out the end of so much."""
    if type(a) is type(b) and isinstance(a, dict):
        return [x for k in sorted({*a, *b}, key=str) for x in apart(a.get(k), b.get(k), "%s/%s" % (at, k))][:12]
    if type(a) is type(b) and isinstance(a, (list, tuple)) and len(a) == len(b):
        return [x for i, (c, d) in enumerate(zip(a, b)) for x in apart(c, d, "%s[%d]" % (at, i))][:12]
    return [] if a == b else ["%s: %r, not %r" % (at, a, b)]


def the_new_one(w):
    return w.sr().current() if w.fresh else (w.sr().get("try") or [None])[0]


def steps(w):
    """The components made since the last look."""
    with open(os.path.join(w.tmp, "log")) as f:
        out = [l.split(" == ")[1].strip() for l in f if " == " in l]
    os.remove(os.path.join(w.tmp, "log"))
    return out


@pytest.fixture(params=[True, False], ids=["install", "update"])
def halfway(tmp_path, request):
    """A headset on which nothing is, or version 1 with a user's things; again() brings it back there."""
    w, fresh = World(tmp_path), request.param
    import sysroot
    w.fresh, start = fresh, {}

    def again():
        subprocess.run(["umount", "-R", w.path("quest1/update/mnt")], stderr=subprocess.DEVNULL)
        cur = [] if fresh else [start["id"]]
        for v in w.sr().versions():
            if v not in cur:
                sysroot.rmtree(w.sr().path(v))
        sysroot.rmtree(w.path("quest1/update"))
        for x in ("try", "failed", "last", "tried") + (("default",) if fresh else ()):
            w.sr().unset(x)
        for n in sysroot.SHARED if fresh else []:
            sysroot.rmtree(w.path(n))
        w.flash(1)
    w.again = again
    try:
        w.flash(1)
        if not fresh:
            assert w.make(1, fresh=True) == 0, read(w.tmp + "/log")
            users_things(w)
            start["id"] = w.sr().current()
        yield w
    finally:
        w.close()


# what fails at the first commit; Valve's and Meta's parts there, and at the commit it is started again with; what is then made: by an
# install, by an update of a system whose parts are all 1
LATER = [
    ("ours", 2, 2, ["ours"], ["ours"]),
    ("hands", 2, 2, ["hands", "ours"], ["hands", "ours"]),
    ("frame", 2, 2, ["frame", "steam", "meta", "hands", "ours"], ["frame", "meta", "hands", "ours"]),
    ("pkgs", 2, 2, ["pkgs", "frame", "steam", "meta", "hands", "ours"], ["pkgs", "frame", "meta", "hands", "ours"]),
    # one is another at the new commit: that one is made again, over what is there
    ("ours", 2, dict(pkgs=2, frame=3, meta=2, hands=2), ["frame", "ours"], ["frame", "ours"]),
    ("ours", 2, dict(pkgs=2, frame=2, meta=2, hands=3), ["hands", "ours"], ["hands", "ours"]),
    ("frame", 2, dict(pkgs=2, frame=3, meta=3, hands=2), ["frame", "steam", "meta", "hands", "ours"], ["frame", "meta", "hands", "ours"]),
    # ...as the version in use has it: nothing to do for an update, but for what the first attempt brought in
    ("ours", 2, dict(pkgs=2), ["frame", "meta", "hands", "ours"], ["frame", "meta", "hands", "ours"]),
    ("frame", dict(frame=2), 1, ["frame", "steam", "meta", "hands", "ours"], ["frame", "ours"]),
    # the packages are others: from the beginning
    ("ours", 2, dict(pkgs=3, frame=2, meta=2, hands=2), ["holo", "pkgs", "frame", "steam", "meta", "hands", "ours"],
     ["pkgs", "frame", "meta", "hands", "ours"]),
    ("frame", 2, 1, ["holo", "pkgs", "frame", "steam", "meta", "hands", "ours"], ["ours"]),
]


def test_started_again_with_another_commit(halfway):
    """What is finished and the same at the new commit is not made again, and the result is the one of an install or update that never
    saw the first commit."""
    w, undisturbed = halfway, {}
    for fail, first, then, install, update in LATER:
        what = "%s: %s, then %s" % (fail, first, then)
        if str(then) not in undisturbed:
            assert w.make(3, fresh=w.fresh, valve=then) == 0, read(w.tmp + "/log")
            new = the_new_one(w)
            assert new.endswith("-a3a3a3a")
            undisturbed[str(then)] = everything(w, new)
            w.again()
        assert w.make(2, fresh=w.fresh, valve=first, fail=fail) == 1
        assert "failed" in read(w.tmp + "/log")
        steps(w)
        assert w.make(3, fresh=w.fresh, valve=then) == 0, read(w.tmp + "/log")
        assert steps(w) == (install if w.fresh else update), what
        assert the_new_one(w) == new and len(w.sr().versions()) == 2 - w.fresh
        assert not apart(everything(w, new), undisturbed[str(then)]), what
        w.again()


def test_the_new_commit_is_interrupted_too(halfway):
    """Killed at each of the first changes the second attempt makes, where the half made version gets its new name, and at some later
    ones; then finished."""
    w = halfway
    then = dict(pkgs=2, frame=3, meta=2, hands=3)
    assert w.make(3, fresh=w.fresh, valve=then) == 0, read(w.tmp + "/log")
    new = the_new_one(w)
    want = everything(w, new)
    w.again()
    for k in [*range(1, 8), 25, 60]:
        assert w.make(2, fresh=w.fresh, valve=2, fail="ours") == 1
        rc = w.make(3, fresh=w.fresh, valve=then, die=k)
        assert rc in (0, 99), read(w.tmp + "/log")
        assert w.make(3, fresh=w.fresh, valve=then) == 0 or rc == 0, read(w.tmp + "/log")
        assert everything(w, new) == want, "killed at %d" % k
        w.again()


def test_our_files_of_two_commits_never_meet(halfway):
    """The first commit's scripts and binaries are in the version already, its boot image is not: from the beginning. Killed there at
    several points, up to the end of the version."""
    w = halfway
    assert w.make(3, fresh=w.fresh, valve=2) == 0, read(w.tmp + "/log")
    new = the_new_one(w)
    want = everything(w, new)
    w.again()
    total = operations(w, v=2, fresh=w.fresh, valve=2)
    w.again()
    seen = set()
    for k in range(total - 1, total // 3, -max(total // 14, 1)):
        rc = w.make(2, fresh=w.fresh, valve=2, die=k)
        if rc == 99 and not the_new_one(w):  # (else it was finished, only the cleaning was left)
            with open(w.path("quest1/update/state.json")) as f:
                seen.add("ours" in json.load(f)["holds"])
            assert w.make(3, fresh=w.fresh, valve=2) == 0, read(w.tmp + "/log")
            assert everything(w, new) == want, "killed at %d" % k
        w.again()
    assert seen == {True, False}


STAND_IN = """
import sys, types, urllib.request
sys.path.insert(0, %r)
import test_update
Context = test_update.fake_context(types.SimpleNamespace(tmp=%r), 2)
FRAME = Context.frame
def asks(self, prog):
    urllib.request.urlopen(%r + "/frame").read()
    FRAME(self, prog)
Context.frame = asks


if __name__ == "__main__":
"""


class Published:
    """The test version on a server, for the installer's own way from its manifest to the end: update.py start(), then the build by the
    tree it downloaded (whose Valve's and Meta's parts are the made-up ones)."""

    def __init__(self, w, server):
        self.w, self.s = w, server

    def put(self, v, names=None):
        """Version v's files take the place of the ones there, or these of them."""
        import hashlib
        import zipfile
        t, pre, commit = self.w.release(v)
        z = os.path.join(self.w.tmp, "tree%d.zip" % v)
        if not os.path.exists(z):
            with zipfile.ZipFile(z, "w") as f:
                for r, _, files in os.walk(t):
                    for n in files:
                        p = os.path.join(r, n)
                        with open(p, "rb") as g:
                            data = g.read()
                        if p.endswith("installer/update.py"):
                            data = data.replace(b'\nif __name__ == "__main__":\n', (STAND_IN % (
                                os.path.dirname(os.path.abspath(__file__)), self.w.tmp, self.s.url)).encode())
                        f.writestr("repo/" + os.path.relpath(p, t), data)
        files = {}
        for n, p in (("tree.zip", z), *((n, os.path.join(pre, n)) for n in ("native-arm64.tar.zst", "boot-native-holo.img"))):
            with open(p, "rb") as f:
                files[n] = f.read()
        man = {"commit": commit, "files": {n: {"size": len(b), "sha256": hashlib.sha256(b).hexdigest()} for n, b in files.items()}}
        files["manifest.json"] = json.dumps(man).encode()
        self.s.files.update({"/" + n: b for n, b in files.items() if names is None or n in names})

    def install(self, fresh):
        """Its exit status; the log says the rest."""
        import bootimg
        import update
        pid = os.fork()
        if pid == 0:
            rc = 1
            try:
                out = os.open(os.path.join(self.w.tmp, "log"), os.O_WRONLY | os.O_CREAT | os.O_TRUNC)
                os.dup2(out, 1)
                os.dup2(out, 2)
                sys.stdout = sys.stderr = os.fdopen(1, "w", buffering=1)
                bootimg.PARTS, update.SETTLE_WAIT = self.w.parts, 0
                update.start(self.w.args(1, tree=None, prebuilt=None, base=self.s.url, channel=None), fresh=fresh)
                rc = 0
            except SystemExit as e:
                rc = e.code or 0
            except BaseException:
                import traceback
                traceback.print_exc()
            finally:
                sys.stdout.flush()
                os._exit(rc)
        return os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1])

    def check_whole(self, v):
        """The new version is v's in all that is ours: its scripts, its binaries, its boot image, its repository."""
        vid = the_new_one(self.w)
        d, info = self.w.sr().path(vid), self.w.sr().info(vid)
        boot = [open(p, "rb").read() for p in (os.path.join(d, "usr/lib/quest1/boot.img"),
                                               os.path.join(self.w.release(v)[1], "boot-native-holo.img"))]
        assert vid.endswith(info["commit"][:7]) and info["commit"] == self.w.release(v)[2]
        assert read(os.path.join(d, "usr/local/sbin/tool")) == "tool v%d\n" % v
        assert read(os.path.join(d, "usr/local/lib/libours.so")) == "lib v%d" % v
        assert boot[0] == boot[1]
        assert "V=%d\n" % v in read(os.path.join(d, "usr/lib/quest1/repo/device/native-setup.sh"))


@pytest.fixture
def published(halfway):
    from httprange import Server
    with Server({"/frame": b""}) as s:
        p = Published(halfway, s)
        p.put(2)
        yield p


def test_the_release_is_replaced_during_the_long_components(published):
    """What stopped the install of 2026-12-24, 2 minutes before its end: it finishes with the version it started with."""
    p, w = published, published.w
    p.s.before = lambda path: p.put(3) if path == "/frame" else None
    assert p.install(w.fresh) == 0, read(w.tmp + "/log")
    p.check_whole(2)
    asked = [f for f, _ in p.s.log]
    assert asked.index("/boot-native-holo.img") < asked.index("/frame") > asked.index("/native-arm64.tar.zst")
    assert asked[-1] == "/frame" and len(asked) == 5  # each once, nothing of ours after


@pytest.mark.parametrize("at", ["tree.zip", "native-arm64.tar.zst", "boot-native-holo.img"])
def test_the_release_is_replaced_under_our_files(published, at):
    """The manifest of one version, the files of another: read again, and all is of the new one."""
    p, w = published, published.w
    p.s.before = lambda path: p.put(3) if path == "/" + at else None
    assert p.install(w.fresh) == 0, read(w.tmp + "/log")
    p.check_whole(3)
    assert "Its manifest is read again" in read(w.tmp + "/log")


def test_the_release_is_being_replaced(published):
    """No manifest for a while (its replacement takes it away first), and the files one after the other."""
    p, w = published, published.w
    del p.s.files["/manifest.json"]
    n = [0]

    def before(path):
        n[0] += 1
        if n[0] == 3:
            p.put(2, ["manifest.json"])  # (an answer from a cache)
            p.put(3, ["tree.zip"])
        elif n[0] == 6:
            p.put(3)
    p.s.before = before
    assert p.install(w.fresh) == 0, read(w.tmp + "/log")
    p.check_whole(3)


def test_a_release_that_does_not_come_back(published):
    """Given up after a few tries; what is there is as it was, and the next try goes on."""
    p, w = published, published.w
    old = w.sr().current()
    p.s.files["/native-arm64.tar.zst"] = b"something else"
    assert p.install(w.fresh) == 1
    import update
    assert [f for f, _ in p.s.log].count("/manifest.json") == update.SETTLE_TRIES
    assert "native-arm64.tar.zst: sha256" in read(w.tmp + "/log") and w.sr().current() == old
    p.put(3)
    assert p.install(w.fresh) == 0, read(w.tmp + "/log")
    p.check_whole(3)


def test_an_install_that_failed_goes_on_with_the_release_of_now(published):
    """The headset's own way through a failure, a replacement and a retry: Valve's server gave out at the first one."""
    p, w = published, published.w
    del p.s.files["/frame"]
    assert p.install(w.fresh) == 1
    p.put(3)
    p.s.files["/frame"] = b""
    assert p.install(w.fresh) == 0, read(w.tmp + "/log")
    p.check_whole(3)
    assert steps(w) == ["frame", *["steam"][:w.fresh], "meta", "hands", "ours"]


def test_a_build_begun_by_an_older_installer_takes_its_files_first(halfway, monkeypatch):
    """start() of an installed version from before 2026-12-24 brings the tree alone: the build of the new one asks for the rest before
    it changes anything."""
    import q1net
    import update
    w = halfway
    tree_, pre, commit = w.release(2)
    man = dict(update.local_manifest(pre, commit), base="http://127.0.0.1:9/")
    write(os.path.join(w.tmp, "m.json"), json.dumps(man))
    monkeypatch.setattr(update, "Context", fake_context(w, 1))
    seen = []

    def gone(url, *a):
        seen.append(url)
        raise q1net.Replaced("gone")
    import parts
    monkeypatch.setattr(parts, "fetch", gone)
    before = w.sr().versions()
    with pytest.raises(q1net.Error, match="gone"):
        update.build(w.args(2, prebuilt=None, fresh=w.fresh, manifest=os.path.join(w.tmp, "m.json")))
    assert len(seen) == 1 and w.sr().versions() == before and not os.path.exists(w.path("quest1/update/state.json"))


def test_what_a_retry_compares_is_more_than_the_keys(world):
    """SteamVR's left-out folders are not in the key of `frame`: a retry at a commit that changed them must see it."""
    import parts
    t, _, commit = world.release(2)
    man = {"commit": commit, "files": {"native-arm64.tar.zst": {"sha256": "x"}}}

    def of():
        c = parts.Context(world.sr(), "9-x", t, man, None, True)
        return c.keys(), c.made_of()
    keys, made = of()
    assert set(made) == set(parts.ORDER) and set(parts.SOURCES) == set(parts.ORDER) - {"ours"}
    p = os.path.join(t, "installer/sources.json")
    src = json.loads(read(p))
    src["steam_frame_ota"]["steamvr_without"].append("x")
    write(p, json.dumps(src))
    keys2, made2 = of()
    assert keys2 == keys and [c for c in made if made[c] != made2[c]] == ["frame"]


def test_what_was_put_there_by_hand_is_taken_for_ours_once_a_version_brings_it(world):
    """2026-12-27: a file installed by hand and then shipped, byte for byte, was in no record: no update would ever remove
    it, and an updated headset kept what a fresh one never gets."""
    w = world
    assert w.make(1, fresh=True) == 0
    write(w.root("usr/local/sbin/only-from-2"), "new\n")  # by hand, as version 2 will write it
    assert w.make(2, valve=2) == 0, read(w.tmp + "/log")
    w.keep(w.boot().id)
    with open(w.root("usr/lib/quest1/ours.json")) as f:
        assert "usr/local/sbin/only-from-2" in json.load(f)["created"]
    with open(w.root("usr/lib/quest1/manifest.json")) as f:
        man = json.load(f)
    assert man["commit"] == w.release(2)[2]
    import sysroot
    for rel in ("usr/local/sbin/only-from-2", "usr/local/sbin/tool", "etc/ours.conf"):
        assert man["files"][rel] == sysroot.signature(w.root(rel))
