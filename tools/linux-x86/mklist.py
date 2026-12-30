#!/usr/bin/env python3
"""Makes installer/linux-x86.json: the files of the Steam Frame's x86 root file system that a Linux game for PCs needs here
(docs/linux-x86.md, "What is taken").

    python3 mklist.py [--bundle FILE.raucb] [--pieces DIR] [--keep DIR] OUT.json

The Frame has it whole at /usr/share/guestos/fex-mesa (996 MB); FEX and Steam's container want an x86 C library and the entry points of the
graphics from it. This walks what each library asks for (DT_NEEDED) from the few that Steam's container looks for by name (SEEDS: read in
steam-runtime-tools, pressure-vessel/runtime.c), and leaves Mesa's drivers out: OpenGL and Vulkan go to the headset's own through FEX's thunks.
What it reads is downloaded from Valve's public server and only looked at: sizes, sha256, links. Needs libzstd. --keep: a folder that keeps
the files, to try them; --pieces: one that keeps what was downloaded, for the next run. Run it again when installer/sources.json moves to another image of the Frame (tests/test_linux_x86.py says so)."""
import argparse, fnmatch, hashlib, json, os, posixpath, stat, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
INSTALLER = os.path.join(HERE, "..", "..", "installer")
sys.path.insert(0, INSTALLER)
import btrfsread, frame_ota
from q1net import METER, Remote, fetch, log

ROOT = "usr/share/guestos/fex-mesa"
LIBS = ("usr/lib", "usr/lib32")  # x86-64, i386
# what pressure-vessel looks for in a graphics provider, by name. Not there: Mesa's own (libGLX_mesa, libEGL_mesa, the drivers), as nothing of theirs
# drives an Adreno 540; VA-API and VDPAU, which the Frame's own graphics_provider.json switches off; what the container has as well (OpenSSL...)
SEEDS = ("ld-linux-x86-64.so.2", "ld-linux.so.2", "libc.so.6", "libm.so.6", "libdl.so.2", "libpthread.so.0", "librt.so.1", "libresolv.so.2",
         "libutil.so.1", "libanl.so.1", "libBrokenLocale.so.1", "libnsl.so.1", "libmvec.so.1", "libthread_db.so.1",
         "libnss_compat.so.2", "libnss_db.so.2", "libnss_dns.so.2", "libnss_files.so.2",
         "libGL.so.1", "libGLX.so.0", "libGLdispatch.so.0", "libOpenGL.so.0", "libEGL.so.1", "libGLESv2.so.2", "libvulkan.so.1", "libdrm.so.2",
         "libsystemd.so.0", "libudev.so.1",
         # A stub of Mesa's that is here for what it asks for: libstdc++. The container takes that from the provider only with a driver that
         # needs it, and its own is too old for FEX's thunks (GLIBCXX_3.4.29, sniper has 3.4.28: measured 2026-12-30). Every *_dri.so counts as one
         "dri/libdril_dri.so")
PROGRAMS = ("ldconfig", "ldd", "locale", "localedef", "getconf", "getent", "iconv",  # pressure-vessel's glibc_executables
            "bash", "sh", "env", "uname", "true", "cat", "ls")  # a shell, and enough to say on the headset that it works
FILES = ("graphics_provider.json", "etc/ld.so.cache", "etc/ld.so.conf", "etc/os-release", "usr/lib/os-release", "etc/arch-release", "etc/steamos-release",
         "etc/nsswitch.conf", "etc/passwd", "etc/group", "etc/host.conf", "etc/gai.conf")
TREES = ("usr/lib/gconv", "usr/lib32/gconv", "usr/lib/locale")
# never, whatever asks for them
NEVER = ("libLLVM*", "libgallium*", "libvulkan_*", "libGLX_mesa*", "libEGL_mesa*", "libgo.so*", "libgphobos*", "libgdruntime*", "libgfortran*")


