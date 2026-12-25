"""The bootloader's count of the starts of a slot (A/B), kept in the partition table: eight bits of boot_a's and boot_b's entries.

Every start of a slot whose system never said that it runs well takes one off its count, from 7. At 0 the bootloader takes the other
slot, and when both are at 0 nothing starts any more, not even an image that a PC sends ("Load Error"). Android says it at each
start; until 2026-12-23 SteamOS did not, and an installed headset stopped at its 7th start. The same count is what brings the other
slot back when a new boot image does not start.

What is changed is those bits of one entry and the sums over them, nothing else, in both copies of the table, as Android's own boot
control does (bootctrl.msm8998.so, read on 2026-12-23): `| 0x40` for a slot that runs well, 0x3F (7 starts, active, the highest
priority) for one to try. The table lies on a disk that holds the bootloader's partitions too, so everything is checked first (both copies whole,
the same, and as expected) and any doubt is an error with nothing written. The copy at the end of the disk is written and read back
before the first one is touched: one of the two is whole at any moment, and a reader takes the one that is."""
import os, struct, time, zlib

from q1net import Error, log

SIG = b"EFI PART"
GOOD, UNBOOTABLE = 1 << 6, 1 << 7  # of the entry's attributes, bits 48 to 55: priority (2 bits), active, starts left (3), these two
STARTS = 7
SYS = "/sys/class/block"
AGAIN = 12  # times a partition that is not there is looked for, a quarter of a second apart
_open = []  # the disk, once it was written: kept open until this program ends (mark)


def find(name, again=AGAIN):
    """The folder in /sys/class/block of the partition with this name, None when there is none. A program that wrote to the disk and
    closed it has udev read its partitions again: all of them are gone for a moment (`mark`), so one that is not there is looked for again."""
    for i in range(again):
        if i:
            time.sleep(0.25)
        for d in os.listdir(SYS):
            try:
                with open(os.path.join(SYS, d, "uevent")) as f:
                    if "PARTNAME=%s\n" % name in f.read():
                        return os.path.join(SYS, d)
            except OSError:
                pass  # gone since the list was made
    return None


def starts(flags):
    return flags >> 3 & 7


def with_starts(flags, n):
    return flags & ~(7 << 3) | n << 3


class Table:
    def __init__(self, f, block):
        """f: the disk, opened for reading or for both. Raises Error unless both copies are whole and say the same."""
        self.f, self.block = f, block
        size = f.seek(0, 2)
        self.last = size // block - 1
        if size % block or self.last < 10:
            raise Error("partition table: a disk of %d bytes" % size)
        self.main, self.spare = self.copy(1, self.last), self.copy(self.last, 1)
        if self.main["entries"] != self.spare["entries"] or self.main["guid"] != self.spare["guid"]:
            raise Error("partition table: its two copies differ")

    def at(self, lba, n=1):
        os.lseek(self.f.fileno(), lba * self.block, 0)
        d = b""
        while len(d) < n * self.block:
            b = os.read(self.f.fileno(), n * self.block - len(d))
            if not b:
                raise Error("partition table: read past the end")
            d += b
        return d

    def copy(self, lba, other):
        h = self.at(lba)
        rev, size, crc = struct.unpack_from("<III", h, 8)
        me, alt = struct.unpack_from("<QQ", h, 24)
        start, n, each, sums = struct.unpack_from("<QIII", h, 72)
        if h[:8] != SIG or rev != 0x10000 or size != 92 or (me, alt) != (lba, other) or each != 128 or not 4 <= n <= 256:
            raise Error("partition table: block %d holds no header as expected" % lba)
        if zlib.crc32(h[:16] + bytes(4) + h[20:size]) != crc:
            raise Error("partition table: the header at block %d is damaged" % lba)
        blocks = -(-n * each // self.block)
        if not (start == 2 if lba == 1 else other < start and start + blocks <= lba):
            raise Error("partition table: entries at block %d" % start)
        entries = self.at(start, blocks)
        if zlib.crc32(entries[:n * each]) != sums:
            raise Error("partition table: the entries at block %d are damaged" % start)
        return {"lba": lba, "header": h, "start": start, "n": n, "entries": entries, "guid": h[56:72]}

    def entry(self, name):
        want = name.encode("utf-16le").ljust(72, b"\0")
        found = [i for i in range(self.main["n"]) if self.main["entries"][i * 128 + 56:i * 128 + 128] == want]
        if len(found) != 1:
            raise Error("partition table: %d partitions called %s" % (len(found), name))
        return found[0]

    def flags(self, name):
        return self.main["entries"][self.entry(name) * 128 + 54]

    def put(self, name, flags):
        """The entry's eight bits. Nothing is written when they are these already."""
        i = self.entry(name)
        if self.flags(name) == flags:
            return False
        for c in (self.spare, self.main):
            e = bytearray(c["entries"])
            e[i * 128 + 54] = flags
            h = bytearray(c["header"])
            struct.pack_into("<I", h, 88, zlib.crc32(bytes(e[:c["n"] * 128])))
            struct.pack_into("<I", h, 16, zlib.crc32(bytes(h[:16] + bytes(4) + h[20:92])))
            k = i * 128 // self.block  # only the block with the entry, then the header
            self.write(c["start"] + k, bytes(e[k * self.block:(k + 1) * self.block]))
            self.write(c["lba"], bytes(h))
            now = self.copy(c["lba"], struct.unpack_from("<Q", h, 32)[0])
            if now["entries"] != bytes(e) or now["header"] != bytes(h):
                raise Error("partition table: it does not read back what was written")
            c.update(now)
        return True

    def write(self, lba, data):
        fd = self.f.fileno()
        os.lseek(fd, lba * self.block, 0)
        if os.write(fd, data) != len(data):
            raise Error("partition table: a short write")
        os.fsync(fd)
        if hasattr(os, "posix_fadvise"):
            os.posix_fadvise(fd, lba * self.block, len(data), os.POSIX_FADV_DONTNEED)  # read back from the storage


def disk_of(name):
    """(the disk that holds this partition, its block size)."""
    p = find(name)
    if not p:
        return None, 0
    d = os.path.dirname(os.path.realpath(p))
    with open(os.path.join(d, "queue", "logical_block_size")) as b:
        return "/dev/" + os.path.basename(d), int(b.read())


def slot_flags(slot, disk=None):
    """boot_<slot>'s bits, None where there is no such partition."""
    path, block = disk or disk_of("boot_" + slot)
    if not path:
        return None
    with open(path, "rb", buffering=0) as f:
        return Table(f, block).flags("boot_" + slot)


def mark(slot, good, disk=None):
    """boot_<slot>'s system runs well (no count any more: one bit, the count stays as it is, as Android leaves it), or it has 7
    starts to say so before the other slot is taken, as after Android's own update."""
    path, block = disk or disk_of("boot_" + slot)
    if not path:
        return False
    f = open(path, "r+b", buffering=0)
    try:
        t = Table(f, block)
        old = t.flags("boot_" + slot)
        new = (old | GOOD if good else with_starts(old, STARTS) & ~GOOD) & ~UNBOOTABLE
        done = t.put("boot_" + slot, new)
    finally:
        # Closed, it makes udev read the disk's partitions again, and the next slot's was not there (2026-12-24, an update that ended
        # half way). So the disk stays open until this program ends
        (f.close if disk else lambda: _open.append(f))()
    if done:
        log("the bootloader is told that slot %s %s" % (slot, "runs well" if good else "is on trial, %d starts" % STARTS))
    return done
