"""The headset's boot partitions, for updates (installer/update.py). Only boot_a and boot_b are ever written, and only
when they already hold an image of ours: a headset that still has Meta's boot image (the development layout, started with
`fastboot boot`) is never touched."""
import gzip, hashlib, os, struct, zlib

import gpt
from q1net import Error, log

PARTS = None  # tests: a folder with files boot_a and boot_b in place of the partitions, and `gpt` in place of their disk


def cmdline_slot():
    try:
        with open("/proc/cmdline") as f:
            for w in f.read().split():
                if w.startswith("androidboot.slot_suffix=_"):
                    return w[-1]
    except OSError:
        pass
    return None


def slot():
    """The first of the two boot slots that holds an image of ours with the selector, the one that booted
    first. A dual-boot headset keeps the selector in at least one of them: Meta's updater writes the other
    one (its stock image), so the selector is not always in the slot that booted this time. One unreadable
    slot (a half-written boot image of the updater's) does not stop the other from being tried."""
    for s in (cmdline_slot() or "a", "b" if (cmdline_slot() or "a") == "a" else "a"):
        p = partition("boot_" + s)
        if not p:
            continue
        try:
            d = read(p, 64 << 20)
        except OSError as e:
            log("boot_%s cannot be read: %s" % (s, e))
            continue
        if has_selector(d):
            return d
    return None


def partition(name, **how):
    if PARTS:
        return os.path.join(PARTS, name)
    p = gpt.find(name, **how)
    return "/dev/" + os.path.basename(p) if p else None


def _disk():
    return (os.path.join(PARTS, "gpt"), 4096) if PARTS else None


def tell(slot, good):
    """The bootloader's count of a slot's starts (gpt.py). What goes wrong here must not stop an update: the headset still starts, the
    PC app fills the count up."""
    if slot not in ("a", "b") or PARTS and not os.path.exists(_disk()[0]):
        return
    try:
        gpt.mark(slot, good, _disk())
    except (Error, OSError) as e:
        log("the bootloader's count of slot %s stays as it is: %s" % (slot, e))


def whole(slot, started):
    """Whether what starts this slot is known to be whole: it has started this system (`started`), or the system before it said so. A slot
    holds a bootloader of its own, and one that Meta's updater was writing when its cable was pulled holds half of it: the updater leaves
    it marked as not to be started, and with that mark gone the bootloader takes it as soon as the other slot has run out."""
    if slot in started:
        return True
    if slot not in ("a", "b") or PARTS and not os.path.exists(_disk()[0]):
        return False
    try:
        return bool((gpt.slot_flags(slot, _disk()) or 0) & gpt.GOOD)
    except (Error, OSError):
        return False


def runs_well(slot, started=()):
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
    if other in started and not flags[other] & gpt.GOOD and (flags[other] & gpt.UNBOOTABLE or not gpt.starts(flags[other])):
        tell(other, False)  # the bootloader gave it up; it holds an image that works again (confirm). A count that only ran is left


def read(path, n=None):
    with open(path, "rb") as f:
        if not PARTS:
            os.posix_fadvise(f.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)  # from the storage, not from memory
        return f.read(n) if n else f.read()


def ramdisk(data):
    """The decompressed initramfs of an Android boot image (v0 header), or None when it cannot be read."""
    if len(data) < 4096 or data[:8] != b"ANDROID!":
        return None
    ksize, _, rsize, _, _, _, _, page = struct.unpack_from("<8I", data, 8)
    if page not in (2048, 4096, 8192, 16384) or rsize == 0 or rsize > len(data):
        return None  # (a header claiming more than the data holds is a corrupt image, not a ramdisk)
    off = page + -(-ksize // page) * page
    if off >= len(data):
        return None
    try:
        return gzip.decompress(data[off:off + rsize])
    except (OSError, EOFError, zlib.error):
        return None


def is_ours(data):
    """An Android boot image whose initramfs is ours (it holds /etc/holo-mode, tools/build-boot.sh)."""
    rd = ramdisk(data)
    return rd is not None and b"etc/holo-mode" in rd


def has_selector(data):
    """An image of ours whose initramfs is the dual-boot selector (initrd/init + q1bootmenu). Updates may write it to
    the boot slots of a dual-boot headset; an older image without the selector must not replace the one that is there."""
    rd = ramdisk(data)
    return rd is not None and b"etc/holo-mode" in rd and b"bin/q1bootmenu" in rd and b"dual_saved" in rd


def holds(part, image):
    """The partition starts with this image."""
    return read(part, len(image)) == image


def write(part, image, replace_foreign=False):
    """image into the partition, read back. The partition is only written when it holds something else.
    replace_foreign: the deliberate dual-boot handoff, where Meta's updater wrote a stock image into the
    other slot of a file-backed headset and this version's selector image must take its place."""
    if holds(part, image):
        return False
    if not is_ours(image):
        raise Error("not a boot image of ours")
    if not is_ours(read(part, 64 << 20)) and not replace_foreign:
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
