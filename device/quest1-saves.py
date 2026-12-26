#!/usr/bin/python3
"""The saves of Encore's games, for the PC app (docs/quest-games.md, "The saves of the games"). Installed by holo-pc-access.sh.

    quest1-saves list     the games that have saves, as JSON
    quest1-saves get      their saves, a tar on stdout
    quest1-saves put      a tar on stdin: each game takes its own at its next start in Encore (src/questgames/.../encore/saves.h)

A member of the tar is PACKAGE/data/... (Android's /sdcard/Android/data/PACKAGE), PACKAGE/shared/... (/sdcard/PACKAGE) or
PACKAGE/private/... (/data/data/PACKAGE). The app runs this as root by ssh; everything is done as Steam's user, whose files these are,
so that a link among them leads nowhere that user could not go. What is a save is decided here as in app/src/engine/saves.rs:
tests/saves_cases.json checks both.
"""
import errno
import io
import json
import os
import re
import shutil
import sys
import tarfile
import time

USER = "steamos"
BIG = 64 << 20
GAME_FILES, GAME_BYTES = 5000, 1 << 30
FOLDERS = {"cache", "code_cache", "unitycache", "il2cpp", "mods", "libs", "lib"}
KINDS = {"apk", "apks", "xapk", "obb", "so", "dex", "jar", "odex", "vdex", "oat", "dll", "exe", "unity3d", "bundle", "assetbundle", "assets",
         "pak", "ress"}
SYSTEM = ("com.oculus.", "com.meta.", "com.facebook.", "com.android.", "com.google.android.", "com.qualcomm.", "com.qti.")
# where the engine has each part of a game's storage, in its folder (its runtime/hle/libc/vfs.cpp). Of the private one only what
# Android's own functions put there: the rest beside it is the engine's
PRIVATE = ("files", "shared_prefs", "databases", "no_backup")


def package(s):
    return bool(re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z0-9_]+)+", s, re.A)) and len(s) <= 200 and not s.lower().startswith(SYSTEM)


def safe(path):
    return len(path.encode("utf-8", "replace")) <= 1024 and all(p not in ("", ".", "..") and len(p.encode("utf-8", "replace")) <= 255 for p in path.split("/")) and \
        not any(ord(c) < 32 or 127 <= ord(c) < 160 or c in "\\\ufffd" or 0xd800 <= ord(c) < 0xe000 for c in path)


def wanted(path, size):
    *folders, name = path.lower().split("/")
    kind = name.rsplit(".", 1)[1] if "." in name else ""
    return size <= BIG and not FOLDERS.intersection(folders) and kind not in KINDS


def runs(data):
    return data.startswith((b"\x7fELF", b"dex\n", b"#!"))


def home():
    if os.environ.get("ENCORE_HOME"):
        return os.environ["ENCORE_HOME"]
    import pwd  # here: the PC's tests of the rest run on Windows too, which has none
    return pwd.getpwnam(USER).pw_dir + "/.local/share/encore"


def become():
    """Steam's user from here on."""
    if os.geteuid() == 0:
        import pwd
        u = pwd.getpwnam(USER)
        os.initgroups(USER, u.pw_gid)
        os.setgid(u.pw_gid)
        os.setuid(u.pw_uid)
    os.umask(0o077)


def files(at, name):
    """[(name in the tar, path, size, time)] below a folder, and how many are too big. Links are not followed."""
    out, left = [], 0
    for d, folders, names in os.walk(at):
        folders.sort()
        for n in sorted(names):
            p = os.path.join(d, n)
            rel = os.path.relpath(p, at)
            try:
                s = os.lstat(p)
            except FileNotFoundError:  # a game that runs took it away
                continue
            inside = "/".join((name.split("/", 1)[1], rel)) if "/" in name else rel
            if os.path.islink(p) or not os.path.isfile(p):
                continue
            if safe(inside) and wanted(inside, s.st_size):
                out.append((name + "/" + rel, p, s.st_size, int(s.st_mtime)))
            elif not safe(inside) or wanted(inside, 0):
                left += 1
    return out, left


def storage(root):
    """The same of a game's folder in the engine: (its files, those left out)."""
    parts = [(root + "/external-data", "data"), (root + "/external/" + os.path.basename(root), "shared")]
    parts += [("%s/%s" % (root, n), "private/" + n) for n in PRIVATE]
    found = [files(at, name) for at, name in parts if os.path.isdir(at) and not os.path.islink(at)]
    return [f for fs, _ in found for f in fs], sum(n for _, n in found)


