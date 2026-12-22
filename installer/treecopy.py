"""Copies a file tree out of an image read in Python (ext4read.py, btrfsread.py): folders and links first, then the
files in the order of their place in the image, so that each piece of an image that is still on a server
(q1net.Pieces) is asked for once and ahead of time.

Going on after an interruption: a file is written under a temporary name and gets its own once it is whole, with its
size and time. On ext4 (data=ordered, the default) a file's size only reaches the disk after its data, so a file found
with the right size, time and mode is whole, also after a power cut, and is not copied again."""
import collections, os, stat

TMP = ".q1part"

# path: relative to the tree's root ("" is the root itself); place: where the data starts in the image;
# ranges: [(offset, length)] in the image; data: function giving (position in the file, bytes); key: shared by hard links
Entry = collections.namedtuple("Entry", "path mode uid gid mtime size target xattrs place ranges data key")


def same(path, e):
    try:
        st = os.lstat(path)
    except OSError:
        return False
    return stat.S_ISREG(st.st_mode) and st.st_size == e.size and int(st.st_mtime) == int(e.mtime) and \
        stat.S_IMODE(st.st_mode) == stat.S_IMODE(e.mode)


def finish(path, e, chown):
    if chown:
        os.lchown(path, e.uid, e.gid)
    for name, value in e.xattrs:
        try:
            os.setxattr(path, name, value, follow_symlinks=False)
        except OSError:
            pass  # a namespace the target does not take
    if not stat.S_ISLNK(e.mode):
        os.chmod(path, stat.S_IMODE(e.mode))
    try:
        os.utime(path, (e.mtime, e.mtime), follow_symlinks=False)
    except NotImplementedError:  # Windows, for a link
        pass


def clear(path):
    """path free for a new entry (a leftover of an earlier version may be of another kind)."""
    import shutil
    if os.path.islink(path) or os.path.isfile(path):
        os.remove(path)
    elif os.path.isdir(path):
        shutil.rmtree(path)


def copy_tree(entries, dst, reader, prog=None, room=None):
    """entries (Entry) into the folder dst (or the file dst, for the root of a file). Returns the number of files.
    room(bytes): called before the first file is written, with what will be; it refuses by an exception."""
    chown = hasattr(os, "geteuid") and os.geteuid() == 0
    dirs, files, links = [], [], {}
    for e in entries:
        p = os.path.join(dst, e.path) if e.path else dst
        if stat.S_ISDIR(e.mode):
            if os.path.islink(p) or (os.path.lexists(p) and not os.path.isdir(p)):
                os.remove(p)
            os.makedirs(p, exist_ok=True)
            dirs.append((p, e))
        elif stat.S_ISLNK(e.mode):
            if not (os.path.islink(p) and os.readlink(p) == e.target):
                clear(p)
                os.symlink(e.target, p)
            finish(p, e, chown)
        elif stat.S_ISREG(e.mode):
            files.append((p, e))
        # devices, fifos, sockets: none in the trees we take
    if prog:
        prog.total = max(sum(e.size for _, e in files), 1)
    files.sort(key=lambda f: (f[1].place, f[1].path))
    todo, again = [], []
    for p, e in files:
        if e.key is not None and e.key in links:
            again.append((p, e))
            continue
        if e.key is not None:
            links[e.key] = p
        if same(p, e):
            if prog:
                prog.add(e.size)
        else:
            todo.append((p, e))
    if room:
        room(sum(e.size for _, e in todo))
    reader.plan([r for _, e in todo for r in e.ranges])
    for p, e in todo:
        with open(p + TMP, "wb") as o:
            for pos, data in e.data():
                if pos < e.size and data.count(0) != len(data):  # zeros stay holes
                    o.seek(pos)
                    o.write(data[:e.size - pos])
            o.truncate(e.size)
        finish(p + TMP, e, chown)
        if os.path.isdir(p) and not os.path.islink(p):
            clear(p)
        os.replace(p + TMP, p)
        if prog:
            prog.add(e.size)
    for p, e in again:  # hard links
        if os.path.lexists(p) and not os.path.samefile(p, links[e.key]):
            clear(p)
        if not os.path.lexists(p):
            os.link(links[e.key], p)
        if prog:
            prog.add(e.size)
    for p, e in reversed(dirs):  # last: writing in a folder changes its time
        finish(p, e, chown)
    return len(files)