def needed(data):
    """The DT_NEEDED names of an ELF file, 32 or 64 bits (little-endian); none if it is something else."""
    if data[:4] != b"\x7fELF":
        return []
    big = data[4] == 2
    phoff, = struct.unpack_from("<Q", data, 32) if big else struct.unpack_from("<I", data, 28)
    size, count = struct.unpack_from("<HH", data, 54 if big else 42)
    loads, dyn = [], None
    for i in range(count):
        p = phoff + i * size
        typ = struct.unpack_from("<I", data, p)[0]
        off, addr, n = struct.unpack_from("<QQ8xQ", data, p + 8) if big else struct.unpack_from("<II4xI", data, p + 4)
        if typ == 1:
            loads.append((addr, off, n))
        elif typ == 2:
            dyn = (off, n)
    if not dyn:
        return []
    tags = list(struct.iter_unpack("<qQ" if big else "<iI", data[dyn[0]:dyn[0] + dyn[1]]))
    strings = next((v for t, v in tags if t == 5), 0)
    base = next((strings - a + o for a, o, n in loads if a <= strings < a + n), strings)
    return [data[base + v:data.index(b"\0", base + v)].decode() for t, v in tags if t == 1]


class Tree:
    """The Frame's folder: what is at a path, links followed inside it."""

    def __init__(self, im):
        self.im, self.kids = im, {"": dict((os.fsdecode(n), c) for n, c in im.children(im.lookup("/" + ROOT)))}
        self.files, self.links, self.dirs = {}, {}, {}

    def node(self, path):
        folder, name = posixpath.split(path)
        if folder not in self.kids:
            n = self.node(folder)
            self.kids[folder] = dict((os.fsdecode(x), c) for x, c in self.im.children(n)) if n else {}
        return self.kids[folder].get(name)

    def take(self, path):
        """path, and what it leads to, into the list. The regular file's data, or None: a folder, or nothing there."""
        parts, at = path.split("/"), ""
        for i, name in enumerate(parts):
            here = at + "/" + name if at else name
            n = self.node(here)
            if n is None:
                return None
            st = self.im.inode(n)
            if stat.S_ISLNK(st["mode"]):
                to = b"".join(b for _, b in self.im.extents(n))[:st["size"]].decode()
                self.links[here] = to
                # (never out of the folder: an absolute link is one of the x86 system's own root)
                full = posixpath.normpath(posixpath.join("" if to.startswith("/") else at, to.lstrip("/"), *parts[i + 1:]))
                return None if full.startswith("..") else self.take(full)
            if stat.S_ISREG(st["mode"]):
                if here not in self.files:
                    self.im.r.plan(self.im.ranges(n))
                    data = b"".join(self.whole(n, st["size"]))
                    self.files[here] = (stat.S_IMODE(st["mode"]), data)
                return self.files[here][1]
            at = here
        return None

    def whole(self, node, size):
        pos = 0
        for off, b in self.im.extents(node):
            yield bytes(off - pos)
            yield b[:size - off]
            pos = off + min(len(b), size - off)
        yield bytes(size - pos)

    def under(self, path):
        for name, child in sorted(self.im_children(path)):
            p = path + "/" + name
            if stat.S_ISDIR(self.im.inode(child)["mode"]):
                yield from self.under(p)
            else:
                yield p

    def im_children(self, path):
        self.node(path + "/x")
        return self.kids[path].items()


def choose(tree):
    """Everything that is taken, into tree; what a library asks for and is not there."""
    lost = set()
    for p in FILES:
        tree.take(p)
    for p in ("bin", "lib", "lib64", "sbin", "usr/lib64", "usr/sbin"):
        tree.take(p)
    for p in TREES:
        for f in tree.under(p):
            tree.take(f)
    todo = [("usr/lib", "usr/bin/" + p) for p in PROGRAMS] + [(d, d + "/" + s) for d in LIBS for s in SEEDS]
    seen = set()
    while todo:
        d, p = todo.pop(0)
        if p in seen or any(fnmatch.fnmatch(posixpath.basename(p), n) for n in NEVER):
            continue
        seen.add(p)
        data = tree.take(p)
        if data is None:
            lost.add(p)
            continue
        todo += [(d, d + "/" + n) for n in needed(data)]  # (d: a library of dri/ asks for those of the folder above)
    return sorted(lost)