def games(top):
    """{package: (files, left out)}. Of a game that several accounts have played, the one played last; saves that were put back and that
    the game has not taken yet come before."""
    out = {}
    users = top + "/data/data/users"
    for user in sorted(os.listdir(users)) if os.path.isdir(users) else ():
        for p in sorted(os.listdir(os.path.join(users, user))) if os.path.isdir(os.path.join(users, user)) else ():
            root = os.path.join(users, user, p)
            if not package(p) or os.path.islink(root) or not os.path.isdir(root):
                continue
            mine, left = storage(root)
            if mine and (p not in out or max(f[3] for f in mine) > max(f[3] for f in out[p][0])):
                out[p] = mine, left
    waiting = top + "/saves"
    for p in sorted(os.listdir(waiting)) if os.path.isdir(waiting) else ():
        if package(p):
            found = [files("%s/%s/%s" % (waiting, p, a), a) for a in ("data", "shared", "private")]
            mine = [f for fs, _ in found for f in fs]
            if mine:
                out[p] = mine, sum(n for _, n in found)
    return {p: v for p, v in sorted(out.items()) if len(v[0]) <= GAME_FILES and sum(f[2] for f in v[0]) <= GAME_BYTES}


def told(all_):
    return {"games": [{"package": p, "files": len(fs), "bytes": sum(f[2] for f in fs), "left": left,
                       "private": any(f[0].startswith("private/") for f in fs)} for p, (fs, left) in all_.items()]}


def get(all_, out):
    with tarfile.open(fileobj=out, mode="w|", format=tarfile.GNU_FORMAT) as tar:
        for p, (fs, _) in all_.items():
            for name, path, _, when in fs:
                # (read whole first: a game that runs may write it meanwhile)
                try:
                    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW)
                except OSError as e:
                    # gone since it was listed (a game's temporary file), or a link now: the other saves are still wanted
                    if e.errno not in (errno.ENOENT, errno.ELOOP):
                        raise
                    continue
                with open(fd, "rb") as f:
                    data = f.read(BIG + 1)
                if runs(data) or len(data) > BIG:
                    continue
                t = tarfile.TarInfo(p + "/" + name)
                t.size, t.mtime, t.mode = len(data), when, 0o600
                tar.addfile(t, io.BytesIO(data))


def keep(top, p, at):
    """What was there goes beside, under its date; the two last ones stay (as encore/saves.h)."""
    kept = top + "/saves-kept"
    os.makedirs(kept, exist_ok=True)
    stamp = time.strftime("%Y%m%d-%H%M%S")
    to = next(t for t in ("%s/%s-%s%s" % (kept, p, stamp, "-%d" % i if i else "") for i in range(1000)) if not os.path.exists(t))
    os.rename(at, to)
    for old in sorted(n for n in os.listdir(kept) if re.fullmatch(re.escape(p) + r"-\d{8}-\d{6}(-\d+)?", n))[:-2]:
        shutil.rmtree(os.path.join(kept, old))


def put(top, given):
    new, waiting = top + "/saves.new", top + "/saves"
    shutil.rmtree(new, ignore_errors=True)
    os.makedirs(new)
    try:
        count, size = {}, {}
        with tarfile.open(fileobj=given, mode="r|") as tar:
            for m in tar:
                p, area, rest = (m.name.split("/", 2) + ["", ""])[:3]
                ok = m.isreg() and package(p) and safe(rest) and wanted(rest, m.size) and (
                    area in ("data", "shared") or area == "private" and rest.split("/")[0] in PRIVATE and "/" in rest)
                count[p], size[p] = count.get(p, 0) + 1, size.get(p, 0) + m.size
                if not ok or count[p] > GAME_FILES or size[p] > GAME_BYTES:
                    raise ValueError("not a save: %r" % m.name[:200])
                data = tar.extractfile(m).read()
                if runs(data):
                    raise ValueError("a program: %r" % m.name[:200])
                at = os.path.join(new, m.name)
                os.makedirs(os.path.dirname(at), exist_ok=True)
                with open(os.open(at, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as f:
                    f.write(data)
                os.utime(at, (m.mtime, m.mtime))
        os.sync()
        # whole: now each game's own takes its place at once
        os.makedirs(waiting, exist_ok=True)
        for p in sorted(count):
            at = os.path.join(waiting, p)
            if os.path.lexists(at):
                keep(top, p, at)
            os.rename(os.path.join(new, p), at)
        return {"games": len(count)}
    finally:
        shutil.rmtree(new, ignore_errors=True)


def main(a):
    if a not in (["list"], ["get"], ["put"]):
        sys.exit(__doc__)
    top = home()
    become()
    if a == ["list"]:
        print(json.dumps(told(games(top))))
    elif a == ["get"]:
        get(games(top), sys.stdout.buffer)
    else:
        os.makedirs(top, exist_ok=True)
        try:
            print(json.dumps(put(top, sys.stdin.buffer)))
        except (ValueError, tarfile.TarError, OSError) as e:
            sys.exit("quest1-saves: %s" % e)


if __name__ == "__main__":
    main(sys.argv[1:])
