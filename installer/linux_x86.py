#!/usr/bin/env python3
"""quest1-linux-x86: what a Linux game made for PCs needs on this headset beside Steam's own parts, fetched when it is needed
(docs/linux-x86.md).

    quest1-linux-x86 on [--force]    look for such games from now on; off by default
    quest1-linux-x86 off             no more, and what was fetched goes
    quest1-linux-x86 fetch           get it now, or what is missing of it (quest1-linux-x86.service calls this)
    quest1-linux-x86 verify          read all of it again; a damaged file is fetched anew
    quest1-linux-x86 status

Steam runs such a game with its own tool FEX-Emu, inside a Steam Linux Runtime, and gets both by itself with the first one. FEX-Emu wants an x86
C library and the entry points of OpenGL and Vulkan at /usr/share/guestos/fex-mesa, a folder of the Steam Frame's system that this one does not
have. As FEX-Emu appears in Steam's folder, the files named in linux-x86.json, each with its sha256, are taken out of Valve's public image of the
Frame, only the pieces that hold them. None is in this repository or its releases.

They lie in /var/lib/quest1/linux-x86, which all versions of the system share: files/ once whole, new/ meanwhile. An interrupted download goes
on where it was; a new list takes over the files that have not changed. Standard library only."""
import argparse, ctypes, errno, fcntl, hashlib, json, mmap, os, platform, shutil, stat, struct, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import btrfsread, frame_ota, parts
from q1net import Error, NoRoom, Remote, log

LIST = os.path.join(HERE, "linux-x86.json")
STORE = "/var/lib/quest1/linux-x86"
LINK = "/usr/share/guestos/fex-mesa"  # where Steam's FEX-Emu looks
STATUS = "/run/quest1-linux-x86/status.json"
MARGIN = 400 << 20  # room left to the rest of the system
PART = ".q1part"


def read_list(path=LIST):
    with open(path, encoding="utf-8") as f:
        want = json.load(f)
    for p in [x[0] for x in want["files"] + want["links"]]:
        if p.startswith("/") or ".." in p.split("/"):
            raise Error("%s: not a path inside the folder" % p)
    want["key"] = hashlib.sha256(json.dumps([want["links"], want["files"]]).encode()).hexdigest()[:16]
    return want


def kernel_misses(libc=None, machine=None):
    """What FEX needs of the kernel and this one does not do (kernel/cpuid-emul.patch, mmap-fixed-noreplace.patch, openat2.patch): without it a
    game ends as it starts, so nothing is fetched."""
    libc = libc or ctypes.CDLL(None, use_errno=True)
    out = []
    if (machine or platform.machine()) == "aarch64":
        libc.getauxval.restype, libc.getauxval.argtypes = ctypes.c_ulong, [ctypes.c_ulong]
        if not libc.getauxval(16) & 1 << 11:  # AT_HWCAP, HWCAP_CPUID
            out.append("reads of the CPU's ID registers")
    page, taken = mmap.PAGESIZE, mmap.mmap(-1, mmap.PAGESIZE)
    here = ctypes.c_char.from_buffer(taken)
    libc.mmap.restype = ctypes.c_void_p
    libc.mmap.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_long]
    # MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, on a page that is taken: a kernel that does not know it maps another one
    got = libc.mmap(ctypes.addressof(here), page, mmap.PROT_READ, 0x100022, -1, 0)
    if got not in (None, ctypes.c_void_p(-1).value):
        libc.munmap(ctypes.c_void_p(got), ctypes.c_size_t(page))
        out.append("MAP_FIXED_NOREPLACE")
    del here
    taken.close()
    root = os.open("/", os.O_RDONLY | os.O_DIRECTORY)
    try:
        how = struct.pack("<QQQ", os.O_RDONLY | os.O_DIRECTORY, 0, 0x10)  # RESOLVE_IN_ROOT
        fd = libc.syscall(ctypes.c_long(437), ctypes.c_int(root), b"/", how, ctypes.c_size_t(len(how)))
        if fd < 0:
            out.append("openat2")
        else:
            os.close(fd)
    finally:
        os.close(root)
    return out


