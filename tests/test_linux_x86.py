"""What Linux games made for PCs need, fetched on demand (installer/linux_x86.py, device/holo-linux-x86.sh), with a small made-up image: its
pieces come over HTTP from a real server, each checked, through the installer's own reader (frame_ota.rootfs, q1net.Pieces). Only the file system
in the image is made up: a list of names at its beginning in the place of btrfs."""
import contextlib
import hashlib
import importlib.util
import json
import os
import re
import stat
import struct
import subprocess
import sys

import pytest

import btrfsread
import frame_ota
import q1net
from conftest import ROOT
from httprange import Server

if not sys.platform.startswith("linux"):
    pytest.skip("runs on the headset: links, flock and Linux's calls", allow_module_level=True)

import linux_x86 as L

PIECE = 1000
FILES = {"usr/lib/libc.so.6": b"C library " * 300, "usr/lib/libGL.so.1.7.0": b"entry points " * 100 + bytes(700) + b"end", "usr/bin/ldconfig": b"program" * 200,
         "etc/empty": b""}
LINKS = {"lib": "usr/lib", "usr/lib/libGL.so.1": "libGL.so.1.7.0"}


def zstd(data):
    """A zstd frame that holds data as it is."""
    block = struct.pack("<I", len(data) << 3 | 1)[:3]
    return struct.pack("<IBI", 0xFD2FB528, 0xA0, len(data)) + block + data


class Image:
    """What Component.download asks of btrfsread.Image."""

    def __init__(self, r):
        n, = struct.unpack("<I", r.read_at(0, 4))
        self.r, self.names = r, json.loads(r.read_at(4, n))

    def lookup(self, path):
        assert path.startswith("/frame/x86/"), path
        return self.names[path[len("/frame/x86/"):]]

    def ranges(self, node):
        return [tuple(node)] if node[1] else []

    def extents(self, node):
        for o in range(0, node[1], 700):
            data = self.r.read_at(node[0] + o, min(700, node[1] - o))
            if data.count(0) != len(data):  # (a hole is not given)
                yield o, data


class World:
    """The server, and a headset's folders."""

    def __init__(self, server, tmp_path, monkeypatch):
        self.server, self.tmp, self.monkeypatch = server, tmp_path, monkeypatch
        self.publish(FILES)

    def publish(self, files, links=LINKS):
        head, data = {}, b""
        size = len(json.dumps({p: [99999, 99999] for p in files})) + 4
        for p, d in files.items():
            head[p] = [size + len(data), len(d)]
            data += d
        img = json.dumps(head).encode()
        img = struct.pack("<I", len(img)) + img
        img = img + bytes(size - len(img)) + data
        items, self.pieces = [], []
        for o in range(0, len(img), PIECE):
            d = img[o:o + PIECE]
            cid = hashlib.new("sha512_256", d).hexdigest()
            self.pieces.append("/chunks.castr/%s/%s.cacnk" % (cid[:4], cid))
            self.server.files[self.pieces[-1]] = zstd(d)
            items.append((o + len(d), cid))
        sha = hashlib.sha256(img).hexdigest()
        index = struct.pack("<QQQQQQ", 48, frame_ota.CA_FORMAT_INDEX, 0, 0, 0, 0) + struct.pack("<QQ", (1 << 64) - 1, frame_ota.CA_FORMAT_TABLE)
        index += b"".join(struct.pack("<Q", e) + bytes.fromhex(c) for e, c in items) + bytes(40)
        manifest = "[update]\nversion=1\n[image.rootfs]\nsize=%d\nsha256=%s\n" % (len(img), sha)
        self.server.files["/b/deckard-b-1.raucb"] = b"bundle"
        self.monkeypatch.setattr(frame_ota, "read_bundle", lambda path: (manifest, index))
        self.monkeypatch.setattr(btrfsread, "Image", Image)
        self.sources = {"steam_frame_ota": {"base": self.server.url + "/", "buildid": "b", "version": "1", "rootfs_sha256": sha,
                                            "raucb_sha256": hashlib.sha256(b"bundle").hexdigest()}}
        self.list = self.tmp / "list.json"
        self.list.write_text(json.dumps({"from": "frame/x86", "rootfs_sha256": sha, "index": [0, 10 ** 9], "links": sorted(map(list, links.items())), "files": sorted(
            [p, 0o755 if "bin/" in p else 0o644, len(d), hashlib.sha256(d).hexdigest()] for p, d in files.items())}))
        self.now = files

    @property
    def c(self):
        return L.Component(L.read_list(str(self.list)), self.sources, str(self.tmp / "store"), str(self.tmp / "guestos" / "fex-mesa"),
                           L.Status(str(self.tmp / "status.json")))

    def run(self, *argv, misses=()):
        self.server.log.clear()
        return L.main(list(argv), self.c, lambda: list(misses))

    def state(self):
        return json.loads((self.tmp / "status.json").read_text())

    def asked(self):
        """The pieces that were downloaded."""
        return [p for p, _ in self.server.log if p.startswith("/chunks")]

    def whole(self):
        at = self.tmp / "guestos" / "fex-mesa"
        return all((at / p).read_bytes() == d for p, d in self.now.items()) and all(os.readlink(at / p) == to for p, to in LINKS.items())


