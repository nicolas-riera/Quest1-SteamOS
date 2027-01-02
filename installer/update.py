#!/usr/bin/env python3
"""Installs SteamOS on the headset's userdata, and updates it (docs/updates.md). Runs on the headset itself: in the
system in use (as `quest1-update`), or in the micro Linux the PC app starts (installer/agent.py). Root, Linux.

In the system in use:
    quest1-update check                    is there an update? (exit status 0: yes, 7: no)
    quest1-update install [--reboot]       make the new version beside the one in use; it starts at the next restart
    quest1-update status                   the versions, and what the last update did
    quest1-update rollback                 the version before, from the next restart
    quest1-update cancel                   forget a new version that has not started yet
    quest1-update channel [stable|test]    which versions it is offered: the releases, or the one being tested
and, run by its services: confirm, carry, invalidate, complete, serve-request.

From the outside:
    update.py fresh --device DEV --accept-wipe [--logs on|off]      format DEV and install
    update.py fresh --top DIR ...                                   the same into a mounted, empty file system
    update.py install --top DIR | --device DEV                      update a system that is not running
    update.py boot --device DEV                                     tell which boot image it needs (@result)

--tree DIR and --prebuilt DIR take our sources and binaries from folders instead of the published ones (development, CI).

Progress for the app and Steam: lines "@step {json}", "@progress {json}", "@result {json}"; the rest is a log."""
import argparse, contextlib, fcntl, glob, hashlib, json, os, re, signal, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bootimg, parts, q1net, sysroot  # noqa: E402
from parts import FIRST_ONLY, ORDER, RELEASE, Context, digest, set_channel, unzip  # noqa: E402
from q1net import Error, Progress, Remote, Replaced, event, fetch, landed, log, read_url  # noqa: E402
from sysroot import LEGACY, OWN, Q, SEED, Sysroot, copy_one, put, rmtree, run, signature  # noqa: E402

CONF = "/etc/quest1/update.conf"          # "channel=test", or "base=URL": another place to take the updates from
CHANNELS = ("stable", "test")             # the last release, or the version being tested for the next one
KEPT = CHANNELS + ("beta",)               # "beta": the releases too, under the name that Steam's menu needs (holo-update.sh)
REQUEST = "/run/quest1-update/request"    # what Steam's page asks for (device/holo-update.sh), and the answer
STATUS = "/run/quest1-update/status.json"
UP_TO_DATE = 7                            # the exit status Steam's steamos-update uses
LABEL = "steamos"
# as tools/ci/image_tests.py checks: nothing Linux 4.4 cannot mount
MKFS = ["mkfs.ext4", "-q", "-F", "-L", LABEL, "-m", "1", "-O", "^orphan_file,^metadata_csum_seed,^metadata_csum"]
# How long a version that is being replaced is waited for. The test version is 6 s without its manifest at each push to main (measured
# 2026-12-24: its manifest goes first and comes back last, tools/ci/releases.py candidate())
SETTLE_TRIES, SETTLE_WAIT = 8, 5
BASE_NEED = 600 << 20  # an update's own room: the new version's folders and databases, our files, the margin


def conf():
    """What /etc/quest1/update.conf says: {"channel": "test"}, {"base": URL}, or nothing."""
    d = {}
    with contextlib.suppress(OSError):
        with open(CONF) as f:
            for l in f:
                k, eq, v = l.partition("=")
                if eq and not k.lstrip().startswith("#"):
                    d[k.strip()] = v.strip()
    return d


def where(base=None, channel=None):
    """(the folder to download from, the release it is): this repository's last release, its test version ("test"), or any
    folder that holds the same files. The release's own address, not "latest": one published in the middle of a download
    would mix its files with those of the one before."""
    c = conf()
    base = base or (None if channel else c.get("base"))
    if base:
        return base.rstrip("/") + "/", None
    channel = channel or c.get("channel") or "stable"
    channel = "stable" if channel == "beta" else channel
    with open(os.path.join(HERE, "sources.json"), encoding="utf-8") as f:
        repo = json.load(f)["releases"]["repo"].rstrip("/")
    if channel == "test":
        tag = "test"
    elif channel == "stable":
        m = re.search("/releases/tag/([^/?#]+)$", landed(repo + "/releases/latest"))
        if not m:
            raise Error("no version has been released yet")
        tag = m.group(1)
    else:
        raise Error("%s: channel=%s is not one of %s" % (CONF, channel, ", ".join(CHANNELS)))
    return "%s/releases/download/%s/" % (repo, tag), tag


def get_manifest(base=None, channel=None):
    base, release = where(base, channel)
    try:
        man = json.loads(read_url(base + "manifest.json"))
    except ValueError:  # a network that answers with a page of its own (a hotel's, a proxy's)
        man = None
    if not isinstance(man, dict) or not re.fullmatch("[0-9a-f]{40}", man.get("commit", "")) or "tree.zip" not in man.get("files", {}):
        raise Error("%smanifest.json is not one this installer can use" % base)
    man.update(base=base, release=release, channel=channel)
    return man


def settled(fn):
    """fn(), which reads a manifest and what it names, once more from the manifest while the version is being replaced."""
    for n in range(1, SETTLE_TRIES + 1):
        try:
            return fn()
        except Replaced as e:
            if n == SETTLE_TRIES:
                raise
            log("%s: is this version being replaced? Its manifest is read again" % e)
            time.sleep(SETTLE_WAIT)


def local_manifest(folder, commit):
    """The manifest of binaries built here."""
    files = {}
    for n in ("native-arm64.tar.zst", "boot-native-holo.img"):
        p = os.path.join(folder, n)
        files[n] = {"size": os.path.getsize(p), "sha256": q1net.sha256_file(p)}
    return {"commit": commit, "files": files, "base": None}


@contextlib.contextmanager
def _mounted_image(image, ro=False):
    t = tempfile.mkdtemp(prefix="quest1-image-")
    loop = subprocess.run(["losetup", "-f", "--show", image], capture_output=True, text=True)
    if loop.returncode:
        with contextlib.suppress(OSError):
            os.rmdir(t)
        raise Error("cannot attach %s: %s" % (image, loop.stderr.strip()))
    mounted = False
    try:
        opts = "ro,noload" if ro else "noatime"
        run("mount", "-t", "ext4", "-o", opts, loop.stdout.strip(), t)
        mounted = True
        yield Sysroot(t)
    finally:
        if mounted:
            for _ in range(20):
                if subprocess.run(["umount", t], stderr=subprocess.DEVNULL).returncode == 0:
                    break
                time.sleep(0.5)
            else:
                run("umount", "-l", t)
        with contextlib.suppress(OSError):
            os.rmdir(t)
        subprocess.run(["losetup", "-d", loop.stdout.strip()], stderr=subprocess.DEVNULL)