class Status:
    """For whoever wants to show it (device/q1-steamui-patch.py), and the journal: a line for each tenth."""

    def __init__(self, path=STATUS):
        self.path, self.total, self.done, self.tenth, self.last = path, 0, 0, -1, 0

    def say(self, state, message="", **more):
        # without its folder (not started by systemd): the journal alone
        try:
            with open(self.path + ".new", "w", encoding="utf-8") as f:
                json.dump(dict(state=state, message=message, done=self.done, total=self.total, **more), f)
            os.chmod(self.path + ".new", 0o644)
            os.replace(self.path + ".new", self.path)
        except OSError:
            pass
        if message:
            log(message)

    def add(self, n):
        self.done += n
        tenth = 10 * self.done // max(self.total, 1)
        if tenth != self.tenth:
            self.tenth = tenth
            log("%d of %d MB" % (self.done / 1e6, self.total / 1e6))
        if time.monotonic() - self.last > 1:
            self.last = time.monotonic()
            self.say("fetching")


def good(path, size, sha=None):
    """Whether path is the file wanted; without sha by its size alone."""
    try:
        st = os.lstat(path)
        if not stat.S_ISREG(st.st_mode) or st.st_size != size:
            return False
    except OSError:
        return False
    if sha is None:
        return True
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest() == sha


