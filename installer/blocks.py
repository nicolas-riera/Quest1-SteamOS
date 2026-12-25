#!/usr/bin/env python3
"""The headset's partitions, piece by piece, for the PC app's backup (installer/agent.py serves it from the micro Linux): what an
installation changes can be kept on the PC and put back. And Meta's own system again, from Meta's server ("stock").

A piece is CHUNK bytes of a partition. As it travels: MAP bytes, one bit per block that holds something; MAP bytes, one bit per
block in use that is all zeros; then the first ones' data. The blocks no file uses are in neither: they are not saved.

Only the partitions in PARTS are ever written. Those in KEPT can be read, for a copy on their owner's PC, never written.

    blocks.py stock --device USERDATA --accept-wipe      Meta's last system in both slots, userdata emptied (Android formats it)"""
import argparse, hashlib, json, os, struct, sys, threading

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bootimg  # noqa: E402
from q1net import Error, Progress, Remote, event, log  # noqa: E402

PARTS = ("boot_a", "boot_b", "system_a", "system_b", "userdata")  # what an installation writes, in the backup's order
# The small partitions that an installation never touches and that nobody could make again. The app keeps a copy of each on the PC
# (app/src/engine/critical.rs), byte for byte: every block of them travels. Sizes: recon/getvar_all.txt (the 64 GB model).
KEPT = (
    "persist",  # 32 MB: the sensors' own registry
    "private",  # 64 MB: Android's /persist, Meta's factory calibration of the cameras, the IMU, the lenses and the controllers
    "vision",  # 512 MB (how much of it is in use is not known): Meta's maps of the room
    "modemst1", "modemst2", "fsg", "fsc",  # 2 MB each, fsc 4 kB: the modem's own settings and their spare copy (Wi-Fi runs on it)
    "devinfo",  # 4 kB: unlocked or not, the highest boot version seen
    "misc", "frp", "keystore",  # 1 MB, 512 kB, 512 kB: what Android and the bootloader tell each other, the reset protection, keys
    "ssd", "sec", "storsec",  # 8, 16, 128 kB: the secure world's
    "cdt", "ddr", "limits",  # 4 kB, 1 MB, 4 kB: this board's description, its memory's training, its chip's limits
    "dip", "dpo", "apdp", "msadp",  # 1 MB, 4 kB, 256 kB, 256 kB: what may be debugged on it
    # The boot chain, 10 MB a slot. Meta's update holds it too, but only the last version of it, and without it nothing starts
    *(n + s for s in ("_a", "_b") for n in ("xbl", "abl", "tz", "rpm", "hyp", "pmic", "keymaster", "cmnlib", "cmnlib64", "devcfg")),
)
READABLE = PARTS + KEPT
BLOCK = 4096
CHUNK = 4 << 20
MAP = CHUNK // BLOCK // 8
ZERO = bytes(BLOCK)
BLKDISCARD = 0x1277
SWAP = "var/swap/swapfile"  # of a SteamOS (device/native-setup.sh)


def size_of(path):
    with open(path, "rb") as f:
        return f.seek(0, 2)