@contextlib.contextmanager
def mounted(a):
    """The file system that holds the versions, as a Sysroot."""
    if getattr(a, "beside", False):
        # Create or reuse the file-backed image inside the still-mounted outer Horizon OS userdata, and run
        # update.py on that image while the outer mount stays alive. Only a fresh install or a build makes
        # the image: every other command (status, rollback, confirm, install...) mounts what is there and
        # must not create 24 GiB of SteamOS as a side effect of being asked its state, nor check the asked
        # size against an image it is only looking at (N4, N15).
        makes = getattr(a, "command", "install") in ("fresh", "build") and not getattr(a, "again", False)
        size = (getattr(a, "size", None) or 24.0) if makes else 16.0

        def undo(top):
            """Remove the image a refused attempt made — never an existing one it merely reused: that one
            may hold 46 GiB of SteamOS and its versions (a documented recovery state after Meta's updater
            replaced both boot slots). Deleting it there would be data loss, not cleanup."""
            with contextlib.suppress(OSError):
                os.remove(dual_image(top))
            with contextlib.suppress(OSError):
                os.remove(dual_path(top, DUAL_MARKER))
            with contextlib.suppress(OSError):
                os.rmdir(dual_path(top))

        if a.top:
            created = dual_layout(a.top) is None
            if makes or not created:
                img = beside_image(a.top, size)
            else:
                # nothing of ours in this Horizon OS userdata and this command does not make it: it has
                # nothing to work on, and the plain top is what the command looks at
                yield Sysroot(a.top)
                return
            try:
                with _mounted_image(img) as sr:
                    sr.dual = True
                    yield sr
            except BesideRefused:
                if created:
                    undo(a.top)
                raise
            return
        if a.device:
            outer = tempfile.mkdtemp(prefix="quest1-beside-")
            # A read-only look first: a manual status/rollback --beside on a device whose journal needs
            # replay must not mount Horizon OS's userdata read-write on a guess (N12).
            if not makes and subprocess.run(["mount", "-t", "ext4", "-o", "ro,noload", a.device, outer],
                                            stderr=subprocess.DEVNULL).returncode:
                with contextlib.suppress(OSError):
                    os.rmdir(outer)
                raise Error("%s cannot be read read-only; refusing to mount it read-write" % a.device)
            try:
                if makes:
                    run("mount", "-t", "ext4", "-o", "noatime", a.device, outer)
                else:
                    run("mount", "-o", "remount,rw", outer)
                created = dual_layout(outer) is None
                if makes or not created:
                    img = beside_image(outer, size)
                    with _mounted_image(img) as sr:
                        sr.dual = True
                        yield sr
                    return
                yield Sysroot(outer)
                return
            except BesideRefused:
                if created:
                    undo(outer)
                raise
            finally:
                for _ in range(20):
                    if subprocess.run(["umount", outer], stderr=subprocess.DEVNULL).returncode == 0:
                        break
                    time.sleep(0.5)
                else:
                    run("umount", "-l", outer)
                with contextlib.suppress(OSError):
                    os.rmdir(outer)
        raise Error("--beside needs --device or --top")
    if getattr(a, "image", None):
        with _mounted_image(a.image, ro=getattr(a, "ro", False)) as sr:
            if getattr(a, "dual", False):
                sr.dual = True
            yield sr
        return
    if a.top:
        yield Sysroot(a.top)
        return
    if a.device:
        # A dual-boot headset keeps SteamOS in userdata/steamos/holo.img: mount that image, never the outer file system
        outer = tempfile.mkdtemp(prefix="quest1-outer-")
        outer_mounted = False
        try:
            if subprocess.run(["mount", "-t", "ext4", "-o", "ro,noload", a.device, outer], stderr=subprocess.DEVNULL).returncode == 0:
                outer_mounted = True
                if dual_layout(outer) is not None:
                    img = dual_image(outer)
                    with _mounted_image(img) as sr:
                        sr.dual = True
                        yield sr
                    return
        finally:
            if outer_mounted:
                subprocess.run(["umount", outer], stderr=subprocess.DEVNULL)
            with contextlib.suppress(OSError):
                os.rmdir(outer)
        if label(a.device) != LABEL and not outer_mounted:
            # The read-only look failed (dirty journal) and nothing says the device is ours: mounting it
            # read-write would replay its journal and lock() would write quest1/ into Horizon OS's data.
            raise Error("%s cannot be read read-only and holds no SteamOS label; refusing to mount it read-write" % a.device)
        t = tempfile.mkdtemp(prefix="quest1-top-")
        run("mount", "-t", "ext4", "-o", "noatime", a.device, t)
        try:
            yield Sysroot(t)
        finally:
            for _ in range(20):
                if subprocess.run(["umount", t], stderr=subprocess.DEVNULL).returncode == 0:
                    break
                time.sleep(0.5)
            else:
                run("umount", "-l", t)
            os.rmdir(t)
        return
    if sysroot.is_mount("/sysroot") and os.path.isdir("/sysroot/quest1"):
        yield Sysroot("/sysroot")
        return
    # a running system of the first installer: the root's own file system, without what is mounted on it
    t = "/run/quest1-top"
    os.makedirs(t, exist_ok=True)
    if not sysroot.is_mount(t):
        run("mount", "--bind", "/", t)
    try:
        yield Sysroot(t)
    finally:
        subprocess.run(["umount", t])


@contextlib.contextmanager
def lock(sr, wait=False):
    """wait: for who has no second try (confirm). complete() holds it while it puts its files in place, about when a new version's first minutes
    are over: refused there, the version stayed on trial, and one that ran well went back to the one before after three starts."""
    os.makedirs(sr.p(Q), exist_ok=True)
    with open(sr.p(Q, "lock"), "w") as f:
        try:
            fcntl.flock(f, fcntl.LOCK_EX | (0 if wait else fcntl.LOCK_NB))
        except OSError:
            raise Error("an update is already in progress")
        yield


class State:
    """The work in progress, on the disk: an interrupted install or update goes on where it stopped."""

    def __init__(self, sr):
        self.path = os.path.join(sr.work, "state.json")
        try:
            with open(self.path) as f:
                self.d = json.load(f)
        except (OSError, ValueError):
            self.d = {}

    def save(self, **kw):
        self.d.update(kw)
        os.sync()  # what it says is done must be on the disk first
        put(self.path, json.dumps(self.d))


def fingerprint(sr, vid):
    """What is installed in a version: an update made from it is made again when a package was added since."""
    db = os.path.join(sr.path(vid), "var/lib/pacman/local" if vid == LEGACY else sysroot.PACMAN + "/local")
    return hashlib.sha256("\n".join(sorted(os.listdir(db))).encode()).hexdigest() if os.path.isdir(db) else ""


def label(dev):
    return subprocess.run(["blkid", "-s", "LABEL", "-o", "value", dev], capture_output=True, text=True).stdout.strip()


# A SteamOS installed beside Horizon OS lives in this one file of Android's userdata. The file name and this
# marker are shared by initrd/init, the installer, the PC app and the future boot selector.
DUAL_DIR, DUAL_IMAGE, DUAL_MARKER = "steamos", "holo.img", "layout.json"


def dual_path(top, *more):
    return os.path.join(top, DUAL_DIR, *more)


def dual_image(top):
    return dual_path(top, DUAL_IMAGE)


def dual_layout(top):
    """The file-backed layout on a mounted userdata, or None. A file is only called a SteamOS image when both the
    versioned marker and an ext4 image are there; an arbitrary file named holo.img is left alone."""
    f = dual_image(top)
    m = dual_path(top, DUAL_MARKER)
    try:
        with open(m, encoding="utf-8") as h:
            info = json.load(h)
    except (OSError, ValueError):
        return None
    if not isinstance(info, dict) or info.get("format") != 1 or info.get("image") != DUAL_IMAGE:
        return None
    try:
        st = os.stat(f)
    except OSError:
        return None
    if not os.path.isfile(f) or st.st_size < 1 << 20:
        return None
    try:
        with open(f, "rb") as h:
            sb = h.read(2048)
    except OSError:
        return None
    if len(sb) < 2048 or sb[1080:1082] != b"\x53\xef":
        return None
    return {"image": DUAL_IMAGE, "size": info.get("size") or st.st_size}


def file_backed(sr):
    """Whether sr is the file-backed SteamOS image of a dual-boot headset (the selector runs it from boot_<slot>)."""
    if getattr(sr, "dual", False):
        return True
    return sr.top == "/sysroot" and dual_layout("/userdata") is not None


def is_whole_steamos(dev):
    """Whether DEV is itself a SteamOS file system, as opposed to Horizon OS's userdata or an unknown medium."""
    return label(dev) == LABEL


def file_backed_device(dev):
    """Whether DEV holds the file-backed layout, without mounting it for writing. True on a valid marker with
    an image; False on a whole-device SteamOS or Horizon-only userdata; None when the check could not be done.
    A present-but-invalid marker (corrupt JSON, format != 1) is not "not file-backed": it is an unexpected
    SteamOS somebody put there, and both the format and the fsck of the outer device must refuse."""
    if label(dev) == LABEL:
        return False  # a whole-device SteamOS: the device is the root, nothing is file-backed here
    t = tempfile.mkdtemp(prefix="quest1-dual-check-")
    try:
        if subprocess.run(["mount", "-t", "ext4", "-o", "ro,noload", dev, t], stderr=subprocess.DEVNULL).returncode:
            return None
        if dual_layout(t) is not None:
            return True
        if os.path.isdir(dual_path(t)) or os.path.exists(dual_path(t, DUAL_MARKER)):
            raise Error("%s/steamos is not a valid file-backed layout (the marker or the image is wrong): "
                        "nothing will boot it and nothing here may repair or erase it. Its image may still hold "
                        "the versions: mount it by hand (mount -o ro,loop %s/steamos/holo.img), copy anything "
                        "wanted out, delete the steamos folder, and install beside Horizon OS again."
                        % (dev, t))
        return False
    finally:
        if sysroot.is_mount(t):
            subprocess.run(["umount", t], stderr=subprocess.DEVNULL)
        with contextlib.suppress(OSError):
            os.rmdir(t)


