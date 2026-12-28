"""The headset's partitions, copied by pieces and put back (installer/blocks.py), on files in place of the partitions and a real ext4
file system in place of userdata."""
import os
import random
import shutil
import subprocess
import time

import pytest

import blocks
import bootimg

pytestmark = pytest.mark.skipif(not hasattr(os, "pread") or not shutil.which("mke2fs") or not shutil.which("e2fsck"),
                                reason="needs Linux and e2fsprogs")
MB = 1 << 20


@pytest.fixture
def headset(tmp_path, monkeypatch):
    """A folder with the partitions, small ones, and what userdata's files hold."""
    rnd = random.Random(7)
    src, parts = tmp_path / "src", tmp_path / "parts"
    parts.mkdir()
    (src / "a/deep").mkdir(parents=True)
    files = {"a/big": rnd.randbytes(9 * MB + 5), "a/deep/small": b"x", "a/zeros": bytes(3 * MB), "b": rnd.randbytes(700)}
    for n, d in files.items():
        (src / n).write_bytes(d)
    # three groups of blocks, most of them never touched, and a last one that is not whole
    subprocess.run(["mke2fs", "-q", "-t", "ext4", "-b", "4096", "-O", "^metadata_csum", "-d", str(src), str(parts / "userdata"), "300M"], check=True)
    with open(parts / "userdata", "r+b") as f:
        f.truncate(300 * MB + 16384)  # Android keeps something of its own behind the file system
        f.seek(300 * MB + 100)
        f.write(b"footer")
    for n in ("boot_a", "boot_b"):
        (parts / n).write_bytes(rnd.randbytes(5 * MB))
    for n in ("system_a", "system_b"):
        (parts / n).write_bytes(rnd.randbytes(MB) + bytes(6 * MB) + rnd.randbytes(MB))
    (parts / "persist").write_bytes(b"calibration".ljust(MB, b"\0"))
    monkeypatch.setattr(bootimg, "PARTS", str(parts))
    monkeypatch.setattr(blocks, "replay", lambda dev: False)
    return parts, files


