"""The headset's partitions, copied by pieces and put back (installer/blocks.py), on files in place of the partitions and a real ext4
file system in place of userdata."""
import os
import random
import shutil
import subprocess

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
    b = blocks.Blocks(serial="SERIAL")
    b.erase()
    whole = b.read("persist", 0)
    assert whole[2 * blocks.MAP:].startswith(b"calibration")
    for n in ("persist", "xbl", "../boot_a"):
        with pytest.raises(blocks.Error):
            b.write(n, 0, whole)
    with pytest.raises(blocks.Error):  # a piece that says more than it holds
        b.write("boot_a", 0, b.read("boot_a", 0)[:-10])


def test_a_file_system_it_does_not_know_is_copied_whole(headset):
    parts, _ = headset
    (parts / "userdata").write_bytes(b"\x10\x20" * (5 * MB))
    v, got = pieces(blocks.Blocks(serial="SERIAL"))
    assert v["parts"][-1]["used"] == 10 * MB
    assert sum(len(d) - 2 * blocks.MAP for (n, _), d in got.items() if n == "userdata") == 10 * MB


def test_the_headset_is_told_apart_without_its_serial_number():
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