def may_format(dev, replace):
    """The one gate in front of every mkfs on a whole device. The user's --accept-wipe is for Horizon OS's
    userdata (or a fresh one); a file-backed SteamOS inside it is never an accident to erase. Refuses when
    DEV holds a valid marker with an image (dual_layout: even one whose inner file system cannot be looked
    at — a corrupt image is exactly nobody's to wipe), when the marker is there but wrong (an unexpected
    SteamOS: detect_layout says so), and when an unlabelled whole-device SteamOS is left there (quest1/ or
    systemd: ours by contents, not by label). Blank media (no file system) is the accepted wipe:
    --accept-wipe was given for exactly that, and the app's flow and CI both depend on it."""
    lbl = label(dev)
    if replace or lbl == LABEL:
        return  # a deliberate layout change, or our own whole-device install: ours to make anew
    if subprocess.run(["blkid", "-p", "-t", "TYPE=ext4", dev], stdout=subprocess.DEVNULL,
                      stderr=subprocess.DEVNULL).returncode != 0:
        return  # no file system at all: blank media, the accepted wipe
    t = tempfile.mkdtemp(prefix="quest1-dual-check-")
    try:
        mounted = subprocess.run(["mount", "-t", "ext4", "-o", "ro,noload", dev, t], stderr=subprocess.DEVNULL).returncode == 0
        if mounted:
            if dual_layout(t) is not None:
                raise Error("%s may hold both SteamOS and Horizon OS; refusing to format it (use a deliberate replace flow)" % dev)
            if os.path.isdir(os.path.join(t, "quest1")) or os.path.isfile(os.path.join(t, "usr/lib/systemd/systemd")):
                raise Error("%s holds an unlabelled SteamOS installation; refusing to format it (use a deliberate replace flow)" % dev)
            kind, more = detect_layout("", top=t)
            if kind in ("both", "both-partial", "steamos", "partial") or more.get("unexpected_steamos"):
                raise Error("%s may hold both SteamOS and Horizon OS; refusing to format it (use a deliberate replace flow)" % dev)
            return  # Horizon OS's userdata: the accepted wipe
        # there is an ext4 (blkid saw it) that cannot be mounted read-only: a dirty journal is replayed
        # by any rw mount, so refuse — unknown is not empty. Note this device may hold only Horizon OS,
        # so do not promise a replace flow that would erase Meta's data; the user must look at it first.
        raise Error("%s may hold both SteamOS and Horizon OS; refusing to format it (it cannot be read "
                    "read-only; repair or erase it first)" % dev)
    finally:
        if sysroot.is_mount(t):
            subprocess.run(["umount", t], stderr=subprocess.DEVNULL)
        with contextlib.suppress(OSError):
            os.rmdir(t)


def guarded_format(dev, replace=False):
    """An ordinary fresh install has the user's --accept-wipe for Horizon OS, but must not erase a dual-boot headset:
    that one needs a deliberate decision, not the old whole-device path. `replace`: the user deliberately changes the
    install type from beside Horizon OS to SteamOS only, which formats userdata (Horizon OS's data is lost)."""
    may_format(dev, replace)


def detect_layout(dev, top=None):
    """Classify what is on DEV without writing it. Returns (kind, more), where kind is one of:
    "steamos" (whole-device SteamOS), "partial" (interrupted whole-device install), "both" (Horizon OS userdata with a
    file-backed SteamOS image), "both-partial" (that image is not a complete SteamOS yet), "horizon" (other non-SteamOS
    data), None (unformatted/unknown)."""
    lbl = label(dev)
    if lbl == LABEL:
        with looked_at(dev) as sr:
            kind, more = look_whole(sr)
            # A whole-device SteamOS always has our label. A stale label on an image/file system whose
            # quest1 tree is gone (seen in CI with a fixture image) still counts as SteamOS only if valid.
            return kind, more
    # not labelled steamos: look at it read-only without replaying Horizon OS's journal, only if the caller has a
    # mounted view (top) or we can mount it ourselves
    share = top is not None
    t = top or tempfile.mkdtemp(prefix="quest1-layout-")
    mounted = False
    try:
        if not share:
            if subprocess.run(["mount", "-t", "ext4", "-o", "ro,noload", dev, t], stderr=subprocess.DEVNULL).returncode:
                return (None, {})
            mounted = True
        # An unlabeled whole-device SteamOS (old fixture or a manually made image): the root has quest1/ or systemd.
        if os.path.isdir(os.path.join(t, "quest1")) or os.path.isfile(os.path.join(t, "usr/lib/systemd/systemd")):
            return look_whole(Sysroot(t))
        layout = dual_layout(t)
        marker = os.path.isdir(dual_path(t)) or os.path.exists(dual_path(t, DUAL_MARKER))
        if layout:
            image = dual_image(t)
            # inspect the image read-only (it is a file, so loop-mount ro,noload, never through the outer device)
            with looked_at(image) as sr:
                cur = sr.current() if sr else None
                if cur:
                    return "both", {"version": cur, "commit": sr.info(cur).get("commit"),
                                    "release": sr.info(cur).get("release"), "previous": previous(sr),
                                    "dual": True, "image": DUAL_IMAGE, "size": layout["size"]}
                # A valid marker and ext4 image with nothing installed yet is a fresh install that was cut before
                # its first version appeared (or before State.save(fresh=True)); it is resumable, not foreign data.
                partial = bool(sr)
                return ("both-partial" if partial else "horizon"), {
                    "dual": partial, "image": DUAL_IMAGE, "size": layout["size"]}
        # marked dual dir without a valid image: never call it SteamOS, and tell that something unexpected is there
        if marker:
            return "horizon", {"dual": False, "unexpected_steamos": True, "layout": "horizon"}
        # A mounted ext4 with data/files is Horizon OS's userdata; a brand-new empty ext4 has lost+found only.
        entries = [n for n in os.listdir(t) if n != "lost+found"] if share else []
        return ("horizon" if entries or os.path.isdir(os.path.join(t, "data")) or os.path.isfile(os.path.join(t, "build.prop")) else None,
                {"layout": "horizon" if entries or os.path.isdir(os.path.join(t, "data")) or os.path.isfile(os.path.join(t, "build.prop")) else "unknown"})
    finally:
        if mounted:
            subprocess.run(["umount", t], stderr=subprocess.DEVNULL)
        if not share:
            with contextlib.suppress(OSError):
                os.rmdir(t)


def look_whole(sr):
    cur = sr.current() if sr else None
    if cur:
        return "steamos", {"version": cur, "commit": sr.info(cur).get("commit"), "release": sr.info(cur).get("release"),
                           "previous": previous(sr)}
    return ("partial" if sr and State(sr).d.get("fresh") else None), {}


def android_started(dev):
    """Meta's Android started on a half made install (the headset restarted before the boot image was written): it labels
    every file of its userdata for SELinux, the top folder first (restorecon, its init.rc), and nothing of ours writes a
    label. Such a file system is not one to go on with: our kernel has SELinux without a policy and refuses to write a label, so
    its overlayfs cannot copy a labelled folder up, and "ours" stopped at its first mkdir with errno 95, at every Resume
    (2026-12-27, a user's headset)."""
    with looked_at(dev) as sr:
        return sr is not None and labelled(sr)


def labelled(sr):
    return any("security.selinux" in os.listxattr(p) for p in
               [sr.top, sr.p(Q), *glob.glob(sr.p(Q, "roots", "*")), *glob.glob(sr.p(Q, "roots", "*", "etc"))])


def never_ran(sr):
    """No system of ours has started from here: what is on it is nobody's yet. "started" came on 2026-12-24, and an older
    installation may hold a user's files without it: systemd leaves its random seed at each start of any of them."""
    return not sr.get("started") and not sr.valid(LEGACY) and not os.path.exists(sr.p("var/lib/systemd/random-seed"))


def format_device(dev, guarded=True, replace=False):
    """DEV as an empty file system for the versions. A half made install on it is kept: it goes on, unless Android has been
    on it since. guarded: an ordinary fresh install may only format blank media or one of ours. replace: the deliberate
    change from beside Horizon OS to SteamOS only."""
    if guarded:
        guarded_format(dev, replace=replace)
    if label(dev) == LABEL and half_made(dev):
        if not android_started(dev):
            log("going on with the install that was interrupted")
            return
        log("Meta's system was started since the install was interrupted: it begins again")
    log("formatting", dev)
    run(*MKFS, dev)


@contextlib.contextmanager
def looked_at(dev):
    """A look at a device: its Sysroot, or None when nothing of ours is on it. Android's userdata is not written to by
    looking: it is first mounted read-only, its journal left alone; ours is then mounted with its journal (at once when the
    label says so: after a power cut, what we wrote last may only be in it), read-only too: a backup that was cut goes on only when
    nothing was written since, and a look is no change (installer/blocks.py, mark)."""
    t = tempfile.mkdtemp(prefix="quest1-look-")
    try:
        base = ("ro,noatime",) if label(dev) == LABEL else ("ro,noload", "ro,noatime")
        is_file = os.path.isfile(dev)
        for opts in tuple(("loop," + o) if is_file else o for o in base):
            if subprocess.run(["mount", "-t", "ext4", "-o", opts, dev, t], stderr=subprocess.DEVNULL).returncode:
                yield None
                return
            sr = Sysroot(t)
            if opts == (("loop," if is_file else "") + "ro,noatime"):
                yield sr
                return
            ours = os.path.isdir(sr.p(Q)) or sr.valid(LEGACY)
            run("umount", t)
            if not ours:
                yield None
                return
    finally:
        if sysroot.is_mount(t):
            run("umount", t)
        os.rmdir(t)


def half_made(dev):
    with looked_at(dev) as sr:
        return sr is not None and State(sr).d.get("fresh") is True and sr.current() is None


