"""Read-only ext4, enough to copy files out of an Android partition image, a local file or one read piece by piece
from Meta's server (payload.py): Meta's `system` (the tracking stack, the GPU driver) and the Quest 2 firmware's
`system` and `system_ext` (hand tracking). Extents and the old block maps, linear and hashed directories (read
linearly: the hash blocks look like empty entries), regular files, directories and symbolic links (kept as links). No
journal replay (the images are made read-only), no inline data, no encryption: an image that uses them is refused.

    python3 ext4read.py IMAGE PATH DEST     copies PATH (a file or a tree) to DEST
"""
import fnmatch, os, stat, struct, sys

from q1net import FileReader
from treecopy import Entry, copy_tree

SB_OFF = 1024
EXT4_MAGIC = 0xEF53
INCOMPAT_64BIT, INCOMPAT_INLINE, INCOMPAT_ENCRYPT = 0x80, 0x8000, 0x10000
FL_EXTENTS, FL_INLINE = 0x80000, 0x10000000
EXTENT_MAGIC = 0xF30A


class Error(Exception):
    pass


class Ext4:
    def __init__(self, src):
        """src: an image's path, or a reader (read_at, plan)"""
        path = src if isinstance(src, str) else "image"
        self.r = FileReader(src) if isinstance(src, str) else src
        sb = self.read_at(SB_OFF, 1024)
        if struct.unpack_from("<H", sb, 56)[0] != EXT4_MAGIC:
            raise Error("%s: not an ext2/3/4 file system" % path)
        self.bs = 1024 << struct.unpack_from("<I", sb, 24)[0]
        self.first_data_block = struct.unpack_from("<I", sb, 20)[0]
        self.inodes_per_group = struct.unpack_from("<I", sb, 40)[0]
        rev = struct.unpack_from("<I", sb, 76)[0]
        self.inode_size = struct.unpack_from("<H", sb, 88)[0] if rev else 128
        incompat = struct.unpack_from("<I", sb, 96)[0]
        if incompat & (INCOMPAT_INLINE | INCOMPAT_ENCRYPT):
            raise Error("%s: inline data or encryption, not supported" % path)
        self.desc_size = struct.unpack_from("<H", sb, 254)[0] if incompat & INCOMPAT_64BIT else 32
        if self.desc_size < 32:
            self.desc_size = 32
        self.gdt = (self.first_data_block + 1) * self.bs

    def read_at(self, off, n):
        d = self.r.read_at(off, n)
        if len(d) != n:
            raise Error("short read at %d" % off)
        return d

    def block(self, b):
        return self.read_at(b * self.bs, self.bs)

    def inode(self, ino):
        g, i = divmod(ino - 1, self.inodes_per_group)
        d = self.read_at(self.gdt + g * self.desc_size, self.desc_size)
        table = struct.unpack_from("<I", d, 8)[0] | ((struct.unpack_from("<I", d, 0x28)[0] << 32) if self.desc_size >= 64 else 0)
        raw = self.read_at(table * self.bs + i * self.inode_size, self.inode_size)
        mode, = struct.unpack_from("<H", raw, 0)
        size = struct.unpack_from("<I", raw, 4)[0] | (struct.unpack_from("<I", raw, 108)[0] << 32)
        flags, = struct.unpack_from("<I", raw, 32)
        mtime, = struct.unpack_from("<I", raw, 16)
        uid = struct.unpack_from("<H", raw, 2)[0] | struct.unpack_from("<H", raw, 120)[0] << 16
        gid = struct.unpack_from("<H", raw, 24)[0] | struct.unpack_from("<H", raw, 122)[0] << 16
        return {"mode": mode, "size": size, "flags": flags, "iblock": raw[40:100], "mtime": mtime, "uid": uid, "gid": gid}

    # the file's blocks: [(logical block, physical block or None for a hole/unwritten run, count)]
    def runs(self, ino):
        if ino["flags"] & FL_INLINE:
            raise Error("inline data, not supported")
        if ino["flags"] & FL_EXTENTS:
            out = []
            self._extents(ino["iblock"], out)
            return out
        return self._blockmap(ino)

    def _extents(self, node, out):
        magic, entries, _, depth = struct.unpack_from("<HHHH", node, 0)
        if magic != EXTENT_MAGIC:
            raise Error("bad extent header")
        for k in range(entries):
            e = 12 + 12 * k
            if depth == 0:
                lblk, ln, hi, lo = struct.unpack_from("<IHHI", node, e)
                unwritten = ln > 32768
                out.append((lblk, None if unwritten else (hi << 32) | lo, ln - 32768 if unwritten else ln))
            else:
                _, lo, hi = struct.unpack_from("<IIH", node, e)
                self._extents(self.block((hi << 32) | lo), out)

    def _blockmap(self, ino):
        n = (ino["size"] + self.bs - 1) // self.bs
        ptrs = struct.unpack("<15I", ino["iblock"])
        per = self.bs // 4
        out, lblk = [], 0

        def walk(b, level):
            nonlocal lblk
            if lblk >= n:
                return
            if level == 0:
                out.append((lblk, b or None, 1))
                lblk += 1
                return
            if not b:
                lblk += per ** level
                return
            for p in struct.unpack("<%dI" % per, self.block(b)):
                walk(p, level - 1)
                if lblk >= n:
                    return

        for b in ptrs[:12]:
            walk(b, 0)
        for level, b in ((1, ptrs[12]), (2, ptrs[13]), (3, ptrs[14])):
            walk(b, level)
        return out

    def data(self, ino):
        """The file's contents (holes and unwritten runs read as zeros)."""
        size = ino["size"]
        if stat.S_ISLNK(ino["mode"]) and size < 60 and not ino["flags"] & FL_EXTENTS:
            return ino["iblock"][:size]  # a fast symlink: the target is in the inode
        buf = bytearray(size)
        for lblk, pblk, cnt in self.runs(ino):
            off = lblk * self.bs
            if off >= size or pblk is None:
                continue
            n = min(cnt * self.bs, size - off)
            buf[off:off + n] = self.read_at(pblk * self.bs, n)
        return bytes(buf)

    def entries(self, ino):
        """A directory's entries: [(name, inode number)], without . and .."""
        d, out, i = self.data(ino), [], 0
        while i + 8 <= len(d):
            num, rec, nlen = struct.unpack_from("<IHB", d, i)
            if rec < 8:
                break
            name = d[i + 8:i + 8 + nlen].decode("utf-8", "surrogateescape")
            if num and name not in (".", ".."):
                out.append((name, num))
            i += rec
        return out

    def lookup(self, path):
        num = 2  # the root
        for part in [p for p in path.split("/") if p]:
            ino = self.inode(num)
            if not stat.S_ISDIR(ino["mode"]):
                raise Error("%s: not a directory on the way" % path)
            hit = [n for name, n in self.entries(ino) if name == part]
            if not hit:
                raise FileNotFoundError(path)
            num = hit[0]
        return num

    def file_data(self, runs, size):
        """(position, bytes) of a file's data, holes left out; pieces of at most 4 MB."""
        for lblk, pblk, cnt in runs:
            off, n = lblk * self.bs, cnt * self.bs
            if pblk is None or off >= size:
                continue
            n = min(n, size - off)
            for o in range(0, n, 4 << 20):
                yield off + o, self.read_at(pblk * self.bs + o, min(4 << 20, n - o))

    def tree(self, path, exclude=()):
        """The Entry of PATH and of everything under it (treecopy.py). exclude: patterns on "./path/in/the/image", as
        tar --exclude takes them (a "*" crosses folders; a folder left out takes its contents with it)."""
        path = path.strip("/")

        def out(rel):
            return any(fnmatch.fnmatchcase("./" + rel, x) for x in exclude)

        def walk(num, rel, under):
            ino = self.inode(num)
            m, target, runs = ino["mode"], None, []
            if stat.S_ISLNK(m):
                target = self.data(ino).decode("utf-8", "surrogateescape")
            elif stat.S_ISREG(m):
                runs = self.runs(ino)
            real = [(p * self.bs, c * self.bs) for _, p, c in runs if p is not None]
            yield Entry(under, m, ino["uid"], ino["gid"], ino["mtime"], ino["size"], target, (), real[0][0] if real else 0,
                        real, lambda: self.file_data(runs, ino["size"]), None)
            if stat.S_ISDIR(m):
                for name, n in sorted(self.entries(ino)):
                    r = rel + "/" + name if rel else name
                    if not out(r):
                        yield from walk(n, r, under + "/" + name if under else name)
        yield from walk(self.lookup(path), path, "")

    def copy(self, path, dest, exclude=(), prog=None):
        """PATH (a file or a tree) to DEST, owners, modes and times kept; returns the number of files."""
        os.makedirs(os.path.dirname(dest) or ".", exist_ok=True)
        return copy_tree(self.tree(path, exclude), dest, self.r, prog)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    print("%d files" % Ext4(sys.argv[1]).copy(sys.argv[2], sys.argv[3]))
