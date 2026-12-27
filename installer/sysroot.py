"""How versions of the system live side by side on userdata, and how a new one is made without touching the one that
runs (docs/updates.md). initrd/rootsel.sh is the other half: it picks the version to boot and puts its root together.

    /quest1/roots/<id>/            a whole version (/usr, /etc, /opt...); .complete once it is finished
    /quest1/boot/                  default, previous, try, failed, last (rootsel.sh); tried: the last new version and its release
    /quest1/update/                the work folder of the install or update in progress
    /home /root /var /data /srv    shared by all versions, never replaced

A version is made from the one in use by hard links: a file both have is stored once, so a version costs its folders and
what changed. Everything that then runs or writes in it (pacman, our install scripts) goes through an overlay: a program
that rewrites a file in place would otherwise change it in the version in use too. The overlay's writes are then moved
in by renames, which can be started again from the top after a power cut."""
import contextlib, errno, hashlib, json, os, re, shutil, stat, subprocess, sys, time

from q1net import Error, log

Q = "quest1"
LEGACY = "legacy"                       # the first installer's system: /usr, /etc... at the top of the file system
SHARED = ["home", "root", "var", "data", "srv"]
EMPTY = ["proc", "sys", "dev", "run", "tmp", "sysroot"]
# the top of a legacy system: what belongs to the version. Anything else there but SHARED (a folder the user made) stays
# where it is and is shared
SYSTEM = {"usr", "etc", "opt", "bin", "sbin", "lib", "lib64", "boot", "mnt", "media", "vendor", "system", "android",
          "firmware", "apex", "persist"}
OWN = "usr/lib/quest1"                  # our folder in a version
PACMAN = OWN + "/pacman"                # its /var/lib/pacman: what is installed belongs to the version
SEED = OWN + "/seed"                    # its files in the shared folders (rootsel.sh q1_seed)
OURS = OWN + "/ours.json"               # what our install scripts made and changed
MANIFEST = OWN + "/manifest.json"       # every file they wrote, with what it is (parts.py record)
PRISTINE = OWN + "/pristine"            # the files they changed, as their package had them
CARRY = OWN + "/carry.json"             # what the old version's /etc, /usr/local, /opt held then (carry())
TRIES = 3