class Used:
    """Which blocks of an ext4 file system hold something, from its own bitmaps."""

    def __init__(self, path):
        self.f = open(path, "rb", buffering=0)
        self.groups, self.mark, self.blank = None, "", []  # blank: runs of blocks (where, how many)
        sb = os.pread(self.f.fileno(), 1024, 1024)
        u32 = lambda o: struct.unpack_from("<I", sb, o)[0]  # noqa: E731
        u16 = lambda o: struct.unpack_from("<H", sb, o)[0]  # noqa: E731
        if len(sb) < 1024 or u16(56) != 0xEF53 or 1024 << u32(24) != BLOCK or u32(20):
            return  # something else (F2FS, nothing): every block counts
        # Its superblock holds when it was last mounted and written: a copy that was cut only goes on when Android did not run since.
        # The bytes in use alone do not tell: files can change in the blocks they have.
        self.mark = hashlib.sha256(sb).hexdigest()[:16]
        incompat, ro = u32(96), u32(100)
        self.dirty = bool(incompat & 4)  # a journal to replay: the bitmaps may be behind
        big = bool(incompat & 0x80)
        self.count = u32(4) | (u32(336) << 32 if big else 0)
        self.per = u32(32)
        if self.per != BLOCK * 8 or incompat & 0x10:  # (meta_bg: never seen on a headset)
            return
        dsize = max(32, u16(254)) if big else 32
        n = -(-self.count // self.per)
        gdt = os.pread(self.f.fileno(), n * dsize, BLOCK)
        table = -(-u32(40) * u16(88) // BLOCK)  # blocks of a group's inode table
        base = 1 + -(-n * dsize // BLOCK) + u16(206)  # a group's own copy of the superblock and the descriptors
        groups, own = [], {}

        def mark(first, blocks):
            for b in range(first, first + blocks):
                own.setdefault(b // self.per, set()).add(b % self.per)
        for g in range(n):
            d = gdt[g * dsize:(g + 1) * dsize]
            hi = struct.unpack_from("<III", d, 32) if dsize >= 64 else (0, 0, 0)
            bb, ib, it = (struct.unpack_from("<I", d, 4 * k)[0] | hi[k] << 32 for k in range(3))
            groups.append((bb, bool(struct.unpack_from("<H", d, 18)[0] & 2)))  # BLOCK_UNINIT: no bitmap was ever written
            mark(bb, 1)
            mark(ib, 1)
            mark(it, table)
            if not ro & 1 or g < 2 or self.power(g):
                mark(g * self.per, base)
        self.own, self.groups, self.last = own, groups, (None, None)
        self.lock = threading.Lock()
        if sb[120:136].rstrip(b"\0") == b"steamos" and not self.dirty:  # (its label: update.py, LABEL)
            self.leave_out_swap()

    @staticmethod
    def power(g):
        for p in (3, 5, 7):
            x = g
            while x % p == 0:
                x //= p
            if x == 1:
                return True
        return False

    def bitmap(self, g):
        with self.lock:
            if self.last[0] == g:
                return self.last[1]
        bb, uninit = self.groups[g]
        m = bytearray(BLOCK) if uninit else bytearray(os.pread(self.f.fileno(), BLOCK, bb * BLOCK))
        for b in self.own.get(g, ()):  # (what the file system itself is made of, whatever the bitmap says)
            m[b >> 3] |= 1 << (b & 7)
        with self.lock:
            self.last = (g, bytes(m))
        return bytes(m)

    def chunk(self, n):
        """The bits of the piece's blocks; None: all of them count."""
        if self.groups is None:
            return None
        first = n * (CHUNK // BLOCK)
        if first >= self.count:
            return None  # behind the file system (Android keeps the encryption's footer there)
        g, b = divmod(first, self.per)
        m = bytearray(self.bitmap(g)[b >> 3:(b >> 3) + MAP])
        for k in range(max(0, self.count - first), CHUNK // BLOCK):
            m[k >> 3] |= 1 << (k & 7)
        return bytes(m)

    def used(self, size):
        if self.groups is None:
            return size
        bits = sum(bin(int.from_bytes(self.bitmap(g), "little")).count("1") for g in range(len(self.groups)))
        tail = len(self.groups) * self.per - self.count  # the last group's bits behind the end are set
        return (bits - tail - sum(n for _, n in self.blank)) * BLOCK + size - self.count * BLOCK

    def leave_out_swap(self):
        """What the memory left in a SteamOS' swap file is of no use after a restart: 4 GB that hardly shrink, and hold whatever the
        programs held. Its blocks count as zeros, but the first one, that makes a swap file of it."""
        import ext4read
        try:
            fs = ext4read.Ext4(self.f.name)
            try:
                ino = fs.inode(fs.lookup(SWAP))
                runs = [(at + (not first), n - (not first)) for first, at, n in fs.runs(ino) if at is not None]
            finally:
                fs.r.close()
        except (OSError, ValueError, struct.error, ext4read.Error) as e:
            log("the swap file is kept as it is: %s" % (e or type(e).__name__))
            return
        self.blank = runs

    def blanks(self, n):
        """The bits of the piece's blocks that count as zeros."""
        first, bits = n * (CHUNK // BLOCK), 0
        for at, ln in self.blank:
            a, b = max(at - first, 0), min(at + ln - first, CHUNK // BLOCK)
            if a < b:
                bits |= (1 << b) - (1 << a)
        return bits.to_bytes(MAP, "little")


class Blocks:
    def __init__(self, userdata=None, serial=None):
        self.devs = {n: bootimg.partition(n) for n in PARTS}
        # (looked for once, now that the others are there: one that this model does not have would hold the start up for 3 s)
        self.devs.update((n, bootimg.partition(n, again=1)) for n in KEPT)
        if userdata:
            self.devs["userdata"] = userdata
        self.maps, self.lock, self.writable = {}, threading.Lock(), False
        self.serial = serial

    def number(self):
        """This headset's serial number, "" when the bootloader did not say it."""
        if self.serial is None:
            with open("/proc/cmdline") as f:
                self.serial = next((w.split("=", 1)[1] for w in f.read().split() if w.startswith("androidboot.serialno=")), "")
        return self.serial

    def ident(self):
        """This headset, without its serial number."""
        return hashlib.sha256(b"quest1-backup:" + self.number().encode()).hexdigest()[:16]

    def dev(self, name):
        if name not in READABLE or not self.devs.get(name):
            raise Error("no such partition: %s" % name)
        return self.devs[name]

    def map(self, name):
        with self.lock:
            if name not in self.maps:
                # systems and boot images are kept whole: their own checks (dm-verity) count every block. So are those of KEPT
                self.maps[name] = Used(self.dev(name)) if name == "userdata" else None
            return self.maps[name]

    def forget(self):
        with self.lock:
            self.maps = {}

    def parts(self):
        self.forget()
        out = []
        for n in PARTS:
            size = size_of(self.dev(n))
            m = self.map(n)
            if m and m.groups is not None and m.dirty and replay(self.dev(n)):
                self.forget()
                m = self.map(n)
            out.append({"name": n, "size": size, "used": m.used(size) if m else size})
        return {"id": self.ident(), "slot": bootimg.cmdline_slot() or "a", "chunk": CHUNK, "parts": out,
                "mark": self.map("userdata").mark, "kept": self.kept()}

    def kept(self):
        """The partitions of KEPT that this headset has."""
        out = []
        for n in KEPT:
            try:
                out.append({"name": n, "size": size_of(self.dev(n))})
            except (OSError, Error):
                pass
        return out

    def read(self, name, n):
        dev, m = self.dev(name), self.map(name)
        bits = m.chunk(n) if m else None
        with open(dev, "rb", buffering=0) as f:
            if bits is not None and not any(bits):
                return bytes(2 * MAP)
            blank = m.blanks(n) if m else bytes(MAP)
            if bits is not None and bits == blank:
                return bytes(MAP) + blank
            d = os.pread(f.fileno(), CHUNK, n * CHUNK)
        full, zero, out = bytearray(MAP), bytearray(MAP), []
        for k in range(-(-len(d) // BLOCK)):
            if bits is None or bits[k >> 3] >> (k & 7) & 1:
                b = d[k * BLOCK:(k + 1) * BLOCK]
                if b == ZERO or blank[k >> 3] >> (k & 7) & 1:
                    zero[k >> 3] |= 1 << (k & 7)
                else:
                    full[k >> 3] |= 1 << (k & 7)
                    out.append(b)
        return b"".join((full, zero, *out))

    def write(self, name, n, body):
        """A piece put back, then read from the storage again."""
        if name not in PARTS or not self.writable:
            raise Error("%s is not to be written" % name)
        dev = self.dev(name)
        if len(body) < 2 * MAP:
            raise Error("%s: a piece is too short" % name)
        full, zero, at = body[:MAP], body[MAP:2 * MAP], 2 * MAP
        size, start = size_of(dev), n * CHUNK
        runs, last = [], -1  # [(offset, [bytes])], where the last one ends
        body = memoryview(body)
        k = 0
        while k < CHUNK // BLOCK:
            # as many blocks at once as are of one kind: one by one, a piece took a tenth of a second of the headset's Python, and a
            # restore went at 34 MB/s with the cable and the storage idle (2026-12-23)
            has, nul = full[k >> 3] >> (k & 7) & 1, zero[k >> 3] >> (k & 7) & 1
            first = k
            while k < CHUNK // BLOCK and (full[k >> 3] >> (k & 7) & 1, zero[k >> 3] >> (k & 7) & 1) == (has, nul):
                same = (255 if has else 0, 255 if nul else 0)
                k += 8 if not k & 7 and (full[k >> 3], zero[k >> 3]) == same else 1
            if not has and not nul:
                continue
            off = start + first * BLOCK
            if start + (k - 1) * BLOCK >= size:
                raise Error("%s: a piece behind its end" % name)
            ln = min((k - first) * BLOCK, size - off)
            b = body[at:at + ln] if has else bytes(ln)
            at += ln if has else 0
            if len(b) != ln:
                raise Error("%s: a piece is too short" % name)
            if last == off:
                runs[-1][1].append(b)
            else:
                runs.append((off, [b]))
            last = off + ln
        if at != len(body):
            raise Error("%s: a piece is too long" % name)
        with open(dev, "r+b", buffering=0) as f:
            put_runs(f, [(off, b"".join(bs)) for off, bs in runs], "%s, piece %d" % (name, n))

    def erase(self):
        """Before a backup is put back: userdata without anything of what was there."""
        self.writable = True
        self.forget()
        empty(self.dev("userdata"))


def put_runs(f, runs, what):
    fd = f.fileno()
    for _ in range(3):
        for off, b in runs:
            done = 0
            while done < len(b):
                done += os.pwrite(fd, b[done:], off + done)
        os.fsync(fd)
        for off, b in runs:  # from the storage, not from memory
            if hasattr(os, "posix_fadvise"):  # (macOS, for the tests, has none)
                os.posix_fadvise(fd, off, len(b), os.POSIX_FADV_DONTNEED)
        if all(os.pread(fd, len(b), off) == b for off, b in runs):
            return
    raise Error("%s does not read back what was written" % what)


def empty(dev):
    size = size_of(dev)
    with open(dev, "r+b", buffering=0) as f:
        try:
            import fcntl
            fcntl.ioctl(f.fileno(), BLKDISCARD, struct.pack("QQ", 0, size))
        except (OSError, ImportError):  # a file (tests), a storage without discard
            pass
        # what makes a file system of it must be gone whatever the discard did: Android formats a userdata that starts with zeros
        for off in (0, max(0, size - (16 << 20))):
            os.pwrite(f.fileno(), bytes(min(16 << 20, size)), off)
        os.fsync(f.fileno())


def replay(dev):
    """The journal of a file system that was not closed (a headset switched off in the middle of something): mounting it is
    what brings it up to date."""
    import subprocess
    import tempfile
    t = tempfile.mkdtemp(prefix="quest1-replay-")
    try:
        if subprocess.run(["mount", "-t", "ext4", "-o", "ro,noatime", dev, t], stderr=subprocess.DEVNULL).returncode:
            log("userdata's journal could not be replayed: the copy holds it as it is")
            return False
        subprocess.run(["umount", t], check=True)
        return True
    finally:
        os.rmdir(t)


def stock(userdata, net=None):
    """Meta's last build, the way its own update writes it: the same boot and system images in both slots. The rest of the
    firmware was never changed by an installation."""
    import payload
    with open(os.path.join(HERE, "sources.json"), encoding="utf-8") as f:
        src = json.load(f)["meta_ota"]
    pl = payload.Payload(src, net or Remote())
    devs = {n: bootimg.partition(n) for n in PARTS[:4]}
    for n, d in devs.items():
        if not d:
            raise Error("no partition %s on this headset" % n)
        if size_of(d) < pl.parts[n[:-2]][0]:
            raise Error("%s is too small for Meta's image" % n)
    event("step", step="stock", status="start")
    prog = Progress("stock", sum(pl.parts[p][0] for p in ("boot", "system")))
    empty(userdata)
    for part in ("boot", "system"):
        r, size, sha = pl.partition(part)
        r.plan([(0, size)])
        h = hashlib.sha256()
        files = [open(devs[part + s], "r+b", buffering=0) for s in ("_a", "_b")]
        try:
            for off in range(0, size, CHUNK):
                b = r.read_at(off, min(CHUNK, size - off))
                h.update(b)
                for f in files:
                    put_runs(f, [(off, b)], part)
                prog.add(len(b))
        finally:
            r.close()
            for f in files:
                f.close()
        if h.hexdigest() != sha:
            raise Error("%s: sha256 %s, the OTA says %s" % (part, h.hexdigest(), sha))
        log("%s: Meta's, in both slots" % part)
    event("step", step="stock", status="done")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("command", choices=["stock"])
    ap.add_argument("--device", required=True)
    ap.add_argument("--accept-wipe", action="store_true")
    ap.add_argument("--no-boot", action="store_true", help="(the agent gives it to every job)")
    a = ap.parse_args()
    if not a.accept_wipe:
        sys.exit("this erases everything on the headset: --accept-wipe")
    try:
        stock(a.device)
    except Error as e:
        event("error", message=str(e))
        sys.exit("%s" % e)


if __name__ == "__main__":
    main()
