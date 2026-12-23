"""installer/gpt.py: the bits of the partition table by which the bootloader knows that a slot runs well. The disk that holds them holds
the bootloader too: nothing else may change, and one copy of the table is whole at any moment."""
import os
import struct
import zlib

import pytest

import gpt
from q1net import Error

NAMES = ["xbl_x", "boot_a", "abl_a", "boot_b", "abl_b", "modem_a"]


def make(path, block=4096, n=64, flags=None):
    """A disk of 400 blocks with both copies of a table, as the headset's: entries of 128 bytes at block 2, the spare ones 4 blocks
    before the last."""
    flags = {"boot_a": 0x37, "boot_b": 0x3A, **(flags or {})}
    e = bytearray(n * 128)
    for i, name in enumerate(NAMES):
        k = i * 7 * 128 % (n * 128)  # in more than one block
        struct.pack_into("<16s16sQQQ72s", e, k, b"T" * 16, bytes([i + 1]) * 16, 10 + i, 10 + i,
                         0x1000000000000000 | flags.get(name, 0x7F) << 48, name.encode("utf-16le"))
    disk, last = bytearray(os.urandom(400 * block)), 399
    disk[:(2 + -(-n * 128 // block)) * block] = bytes((2 + -(-n * 128 // block)) * block)
    for me, other, start in ((1, last, 2), (last, 1, last - max(4, n * 128 // block))):
        h = bytearray(92)
        struct.pack_into("<8sIIIIQQQQ16sQIII", h, 0, b"EFI PART", 0x10000, 92, 0, 0, me, other, 6, last - 5, b"G" * 16, start, n, 128,
                         zlib.crc32(bytes(e)))
        struct.pack_into("<I", h, 16, zlib.crc32(bytes(h)))
        disk[start * block:start * block + len(e)] = e
        disk[me * block:(me + 1) * block] = bytes(h).ljust(block, b"\0")
    path.write_bytes(disk)
    return str(path), block


def whole(disk, block, lba, other):
    """Is this copy of the table one that a bootloader takes?"""
    class T(gpt.Table):
        def __init__(self, f):
            self.f, self.block = f, block
    with open(disk, "rb", buffering=0) as f:
        try:
            return T(f).copy(lba, other)
        except Error:
            return None


@pytest.mark.parametrize("block", [4096, 512])
def test_a_slot_that_runs_well(tmp_path, block):
    d = make(tmp_path / "sde", block)
    before = open(d[0], "rb").read()
    assert gpt.slot_flags("a", d) == 0x37 and gpt.starts(0x37) == 6
    assert gpt.mark("a", True, disk=d) is True
    after = open(d[0], "rb").read()
    assert gpt.slot_flags("a", d) == 0x77 and gpt.slot_flags("b", d) == 0x3A  # what Android makes of 0x37 on the headset
    # one byte of one entry, twice, and the two sums of each header
    changed = [i for i in range(len(before)) if before[i] != after[i]]
    headers = [i for i in changed if i // block in (1, 399)]
    assert len(changed) - len(headers) == 2
    assert all(i % block in (*range(16, 20), *range(88, 92)) for i in headers)
    assert gpt.mark("a", True, disk=d) is False and open(d[0], "rb").read() == after  # nothing to say: nothing written


def test_a_slot_on_trial_and_one_that_was_given_up(tmp_path):
    d = make(tmp_path / "sde", flags={"boot_a": 0x7F, "boot_b": 0x82})
    gpt.mark("a", False, disk=d)
    assert gpt.slot_flags("a", d) == 0x3F  # what Android writes for a slot to try
    gpt.mark("b", True, disk=d)
    assert gpt.slot_flags("b", d) == 0x42


@pytest.mark.parametrize("cut", range(5))
def test_the_power_goes_in_the_middle(tmp_path, monkeypatch, cut):
    """Four writes: before each of them, and after the last, one copy is whole; it says the old bits or the new ones."""
    d = make(tmp_path / "sde")
    real, n = gpt.Table.write, [0]

    def write(self, lba, data):
        if n[0] == cut:
            raise KeyboardInterrupt
        n[0] += 1
        real(self, lba, data)
    monkeypatch.setattr(gpt.Table, "write", write)
    if cut < 4:
        with pytest.raises(KeyboardInterrupt):
            gpt.mark("a", True, disk=d)
    else:
        gpt.mark("a", True, disk=d)
    copies = [whole(*d, 1, 399), whole(*d, 399, 1)]
    assert any(copies)
    assert {c["entries"][7 * 128 + 54] for c in copies if c} <= {0x37, 0x77}


@pytest.mark.parametrize("at", ["entries", "header", "spare entries", "spare header", "size", "two"])
def test_any_doubt_writes_nothing(tmp_path, at):
    p = tmp_path / "sde"
    d = make(p)
    b = bytearray(p.read_bytes())
    if at == "size":
        b += bytes(4096)
    elif at == "two":  # another partition with the name, in both copies, sums and all
        d = make(p, flags={})
        global NAMES
        old, NAMES = NAMES, [*NAMES[:-1], "boot_a"]
        d, NAMES = make(p), old
        b = bytearray(p.read_bytes())
    else:
        b[{"entries": 2 * 4096 + 5, "header": 4096 + 40, "spare entries": 395 * 4096 + 5, "spare header": 399 * 4096 + 40}[at]] ^= 1
    p.write_bytes(b)
    with pytest.raises(Error, match="partition table"):
        gpt.mark("a", True, disk=d)
    assert p.read_bytes() == bytes(b)


def test_copies_that_differ(tmp_path):
    """Both whole, but one says something else: not for us to choose."""
    a, b = make(tmp_path / "a"), make(tmp_path / "b", flags={"boot_b": 0x7F})
    x, y = bytearray(open(a[0], "rb").read()), open(b[0], "rb").read()
    x[395 * 4096:] = y[395 * 4096:]
    open(a[0], "wb").write(x)
    with pytest.raises(Error, match="differ"):
        gpt.mark("a", True, disk=a)


def test_the_partitions_go_away_for_a_moment(tmp_path, monkeypatch):
    """What udev does each time a program closes the disk it wrote to (2026-12-24: an update that found no boot_a)."""
    disk = tmp_path / "devices" / "sde"
    (disk / "queue").mkdir(parents=True)
    (disk / "queue" / "logical_block_size").write_text("4096\n")
    sys_ = tmp_path / "class"
    sys_.mkdir()

    def there(name, part):
        (disk / part).mkdir()
        (disk / part / "uevent").write_text("DEVTYPE=partition\nPARTNAME=%s\n" % name)
        os.symlink(disk / part, sys_ / part, target_is_directory=True)
    try:
        there("abl_a", "sde4")
    except OSError:
        pytest.skip("no links here")
    os.symlink(tmp_path / "gone", sys_ / "sde1")  # listed, and gone when it is read
    monkeypatch.setattr(gpt, "SYS", str(sys_))
    waits = []

    def sleep(s):
        waits.append(s)
        if len(waits) == 3:
            there("boot_a", "sde10")
    monkeypatch.setattr(gpt.time, "sleep", sleep)
    assert gpt.disk_of("boot_a") == ("/dev/sde", 4096) and len(waits) == 3
    assert gpt.disk_of("nothing") == (None, 0) and sum(waits) < 5


def test_the_disk_stays_open_once_written(tmp_path, monkeypatch):
    """Closed, it would make the partitions go away while the update still needs them."""
    d = make(tmp_path / "sde")
    monkeypatch.setattr(gpt, "disk_of", lambda name: d)
    monkeypatch.setattr(gpt, "_open", [])
    assert gpt.mark("b", True) and gpt.mark("a", False)
    assert gpt.slot_flags("a") == 0x3F and gpt.slot_flags("b") == 0x7A
    assert len(gpt._open) == 2 and not any(f.closed for f in gpt._open)
    for f in gpt._open:
        f.close()