@pytest.fixture
def world(tmp_path, monkeypatch):
    try:
        assert btrfsread.zstd_decompress(zstd(b"x" * 50), 50) == b"x" * 50
    except OSError:
        pytest.skip("no libzstd on this PC")
    monkeypatch.setattr(q1net, "RETRY_WAIT", 0)
    monkeypatch.setattr(L, "MARGIN", 0)
    with Server({}) as s:
        yield World(s, tmp_path, monkeypatch)


def test_everything_is_there_and_is_not_fetched_again(world):
    assert world.run("fetch") == 0
    assert world.whole() and world.asked()
    assert world.state()["state"] == "ready" and world.state()["fetched"] == len(FILES) and world.state()["done"] == world.state()["total"]
    at = world.tmp / "store" / "files"
    assert stat.S_IMODE((at / "usr/bin/ldconfig").stat().st_mode) == 0o755
    assert sorted(os.listdir(world.tmp / "store")) == ["files", "lock"]  # neither the bundle nor what was half done
    assert world.run("fetch") == 0 and world.server.log == [] and world.state()["fetched"] == 0


def test_an_interrupted_download_goes_on(world):
    """The server goes away in the middle: nothing is given to FEX, the next run asks for the rest alone."""
    lost = {p: world.server.files.pop(p) for p in world.pieces[-2:]}
    assert world.run("fetch") == 1
    assert world.state()["state"] == "waiting" and not os.path.lexists(world.tmp / "guestos" / "fex-mesa")
    before = set(world.asked())
    here = [p for p in FILES if (world.tmp / "store/new" / p).exists()]
    assert here and len(here) < len(FILES)
    (world.tmp / "store/new/usr/lib/libc.so.6.q1part").write_bytes(b"half")  # a power cut in the middle of a file
    world.server.files.update(lost)
    assert world.run("fetch") == 0 and world.whole()
    assert set(lost) <= set(world.asked()) and not before <= set(world.asked()) and world.state()["fetched"] == len(FILES) - len(here)
    assert not list((world.tmp / "store").rglob("*.q1part"))


def test_a_connection_that_is_cut_is_tried_again(world):
    world.server.cut[world.pieces[1]] = [10]
    assert world.run("fetch") == 0 and world.whole()


def test_a_wrong_piece_is_never_used(world):
    world.server.files[world.pieces[2]] = zstd(b"another" * 100)
    assert world.run("fetch") == 1
    assert "corrupt" in world.state()["message"] and not os.path.lexists(world.tmp / "guestos" / "fex-mesa")


def test_a_file_that_is_not_the_lists_is_refused(world):
    want = json.loads(world.list.read_text())
    want["files"][1][3] = "0" * 64
    world.list.write_text(json.dumps(want))
    assert world.run("fetch") == 1 and want["files"][1][0] in world.state()["message"]
    assert not (world.tmp / "store/new" / want["files"][1][0]).exists() and not os.path.lexists(world.tmp / "guestos" / "fex-mesa")