def look_with_layout(dev):
    """Look at DEV once for both the /info system state and layout marker: (kind, more, layout).
    What userdata holds: "steamos", "partial" (an install that was interrupted), or None; and the versions.
    A whole version that no system of ours has started, on a file system that Android labelled, is "partial" too: its boot
    image was never written and Android started instead. With the boot image alone (what the app does for "steamos") it
    would start, and every update of it would stop at errno 95 (android_started); "partial" has it installed again."""
    with looked_at(dev) as sr:
        cur = sr.current() if sr else None
        if cur and never_ran(sr) and labelled(sr):
            return "partial", {}, "whole"
        if cur:
            return "steamos", {"version": cur, "commit": sr.info(cur).get("commit"), "release": sr.info(cur).get("release"),
                               "previous": previous(sr)}, "whole"
        if sr and State(sr).d.get("fresh"):
            return "partial", {}, "whole"
    kind, more = detect_layout(dev)
    if kind in ("both", "both-partial"):
        return kind, more, "file"
    if kind == "horizon":
        return None, {"layout": "horizon"}, "horizon"
    return None, {}, "unknown"


def look(dev):
    """What userdata holds: "steamos", "partial" (an install that was interrupted), "both" (Horizon OS's userdata with a
    file-backed SteamOS), "both-partial" (that image is still being installed), or None; and the versions."""
    kind, more, _ = look_with_layout(dev)
    return kind, more

# --- making a version -----------------------------------------------------------------------------------------------

def get_release(a, sr, man, fresh):
    """All that is ours in a version, checked, in the work folder before anything else is done: our source tree at the manifest's
    commit, unpacked (returned), and the files that are needed at the end (parts.py ours_file). A push replaces the test version at any
    time, and these must be of one version; the rest of a version is pinned in the tree (issue #171)."""
    if a.tree and a.prebuilt:
        return os.path.abspath(a.tree)
    dl, out = os.path.join(sr.work, "dl"), os.path.join(sr.work, "tree")
    mark, sha = os.path.join(out, ".sha256"), man["files"].get("tree.zip", {}).get("sha256")
    there = os.path.exists(mark) and open(mark).read() == sha
    names = ([] if a.tree or there else ["tree.zip"]) + ([] if a.prebuilt else list(RELEASE))
    prog = Progress("copy", sum(man["files"][n]["size"] for n in names))
    if fresh:  # the app's step "Getting ready". An update has it for the copy of the version in use, and is there already
        event("step", step="copy", status="start")
    for n in names:
        f = man["files"][n]
        fetch(man["base"] + n, os.path.join(dl, n), f["sha256"], f["size"], prog if fresh else None)
    if "tree.zip" in names:
        z = os.path.join(dl, "tree.zip")
        with contextlib.suppress(FileNotFoundError):
            os.remove(mark)  # first: what is left of a tree is not one
        rmtree(out)
        unzip(z, out, strip=1)
        os.sync()
        put(mark, sha)
        os.remove(z)
    if fresh:
        event("step", step="copy", status="done")
    return os.path.abspath(a.tree) if a.tree else out