def pieces(b):
    v = b.parts()
    return v, {(p["name"], n): b.read(p["name"], n) for p in v["parts"] for n in range(-(-p["size"] // v["chunk"]))}


def test_a_copy_put_back_is_the_same(headset, tmp_path):
    parts, files = headset
    b = blocks.Blocks(serial="SERIAL")
    v, got = pieces(b)
    assert [p["name"] for p in v["parts"]] == list(blocks.PARTS)
    before = {n: (parts / n).read_bytes() for n in blocks.PARTS}
    # the free blocks stay out: 12 MB of files in 300 MB
    data = sum(len(d) - 2 * blocks.MAP for (n, _), d in got.items() if n == "userdata")
    assert 9 * MB < data < 25 * MB
    used = v["parts"][-1]["used"]
    assert data <= used < 60 * MB

    with pytest.raises(blocks.Error):  # nothing is written before the user's yes
        b.write("boot_a", 0, got["boot_a", 0])
    for n in blocks.PARTS:
        (parts / n).write_bytes(os.urandom(MB) * (len(before[n]) // MB) + bytes(len(before[n]) % MB))
    b.erase()
    for (n, i), d in reversed(list(got.items())):  # (the PC's pieces come in any order)
        b.write(n, i, d)
    for n in blocks.PARTS[:4]:
        assert (parts / n).read_bytes() == before[n], n
    assert (parts / "userdata").read_bytes()[300 * MB:] == before["userdata"][300 * MB:]
    subprocess.run(["e2fsck", "-fn", str(parts / "userdata")], check=True, stdout=subprocess.DEVNULL)
    for n, d in files.items():
        out = tmp_path / "out"
        subprocess.run(["debugfs", "-R", "dump /%s %s" % (n, out), str(parts / "userdata")], check=True, stderr=subprocess.DEVNULL)
        assert out.read_bytes() == d, n


def test_a_headset_that_ran_since_says_another_mark(headset):
    parts, _ = headset
    first = blocks.Blocks(serial="S").parts()
    assert first["mark"] and blocks.Blocks(serial="S").parts() == first  # the installer started again: nothing changed
    subprocess.run(["debugfs", "-w", "-R", "ssv mtime 20261224120000", str(parts / "userdata")], check=True, capture_output=True)
    after = blocks.Blocks(serial="S").parts()
    assert after["mark"] != first["mark"] and after["parts"] == first["parts"]


def test_only_what_an_installation_writes_can_be_written(headset):
    parts, _ = headset
    b = blocks.Blocks(serial="SERIAL")
    b.erase()
    whole = b.read("persist", 0)
    assert whole[2 * blocks.MAP:].startswith(b"calibration")
    for n in blocks.KEPT:
        (parts / n).write_bytes(b"its own")
    for n in (*blocks.KEPT, "xbl", "../boot_a"):
        with pytest.raises(blocks.Error):
            b.write(n, 0, whole)
    assert not set(blocks.KEPT) & set(blocks.PARTS) and all((parts / n).read_bytes() == b"its own" for n in blocks.KEPT)
    with pytest.raises(blocks.Error):  # a piece that says more than it holds
        b.write("boot_a", 0, b.read("boot_a", 0)[:-10])


def test_the_small_partitions_travel_whole(headset, monkeypatch):
    parts, _ = headset
    assert blocks.Blocks(serial="S").parts()["kept"] == [{"name": "persist", "size": MB}], "what a headset does not have is not named"
    # a file system with files that were deleted, blocks of zeros, and an end that is no whole piece: all of it, whatever its bitmaps say
    subprocess.run(["mke2fs", "-q", "-t", "ext4", "-b", "4096", str(parts / "private"), "18M"], check=True)
    with open(parts / "private", "r+b") as f:
        f.truncate(18 * MB + 4096)
        f.seek(15 * MB)
        f.write(b"what no file uses any more")
    (parts / "devinfo").write_bytes(b"ANDROID-BOOT!".ljust(4096, b"\0"))
    opened = []
    monkeypatch.setattr(blocks, "open", lambda p, mode="r", **k: opened.append(mode) or open(p, mode, **k), raising=False)
    b = blocks.Blocks(serial="S")
    v = b.parts()
    assert [k["name"] for k in v["kept"]] == ["persist", "private", "devinfo"] and [p["name"] for p in v["parts"]] == list(blocks.PARTS)
    for k in v["kept"]:
        whole = bytearray()
        for n in range(-(-k["size"] // v["chunk"])):
            d = b.read(k["name"], n)
            full, zero, at = d[:blocks.MAP], d[blocks.MAP:2 * blocks.MAP], 2 * blocks.MAP
            for i in range(min(blocks.CHUNK, k["size"] - n * blocks.CHUNK) // blocks.BLOCK):
                has, nul = full[i >> 3] >> (i & 7) & 1, zero[i >> 3] >> (i & 7) & 1
                assert has != nul, "each block is one or the other"
                whole += d[at:at + blocks.BLOCK] if has else blocks.ZERO
                at += blocks.BLOCK if has else 0
            assert at == len(d)
        assert whole == (parts / k["name"]).read_bytes(), k["name"]
    assert set(opened) == {"rb"}


def test_a_file_system_it_does_not_know_is_copied_whole(headset):
    parts, _ = headset
    (parts / "userdata").write_bytes(b"\x10\x20" * (5 * MB))
    v, got = pieces(blocks.Blocks(serial="SERIAL"))
    assert v["parts"][-1]["used"] == 10 * MB
    assert sum(len(d) - 2 * blocks.MAP for (n, _), d in got.items() if n == "userdata") == 10 * MB


def test_the_headset_is_told_apart_without_its_serial_number(tmp_path, monkeypatch):
    monkeypatch.setattr(bootimg, "PARTS", str(tmp_path))  # (it looks for each partition of a real headset for 3 s)
    a, b = blocks.Blocks(serial="A").ident(), blocks.Blocks(serial="B").ident()
    assert a != b and len(a) == 16 and "A" not in a


def test_stock_writes_both_slots_and_empties_userdata(headset, monkeypatch):
    parts, _ = headset
    import payload
    images = {"boot": os.urandom(3 * MB), "system": os.urandom(MB) + bytes(5 * MB)}

    class Reader:
        def __init__(self, d):
            self.d = d

        def plan(self, r):
            pass

        def close(self):
            pass

        def read_at(self, off, n):
            return self.d[off:off + n]

    class Payload:
        def __init__(self, src, net):
            self.parts = {n: (len(d), "", []) for n, d in images.items()}

        def partition(self, name):
            import hashlib
            return Reader(images[name]), len(images[name]), hashlib.sha256(images[name]).hexdigest()

    monkeypatch.setattr(payload, "Payload", Payload)
    persist = (parts / "persist").read_bytes()
    blocks.stock(str(parts / "userdata"), net=object())
    for s in ("_a", "_b"):
        for n, d in images.items():
            assert (parts / (n + s)).read_bytes()[:len(d)] == d
    assert (parts / "userdata").read_bytes()[:MB] == bytes(MB)  # Android formats a userdata that starts with zeros
    assert (parts / "persist").read_bytes() == persist


# --- a headset that runs SteamOS: its storage as the installer formats it ------------------------------------------------------------

def steamos_files(top, rnd):
    """What a SteamOS leaves on its storage, small: {name: its bytes}, and a swap file that the memory wrote to."""
    files = {"quest1/roots/2-abcdef0/usr/lib/big": rnd.randbytes(9 * MB + 5), "home/steamos/save": b"level 7", "data/map": rnd.randbytes(70000),
             "var/zeros": bytes(3 * MB), "home/steamos/with space é": b"x" * 5000}
    for n, d in files.items():
        (top / n).parent.mkdir(parents=True, exist_ok=True)
        (top / n).write_bytes(d)
    for i in range(3000):  # (more than one block of names)
        (top / "home/steamos" / ("small-%d" % i)).write_bytes(b"%d" % i)
    swap = bytes(4086) + b"SWAPSPACE2" + b"what the memory held" * (12 * MB // 20)
    (top / "var/swap").mkdir()
    (top / "var/swap/swapfile").write_bytes(swap[:12 * MB])
    return files


def listing(img):
    """Every file and folder, its mode, owner, size and date."""
    return subprocess.run(["debugfs", "-R", "ls -l /home/steamos", str(img)], capture_output=True, check=True).stdout


def contents(img, name, tmp):
    out = tmp / "out"
    subprocess.run(["debugfs", "-R", 'dump "/%s" %s' % (name, out), str(img)], check=True, stderr=subprocess.DEVNULL)
    return out.read_bytes()


def put_back(got, monkeypatch, parts, to):
    """The pieces into another headset's storage, full of something else."""
    to.mkdir()
    for n in blocks.PARTS:
        with open(to / n, "wb") as f:
            for off in range(0, (parts / n).stat().st_size, 64 * MB):  # (what was there; a hole in between)
                f.seek(off)
                f.write(b"\xa5" * MB)
            f.truncate((parts / n).stat().st_size)
    monkeypatch.setattr(bootimg, "PARTS", str(to))
    b = blocks.Blocks(serial="SERIAL")
    b.erase()
    for (n, i), d in got.items():
        b.write(n, i, d)


@pytest.fixture
def steamos(tmp_path, monkeypatch):
    import update
    parts, src = tmp_path / "parts", tmp_path / "src"
    parts.mkdir()
    src.mkdir()
    rnd = random.Random(8)
    files = steamos_files(src, rnd)
    with open(parts / "userdata", "wb") as f:
        f.truncate(5 << 30)  # 40 groups, copies of the superblock in some of them, nothing in most
    if subprocess.run([*update.MKFS, "-d", str(src), str(parts / "userdata")], capture_output=True).returncode:
        pytest.skip("this mkfs.ext4 does not know the installer's options")
    for n in blocks.PARTS[:4]:
        (parts / n).write_bytes(rnd.randbytes(MB) if n.startswith("boot") else bytes(MB))
    monkeypatch.setattr(bootimg, "PARTS", str(parts))
    return parts, files


def test_a_steamos_put_back_on_another_storage_is_the_same(steamos, tmp_path, monkeypatch):
    parts, files = steamos
    monkeypatch.setattr(blocks, "replay", lambda dev: False)
    v, got = pieces(blocks.Blocks(serial="SERIAL"))
    data = sum(len(d) - 2 * blocks.MAP for (n, _), d in got.items() if n == "userdata")
    assert data <= v["parts"][-1]["used"]
    assert not any(b"what the memory held" in d for d in got.values()), "nothing of the swap file leaves the headset"
    to = tmp_path / "to"
    put_back(got, monkeypatch, parts, to)
    r = subprocess.run(["e2fsck", "-f", "-n", str(to / "userdata")], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout
    assert listing(to / "userdata") == listing(parts / "userdata")
    for n, d in files.items():
        assert contents(to / "userdata", n, tmp_path) == d, n
    swap = contents(to / "userdata", "var/swap/swapfile", tmp_path)
    assert len(swap) == 12 * MB and swap[4086:4096] == b"SWAPSPACE2" and not any(swap[4096:]), "still a swap file"
    for n in ("boot_a", "boot_b"):
        assert (to / n).read_bytes() == (parts / n).read_bytes()


def mounts():
    """Can this PC mount a file? (root, loop devices)"""
    return hasattr(os, "geteuid") and os.geteuid() == 0 and shutil.which("losetup") and \
        subprocess.run(["losetup", "-f"], capture_output=True).returncode == 0


@pytest.mark.skipif(not mounts(), reason="needs root and loop devices")
def test_a_steamos_that_was_switched_off_in_the_middle(steamos, tmp_path, monkeypatch):
    """Its last changes are in the journal only: they are in the copy, and looking at it changes nothing."""
    import update
    parts, files = steamos
    at = tmp_path / "at"
    at.mkdir()
    disk = str(parts / "userdata")
    subprocess.run(["mount", "-o", "loop,noatime", disk, str(at)], check=True)
    try:
        (at / "home/steamos/new").write_bytes(b"written last" * 1000)
        os.remove(at / "data/map")
        subprocess.run(["sync", "-f", str(at)], check=True)
        cut = tmp_path / "cut"
        subprocess.run(["cp", "--sparse=always", disk, str(cut)], check=True)
    finally:
        # "target is busy" once, for an instant, with ten parts of the suite at work (2026-12-28)
        for _ in range(50):
            if subprocess.run(["umount", str(at)]).returncode == 0:
                break
            time.sleep(0.2)
    assert not os.path.ismount(at)
    os.replace(cut, disk)
    assert blocks.Used(disk).dirty
    loop = subprocess.run(["losetup", "-f", "--show", disk], capture_output=True, text=True, check=True).stdout.strip()
    try:
        first = blocks.Blocks(loop, serial="SERIAL")
        v, got = pieces(first)
        assert not first.map("userdata").dirty
        update.look(loop)  # the installer started again
        assert blocks.Blocks(loop, serial="SERIAL").parts() == v, "a copy that was cut goes on"
    finally:
        subprocess.run(["losetup", "-d", loop], check=True)
    to = tmp_path / "to"
    put_back(got, monkeypatch, parts, to)
    r = subprocess.run(["e2fsck", "-f", "-n", str(to / "userdata")], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout
    assert contents(to / "userdata", "home/steamos/new", tmp_path) == b"written last" * 1000
    assert contents(to / "userdata", "quest1/roots/2-abcdef0/usr/lib/big", tmp_path) == files["quest1/roots/2-abcdef0/usr/lib/big"]
    assert "File not found" in subprocess.run(["debugfs", "-R", "stat /data/map", str(to / "userdata")], capture_output=True, text=True).stderr