def kept(load, folder):
    """load, of q1net.Pieces, with the pieces kept in folder."""
    def get(i):
        p = os.path.join(folder, "%d" % i)
        if os.path.exists(p):
            with open(p, "rb") as f:
                return f.read()
        data = load(i)
        with open(p + ".new", "wb") as f:
            f.write(data)
        os.replace(p + ".new", p)
        return data
    return get


def index(r, paths):
    """Where the image is read to find these files and where their data are: the start of each piece."""
    seen, piece = set(), r.piece
    r.piece = lambda i: (seen.add(i), piece(i))[1]
    im = btrfsread.Image(r)
    for p in paths:
        im.ranges(im.lookup("/%s/%s" % (ROOT, p)))
    r.piece = piece
    return sorted(r.start(i) for i in seen)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out")
    ap.add_argument("--bundle", help="the Frame's bundle, if it is here already")
    ap.add_argument("--keep", help="a folder that keeps the files")
    ap.add_argument("--pieces", help="a folder that keeps the pieces of the image")
    a = ap.parse_args()
    with open(os.path.join(INSTALLER, "sources.json"), encoding="utf-8") as f:
        s = json.load(f)["steam_frame_ota"]
    name = "deckard-%s-%s.raucb" % (s["buildid"], s["version"])
    bundle = fetch(s["base"] + s["buildid"] + "/" + name, a.bundle or name, s["raucb_sha256"])
    r, _ = frame_ota.rootfs(s, bundle, Remote(), threads=8, ahead=16, cache=512)
    if a.pieces:
        os.makedirs(a.pieces, exist_ok=True)
        r.load = kept(r.load, a.pieces)
    tree = Tree(btrfsread.Image(r))
    lost = choose(tree)
    first = index(r, sorted(tree.files))
    r.close()
    files = [[p, m, len(d), hashlib.sha256(d).hexdigest()] for p, (m, d) in sorted(tree.files.items())]
    head = {"comment": "The files of the Steam Frame's x86 root file system that a Linux game for PCs needs on this headset (docs/linux-x86.md). "
                       "Made by tools/linux-x86/mklist.py, not by hand. files: path, mode, size, sha256; links: path, target; "
                       "index: where the image is read to find them, only to ask for all of that at once.",
            "from": ROOT, "rootfs_sha256": s["rootfs_sha256"], "index": first}
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write("{\n" + "".join(" %s: %s,\n" % (json.dumps(k), json.dumps(v)) for k, v in head.items()))
        for i, (k, rows) in enumerate((("links", sorted(map(list, tree.links.items()))), ("files", files))):
            f.write(" %s: [\n%s\n ]%s\n" % (json.dumps(k), ",\n".join("  " + json.dumps(x) for x in rows), "," if not i else ""))
        f.write("}\n")
    if a.keep:
        for p, (m, d) in tree.files.items():
            q = os.path.join(a.keep, p)
            os.makedirs(os.path.dirname(q), exist_ok=True)
            with open(q, "wb") as f:
                f.write(d)
            os.chmod(q, m)
        for p, to in tree.links.items():
            q = os.path.join(a.keep, p)
            os.makedirs(os.path.dirname(q), exist_ok=True)
            os.path.lexists(q) or os.symlink(to, q)
    log("%d files, %.1f MB, %d links; %.1f MB downloaded; not there: %s" % (
        len(files), sum(f[2] for f in files) / 1e6, len(tree.links), METER.n / 1e6, " ".join(lost) or "nothing"))


if __name__ == "__main__":
    main()