def test_no_room_is_said_before_anything_is_downloaded(world, monkeypatch):
    monkeypatch.setattr(L.shutil, "disk_usage", lambda p: type("U", (), {"free": 1000})())
    monkeypatch.setattr(L, "MARGIN", 200000000)
    assert world.run("fetch") == 1 and world.server.log == []
    assert world.state()["state"] == "no-room" and "201 MB" in world.state()["message"]


def test_no_network(world):
    world.server.srv.shutdown()
    world.server.srv.server_close()
    assert world.run("fetch") == 1 and world.state()["state"] == "waiting"
    assert not os.path.lexists(world.tmp / "guestos" / "fex-mesa")


def test_a_new_list_takes_over_what_has_not_changed(world):
    assert world.run("fetch") == 0
    world.publish(dict(FILES, **{"usr/bin/ldconfig": b"newer" * 100, "usr/bin/ldd": b"a script"}))
    (world.tmp / "store/files/etc/odd").write_text("no list has it")
    assert world.run("fetch") == 0 and world.whole() and world.state()["fetched"] == 2
    del world.now["usr/bin/ldd"]
    world.publish(world.now)
    assert world.run("fetch") == 0 and world.whole() and world.asked() == []
    assert not (world.tmp / "store/files/usr/bin/ldd").exists() and not (world.tmp / "store/files/etc/odd").exists()


def test_a_damaged_file_is_found_and_fetched_anew(world):
    assert world.run("fetch") == 0
    f = world.tmp / "store/files/usr/lib/libc.so.6"
    f.write_bytes(b"x" + f.read_bytes()[1:])
    assert world.run("verify") == 0 and world.whole() and world.state()["fetched"] == 1
    f.unlink()
    assert world.run("fetch") == 0 and world.whole() and world.state()["fetched"] == 1


def test_off_leaves_nothing(world):
    assert world.run("on") == 0 and world.run("fetch") == 0
    assert world.run("off") == 0
    assert os.listdir(world.tmp / "store") == ["lock"] and not os.path.lexists(world.tmp / "guestos" / "fex-mesa")


def test_somebodys_own_folder_stays(world):
    own = world.tmp / "own"
    own.mkdir()
    link = world.tmp / "guestos" / "fex-mesa"
    link.parent.mkdir()
    link.symlink_to(own)
    assert world.run("fetch") == 0 and os.readlink(link) == str(own)
    assert world.run("off") == 0 and os.readlink(link) == str(own)
    link.unlink()
    link.symlink_to(world.tmp / "gone")  # one that leads nowhere is nobody's
    assert world.run("fetch") == 0 and world.whole()


def test_a_kernel_that_cannot_fetches_nothing(world):
    """Today's releases: the switch says so and stays off."""
    assert world.run("on", misses=["openat2"]) == 3 and not (world.tmp / "store/on").exists() and world.state()["state"] == "kernel"
    assert world.run("fetch", misses=["openat2"]) == 3 and world.server.log == []
    assert world.run("on", "--force", misses=["openat2"]) == 0 and world.run("fetch", misses=["openat2"]) == 0 and world.whole()


def test_what_the_kernel_lacks():
    class Old:
        """A libc on Linux 4.4: it maps somewhere else, and does not know the call."""
        def __init__(self, hwcap):
            self.freed = []
            self.getauxval = self.call(lambda n: hwcap)
            self.mmap = self.call(lambda *a: 0x5000)
            self.munmap = lambda *a: self.freed.append(a[0].value)
            self.syscall = lambda *a: -1

        @staticmethod
        def call(f):
            class C:
                def __call__(self, *a):
                    return f(*a)
            return C()
    old = Old(1 << 8)
    assert L.kernel_misses(old, "aarch64") == ["reads of the CPU's ID registers", "MAP_FIXED_NOREPLACE", "openat2"] and old.freed == [0x5000]
    assert L.kernel_misses(Old(1 << 11), "aarch64") == ["MAP_FIXED_NOREPLACE", "openat2"]
    new = tuple(int(x) for x in re.findall(r"\d+", os.uname().release)[:2]) >= (5, 6)
    if new and "microsoft" not in os.uname().release.lower() and os.uname().machine == "x86_64":
        assert L.kernel_misses() in ([], ["openat2"])  # (a container's filter may refuse it)


