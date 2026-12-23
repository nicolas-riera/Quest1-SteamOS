"""The headset's boot partitions, for updates (installer/update.py). Only boot_a and boot_b are ever written, and only
when they already hold an image of ours: a headset that still has Meta's boot image (the development layout, started with
`fastboot boot`) is never touched."""
import glob, gzip, hashlib, os, struct, zlib

import gpt
from q1net import Error, log

PARTS = None  # tests: a folder with files boot_a and boot_b in place of the partitions, and `gpt` in place of their disk
TRIAL = 5  # the starts a new boot image gets before the bootloader takes the other slot. More than a version's own TRIES


def cmdline_slot():
    try:
        with open("/proc/cmdline") as f:
            for w in f.read().split():
                if w.startswith("androidboot.slot_suffix=_"):
                    return w[-1]
    except OSError:
        pass
    return None


def partition(name):
    if PARTS:
        return os.path.join(PARTS, name)
    for u in glob.glob("/sys/class/block/*/uevent"):
        with open(u) as f:
            if "PARTNAME=%s\n" % name in f.read():
                return "/dev/" + u.split("/")[4]
    return None


def _disk():
    return (os.path.join(PARTS, "gpt"), 4096) if PARTS else None


def tell(slot, good, left=gpt.STARTS):
    """The bootloader's count of a slot's starts (gpt.py). What goes wrong here must not stop an update: the headset still starts, the
    PC app fills the count up."""
    if slot not in ("a", "b") or PARTS and not os.path.exists(_disk()[0]):
        return
    try:
        gpt.mark(slot, good, left, _disk())
    except (Error, OSError) as e:
        log("the bootloader's count of slot %s stays as it is: %s" % (slot, e))


def runs_well(slot):
    """Said at each start that is no trial: written once, then there is nothing to change."""
    if slot not in ("a", "b") or PARTS and not os.path.exists(_disk()[0]):
        return
    try:
        flags = {s: gpt.slot_flags(s, _disk()) for s in ("a", "b")}
    except (Error, OSError) as e:
        log("the bootloader's count is not readable: %s" % e)
        return
    if None in flags.values():
        return
    ours = partition("boot_" + slot)
    if not flags[slot] & gpt.GOOD and ours and is_ours(read(ours, 64 << 20)):
        tell(slot, True)
    other = "b" if slot == "a" else "a"
    if not flags[other] & gpt.GOOD and (flags[other] & gpt.UNBOOTABLE or gpt.starts(flags[other]) < gpt.STARTS):
        tell(other, False)  # it can be needed again


def read(path, n=None):
    with open(path, "rb") as f:
        if not PARTS:
            os.posix_fadvise(f.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)  # from the storage, not from memory
        return f.read(n) if n else f.read()


def is_ours(data):
    """An Android boot image whose initramfs is ours (it holds /etc/holo-mode, tools/build-boot.sh)."""
    if data[:8] != b"ANDROID!":
        return False
    ksize, _, rsize, _, _, _, _, page = struct.unpack_from("<8I", data, 8)
    if page not in (2048, 4096, 8192, 16384):
        return False
    off = page + -(-ksize // page) * page
    try:
        return b"etc/holo-mode" in gzip.decompress(data[off:off + rsize])
    except (OSError, EOFError, zlib.error):
        return False


def holds(part, image):
    """The partition starts with this image."""
    return read(part, len(image)) == image


def write(part, image):
    """image into the partition, read back. The partition is only written when it holds something else."""
    if holds(part, image):
        return False
    if not is_ours(image):
        raise Error("not a boot image of ours")
    if not is_ours(read(part, 64 << 20)):
        raise Error("%s does not hold a boot image of ours: not written" % part)
    if not PARTS and os.path.getsize(part) == 0:
        with open(part, "rb") as f:
            if f.seek(0, 2) < len(image):
                raise Error("%s is too small" % part)
    for _ in range(3):
        with open(part, "r+b") as f:
            f.write(image)
            f.flush()
            os.fsync(f.fileno())
        if holds(part, image):
            log("boot image %s written to %s" % (hashlib.sha256(image).hexdigest()[:12], os.path.basename(part)))
            return True
    raise Error("%s does not read back what was written" % part)