def check_storage(device):
    """A repair begins under the files: nothing else ever checks the headset's file system (Android does it at each start), and what a
    failing storage or a power cut left wrong there only grows. From the micro Linux only: nothing of it may be in use."""
    r = subprocess.run(["e2fsck", "-f", "-y", device], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    said = [l for l in r.stdout.splitlines() if l.strip() and not re.match(r"e2fsck |Pass \d|Restarting", l)]
    if r.returncode & ~3:  # 1: corrected, 2: corrected, "restart"
        raise Error("the headset's file system cannot be repaired: %s" % " / ".join(said[-3:]))
    if r.returncode:
        for l in said[:40]:
            log("storage: %s" % l)
    log("storage: %s" % ("errors were corrected" if r.returncode else "no error"))


def choose(a, sr, fresh):
    """(the manifest of the version to make, its tree), all of our own files at hand; None when that version is ready already."""
    if a.prebuilt:
        man = local_manifest(a.prebuilt, a.commit)
    else:
        man = get_manifest(a.base, a.channel)
    if not fresh:
        cur = sr.current()
        if not cur:
            raise Error("no SteamOS to update here")
        if sr.running() not in (None, cur):
            raise Error("this system runs from another version (%s): restart first" % sr.running())
        if sr.get("try"):
            if waiting(sr) and sr.info(sr.get("try")[0]).get("commit") == man["commit"] and not a.again:
                log("version %s is ready: it starts at the next restart" % sr.get("try")[0])
                # with its slot: the PC may have been stopped before it wrote the boot image
                result(sr, sr.get("try")[0], try_slot(sr))
                return None
            cancel(sr, a.no_boot)
        if sr.info(cur).get("commit") == man["commit"] and not a.again:
            log("up to date (%s)" % man["commit"][:7])
            sys.exit(UP_TO_DATE)
    room = sysroot.free_space(sr.top)
    if room < (BASE_NEED if not State(sr).d.get("derived") else parts.MARGIN):
        raise Error("not enough free space on the headset: %.1f GB needed at least, %.1f GB free" %
                    (BASE_NEED / 1e9, room / 1e9))
    os.makedirs(sr.work, exist_ok=True)
    return man, get_release(a, sr, man, fresh)


def child_flags(tree):
    """The --flags the update.py of this *downloaded* version understands. start() may be running a
    version older than this branch (a published release): the child is built from that tree, so only
    hand it flags its own argparse defines — otherwise it dies with 'unrecognized arguments'."""
    p = os.path.join(tree, "installer", "update.py")
    try:
        with open(p, encoding="utf-8") as f:
            return set(re.findall(r'add_argument\("--([a-z0-9-]+)"', f.read()))
    except OSError:
        return set()


def selector_ready(a, sr, tree=None):
    """Whether the version this install is about to make has a boot image with the selector: downloaded
    already (get_release put it in the work folder, checked against the manifest) or local (--prebuilt),
    or a slot that holds the selector (kept by ready()). The actual bytes are looked at: a manifest row
    names every published version, the ones before the dual-boot work included, and it is the image that
    decides."""
    if sr is not None:
        dl = os.path.join(sr.work, "dl", "boot-native-holo.img")
        local = os.path.join(a.prebuilt, "boot-native-holo.img") if getattr(a, "prebuilt", None) else None
        for p in (local, dl):
            if not p:
                continue
            try:
                with open(p, "rb") as f:
                    if bootimg.has_selector(f.read(64 << 20)):
                        return True
            except OSError:
                pass
    return bootimg.slot() is not None


class BesideRefused(Exception):
    """A beside install refused once its image was already made. mounted() removes the image and its
    marker while it still has the outer file system mounted, so the headset is not left marked dual by
    an attempt that was refused."""
    def __init__(self, top):
        self.top = top


def start(a, fresh):
    """Finds what to install and hands over to the update.py of that very version: the one that is installed may be too
    old to know how its successor is made."""
    if getattr(a, "whole", False) and a.device and not a.top:
        fb = file_backed_device(a.device)
        if fb is True:
            # A repair of a dual-boot headset must not e2fsck the outer userdata (Horizon OS's): it would
            # write corrections into Meta's data. What is repaired is the SteamOS image, and its file
            # system is checked when repair mounts it (an image that cannot be mounted fails there).
            log("storage: file-backed layout, the whole device is not fscked; the image is checked as it is mounted")
        elif fb is False:
            # False means Horizon-only (or the device is labelled ours and checked below). An e2fsck of
            # Horizon OS's userdata is what this branch exists to prevent, even when invoked by hand.
            if label(a.device) == LABEL:
                check_storage(a.device)
            else:
                log("storage: Horizon OS's userdata, not fscked here")
        else:
            # the check itself failed (dirty journal): fscking Horizon OS's userdata on a guess is what
            # this branch exists to prevent, and the SteamOS image may hold the versions — refuse.
            raise Error("cannot tell whether %s holds a file-backed SteamOS (the read-only check failed); "
                        "repair it by hand, or start it once and repair from SteamOS" % a.device)
    with mounted(a) as sr, lock(sr):
            if fresh and not State(sr).d.get("fresh"):
                # Before anything that can fail (the network): Android is gone already, and without this the PC's app finds
                # nothing of ours on the headset to go on with (look)
                os.makedirs(sr.work, exist_ok=True)
                State(sr).save(fresh=True)
            got = settled(lambda: choose(a, sr, fresh))
            if not got:
                return
            man, tree = got
            # Will anything be able to start what this beside install makes, and does the version being
            # built know the file-backed layout at all? Both are known only now: the version's tree and
            # its boot image were downloaded and checked (choose/get_release put them in the work folder),
            # and only a slot that already holds the selector can answer before that. Every published
            # version before the dual-boot work has a boot-native-holo.img row in its manifest and no
            # selector in it, and its update.py has no --dual, so the tree and the image are both read.
            # The check stands before the long build begins, and a refusal takes only an image this
            # attempt made with it (BesideRefused): a beside install without anything to start would put
            # SteamOS on the headset that nothing can boot, and a leftover image would mark the headset
            # dual with nothing on it — but an existing dual install is never deleted here.
            if getattr(a, "beside", False) and not getattr(a, "no_selector_ok", False):
                flags = child_flags(tree)
                if "dual" not in flags or not selector_ready(a, sr, tree):
                    raise BesideRefused(a.top)
            mf = os.path.join(sr.work, "manifest.json")
            put(mf, json.dumps(man))
            # an installed version calls its successors' update.py this way: "build" and these options must stay understood
            cmd = [sys.executable, os.path.join(tree, "installer", "update.py"), "build", "--top", sr.top, "--tree", tree,
                   "--manifest", mf, "--logs", a.logs]
            cmd += ["--fresh"] if fresh else []
            cmd += ["--prebuilt", os.path.abspath(a.prebuilt)] if a.prebuilt else []
            cmd += ["--no-boot"] if a.no_boot else []
            cmd += ["--no-selector-ok"] if getattr(a, "beside", False) and "no-selector-ok" in flags else []
            cmd += ["--parts", a.parts] if a.parts else []
            cmd += ["--live"] if not (a.top or a.device) else []
            cmd += ["--whole"] if a.whole else []
            if file_backed(sr) and "dual" in flags:
                cmd += ["--dual"]
            p = subprocess.Popen(cmd)
            for s in (signal.SIGTERM, signal.SIGINT):
                signal.signal(s, lambda n, f: p.send_signal(signal.SIGTERM))
            rc = p.wait()
            if rc:
                sys.exit(rc)
    if getattr(a, "reboot", False):
        run("systemctl", "reboot")

def build(a):
    """The new version, component by component, in the tree of that version (see start)."""
    sr = Sysroot(a.top)
    if getattr(a, "dual", False):
        sr.dual = True
    with open(a.manifest) as f:
        man = json.load(f)
    st, cur = State(sr), None if a.fresh else sr.current()
    ctx = Context(sr, "", a.tree, man, Remote(), a.fresh, a.logs, a.prebuilt, a.live)
    ctx.whole = a.whole
    for n in RELEASE:  # (at hand already, unless an older version's start() began this)
        ctx.ours_file(n)
    keys, made = ctx.keys(), ctx.made_of()
    vid = ctx.vid = begin(sr, st, man, made, {"fresh": a.fresh, "from": cur, "had": fingerprint(sr, cur) if cur else "",
                                              "whole": a.whole})
    ctx.dir = sr.path(vid)
    have = sr.info(cur).get("components", {}) if cur else {}
    # (what an attempt at another commit brought in is made again too when the version in use has the right one)
    todo = [c for c in ORDER if a.fresh or (c not in FIRST_ONLY and (a.whole or have.get(c) != keys[c] or c in st.d["holds"]))]
    if "pkgs" in todo and "ours" not in todo:  # our edits of the packages' files are made again
        todo.append("ours")
    log("version %s%s: %s" % (vid, " from " + cur if cur else "", ", ".join(todo)))
    # what changes must fit beside what is there. The packages come first and pacman tells exactly what they need
    # (parts.py pkgs), before anything else is downloaded; a first installer's system has no keys, but most of it is there
    ctx.later = (0 if st.d.get("derived") else BASE_NEED - parts.MARGIN) + sum(ctx.src["sizes"][c] for c in todo
                                                       if c not in ["pkgs", "ours"] + st.d["done"] and (have or a.fresh))
    try:
        ctx.room(ctx.later)
        make(a, sr, st, ctx, keys, have, todo)
    except q1net.NoRoom:  # not left there half made, taking the little room there is
        if not a.fresh:
            clean(sr)
            rmtree(os.path.join(sr.work, "dl"))
        raise


def begin(sr, st, man, made, base):
    """The id of the version to make: the one an interrupted run was making, or a new one.

    That run may have been for another commit (the test version is replaced at each push). What it finished is then kept where it
    is the same for this one (`made`: Context.made_of) and the rest made again over it, as an update does; st.d["holds"] says what
    of each component is in the version, whole or not. It begins again from nothing when that cannot be undone in place:
    - our scripts and binaries are in it: they are the last component and take their predecessors' work apart by the records of a
      version that was finished;
    - the packages (or Holo, under them) are others: pacman neither goes down to an older one nor removes what is not asked for."""
    of, holds = {"commit": man["commit"], "files": digest(man["files"])}, st.d.get("holds")
    go_on = holds is not None and all(st.d.get(k) == v for k, v in base.items())
    if go_on and (any(st.d.get(k) != v for k, v in of.items()) or any(made[c] != k for c, k in holds.items())):
        go_on = "ours" not in holds and all(holds.get(c, made[c]) == made[c] for c in ("holo", "pkgs"))
        if go_on:
            old, done = st.d["id"], [c for c in st.d["done"] if holds[c] == made[c]]
            # (where its folder is: a run that was cut before the renaming below named it anew already)
            was = old if os.path.isdir(sr.path(old)) else st.d.get("was")
            log("going on with version %s for %s, with its %s" % (old, man["commit"][:7], ", ".join(done) or "beginning"))
            st.save(id=sr.id_of(int(old.split("-")[0]), man["commit"]), was=was, done=done, **of)
    if not go_on:
        clean(sr)
        st.d = {}
        st.save(id=sr.new_id(man["commit"]), done=[], merge=None, holds={}, **base, **of)
    vid, was = st.d["id"], st.d.get("was")
    if was and was != vid and os.path.isdir(sr.path(was)):
        sr.unmount(sr.work)
        os.rename(sr.path(was), sr.path(vid))
        sysroot.fsync_dir(os.path.dirname(sr.path(vid)))
    return vid


def make(a, sr, st, ctx, keys, have, todo):
    vid, cur, made = ctx.vid, st.d["from"], ctx.made_of()
    os.makedirs(ctx.dl, exist_ok=True)
    plan = {c: ctx.src["sizes"][c] if a.fresh or have else 1 for c in todo}
    event("plan", steps=plan)
    if cur and not st.d.get("derived"):
        event("step", step="copy", status="start")
        sr.derive(cur, vid)
        st.save(derived=True)
        event("step", step="copy", status="done")
    for c in todo:
        if c in st.d["done"]:
            continue
        event("step", step=c, status="start")
        t = 0
        layered = c == "ours" or (c == "pkgs" and not a.fresh)
        if st.d["merge"] != c:
            log("==", c)
            t, n, free = time.time(), q1net.METER.n, sysroot.free_space(sr.top)
            if st.d["holds"].get(c, made[c]) != made[c]:
                ctx.forget(c)
            now = {"holds": {**st.d["holds"], c: made[c]}}  # (saved before its first file is in the version)
            if not layered:
                st.save(**now)
            getattr(ctx, c)(Progress(c))
            if layered:
                st.save(merge=c, notes=ctx.notes, **now)
        if layered:
            sr.commit(vid)
        st.save(done=st.d["done"] + [c], merge=None)
        for x in ("pkgs", "up", "wk"):
            rmtree(os.path.join(sr.work, x))
        if t:
            log("%s: %d s, %.0f MB downloaded, %.0f MB more used" % (c, time.time() - t, (q1net.METER.n - n) / 1e6,
                                                                  (free - sysroot.free_space(sr.top)) / 1e6))
        event("step", step=c, status="done")
    event("step", step="finish", status="start")
    ctx.drop(ctx.dir)
    ctx.notes = st.d.get("notes", [])
    for n in ctx.notes:
        log("note:", n)
    if cur and fingerprint(sr, cur) != st.d["had"]:  # (invalidate() only knows of an update that is ready)
        raise Error("a package was installed or removed during the update: start it again to have it in the new version")
    ctx.finish({**have, **keys} if not a.fresh else keys)
    if cur == LEGACY:
        legacy_seed(sr, vid)
    sr.complete(vid)
    if a.fresh:
        sr.set("default", vid)
        slot = None
    else:
        slot = ready(sr, vid, cur, a.no_boot)
    rmtree(sr.work)
    event("step", step="finish", status="done")
    result(sr, vid, slot)


def result(sr, vid, slot=None):
    """What the app needs to end the work: the boot image to flash (path from the top of the file system). On a
    file-backed dual-boot headset the app may flash the selector image: the version's own if it holds the selector,
    else the selector already in the active boot slot — which the agent then serves for /boot.img itself (it reads
    the slot), so the path named here is only ever the version's own image when that holds the selector."""
    img = os.path.join(sr.path(vid), OWN, "boot.img")
    boot = None
    if os.path.exists(img):
        with open(img, "rb") as f:
            ours = bootimg.has_selector(f.read())
        if not file_backed(sr):
            boot = os.path.relpath(img, sr.top)
        elif ours:
            boot = os.path.relpath(img, sr.top)
        # else: the version's image has no selector. The app must flash the one already in a slot; the
        # agent serves those bytes for /boot.img (agent.py reads either slot), so naming the version's
        # own path here would have the app flash an image that cannot boot. No boot is announced, and
        # the agent's /info result keeps boot unset: the app falls back to its "no boot image" answer
        # only when the agent also has no selector to serve — and that is the truth then.
    event("result", id=vid, commit=sr.info(vid).get("commit"), slot=slot, boot=boot)


def clean(sr):
    """Everything an earlier install or update left, but the version in use. The one before it goes too: from here on the
    way back is the version in use, and its room is needed."""
    sr.unmount(sr.work)  # what an attempt that was killed left mounted
    keep = {sr.current(), sr.running()}
    for v in sr.versions():
        if v not in keep:
            log("removing version", v)
            sr.remove(v)
    if sr.get("previous") and sr.get("previous")[0] not in keep:
        sr.unset("previous")
    dl = os.path.join(sr.work, "dl")
    if os.path.isdir(sr.work):
        for n in os.listdir(sr.work):
            if n not in ("dl", "tree", "manifest.json"):
                rmtree(os.path.join(sr.work, n))
    os.makedirs(dl, exist_ok=True)


def legacy_seed(sr, vid):
    """The first installer's own files in the shared folders, kept for a way back to it: the new version replaces them."""
    seed, out = os.path.join(sr.path(vid), SEED), sr.p(Q, "legacy-seed")
    rmtree(out)
    for top in ("data", "var"):
        for rel in sysroot.written(os.path.join(seed, top)) if os.path.isdir(os.path.join(seed, top)) else []:
            p = sr.p(top, rel)
            if os.path.lexists(p) and signature(p) != signature(os.path.join(seed, top, rel)):
                sr.parents(sr.p(top), os.path.join(out, top), os.path.dirname(rel)) if os.path.isdir(
                    os.path.join(out, top)) else os.makedirs(os.path.join(out, top))
                sr.parents(sr.p(top), os.path.join(out, top), os.path.dirname(rel))
                copy_one(p, os.path.join(out, top, rel))


# --- starting it, keeping it or not ---------------------------------------------------------------------------------

def boot_file(sr, vid):
    with contextlib.suppress(OSError):
        with open(os.path.join(sr.path(vid), OWN, "boot.img"), "rb") as f:
            return f.read()
    return None


def ready(sr, vid, cur, no_boot):
    """The new version is whole: its boot image goes to the slot in use (the other one keeps the image that works), and it
    is started at the next restart, at most TRIES times until it confirms itself."""
    slot, img = bootimg.cmdline_slot() or "a", boot_file(sr, vid)
    written = None
    if file_backed(sr) and img and not bootimg.has_selector(img):
        log("dual-boot headset: the new version has no selector boot image; keeping the selector in boot_%s" % slot)
        no_boot = True
    if not no_boot:
        part, other = bootimg.partition("boot_" + slot), bootimg.partition("boot_" + ("b" if slot == "a" else "a"))
        if not part or not bootimg.is_ours(bootimg.read(part, 64 << 20)):
            log("the boot partition does not hold our image (this system is started from a PC): start it next time with "
                "the new version's own, %s/boot.img" % os.path.join(sr.path(vid), OWN))
        elif not bootimg.holds(part, img):
            battery_ok()
            # the way back first: the other slot gets the image this system started with
            now = boot_file(sr, cur) or bootimg.read(part)
            if not other or not bootimg.is_ours(bootimg.read(other, 64 << 20)):
                # Meta's updater wrote its own image into the other slot (the headset stayed paired on
                # Horizon OS's side of a dual install). An update that wrote its slot now would leave
                # nothing of ours to go back to — but the version's own image is here: the other slot
                # gets it, so the update can go on where a refusal would have stranded the headset on
                # an image nobody can ask to boot.
                if file_backed(sr) and img:
                    log("the other boot partition holds Meta's image (its updater ran on Horizon OS's side): "
                        "it gets this version's own, and the update goes on")
                    back = "b" if slot == "a" else "a"
                    bootimg.tell(back, False)
                    bootimg.write(other, img, replace_foreign=True)
                    bootimg.write(part, img)
                    sr.unset("failed")
                    if not sr.get("default"):
                        sr.set("default", cur)
                    sr.set("tried", vid, sr.info(vid).get("release") or "-")
                    sr.set("try", vid, sysroot.TRIES, slot)
                    log("version %s is ready: it starts at the next restart (both slots hold its image)" % vid)
                    return slot
                raise Error("the other boot partition does not hold a boot image of ours: nothing was changed")
            bootimg.write(other, now)
            back = "b" if slot == "a" else "a"
            if bootimg.whole(back, started(sr)):
                # before the image: what is cut in the middle must not be a slot that is said to run well
                bootimg.tell(back, True)
                bootimg.tell(slot, False)
            else:  # no way back by the bootloader: this slot stays the one that starts, and the initramfs goes back after its trials
                log("slot %s has never started here: it is not offered to the bootloader" % back)
            bootimg.write(part, img)
            written = slot
    else:
        written = slot
    sr.unset("failed")
    if not sr.get("default"):  # the first installer's system: named, so that it is what a failed trial goes back to
        sr.set("default", cur)
    sr.set("tried", vid, sr.info(vid).get("release") or "-")  # its release, for when it was not kept and is gone (quest1-pc state)
    sr.set("try", vid, sysroot.TRIES, written or "-")
    log("version %s is ready: it starts at the next restart" % vid)
    return written


def battery_ok():
    try:
        with open("/sys/class/power_supply/battery/capacity") as f:
            level = int(f.read())
    except (OSError, ValueError):
        return
    if level < 15:
        raise Error("battery at %d %%: charge the headset before the update writes its boot image" % level)


def waiting(sr):
    """A new version is ready and has not started yet."""
    t = sr.get("try")
    return bool(t) and sr.valid(t[0]) and sr.running() != t[0]


def try_slot(sr):
    """The slot whose boot image is the new version's, None when none was written."""
    t = sr.get("try")
    return t[2] if t[2:] and t[2] in ("a", "b") else None


def previous(sr):
    p = (sr.get("previous") or [None])[0]
    return p if p and sr.valid(p) else None


def started(sr, now=None):
    """The slots that have started this installation, `now` among them from here on."""
    s = [x for x in sr.get("started") or [] if x in ("a", "b")]
    if now in ("a", "b") and now not in s:
        s = sorted([*s, now])
        sr.set("started", *s)
    return s


def cancel(sr, no_boot=False):
    """A new version that did not start is forgotten; the boot image of the version in use comes back."""
    t = sr.get("try")
    if t and sr.running() == t[0]:
        raise Error("version %s runs now: use rollback" % t[0])
    sr.unset("try")
    if t and not no_boot:
        restore_boot(sr, t[2] if len(t) > 2 else "-")
        if len(t) > 2:
            bootimg.tell(t[2], True)


def restore_boot(sr, slot):
    """The slot's boot image is the one of the version in use again."""
    if slot not in ("a", "b") or not bootimg.partition("boot_" + slot):
        return
    img = boot_file(sr, sr.current())
    if img is None:  # the first installer's system: its image is in the other slot (ready())
        img = bootimg.read(bootimg.partition("boot_" + ("b" if slot == "a" else "a")))
    if bootimg.is_ours(img) and (not file_backed(sr) or bootimg.has_selector(img)):
        bootimg.write(bootimg.partition("boot_" + slot), img)


CHECK_UNITS = ["holo-android-blobs.service", "monado.service", "steam.service", "quest1-steamvr.service"]


def healthy():
    """The units a usable headset needs, but those the user turned off: {unit: (state, restarts)}."""
    out = {}
    for u in CHECK_UNITS:
        r = subprocess.run(["systemctl", "show", u, "-p", "UnitFileState", "-p", "LoadState", "-p", "ActiveState", "-p",
                            "NRestarts"],
                           capture_output=True, text=True).stdout
        v = dict(l.split("=", 1) for l in r.splitlines() if "=" in l)
        if v.get("LoadState") == "loaded" and v.get("UnitFileState") != "disabled":
            out[u] = (v.get("ActiveState"), int(v.get("NRestarts") or 0))
    return out


def confirm(a):
    """At each start of a version on trial: kept once what a usable headset needs has run for a while, else back to the
    one before. After a trial that failed: the boot image and the disk put in order."""
    with mounted(a) as sr:
        me, t = sr.running(), sr.get("try")
        if not t or t[0] != me:
            f = sr.get("failed")
            if f and f[0] != me:
                log("version %s was not kept: %s" % (f[0], " ".join(f[1:])))
                with lock(sr, wait=True):
                    slot = bootimg.cmdline_slot()
                    # both slots start this version again; the one in use last. One that does not hold our image is left as it is:
                    # Meta's, with a system started from a PC (ready()), and an error here kept the failed version for good
                    for s in sorted(("a", "b"), key=lambda s: s == slot):
                        part = bootimg.partition("boot_" + s)
                        if part and bootimg.is_ours(bootimg.read(part, 64 << 20)):
                            restore_boot(sr, s)
                    if sr.valid(f[0]) and f[0] not in sr.get("default"):
                        sr.remove(f[0])
            bootimg.runs_well(bootimg.cmdline_slot(), started(sr, bootimg.cmdline_slot()))
            return
        # the monotonic clock: the network sets the wall clock during this very start, and a sleep is not counted
        since, last, end = None, None, time.monotonic() + a.timeout
        while time.monotonic() < end:
            if sr.get("try")[:1] != [me]:
                log("version %s is not on trial any more" % me)  # the user went back meanwhile (rollback)
                return
            now = healthy()
            if all(s == "active" for s, _ in now.values()) and now == last:
                since = since or time.monotonic()
                if time.monotonic() - since >= a.steady:
                    keep(sr, me)
                    bootimg.runs_well(bootimg.cmdline_slot(), started(sr, bootimg.cmdline_slot()))
                    return
            else:
                since = None
            last = now
            time.sleep(min(5, a.steady))
        why = "did not run well: " + ", ".join("%s %s (%d restarts)" % (u, s, n) for u, (s, n) in last.items())
        log("version %s %s" % (me, why))
        sr.set("failed", me, why)
        sr.unset("try")
        run("systemctl", "reboot")


def keep(sr, me):
    """The version on trial becomes the one in use; both slots now hold its boot image."""
    with lock(sr, wait=True):
        old, t = sr.current(), sr.get("try")
        if t[:1] != [me]:
            return
        if old and old != me:
            sr.set("previous", old)
        sr.set("default", me)
        sr.unset("try")
        img = boot_file(sr, me)
        if t[2:] and t[2] in ("a", "b") and img and (not file_backed(sr) or bootimg.has_selector(img)):
            for s in ("a", "b"):
                p = bootimg.partition("boot_" + s)
                if p and bootimg.is_ours(bootimg.read(p, 64 << 20)):
                    bootimg.write(p, img)
                    if bootimg.whole(s, started(sr, bootimg.cmdline_slot())):
                        bootimg.tell(s, True)
    log("version %s is kept" % me)


def ran(sr):
    """What changes each time a system of this storage runs (systemd saves its random seed at each start and stop), None without it."""
    try:
        return str(os.stat(sr.p("var/lib/systemd/random-seed")).st_mtime_ns)
    except OSError:
        return None


def rollback(a):
    """--no-boot: the PC writes the boot image afterwards. When that failed it asks again, and what is asked again before anything has
    run is the same way back: a second one would lead to the version the user is leaving."""
    if a.no_boot:
        with mounted(a) as sr, lock(sr):
            cur = sr.current()
            if cur and ran(sr) and sr.get("rolled") == [cur, ran(sr)]:
                log("version %s starts at the next restart, as asked before" % cur)
                return result(sr, cur, bootimg.cmdline_slot() or "a")
    go_back(a)
    if a.no_boot:
        with mounted(a) as sr, lock(sr):
            sr.set("rolled", sr.current(), ran(sr) or "-")


def go_back(a):
    with mounted(a) as sr, lock(sr):
        if waiting(sr):
            slot = sr.get("try")[2:]
            cancel(sr, a.no_boot)
            log("the new version is forgotten")
            result(sr, sr.current(), slot[0] if slot and slot[0] != "-" else None)
            return
        if sr.get("try"):  # it runs, on trial: the one in use is still the version before it
            slot = try_slot(sr)
            sr.unset("try")
            if not a.no_boot:
                restore_boot(sr, slot)
                bootimg.tell(slot, True)
            log("version %s starts at the next restart (now: %s)" % (sr.current(), sr.running()))
            result(sr, sr.current(), slot)
            return
        cur, old = sr.current(), previous(sr)
        if not old:
            raise Error("there is no version before this one")
        slot = bootimg.cmdline_slot() or "a"
        img = boot_file(sr, old)
        if old == LEGACY and not a.no_boot:
            img = None  # ours reads both layouts: it stays
        sr.set("default", old)
        sr.set("previous", cur)
        sr.unset("try")
        if img and not a.no_boot and bootimg.partition("boot_" + slot) and (not file_backed(sr) or bootimg.has_selector(img)):
            for s in ("b" if slot == "a" else "a", slot):
                if bootimg.is_ours(bootimg.read(bootimg.partition("boot_" + s), 64 << 20)):
                    bootimg.write(bootimg.partition("boot_" + s), img)
        log("version %s starts at the next restart (now: %s)" % (old, cur))
        result(sr, old, slot)


def check(a):
    with mounted(a) as sr:
        man = settled(lambda: get_manifest(a.base, a.channel))
        cur = sr.current()
        have = sr.info(cur).get("commit") if cur else None
        t = sr.get("try")
        new = have != man["commit"]
        print(json.dumps({"installed": have, "available": man["commit"], "release": man["release"], "update": new,
                          "ready": bool(t) and sr.info(t[0]).get("commit") == man["commit"]}))
        sys.exit(0 if new else UP_TO_DATE)


def channel(a):
    """Tells which versions this headset is offered, or changes it."""
    if a.value:
        if a.value not in KEPT:
            raise Error("channel: %s" % " or ".join(KEPT))
        if a.value == "stable":
            with contextlib.suppress(FileNotFoundError):
                os.remove(CONF)
        else:
            set_channel("/", a.value)
    c = conf()
    name = c.get("channel") or "stable"
    print(c.get("base") or ('stable ("Beta" in Steam\'s settings: the releases too)' if name == "beta" else name))


def boot(a):
    """The version in use, for a PC that writes its boot image again (an install whose end was missed, a broken slot)."""
    with mounted(a) as sr:
        v = sr.current()
        if not v or boot_file(sr, v) is None:
            raise Error("no version with a boot image here")
        result(sr, v, bootimg.cmdline_slot() or "a")


def status(a):
    with mounted(a) as sr:
        run_, cur, prev, t, f = sr.running(), sr.current(), previous(sr), sr.get("try"), sr.get("failed")
        for v in sr.versions():
            i = sr.info(v)
            what = [w for w, on in (("in use", v == cur), ("running", v == run_), ("before", v == prev),
                                    ("on trial, %s starts left" % (t[1] if len(t) > 1 else "?"), t[:1] == [v]),
                                    ("not finished", not sr.valid(v))) if on]
            print("%-12s %s  %s" % (v, i.get("built", "(the first installer's)" if v == LEGACY else ""), ", ".join(what)))
            if v == cur:
                for n in i.get("notes", []):
                    print("    " + n)
        if f:
            print("version %s was not kept: %s" % (f[0], " ".join(f[1:])))
        print("free: %.1f GB" % (sysroot.free_space(sr.top) / 1e9))


class Percent:
    """One percentage out of the @plan, @step and @progress lines of an install or update."""

    def __init__(self):
        self.plan, self.done, self.now, self.part = {}, 0, None, 0.0

    def line(self, l):
        kind, _, js = l.partition(" ")
        if kind not in ("@plan", "@step", "@progress"):
            return False
        d = json.loads(js)
        if kind == "@plan":
            small = max(sum(d["steps"].values()) // 50, 1)
            self.plan = {c: max(n, small) for c, n in d["steps"].items()}
        elif kind == "@progress" and d["step"] == self.now:
            self.part = d["done"] / d["total"]
        elif kind == "@step":
            if d["status"] == "done":
                self.done += self.plan.get(d["step"], 0)
            self.now, self.part = d["step"] if d["status"] == "start" else None, 0.0
        return True

    def value(self):
        total = sum(self.plan.values())
        return round(100 * min(self.done + self.part * self.plan.get(self.now, 0), total) / total, 1) if total else 0.0


def serve_request(a):
    """Steam's page asked for a check, an install or a channel: run it, and tell how it goes in a file."""
    with open(REQUEST) as f:
        op, me = (f.read().split() + ["", ""])[:2]
    todo = {"check": ["check"], "install": ["install"], **{"channel-" + c: ["channel", c] for c in KEPT}}.get(op)
    if not todo or not re.fullmatch("[0-9-]+", me):
        return
    pct, tell = Percent(), {"request": me, "op": op, "percent": 0}

    def put_status():
        with open(STATUS + ".new", "w") as f:
            json.dump(tell, f)
        os.replace(STATUS + ".new", STATUS)
    put_status()
    p = subprocess.Popen([sys.executable, os.path.abspath(__file__)] + todo, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True, errors="replace")
    last = ""
    for l in p.stdout:
        if pct.line(l):
            if pct.value() != tell["percent"]:
                tell["percent"] = pct.value()
                put_status()
            continue
        print(l, end="", flush=True)
        last = l.strip() if l.startswith("quest1-update:") else last
        if op == "check" and l.startswith('{"installed"'):  # (check's answer)
            new = json.loads(l)
            tell["version"] = new["available"][:7] if new["release"] == "test" else new["release"]
    tell.update(rc=p.wait(), message=last)
    put_status()


def carry(a):
    with mounted(a) as sr:
        me = sr.running()
        done = sr.carry(me) if me and me != LEGACY else []
        for p in done:
            log("from the version before:", p)
        if any(p.startswith("etc/systemd/") for p in done):
            subprocess.run(["systemctl", "--no-block", "daemon-reload"])


def invalidate(a):
    """After a package was installed or removed (a pacman hook): an update that waits for the restart does not have it."""
    if not os.path.exists("/run/quest1-root"):
        return  # in a version being made
    with mounted(a) as sr:
        if waiting(sr):
            with lock(sr):
                cancel(sr)
            print("quest1-update: the update that waited for the restart was made before this change: it will be made again")


def complete(a):
    """What the install or the last update had to go on without (parts.py LATER). quest1-complete.timer asks until nothing is missing."""
    with mounted(a) as sr:
        root, dl = sr.path(sr.running() or sr.current()), sr.p(Q, "later")
        if parts.missing(root):
            with open(os.path.join(a.tree or os.path.dirname(HERE), "installer", "sources.json"), encoding="utf-8") as f:
                src = json.load(f)
            left = parts.complete(root, src, dl, lambda: lock(sr))
            if left:
                raise Error("still missing: %s" % ", ".join(left))
        rmtree(dl)


def posix_fallocate(fd, size):
    """Reserve the whole file on the outer file system, so Horizon OS cannot use the room SteamOS was promised."""
    os.posix_fallocate(fd, 0, size)


def beside_image(top, size_gib):
    """Create (or reuse) the allocated ext4 image inside a mounted Horizon OS userdata. Nothing outside the image's
    parent directory is touched; a marker is written last."""
    if not os.path.isdir(top):
        raise Error("%s is not a mounted directory" % top)
    d, image, marker = dual_path(top), dual_image(top), dual_path(top, DUAL_MARKER)
    existing = detect_layout("", top=top)
    if existing[0] in ("steamos", "partial"):
        raise Error("%s holds a whole-device SteamOS, not Horizon OS" % top)
    if existing[0] in ("both", "both-partial"):
        # The image is there already (a finished or cut install): it is reused, not grown. Say so when the
        # user asked for a different size, so a retry with --size 64 does not silently install into 16 GiB
        # (the errno 28 incident in docs/dual-boot.md) — growing an ext4 image online is a later piece.
        try:
            asked, have = float(size_gib) * (1 << 30), os.path.getsize(image)
        except OSError:
            return image
        if asked > have + (1 << 20):
            raise Error("a %.1f GiB SteamOS image is there already; asked %.1f GiB. It is reused as it is: "
                        "growing it means stopping SteamOS and running resize2fs by hand (see docs/dual-boot.md), "
                        "or rerunning with the size it has."
                        % (have / (1 << 30), size_gib))
        return image
    if os.path.exists(d) and existing[0] == "horizon":
        # Our own interrupted attempt can leave a half-written image, a markerless image (cut between
        # os.replace and put(marker)), or an old holo.img.new. Anything else is foreign: never overwrite it.
        # the selector's one-shot boot choice files: ours, and never a reason to refuse a resume
        allowed = {DUAL_IMAGE, DUAL_IMAGE + ".new", DUAL_MARKER, "boot-next", "boot-last", "boot-last.new"}
        for name in os.listdir(d):
            if name not in allowed:
                raise Error("%s/steamos exists but is not a valid file-backed layout: refusing to overwrite it" % top)
        if os.path.exists(image) and not dual_layout(top):
            try:
                with open(image, "rb") as h:
                    sb = h.read(2048)
                if len(sb) < 2048 or sb[1080:1082] != b"\x53\xef" or os.path.getsize(image) < 1 << 20:
                    raise Error("%s/steamos exists but is not a valid file-backed layout: refusing to overwrite it" % top)
            except OSError:
                raise Error("%s/steamos exists but is not a valid file-backed layout: refusing to overwrite it" % top)
        with contextlib.suppress(FileNotFoundError):
            os.remove(image + ".new")
    size = int(size_gib * (1 << 30))
    if size < 16 * (1 << 30):
        raise Error("the SteamOS image must be at least 16 GiB (asked %.1f GiB)" % size_gib)
    need = size + (512 << 20)
    if sysroot.free_space(top) < need:
        raise Error("not enough room on userdata: need %.1f GB, have %.1f GB" %
                    (need / 1e9, sysroot.free_space(top) / 1e9))
    os.makedirs(d, mode=0o755, exist_ok=True)
    with open(image + ".new", "wb") as f:
        f.truncate(size)
        posix_fallocate(f.fileno(), size)
        f.flush()
        os.fsync(f.fileno())
    run(*MKFS, image + ".new")
    os.replace(image + ".new", image)
    put(marker, json.dumps({"format": 1, "image": DUAL_IMAGE, "size": size}) + "\n")
    return image


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0], formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__)
    ap.add_argument("command", choices=["check", "install", "status", "rollback", "cancel", "fresh", "build", "confirm", "carry",
                                        "invalidate", "complete", "serve-request", "boot", "channel"])
    ap.add_argument("value", nargs="?", help="channel: stable or test")
    ap.add_argument("--top", help="the mounted file system that holds the versions")
    ap.add_argument("--device", help="the block device that holds it")
    ap.add_argument("--accept-wipe", action="store_true", help="fresh: everything on the device is erased")
    ap.add_argument("--logs", choices=("on", "off"), default="on", help="fresh: our logs (on unless asked off)")
    ap.add_argument("--channel", choices=CHANNELS, help="take the last release (stable) or the version being tested; an "
                    "install from the test channel stays on it")
    ap.add_argument("--base", help="where manifest.json and our binaries are")
    ap.add_argument("--tree", help="our source tree, instead of the published one")
    ap.add_argument("--prebuilt", help="a folder with our binaries, instead of the published ones")
    ap.add_argument("--commit", default="0" * 40, help="with --prebuilt: the commit to record")
    ap.add_argument("--again", action="store_true", help="install: also when this version is installed already")
    ap.add_argument("--whole", action="store_true", help="install: every component is made again, not only those that changed "
                    "(a repair, with --again)")
    ap.add_argument("--no-boot", action="store_true", help="leave the boot partitions to the PC")
    ap.add_argument("--no-selector-ok", action="store_true", help=argparse.SUPPRESS)
    ap.add_argument("--parts", help="tests: a folder with files boot_a and boot_b instead of the partitions")
    ap.add_argument("--beside", action="store_true", help="fresh: install SteamOS in a file on existing userdata, keeping Horizon OS")
    ap.add_argument("--size", type=float, help="fresh --beside: size of the SteamOS image in GiB (default: 24)")
    ap.add_argument("--replace", action="store_true", help="fresh: replace a dual-boot layout with SteamOS only (formats userdata)")
    ap.add_argument("--dual", action="store_true", help=argparse.SUPPRESS)
    ap.add_argument("--reboot", action="store_true", help="install: restart when it is ready")
    ap.add_argument("--timeout", type=int, default=420, help="confirm: seconds to run well")
    ap.add_argument("--steady", type=int, default=60, help="confirm: seconds in a row")
    ap.add_argument("--manifest", help=argparse.SUPPRESS)
    ap.add_argument("--fresh", action="store_true", help=argparse.SUPPRESS)
    ap.add_argument("--live", action="store_true", help=argparse.SUPPRESS)
    a = ap.parse_args()
    if os.geteuid():
        sys.exit("run as root")
    bootimg.PARTS = a.parts
    try:
        if a.command == "fresh":
            if getattr(a, "beside", False):
                if a.accept_wipe:
                    raise Error("--beside keeps Horizon OS and does not accept --accept-wipe")
                if a.size is not None and not (16 <= a.size <= 1024):
                    raise Error("the SteamOS image must be between 16 and 1024 GiB (asked %.1f GiB)" % a.size)
                a.dual = True
                a.beside = True
                if not a.top and not a.device:
                    raise Error("--beside needs --device or --top")
                if a.replace and (a.device or a.top):
                    raise Error("--replace changes an existing dual-boot layout to SteamOS only; it does not combine with --beside")
            elif a.device:
                if not a.accept_wipe:
                    raise Error("this erases %s: --accept-wipe" % a.device)
                format_device(a.device, replace=getattr(a, "replace", False))
            elif not a.top:
                raise Error("fresh needs --device or --top")
            else:
                sr = Sysroot(a.top)
                if sr.current():
                    raise Error("%s already holds a system" % a.top)
                kind, _ = detect_layout("", top=a.top)
                if kind in ("steamos", "both", "both-partial", "partial"):
                    raise Error("%s holds %s, not an empty SteamOS file system" % (a.top, kind))
                if os.path.isdir(a.top) and any(n not in ("lost+found",) for n in os.listdir(a.top)):
                    raise Error("%s is not empty: install beside Horizon OS with --beside, or into an empty file system" % a.top)
            try:
                start(a, fresh=True)
            except BesideRefused:
                # The image this attempt made (if any) was removed by the mounted() that made it, on
                # the way out; an image that was there before was reused and kept.
                raise Error("nothing can start a beside install from this version: neither its boot image "
                            "nor either boot slot holds the selector, or this version does not know the "
                            "file-backed layout. Use a version whose boot image and installer have the selector.")
        elif a.command == "install":
            try:
                start(a, fresh=False)
            except BesideRefused:
                raise Error("nothing can start a beside install from this version: neither its boot image "
                            "nor either boot slot holds the selector, or this version does not know the "
                            "file-backed layout. Use a version whose boot image and installer have the selector.")
        elif a.command == "cancel":
            with mounted(a) as sr, lock(sr):
                cancel(sr, a.no_boot)
        else:
            {"build": build, "check": check, "status": status, "rollback": rollback, "confirm": confirm, "carry": carry,
             "invalidate": invalidate, "complete": complete, "serve-request": serve_request, "boot": boot, "channel": channel}[a.command](a)
    except Error as e:
        event("error", message=str(e))
        sys.exit("quest1-update: %s" % e)


if __name__ == "__main__":
    main()