# --- the list, and the units ------------------------------------------------------------------------------------------------

def test_the_list_is_of_the_image_that_is_pinned():
    """Another image of the Frame in sources.json: tools/linux-x86/mklist.py makes the list again."""
    want = L.read_list()
    with open(os.path.join(ROOT, "installer", "sources.json"), encoding="utf-8") as f:
        assert want["rootfs_sha256"] == json.load(f)["steam_frame_ota"]["rootfs_sha256"]
    names = {f[0] for f in want["files"]} | {l[0] for l in want["links"]}
    assert len(names) == len(want["files"]) + len(want["links"])
    for lib in ("usr/lib", "usr/lib32"):
        # the last two: without them FEX's thunks do not load in the container (docs/linux-x86.md)
        assert {lib + "/" + n for n in ("libc.so.6", "libGL.so.1", "libdrm.so.2", "dri/libdril_dri.so", "libstdc++.so.6")} <= names
    assert {"graphics_provider.json", "etc/ld.so.cache", "sbin", "usr/bin/ldconfig", "usr/lib/ld-linux-x86-64.so.2", "usr/lib/ld-linux.so.2"} <= names
    assert not [n for n in names if re.search("LLVM|gallium|libvulkan_|_mesa", n)] and sum(f[2] for f in want["files"]) < 100e6
    # every link leads to something of the list
    for p, to in want["links"]:
        full = os.path.normpath(os.path.join(os.path.dirname(p), to))
        assert full in names or any(n.startswith(full + "/") for n in names), (p, to)


def test_a_list_that_leads_out_is_refused(tmp_path):
    for bad in ("/etc/passwd", "usr/../../x"):
        (tmp_path / "l").write_text(json.dumps({"files": [[bad, 420, 0, ""]], "links": []}))
        with pytest.raises(q1net.Error):
            L.read_list(str(tmp_path / "l"))


def test_the_units_are_off_until_asked():
    with open(os.path.join(ROOT, "device", "holo-linux-x86.sh"), encoding="utf-8") as f:
        text = f.read()
    path, service = (text.split("quest1-linux-x86.%s <<'EOF'\n" % k)[1].split("\nEOF\n")[0] for k in ("path", "service"))
    assert all("ConditionPathExists=%s/on\n" % L.STORE in u for u in (path, service))
    # a service that ends while PathExists holds is started again at once, for good
    assert "PathExists=" in path and "RemainAfterExit=yes" in service and "Restart=on-failure" in service
    assert "/%s\n" % os.path.basename(os.path.dirname(L.STATUS)) in service.replace("RuntimeDirectory=", "RuntimeDirectory=/")
    command = text.split("quest1-linux-x86 <<'EOF'\n")[1].split("\nEOF\n")[0]
    assert command.index("systemctl stop") < command.index("linux_x86.py") < command.index("systemctl restart")  # (a download holds the lock)
    with open(os.path.join(ROOT, "device", "install-image.sh"), encoding="utf-8") as f:
        assert "sh holo-linux-x86.sh install" in f.read()


# --- the tool that makes the list ---------------------------------------------------------------------------------------------

@pytest.mark.parametrize("flags", ([], ["-m32"]))
def test_what_a_library_asks_for(tmp_path, flags):
    spec = importlib.util.spec_from_file_location("mklist", os.path.join(ROOT, "tools", "linux-x86", "mklist.py"))
    mklist = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mklist)
    with contextlib.suppress(OSError):
        for n, more in (("liba.so", ["-Wl,-soname,liba.so.1"]), ("libb.so", ["-Wl,--no-as-needed", "-L", str(tmp_path), "-la"])):
            r = subprocess.run(["gcc", *flags, "-shared", "-nostdlib", "-x", "c", "/dev/null", "-o", str(tmp_path / n), *more], capture_output=True, text=True)
            if r.returncode:
                pytest.skip("gcc %s does not link here" % " ".join(flags))
        assert mklist.needed((tmp_path / "libb.so").read_bytes()) == ["liba.so.1"] and mklist.needed(b"#!/bin/sh") == []
        return
    pytest.skip("no gcc")