class Component:
    def __init__(self, want, sources, store=STORE, link=LINK, status=None, image=None):
        self.want, self.sources, self.store, self.link = want, sources, store, link
        self.status, self.image = status or Status(), image or parts.frame_image
        self.files, self.new = os.path.join(store, "files"), os.path.join(store, "new")

    def key(self):
        try:
            with open(os.path.join(self.files, ".q1key"), encoding="utf-8") as f:
                return f.read()
        except OSError:
            return None

    def ready(self, whole=False):
        """Whether files/ is this list's, and there. whole: each file read again."""
        return self.key() == self.want["key"] and \
            all(good(os.path.join(self.files, p), n, sha if whole else None) for p, _, n, sha in self.want["files"]) and \
            all(os.path.islink(os.path.join(self.files, p)) for p, _ in self.want["links"])

    def room(self, need):
        """Room for need bytes, or NoRoom."""
        free = shutil.disk_usage(self.store).free
        if free < need + MARGIN:
            raise NoRoom("Linux games need %d MB more room" % -(-(need + MARGIN - free) // 1000000))

    def take_over(self):
        """The files that are here already, in new/ or in the version in use, whatever ended the last run. Those still to be had."""
        left = []
        for f in self.want["files"]:
            p, _, n, sha = f
            to, old = os.path.join(self.new, p), os.path.join(self.files, p)
            if good(to, n, sha):
                continue
            os.makedirs(os.path.dirname(to), exist_ok=True)
            if good(old, n, sha):
                if os.path.lexists(to):
                    os.remove(to)
                os.link(old, to)
            else:
                left.append(f)
        return left

    def download(self, left):
        with self.image(self.sources["steam_frame_ota"], os.path.join(self.store, "dl"), Remote(), threads=16, ahead=48, cache=128) as (im, r):
            # where the folders and the files' places are, all asked for at once: one after the other, each answer names the next
            r.plan([(o, 1) for o in self.want.get("index", []) if o < r.size])
            todo = []
            for p, mode, n, sha in left:
                node = im.lookup("/%s/%s" % (self.want["from"], p))
                todo.append((im.ranges(node), node, p, mode, n, sha))
            todo.sort(key=lambda t: t[0][:1])  # as they lie in the image: a piece holds several files
            r.plan([x for t in todo for x in t[0]])
            for _, node, p, mode, n, sha in todo:
                to = os.path.join(self.new, p)
                h, at = hashlib.sha256(), 0
                with open(to + PART, "wb") as f:
                    for off, data in im.extents(node):
                        data = data[:n - off]
                        for b in (bytes(off - at), data):
                            f.write(b)
                            h.update(b)
                        at = off + len(data)
                    f.write(bytes(n - at))
                    h.update(bytes(n - at))
                if h.hexdigest() != sha:
                    os.remove(to + PART)
                    raise Error("%s is not the file that linux-x86.json names" % p)
                os.chmod(to + PART, mode)
                os.replace(to + PART, to)
                self.status.add(n)

    def put_link(self):
        """FEX-Emu's folder leads to ours. Another one that is there, somebody's own, stays."""
        if os.path.lexists(self.link) and not (os.path.islink(self.link) and
                                               (os.readlink(self.link) == self.files or not os.path.exists(self.link))):
            log("%s is somebody's own: left alone" % self.link)
            return
        if os.path.islink(self.link) and os.readlink(self.link) == self.files:
            return
        os.makedirs(os.path.dirname(self.link), exist_ok=True)
        if os.path.lexists(self.link + PART):
            os.remove(self.link + PART)
        os.symlink(self.files, self.link + PART)
        os.replace(self.link + PART, self.link)

    def fetch(self, whole=False):
        """Everything there, checked, and FEX-Emu's folder leading to it. Returns the number of files downloaded."""
        n = 0
        if not self.ready(whole):
            os.makedirs(self.new, exist_ok=True)
            total = sum(f[2] for f in self.want["files"])
            left = self.take_over()
            self.status.total, self.status.done = total, total - sum(f[2] for f in left)
            if left:
                self.room(sum(f[2] for f in left))
                self.status.say("fetching", "getting what Linux games need: %d files, %d MB" % (len(left), sum(f[2] for f in left) / 1e6))
                self.download(left)
                n = len(left)
            for p, to in self.want["links"]:
                at = os.path.join(self.new, p)
                os.makedirs(os.path.dirname(at), exist_ok=True)
                if os.path.lexists(at):
                    os.remove(at)
                os.symlink(to, at)
            # (what an older list had and this one has not)
            keep = {p for p, *_ in self.want["files"] + self.want["links"]}
            for d, _, names in os.walk(self.new):
                for x in names:
                    p = os.path.join(d, x)
                    if os.path.relpath(p, self.new).replace(os.sep, "/") not in keep:
                        os.remove(p)
            with open(os.path.join(self.new, ".q1key"), "w", encoding="utf-8") as f:
                f.write(self.want["key"])
            os.sync()  # all of it on the disk before it has its name
            self.gone(self.files)
            os.rename(self.new, self.files)
            self.gone(os.path.join(self.store, "dl"))
        self.put_link()
        self.status.say("ready", "Linux games have what they need", fetched=n)
        return n

    def gone(self, folder):
        """folder away: out of the way under another name first, so that what is left of it after a power cut is never taken for it."""
        old = os.path.join(self.store, "old")
        for x in (old, folder):
            if os.path.lexists(x):
                if x != old:
                    os.rename(x, old)
                shutil.rmtree(old)

    def remove(self):
        if os.path.islink(self.link) and os.readlink(self.link) == self.files:
            os.remove(self.link)
        for x in ("files", "new", "dl"):
            self.gone(os.path.join(self.store, x))


def forced(switch):
    try:
        with open(switch, encoding="utf-8") as f:
            return f.read() == "forced"
    except OSError:
        return False


def main(argv=None, component=None, misses=kernel_misses):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0], formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument("command", choices=("on", "off", "fetch", "verify", "status"))
    ap.add_argument("--force", action="store_true", help="on: whatever the kernel lacks")
    a = ap.parse_args(argv)
    if component is None:
        with open(os.path.join(HERE, "sources.json"), encoding="utf-8") as f:
            component = Component(read_list(), json.load(f))
    c, switch = component, os.path.join(component.store, "on")
    if a.command == "status":
        lacks = misses()
        print("switched %s; %s%s" % ("on" if os.path.exists(switch) else "off", "fetched" if c.ready() else "not fetched",
                                     "; this kernel lacks: " + ", ".join(lacks) if lacks else ""))
        return 0
    os.makedirs(c.store, exist_ok=True)
    with open(os.path.join(c.store, "lock"), "w") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as e:
            if e.errno not in (errno.EAGAIN, errno.EACCES):
                raise
            print("quest1-linux-x86: another one is at work", file=sys.stderr)
            return 1
        if a.command == "off":
            if os.path.exists(switch):
                os.remove(switch)
            c.remove()
            c.status.say("off", "off, and nothing left of it")
            return 0
        lacks = [] if a.force or forced(switch) else misses()
        if lacks:
            c.status.say("kernel", "this kernel lacks what FEX needs: %s" % ", ".join(lacks))
            return 3
        if a.command == "on":
            with open(switch, "w") as f:
                f.write("forced" if a.force else "")
            return 0
        try:
            c.fetch(whole=a.command == "verify")
        except NoRoom as e:
            c.status.say("no-room", str(e))
            return 1
        except (Error, frame_ota.Error, btrfsread.Error, OSError) as e:
            c.status.say("waiting", "%s; what is here stays, tried again later" % e)
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