def fsync_dir(path):
    fd = os.open(path, os.O_RDONLY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def put(path, text):
    """A small file written so that a power cut leaves the old or the new one."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + ".new", "w", newline="\n") as f:
        f.write(text)
        f.flush()
        os.fsync(f.fileno())
    os.replace(path + ".new", path)
    if os.name == "posix":
        fsync_dir(os.path.dirname(path))


def run(*cmd, **kw):
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **kw)
    if p.returncode:
        raise Error("%s failed (%d): %s" % (" ".join(cmd), p.returncode, p.stdout.decode("utf-8", "replace").strip()))
    return p.stdout.decode("utf-8", "replace")


def mounts_under(path):
    """The mount points at path or below it."""
    if not os.path.exists("/proc/self/mountinfo"):
        return []
    path = os.path.realpath(path)
    with open("/proc/self/mountinfo") as f:
        pts = [l.split()[4].replace("\\040", " ") for l in f]
    return sorted(p for p in pts if p == path or p.startswith(path + "/"))


def is_mount(path):
    """os.path.ismount does not see a folder mounted elsewhere on its own file system, which is all we do."""
    return os.path.realpath(path) in mounts_under(path)


def rmtree(path):
    """path gone, whatever it is. Never through a mount: the work folder has the user's /home mounted in it at times."""
    if os.path.islink(path) or os.path.isfile(path):
        os.remove(path)
    elif os.path.isdir(path):
        if mounts_under(path):
            raise Error("%s is mounted: nothing deleted" % mounts_under(path)[0])
        shutil.rmtree(path)
    elif os.path.lexists(path):
        os.remove(path)


def du(path):
    """Bytes a tree takes, a file with several links counted once."""
    n, seen = 0, set()
    for root, dirs, files in os.walk(path):
        for f in dirs + files:
            st = os.lstat(os.path.join(root, f))
            if st.st_nlink > 1 and not stat.S_ISDIR(st.st_mode):
                if (st.st_dev, st.st_ino) in seen:
                    continue
                seen.add((st.st_dev, st.st_ino))
            n += st.st_blocks * 512
    return n


def free_space(path):
    s = os.statvfs(path)
    return s.f_bavail * s.f_frsize if os.geteuid() else s.f_bfree * s.f_frsize


def signature(path):
    """What a file is, as one string: kind, mode, contents; None when it does not exist."""
    try:
        st = os.lstat(path)
    except OSError:
        return None
    if stat.S_ISLNK(st.st_mode):
        return "l:" + os.readlink(path)
    if stat.S_ISREG(st.st_mode):
        h = hashlib.sha256()
        with open(path, "rb") as f:
            for b in iter(lambda: f.read(1 << 20), b""):
                h.update(b)
        return "f%o:%s" % (stat.S_IMODE(st.st_mode), h.hexdigest())
    return "d" if stat.S_ISDIR(st.st_mode) else "o"


def signatures(top):
    """{relative path: signature} of the files and links under top."""
    out = {}
    for root, dirs, files in os.walk(top):
        for n in files + [d for d in dirs if os.path.islink(os.path.join(root, d))]:
            p = os.path.join(root, n)
            out[os.path.relpath(p, top)] = signature(p)
    return out


# --- copying trees ------------------------------------------------------------------------------------------------

def copy_meta(src, dst, link=False):
    st = os.lstat(src)
    os.chown(dst, st.st_uid, st.st_gid, follow_symlinks=False)
    for n in os.listxattr(src, follow_symlinks=False):
        if not n.startswith("trusted.overlay."):
            with contextlib.suppress(OSError):
                os.setxattr(dst, n, os.getxattr(src, n, follow_symlinks=False), follow_symlinks=False)
    if not link:
        os.chmod(dst, stat.S_IMODE(st.st_mode))
    os.utime(dst, ns=(st.st_atime_ns, st.st_mtime_ns), follow_symlinks=False)


def copy_one(src, dst):
    """A file or link, copied (not linked), its attributes kept, in place at once."""
    tmp = dst + ".q1new"
    rmtree(tmp)
    if os.path.islink(src):
        os.symlink(os.readlink(src), tmp)
        copy_meta(src, tmp, link=True)
    else:
        shutil.copyfile(src, tmp)
        copy_meta(src, tmp)
    if os.path.isdir(dst) and not os.path.islink(dst):
        rmtree(dst)
    os.replace(tmp, dst)


def clone(src, dst, link=True, skip=()):
    """The tree src as dst: its files hard-linked (link) or copied; skip: names left out at the top."""
    os.makedirs(dst, exist_ok=True)
    with os.scandir(src) as it:
        entries = [e for e in it if e.name not in skip]
    for e in entries:
        d = os.path.join(dst, e.name)
        if e.is_dir(follow_symlinks=False):
            clone(e.path, d, link)
        elif e.is_symlink() or e.is_file(follow_symlinks=False):
            if link:
                try:
                    os.link(e.path, d, follow_symlinks=False)
                    continue
                except OSError as x:
                    if x.errno not in (errno.EMLINK, errno.EPERM, errno.EXDEV):
                        raise
            copy_one(e.path, d)
    copy_meta(src, dst)


# --- overlay layers -----------------------------------------------------------------------------------------------

def is_whiteout(st):
    return stat.S_ISCHR(st.st_mode) and st.st_rdev == 0


def overlay_options():
    """New kernels can record a moved folder or a file's attributes instead of copying it: merge() needs plain copies.
    Linux 4.4 has none of these options (and refuses them)."""
    p = "/sys/module/overlay/parameters/"
    return "".join(",%s=off" % o for o in ("redirect_dir", "metacopy", "index") if os.path.exists(p + o))


def merge(upper, dst):
    """What an overlay wrote (upper) moved into the folder it covered (dst). Started again after an interruption, it
    goes on with what is left in upper."""
    with os.scandir(upper) as it:
        names = sorted(e.name for e in it)
    for n in names:
        u, d = os.path.join(upper, n), os.path.join(dst, n)
        st = os.lstat(u)
        if is_whiteout(st):  # deleted
            rmtree(d)
            os.remove(u)
        elif stat.S_ISDIR(st.st_mode):
            if os.path.islink(d) or (os.path.lexists(d) and not os.path.isdir(d)):
                os.remove(d)
            opaque = [a for a in os.listxattr(u) if a == "trusted.overlay.opaque" and os.getxattr(u, a) == b"y"]
            if opaque:  # a new folder in the place of an old one: the old contents go, once
                rmtree(d)
                os.mkdir(d)
                os.removexattr(u, opaque[0])
            os.makedirs(d, exist_ok=True)
            merge(u, d)
            copy_meta(u, d)
            os.rmdir(u)
        else:
            if os.path.isdir(d) and not os.path.islink(d):
                rmtree(d)
            for a in os.listxattr(u, follow_symlinks=False):
                if a.startswith("trusted.overlay."):
                    os.removexattr(u, a, follow_symlinks=False)
            os.replace(u, d)


def written(upper):
    """The files and links an overlay's upper folder holds, relative paths; whiteouts and folders left out."""
    out = []
    for root, dirs, files in os.walk(upper):
        for n in files + [d for d in dirs if os.path.islink(os.path.join(root, d))]:
            p = os.path.join(root, n)
            if not is_whiteout(os.lstat(p)):
                out.append(os.path.relpath(p, upper))
    return sorted(out)


# the command runs with its own processes, mounts, network and /dev: our install scripts also run on live systems, where
# they reload udev, sysctl or a service; from here none of it reaches the system that runs, and what a program leaves
# behind (gpg-agent, from pacman-key --init) ends with it. SYSTEMD_OFFLINE: systemctl knows a chroot by its own process 1,
# which is in the chroot here, and would look for a running systemd. $1: the root, then the command
ENTER = r"""
set -e
m=$1; shift
mkdir -p "$m/proc" "$m/sys" "$m/dev" "$m/run" "$m/tmp"
mount -t proc proc "$m/proc"
mount -o bind "$m/proc/sys" "$m/proc/sys"
mount -o remount,ro,bind "$m/proc/sys"
mount -t sysfs -o ro sysfs "$m/sys" 2>/dev/null || true
mount -t tmpfs -o mode=755 tmpfs "$m/dev"
mount -t tmpfs -o mode=755 tmpfs "$m/run"
mount -t tmpfs -o mode=1777 tmpfs "$m/tmp"
for n in "null 3" "zero 5" "full 7" "random 8" "urandom 9"; do set -- $n "$@"; mknod -m 666 "$m/dev/$1" c 1 $2; shift 2; done
mknod -m 666 "$m/dev/tty" c 5 0
mkdir -p "$m/dev/pts" "$m/dev/shm"
mount -t devpts -o newinstance,ptmxmode=0666,mode=620 devpts "$m/dev/pts" 2>/dev/null || true
ln -s pts/ptmx "$m/dev/ptmx"
chmod 1777 "$m/dev/shm"
ln -s /proc/self/fd "$m/dev/fd"; ln -s fd/0 "$m/dev/stdin"; ln -s fd/1 "$m/dev/stdout"; ln -s fd/2 "$m/dev/stderr"
if [ -n "$Q1_TREE" ]; then
	mkdir -p "$m/run/$Q1_AT"
	mount -o bind "$Q1_TREE" "$m/run/$Q1_AT"
	[ "$Q1_AT" = q1pkgs ] || mount -o remount,ro,bind "$m/run/$Q1_AT"
fi
exec chroot "$m" /usr/bin/env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin HOME=/root LANG=C.UTF-8 \
	SYSTEMD_OFFLINE=1 SYSTEMD_IN_CHROOT=1 QUEST1_LAYOUT=full "$@"
"""


def enter(root, *cmd, tree=None, at="q1src", on_line=None):
    """A command in the root, in an arm64 chroot of its own (see ENTER); tree: a folder seen as /run/<at>, read-only
    (but the package cache, q1pkgs, which pacman wants to write to).
    on_line(line): true when the line needs no printing."""
    log("$ chroot", *cmd)
    # stdin /dev/null, never closed: pacman hands its hooks their targets on a pipe, and with fd 0 closed that pipe takes
    # fd 0 and the hooks read nothing ("read: 0: read error: Bad file descriptor")
    p = subprocess.Popen(["unshare", "-m", "-p", "-n", "-f", "sh", "-c", ENTER, "sh", root, *cmd],
                         env=dict(os.environ, Q1_TREE=tree or "", Q1_AT=at), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True, errors="replace")
    tail = []
    for line in p.stdout:
        tail = (tail + [line.rstrip()])[-8:]
        if not (on_line and on_line(line)):
            print(line, end="", flush=True)
    if p.wait():
        raise Error("%s failed (%d): %s" % (" ".join(cmd[:4]), p.returncode, " / ".join(tail)))


class Sysroot:
    """The file system that holds the versions; top: where it is mounted (/sysroot in a running system)."""

    def __init__(self, top):
        self.top = os.path.realpath(top)
        self.boot, self.work = self.p(Q, "boot"), self.p(Q, "update")

    def p(self, *parts):
        return os.path.join(self.top, *parts)

    # --- the versions ---
    def get(self, name):
        """The words of a boot/ file, [] without one."""
        try:
            with open(os.path.join(self.boot, name)) as f:
                return f.read().split()
        except OSError:
            return []

    def set(self, name, *words):
        put(os.path.join(self.boot, name), " ".join(str(w) for w in words) + "\n")

    def unset(self, name):
        with contextlib.suppress(FileNotFoundError):
            os.remove(os.path.join(self.boot, name))
            fsync_dir(self.boot)

    def path(self, vid):
        return self.top if vid == LEGACY else self.p(Q, "roots", vid)

    def valid(self, vid):
        """As rootsel.sh's q1_valid."""
        if not vid or not re.fullmatch("[0-9a-z-]+", vid):
            return False
        return os.path.isfile(os.path.join(self.path(vid), "usr/lib/systemd/systemd")) and \
            (vid == LEGACY or os.path.isfile(self.p(Q, "roots", vid, ".complete")))

    def versions(self):
        d = self.p(Q, "roots")
        ids = [v for v in (os.listdir(d) if os.path.isdir(d) else []) if re.fullmatch("[0-9]+-[0-9a-z]+", v)]
        ids.sort(key=lambda v: int(v.split("-")[0]))
        return ([LEGACY] if self.valid(LEGACY) else []) + ids

    def current(self):
        """The version in use: the default one (an update waiting for its first start is not)."""
        v = (self.get("default") or [None])[0]
        return v if self.valid(v) else LEGACY if self.valid(LEGACY) else None

    def running(self):
        """The version this system started from (initrd/init writes it), None when nothing of ours runs from here."""
        try:
            with open("/run/quest1-root") as f:
                v = f.read().strip()
        except OSError:
            return None
        return v if is_mount("/sysroot") and os.path.samefile("/sysroot", self.top) or v == LEGACY else None

    def new_id(self, commit):
        last = [int(v.split("-")[0]) for v in self.versions() if v != LEGACY]
        return self.id_of(max(last + [0]) + 1, commit)

    @staticmethod
    def id_of(n, commit):
        return "%d-%s" % (n, re.sub("[^0-9a-z]", "", commit.lower())[:7] or "local")

    def shared(self, vid):
        try:
            with open(os.path.join(self.path(vid), OWN, "shared")) as f:
                return f.read().split()
        except OSError:
            return list(SHARED)

    def info(self, vid):
        """The version's own description (its components), {} for a legacy one."""
        try:
            with open(os.path.join(self.path(vid), OWN, "components.json")) as f:
                return json.load(f)
        except (OSError, ValueError):
            return {}

    # --- making one ---
    def begin(self, vid):
        """An empty version."""
        d = self.path(vid)
        rmtree(d)
        os.makedirs(d)
        os.chmod(d, 0o755)
        for n in EMPTY + SHARED:
            os.mkdir(os.path.join(d, n), 0o1777 if n == "tmp" else 0o755)
            os.chmod(os.path.join(d, n), 0o1777 if n == "tmp" else 0o755)
            if n in SHARED:
                os.makedirs(self.p(n), exist_ok=True)
        os.makedirs(os.path.join(d, PACMAN, "local"))
        put(os.path.join(d, OWN, "shared"), "\n".join(SHARED) + "\n")
        return d

    def derive(self, old, vid):
        """A version that starts as the one called old, by hard links. /etc and pacman's database are copied: programs
        rewrite files of theirs in place while the system runs."""
        src, d = self.path(old), self.begin(vid)
        shared = self.shared(old)
        if old == LEGACY:
            names = sorted(os.listdir(src))
            shared += [n for n in names if n not in SYSTEM and n not in SHARED + EMPTY + [Q, "lost+found", "userdata"] and
                       os.path.isdir(os.path.join(src, n)) and not os.path.islink(os.path.join(src, n))]
            names = [n for n in names if n in SYSTEM]
        else:
            names = [n for n in sorted(os.listdir(src)) if n not in shared + EMPTY + [".complete"]]
        for n in shared:
            os.makedirs(os.path.join(d, n), exist_ok=True)
        for n in names:
            s, t = os.path.join(src, n), os.path.join(d, n)
            rmtree(t)
            if os.path.islink(s):
                os.symlink(os.readlink(s), t)
            elif os.path.isdir(s):
                clone(s, t, link=n != "etc")
        # pacman's database: its own copy
        rmtree(os.path.join(d, PACMAN))
        db = os.path.join(src, "var/lib/pacman") if old == LEGACY else os.path.join(src, PACMAN)
        clone(db, os.path.join(d, PACMAN), link=False, skip=("db.lck",))
        put(os.path.join(d, OWN, "shared"), "\n".join(shared) + "\n")
        for f in (CARRY, SEED):
            rmtree(os.path.join(d, f))
        put(os.path.join(d, CARRY), json.dumps({"from": old, "time": time.time(), "files": self.by_hand(src),
                                                "etc": signatures(os.path.join(src, "etc"))}))
        return d

    @contextlib.contextmanager
    def root(self, vid, layer=False):
        """The version's root as the system will see it, mounted in the work folder. layer: under an overlay, whose
        writes land in <work>/up ("@": the version's own, else a folder per shared one) and are moved in by commit()."""
        d, m, up, wk = self.path(vid), os.path.join(self.work, "mnt"), os.path.join(self.work, "up"), \
            os.path.join(self.work, "wk")
        self.unmount(m)
        os.makedirs(m, exist_ok=True)
        if layer:
            for x in (up, wk):
                rmtree(x)
                os.makedirs(x)

        def mount(low, at, name):
            if not layer:
                run("mount", "--bind", low, at)
                return
            u, w = os.path.join(up, name), os.path.join(wk, name)
            os.makedirs(u)
            os.makedirs(w)
            copy_meta(low, u)
            run("mount", "-t", "overlay", "overlay", "-o", "lowerdir=%s,upperdir=%s,workdir=%s%s" %
                (low, u, w, overlay_options()), at)
        try:
            mount(d, m, "@")
            for n in self.shared(vid):
                os.makedirs(os.path.join(m, n), exist_ok=True)
                os.makedirs(self.p(n), exist_ok=True)
                mount(self.p(n), os.path.join(m, n), n)
            os.makedirs(os.path.join(m, "var/lib/pacman"), exist_ok=True)
            run("mount", "--bind", os.path.join(m, PACMAN), os.path.join(m, "var/lib/pacman"))
            yield m
        finally:
            self.unmount(m)

    def unmount(self, m):
        """Everything mounted at m or under it."""
        for p in reversed(mounts_under(m)):
            for i in range(50):
                if subprocess.run(["umount", p], stderr=subprocess.DEVNULL).returncode == 0:
                    break
                time.sleep(0.1)  # a process of the chroot that is just ending
            else:
                run("umount", "-l", p)

    # --- the layer's writes moved in ---
    # Not taken into the seed: the shared folders' own life (databases, logs, caches of programs that run)
    SEED_SKIP = ("var/lib/pacman", "var/cache/pacman", "var/log", "var/tmp", "var/run", "var/lock", "var/lib/NetworkManager",
                 "var/lib/bluetooth", "var/lib/dbus", "var/lib/private", "var/lib/systemd/random-seed",
                 "var/lib/flatpak/repo", "var/lib/quest1", "var/swap", "var/cache/ldconfig")

    def commit(self, vid):
        """The overlay's writes moved into the version; those in the shared folders become its seed (put in place when
        it first boots): the system in use must not see them. In /home and /root only what is new: never a file of the
        user. Can be started again after an interruption."""
        up, d = os.path.join(self.work, "up"), self.path(vid)
        for n in self.shared(vid):
            u = os.path.join(up, n)
            if not os.path.isdir(u):
                continue
            for rel in written(u):
                full = n + "/" + rel
                if any(full == s or full.startswith(s + "/") for s in self.SEED_SKIP):
                    continue
                if n not in ("var", "data") and os.path.lexists(self.p(full)):
                    continue
                self.seed_dirs(u, n, os.path.dirname(rel), d)
                t = os.path.join(d, SEED, full)
                for a in os.listxattr(os.path.join(u, rel), follow_symlinks=False):
                    if a.startswith("trusted.overlay."):
                        os.removexattr(os.path.join(u, rel), a, follow_symlinks=False)
                os.replace(os.path.join(u, rel), t)
        merge(os.path.join(up, "@"), d)
        os.sync()

    def seed_dirs(self, u, n, rel, d):
        """The folders of a seed file, with their owners and modes."""
        done = ""
        for part in [""] + [x for x in rel.split("/") if x]:
            done = os.path.join(done, part) if part else ""
            t = os.path.join(d, SEED, n, done) if done else os.path.join(d, SEED, n)
            if not os.path.isdir(t):
                os.makedirs(t)
                copy_meta(os.path.join(u, done) if done else u, t)

    def complete(self, vid):
        os.sync()
        put(os.path.join(self.path(vid), ".complete"), time.strftime("%Y-%m-%dT%H:%M:%S\n"))

    # --- old ones ---
    def remove(self, vid):
        """A version's files. A legacy one: its folders at the top of the file system; the shared ones stay."""
        if vid in self.get("default")[:1] + [self.running()]:
            raise Error("version %s is in use" % vid)
        if vid == LEGACY:
            sd = self.p("usr/lib/systemd/systemd")
            rmtree(sd)  # no longer a version from here on
            for n in SYSTEM:
                p = self.p(n)
                if os.path.lexists(p) and not is_mount(p):
                    rmtree(p)
            rmtree(self.p("var/lib/pacman/local"))
            rmtree(self.p(Q, "legacy-seed"))
            return
        d = self.path(vid)
        with contextlib.suppress(FileNotFoundError):
            os.remove(os.path.join(d, ".complete"))
            fsync_dir(d)
        rmtree(d)

    # --- what changed in the old version while the new one waited ---
    def carry(self, vid):
        """At the new version's first start: what the user (or a program) changed in the old one's /etc, /usr/local and
        /opt after the new one was made from it, e.g. a Wi-Fi network added before the restart. Returns the paths."""
        new = self.path(vid)
        f = os.path.join(new, CARRY)
        if not os.path.exists(f):
            return []
        with open(f) as h:
            rec = json.load(h)
        old, done = self.path(rec["from"]), []
        if os.path.isdir(old):
            now = signatures(os.path.join(old, "etc"))
            for rel in sorted(set(now) | set(rec["etc"])):
                if now.get(rel) == rec["etc"].get(rel):
                    continue
                t = os.path.join(new, "etc", rel)
                if rel not in now:
                    rmtree(t)
                else:
                    self.parents(os.path.join(old, "etc"), os.path.join(new, "etc"), os.path.dirname(rel))
                    copy_one(os.path.join(old, "etc", rel), t)
                done.append("etc/" + rel)
            had = set(rec["files"])
            for rel in self.by_hand(old):
                if rel not in had or os.lstat(os.path.join(old, rel)).st_mtime > rec["time"]:
                    self.parents(old, new, os.path.dirname(rel))
                    copy_one(os.path.join(old, rel), os.path.join(new, rel))
                    done.append(rel)
        os.sync()
        os.remove(f)
        return done

    @staticmethod
    def by_hand(root):
        """The files of the folders where a user puts things by hand; SteamVR's own is left out."""
        out = []
        for top in ("usr/local", "opt"):
            for r, dirs, files in os.walk(os.path.join(root, top)):
                if os.path.relpath(r, root) == "opt/steamvr":
                    dirs[:] = []
                    continue
                out += [os.path.relpath(os.path.join(r, n), root) for n in files]
        return sorted(out)

    @staticmethod
    def parents(src, dst, rel):
        cur = ""
        for part in [x for x in rel.split("/") if x]:
            cur = os.path.join(cur, part)
            if not os.path.isdir(os.path.join(dst, cur)):
                os.mkdir(os.path.join(dst, cur))
                copy_meta(os.path.join(src, cur), os.path.join(dst, cur))
