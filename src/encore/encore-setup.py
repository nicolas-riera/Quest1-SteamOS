#!/usr/bin/python3
"""encore-setup: what the app Encore asks of the system (docs/quest-games.md). One JSON object a line, as encore-cli.

  encore-setup.py check            is the engine there, and this version of it
  encore-setup.py get              download the part that comes from Venture's own release, and put the engine together
  encore-setup.py browse URL       open Meta's page and give back the oculus:// address it ends on
  encore-setup.py callback URL     (the desktop's handler of oculus:// links) give that address to the one that waits
  encore-setup.py steam            Steam's library as it should be: Encore and every installed game, and no removed one
  encore-setup.py steam wait       the same once Steam is up (the first start of the headset)
  encore-setup.py files            the APKs and ZIPs that can be installed, newest first: the home folder (Downloads, what
                                   was copied from a PC: docs/pc-access.md) and USB storage
  encore-setup.py front            the dashboard on Encore's window, once it is there (a game did not run: it says why)
  encore-setup.py vrkey GAME       (encore-run) a game's application key in SteamVR, by itself on a line
  encore-setup.py ready            (once the engine is put together) what makes the games start faster
  encore-setup.py renew            (each start of the headset) an engine that is there becomes this version's, before a game is started with the last one's
  encore-setup.py remove           delete the engine (the games and the account stay)

The engine is two programs of ours (src/questgames, GPL-3.0-or-later, installed with the system) beside files that
Venture's release of the same version has: the Java half, the JRE, ANGLE, FFmpeg, SQLite. They are not in our releases: 67 MB
that only those who use Encore download, checked against the hash below."""
import contextlib
import base64
import errno
import glob
import hashlib
import importlib.machinery
import importlib.util
import json
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import tarfile
import threading
import time
import urllib.parse
import urllib.request
import zipfile

VERSION = "0.3.3"
URL = "https://github.com/Villagers654/Venture/releases/download/v%s/Venture-%s-linux-aarch64.tar.gz" % (VERSION, VERSION)
SHA256 = "84df52171abf7e5b632f06f49eb0e3380a4a331a1630dfaf25fd7904f8dc3421"
SIZE = 67479868
NEEDED = re.compile(r"(java/.+|licenses/.+|LICENSE|venture-(framework|java-bridge)\.jar|lib(EGL|GLESv2)\.so|"
                    r"lib(avcodec|avformat|avutil|swresample|swscale)\.so\.\d+|libsqlite3\.so\.0)\Z")
OURS = ("encore-engine", "encore-cli")
# After a start of the headset with a new engine: by then Steam is open, and what makes the games ready (640 MB of memory) no longer stands in its way
READY_AFTER_S = 150
# What Venture's Java half lacks of Android: a game that asks for it is ended (#212). It is added, empty (tools/encore_api.py)
FRAMEWORK = "venture-framework.jar"
API = "android-api.txt"
# Java's own archive of classes read and checked before (share_classes), where it looks for it by itself, and what is in it
CLASSES = "java-classes.txt"
SHARED = "java/jdk/lib/server/classes.jsa"
# The object that a game's OpenGL context gives in Java, and the kinds of it that a game may take it for (with_gl)
GL_CONTEXT = "javax/microedition/khronos/egl/EGLContext"
GL_KINDS = ["javax/microedition/khronos/opengles/" + k for k in ("GL10", "GL10Ext", "GL11", "GL11Ext", "GL11ExtensionPack")]
GL_OBJECT = "encore/GlObject"
# What writes the certificates that a game trusts, at each start: the engine does it, and asks for this one when it has to be done (encore/trust_roots.h)
RUNTIME = "com/venture/runtime/RuntimeEnvironment"
TRUST = ("installNativeOpenSslCaBundle", "(Lcom/venture/runtime/RuntimeEnvironment;)V")
ONCE = "encoreWriteTrust"
# The program that converts a game's Java code may take 2 GB, and takes them: 1.8 for YouTube VR's 16 MB of code, on a headset that has 4. With 640 MB
# it held 553 and needed 66 s instead of 63 (2026-12-27)
CONVERTER = "java/dex/classes/com/venture/dex/ApkCache.class"
CONVERTER_HEAP = (b"-Xmx2g", b"-Xmx640m")

LIB = os.environ.get("ENCORE_LIB", "/usr/local/lib/encore")
WINDOW = "Encore"  # its title. What another window of this kind has of its own is set over ours by its script (src/metapc/metapc-setup.py)
DATA = os.path.join(os.environ.get("XDG_DATA_HOME") or os.path.expanduser("~/.local/share"), "encore")
ENGINE = os.path.join(DATA, "engine", "current")  # q1-memguard knows the engine's processes by encore/engine/
SOCKET = os.path.join(os.environ.get("XDG_RUNTIME_DIR", "/run/user/%d" % (os.getuid() if hasattr(os, "getuid") else 0)),
                      "encore-sign-in")
QAMD = "/usr/local/lib/q1qam/q1qamd"
CALLBACK = re.compile(r"oculus(?:-client)?://[^\s\"'<>`\\]+", re.I)
META = re.compile(r"https://([a-z0-9-]+\.)*(meta|oculus|facebook)\.com/", re.I)


class Refused(Exception):
    def __init__(self, word, text):
        super().__init__(text)
        self.word = word


def say(**line):
    print(json.dumps(line), flush=True)


def identity(lib=LIB):
    """This version of the engine: the release it is made from, what we add to it and our two programs."""
    h = hashlib.sha256((SHA256 + repr(CONVERTER_HEAP) + ONCE).encode())
    for name in (*OURS, API):
        try:
            with open(os.path.join(lib, name), "rb") as f:
                for block in iter(lambda: f.read(1 << 20), b""):
                    h.update(block)
        except FileNotFoundError:
            raise Refused("engine", "%s is not in %s" % (name, lib))
    return h.hexdigest()


def stamp(folder):
    try:
        with open(os.path.join(folder, "encore.stamp"), encoding="ascii") as f:
            return f.read().split()
    except (OSError, UnicodeDecodeError):
        return []


def ready(then=None):
    """True when the engine is there; put together again, without a download, when a new SteamOS brought other programs. Then what makes the games
    start faster, by a program of its own (`then` in its place)."""
    now = stamp(ENGINE)
    if len(now) == 2 and now[1] == identity():
        return True
    source = os.path.join(DATA, "engine", "venture-" + VERSION)
    if not os.path.isdir(source):
        return False
    assemble(source, ENGINE)
    (then or games_ready)()
    return True


def read_class(data):
    """What a class file says: (its name, what it comes from, {(name, descriptor)} of its fields and methods, where its pool ends, its fields and
    its methods begin and those end)."""
    def u2(at):
        return struct.unpack_from(">H", data, at)[0]

    texts, classes, at, i, count = {}, {}, 10, 1, u2(8)
    while i < count:
        tag = data[at]
        if tag == 1:
            texts[i] = data[at + 3:at + 3 + u2(at + 1)].decode("utf-8", "replace")
            at += 3 + u2(at + 1)
        else:
            if tag == 7:
                classes[i] = u2(at + 1)
            at += {5: 9, 6: 9, 7: 3, 8: 3, 15: 4, 16: 3, 19: 3, 20: 3}.get(tag, 5)
        i += 2 if tag in (5, 6) else 1  # a long or a double takes two numbers
    marks, members = [at], set()
    above = [texts[classes[u2(a)]] for a in [at + 4, *range(at + 8, at + 8 + 2 * u2(at + 6), 2)] if u2(a)]
    name = texts[classes[u2(at + 2)]]
    at += 8 + 2 * u2(at + 6)
    for _ in range(2):  # its fields, then its methods
        marks.append(at)
        at += 2
        for _ in range(u2(marks[-1])):
            members.add((texts[u2(at + 2)], texts[u2(at + 4)]))
            attributes = u2(at + 6)
            at += 8
            for _ in range(attributes):
                at += 6 + struct.unpack_from(">I", data, at + 2)[0]
    return name, above, members, *marks, at


class Pool:
    """Constants for a class file, numbered from `first`."""
    def __init__(self, first):
        self.first, self.made = first, []

    def add(self, constant):
        if constant not in self.made:
            self.made.append(constant)
        return self.first + self.made.index(constant)

    def text(self, t):
        return self.add(b"\x01" + struct.pack(">H", len(t)) + t.encode())

    def named(self, name):
        return self.add(b"\x07" + struct.pack(">H", self.text(name)))

    def constructor(self, name, kind):
        both = self.add(b"\x0c" + struct.pack(">HH", self.text("<init>"), self.text(kind)))
        return self.add(b"\x0a" + struct.pack(">HH", self.named(name), both))


def given(kind):
    return re.findall(r"\[*(?:L[^;]+;|.)", kind[1:kind.index(")")])


def written(pool, members, above=None):
    """([its fields], [its methods]) for a class file: methods that do nothing and answer 0, false or null. above: (the class above it, the
    descriptor of a constructor of that one), for its own constructors."""
    none = {"J": b"\x09", "F": b"\x0b", "D": b"\x0e", "L": b"\x01", "[": b"\x01"}  # the constant of a type; the others are an int's
    back = {"V": b"\xb1", "J": b"\xad", "F": b"\xae", "D": b"\xaf", "L": b"\xb0", "[": b"\xb0"}
    fields, methods = [], []
    for name, kind, mark in members:
        static = mark == "+"
        head = struct.pack(">HHH", 9 if static else 0x401 if mark == "-" else 1, pool.text(name), pool.text(kind))
        if "(" not in kind:
            fields.append(head + b"\0\0")
            continue
        if mark == "-":
            methods.append(head + b"\0\0")
            continue
        slots, deep = (not static) + sum(2 if t in ("J", "D") else 1 for t in given(kind)), 2
        what = kind[kind.index(")") + 1]
        body = (b"" if what == "V" else none.get(what, b"\x03")) + back.get(what, b"\xac")
        if name == "<init>":
            asked = given(above[1])
            body = b"\x2a" + b"".join(none.get(t[0], b"\x03") for t in asked) + b"\xb7" + struct.pack(">H", pool.constructor(*above)) + body
            deep = 1 + 2 * len(asked)
        code = struct.pack(">HHI", deep, slots, len(body)) + body + bytes(4)
        methods.append(head + struct.pack(">HHI", 1, pool.text("Code"), len(code)) + code)
    return fields, methods


def with_members(data, members):
    """The class file `data` with more public members, [(name, descriptor, "+" for a static one)]."""
    end, fields_at, methods_at, over = read_class(data)[3:]
    count = struct.unpack_from(">H", data, 8)[0]
    pool = Pool(count)
    fields, methods = written(pool, members)

    def more(at, made):
        return struct.pack(">H", struct.unpack_from(">H", data, at)[0] + len(made))

    return b"".join([data[:8], struct.pack(">H", count + len(pool.made)), data[10:end], *pool.made, data[end:fields_at], more(fields_at, fields),
                     data[fields_at + 2:methods_at], *fields, more(methods_at, methods), data[methods_at + 2:over], *methods, data[over:]])


def giving_new(data, method, name):
    """The class file `data`, whose `method` (name, descriptor) answers a new object of class `name`."""
    end, _, methods_at = read_class(data)[3:6]
    pool = Pool(struct.unpack_from(">H", data, 8)[0])
    static = struct.pack(">HH", pool.text(method[0]), pool.text(method[1]))
    body = b"\xbb" + struct.pack(">H", pool.named(name)) + b"\x59\xb7" + struct.pack(">H", pool.constructor(name, "()V")) + b"\xb0"
    code = struct.pack(">HHI", 2, 1 + sum(2 if t in ("J", "D") else 1 for t in given(method[1])), len(body)) + body + bytes(4)
    code = struct.pack(">HHI", 1, pool.text("Code"), len(code)) + code
    at = methods_at + 2
    for _ in range(struct.unpack_from(">H", data, methods_at)[0]):
        flags, *named, attributes = struct.unpack_from(">HHHH", data, at)
        begin, at = at, at + 8
        for _ in range(attributes):
            at += 6 + struct.unpack_from(">I", data, at + 2)[0]
        if tuple(text_of(data, i) for i in named) == method:
            return b"".join([data[:8], struct.pack(">H", pool.first + len(pool.made)), data[10:end], *pool.made, data[end:begin],
                             struct.pack(">H", flags), static, code, data[at:]])
    return data  # another Venture has it no more


def handed_over(data, method, name):
    """The class file `data`, whose `method` (name, descriptor) has the name `name` now, and a native one in its place."""
    end, _, methods_at = read_class(data)[3:6]
    first, count, at = struct.unpack_from(">H", data, 8)[0], struct.unpack_from(">H", data, methods_at)[0], methods_at + 2
    for _ in range(count):
        flags, *named, attributes = struct.unpack_from(">HHHH", data, at)
        if tuple(text_of(data, i) for i in named) == method:
            native = struct.pack(">HHHH", flags | 0x100, *named, 0)
            return b"".join([data[:8], struct.pack(">H", first + 1), data[10:end], b"\x01" + struct.pack(">H", len(name)) + name.encode(), data[end:methods_at],
                             struct.pack(">H", count + 1), native, data[methods_at + 2:at + 2], struct.pack(">H", first), data[at + 4:]])
        at += 8
        for _ in range(attributes):
            at += 6 + struct.unpack_from(">I", data, at + 2)[0]
    return data  # another Venture has it no more


def text_of(data, number):
    """A text of the class file's pool by its number."""
    at, i = 10, 1
    while i < number:
        tag = data[at]
        at += 3 + struct.unpack_from(">H", data, at + 1)[0] if tag == 1 else {5: 9, 6: 9, 7: 3, 8: 3, 15: 4, 16: 3, 19: 3, 20: 3}.get(tag, 5)
        i += 2 if tag in (5, 6) else 1
    return data[at + 3:at + 3 + struct.unpack_from(">H", data, at + 1)[0]].decode("utf-8", "replace") if data[at] == 1 else None


def new_class(name, kind, above, members, constructor):
    """A class file of its own. above: the class above it, but for an interface, then the interfaces. constructor: the descriptor of one above."""
    flags = {"interface": 0x601, "@interface": 0x2601}.get(kind, 0x21)
    parents = above if flags == 0x21 else ["java/lang/Object", *above]
    pool = Pool(1)
    fields, methods = written(pool, members, (parents[0], constructor))
    head = struct.pack(">HHHH", flags, pool.named(name), pool.named(parents[0]), len(parents) - 1) + b"".join(
        struct.pack(">H", pool.named(i)) for i in parents[1:])
    return b"".join([b"\xca\xfe\xba\xbe", struct.pack(">HHH", 0, 65, len(pool.made) + 1), *pool.made, head, struct.pack(">H", len(fields)), *fields,
                     struct.pack(">H", len(methods)), *methods, b"\0\0"])


def missing():
    """{class: ([its kind and what it comes from], for one that is not there at all, [(name, descriptor, mark)])} of API."""
    out = {}
    with open(os.path.join(LIB, API), encoding="ascii") as f:
        for line in f:
            if line.startswith(" "):
                m = re.match(r" ([^ (]+) ?(\(.*\))?([^+-]+)([+-]?)$", line.rstrip("\n"))
                members.append((m[1], (m[2] or "") + m[3], m[4]))
            elif not line.startswith("#"):
                name, *more = line.split()
                members = []
                out[name] = (more, members)
    return out


def forebears(jar):
    """{class: (what it comes from, its fields and methods)} of a jar."""
    with zipfile.ZipFile(jar) as z:
        read = (read_class(z.read(n)) for n in z.namelist() if n.endswith(".class"))
        return {c[0]: (c[1], c[2]) for c in read}


def complete(jar):
    """Venture's Java half with API. Only the classes concerned are written again, at the end: a zip is read by its index."""
    known = forebears(jar)
    api = missing()

    def has(name, member):  # another Venture may have it, there or in what the class comes from: an empty one must not hide it
        above, members = known.get(name, ((), ()))
        return member in members or any(has(a, member) for a in above)

    def constructor(name):  # the shortest one
        own = known[name][1] if name in known else [m[:2] for m in api[name][1]] if name in api else []
        if name == "java/lang/Enum":
            return "(Ljava/lang/String;I)V"
        return min((k for n, k in own if n == "<init>"), key=lambda k: len(given(k)), default="()V")

    new = jar + ".new"
    shutil.copyfile(jar, new)  # `jar` is a link to the release's own file, which stays as it came
    with zipfile.ZipFile(new, "a", zipfile.ZIP_DEFLATED) as z:
        for name, (more, members) in api.items():
            if name in known:
                wanted = [m for m in members if m[0] != "<init>" and not has(name, m[:2])]
                if not wanted:
                    continue
                info = z.getinfo(name + ".class")
                data = with_members(z.read(info), wanted)
                z.filelist.remove(info)
                del z.NameToInfo[info.filename]
            elif more:
                kind, *above = more
                if kind == "class" and not any(m[0] == "<init>" for m in members):
                    members = [*members, ("<init>", "()V", "")]
                data = new_class(name, kind, above, members, constructor(above[0]) if above else "()V")
            else:
                continue  # another Venture has it no more
            z.writestr(name + ".class", data)
    os.replace(new, jar)


def with_gl(jar):
    """What a game gets that asks its OpenGL context for the object of OpenGL ES 1 (EGLContext.getGL). Venture says null, and what Android's own
    GLSurfaceView does with it, which engines have a copy of (Godot), ends there. None of them calls it: they draw by GLES20 or in C. Its
    methods do nothing, as for a picture that is not drawn."""
    known = forebears(jar)
    if not all(c in known for c in (GL_CONTEXT, GL_KINDS[0])) or GL_OBJECT in known:
        return
    kinds = [k for k in GL_KINDS if k in known]
    members = sorted({m for k in kinds for m in known[k][1] if "(" in m[1] and m[0] != "<clinit>"})
    new = jar + ".new"
    shutil.copyfile(jar, new)
    with zipfile.ZipFile(new, "a", zipfile.ZIP_DEFLATED) as z:
        info = z.getinfo(GL_CONTEXT + ".class")
        data = giving_new(z.read(info), ("getGL", "()Ljavax/microedition/khronos/opengles/GL;"), GL_OBJECT)
        z.filelist.remove(info)
        del z.NameToInfo[info.filename]
        z.writestr(GL_CONTEXT + ".class", data)
        z.writestr(GL_OBJECT + ".class", new_class(GL_OBJECT, "class", ["java/lang/Object", *kinds], [("<init>", "()V", "")] + [(*m, "") for m in members], "()V"))
    os.replace(new, jar)


def with_trust(jar):
    """Venture's Java half, whose certificates the engine has written once (ONCE)."""
    with zipfile.ZipFile(jar) as z:
        if RUNTIME + ".class" not in z.namelist() or (ONCE, TRUST[1]) in read_class(z.read(RUNTIME + ".class"))[2]:
            return
    new = jar + ".new"
    shutil.copyfile(jar, new)
    with zipfile.ZipFile(new, "a", zipfile.ZIP_DEFLATED) as z:
        info = z.getinfo(RUNTIME + ".class")
        data = z.read(info)
        z.filelist.remove(info)
        del z.NameToInfo[info.filename]
        z.writestr(RUNTIME + ".class", handed_over(data, TRUST, ONCE))
    os.replace(new, jar)


def lighten(path):
    """The converter with CONVERTER_HEAP: a text of a class file has its length before it, and nothing in the file counts from its start."""
    with open(path, "rb") as f:
        data = f.read()
    old, new = (b"\x01" + struct.pack(">H", len(t)) + t for t in CONVERTER_HEAP)
    if data.count(old) != 1:
        return  # another Venture: it converts as it does there
    with open(path + ".new", "wb") as f:  # `path` is a link to the release's own file
        f.write(data.replace(old, new))
    os.replace(path + ".new", path)


def assemble(source, target):
    """target: the release's files (source), as links, and our two programs, copied: they find the rest beside themselves."""
    new = target + ".new"
    shutil.rmtree(new, ignore_errors=True)
    shutil.copytree(source, new, copy_function=os.link)
    complete(os.path.join(new, FRAMEWORK))
    with_gl(os.path.join(new, FRAMEWORK))
    with_trust(os.path.join(new, FRAMEWORK))
    if os.path.exists(os.path.join(new, CONVERTER)):
        lighten(os.path.join(new, CONVERTER))
    for name in OURS:
        shutil.copy2(os.path.join(LIB, name), os.path.join(new, name))
        os.chmod(os.path.join(new, name), 0o755)
    with open(os.path.join(new, "encore.stamp"), "w", encoding="ascii") as f:
        f.write("%s %s\n" % (VERSION, identity()))
    shutil.rmtree(target, ignore_errors=True)
    os.rename(new, target)


def games_ready():
    """What the games' first starts had made ready was for the Java half of before."""
    try:
        subprocess.Popen([sys.executable, os.path.abspath(__file__), "ready"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         start_new_session=True)
    except OSError:
        pass


def share_classes():
    """Java's archive of the 2300 classes that each game's start reads, unpacks and verifies. Java takes it only for the very files that it was made from,
    and starts as before without it."""
    jars = os.pathsep.join(os.path.join(ENGINE, name) for name in (FRAMEWORK, "venture-java-bridge.jar"))  # as the engine names them
    shared = os.path.join(ENGINE, SHARED)
    try:
        r = subprocess.run(["nice", os.path.join(ENGINE, "java/jdk/bin/java"), "-Xshare:dump", "-XX:+UseSerialGC", "-XX:SharedClassListFile=" + os.path.join(LIB, CLASSES),
                            "-XX:SharedArchiveFile=" + shared + ".new", "-cp", jars], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, timeout=120)
        if r.returncode == 0:
            os.replace(shared + ".new", shared)
    except (OSError, subprocess.SubprocessError):
        pass


def renew():
    """At each start of the headset. Only Encore's window looked whether the engine is this system's, so who starts the games from Steam's library kept
    the engine of before an update, with all that had been fixed since (2026-12-29)."""
    def later():
        time.sleep(READY_AFTER_S)
        make_ready()

    if stamp(ENGINE):
        ready(later)


def make_ready():
    """What makes the games start faster, by a program that nothing waits for."""
    share_classes()
    os.execv(os.path.join(LIB, "encore-run"), [os.path.join(LIB, "encore-run"), "prepare"])


def download(part, stop):
    """The release into the file `part`, going on from what an interrupted download left; its hash is checked at the end."""
    have = os.path.getsize(part) if os.path.exists(part) else 0
    if have >= SIZE:
        have = 0
    request = urllib.request.Request(URL, headers={"User-Agent": "encore"})
    if have:
        request.add_header("Range", "bytes=%d-" % have)
    with urllib.request.urlopen(request, timeout=30) as r:
        if have and r.status != 206:
            have = 0
        said = 0.0
        with open(part, "ab" if have else "wb") as f:
            while True:
                if stop.is_set():
                    raise Refused("cancelled", "stopped")
                block = r.read(1 << 18)
                if not block:
                    break
                f.write(block)
                have += len(block)
                if time.monotonic() - said > 0.25:
                    said = time.monotonic()
                    say(done=have, total=SIZE)
    if have < SIZE:  # the line was cut: what came is good, the next try goes on from it
        raise Refused("offline", "the download stopped at %d of %d bytes" % (have, SIZE))
    h = hashlib.sha256()
    with open(part, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    if h.hexdigest() != SHA256:
        os.unlink(part)
        raise Refused("download", "the downloaded file is not the one expected")


def unpack(archive, folder):
    """The files of the release that the engine reads, without the release's first folder."""
    new = folder + ".new"
    shutil.rmtree(new, ignore_errors=True)
    os.makedirs(new)
    with tarfile.open(archive) as tar:
        for member in tar:
            name = member.name.partition("/")[2]
            if not member.isfile() or not NEEDED.match(name) or ".." in name.split("/"):
                continue
            path = os.path.join(new, name)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with tar.extractfile(member) as src, open(path, "wb") as dst:
                shutil.copyfileobj(src, dst, 1 << 20)
            os.chmod(path, 0o755 if member.mode & 0o100 else 0o644)
    for name in (FRAMEWORK, "java/jdk/lib/server/libjvm.so", "libGLESv2.so"):
        if not os.path.exists(os.path.join(new, name)):
            raise Refused("download", "%s is missing in the release" % name)
    shutil.rmtree(folder, ignore_errors=True)
    os.rename(new, folder)


def get():
    identity()  # without our programs the rest is of no use
    base = os.path.join(DATA, "engine")
    os.makedirs(base, exist_ok=True)
    source = os.path.join(base, "venture-" + VERSION)
    stop = threading.Event()
    threading.Thread(target=lambda: (sys.stdin.buffer.read(), stop.set()), daemon=True).start()
    if not os.path.isdir(source):
        if shutil.disk_usage(base).free < 3 * SIZE + 500_000_000:
            raise Refused("space", "not enough room for the engine")
        part = os.path.join(base, "venture.part")
        download(part, stop)
        unpack(part, source)
        os.unlink(part)
    assemble(source, ENGINE)
    games_ready()
    for name in os.listdir(base):  # an older release's files
        if name.startswith("venture-") and name != os.path.basename(source):
            shutil.rmtree(os.path.join(base, name), ignore_errors=True)
    say(ok=True)


# --- signing in: the page is Meta's, in a browser; the program only waits for the address it ends on
def found(text, give):
    m = CALLBACK.search(text)
    if m:
        give(m.group(0))
    return bool(m)


def listen(give):
    """The desktop's way: a browser hands an oculus:// link to our .desktop file, which calls `callback`."""
    try:
        os.unlink(SOCKET)
    except FileNotFoundError:
        pass
    s = socket.socket(socket.AF_UNIX)
    old = os.umask(0o177)
    try:
        s.bind(SOCKET)
    finally:
        os.umask(old)
    s.listen(1)

    def serve():
        while True:
            c, _ = s.accept()
            with c:
                c.settimeout(5)
                data = b""
                try:
                    while len(data) < 3 << 20:
                        block = c.recv(65536)
                        if not block:
                            break
                        data += block
                except OSError:
                    continue
            found(data.decode("utf-8", "replace"), give)

    threading.Thread(target=serve, daemon=True).start()


def qamd():
    """Our tab's program in Steam's quick menu (src/q1qam): it knows how to speak to Steam's debug port."""
    loader = importlib.machinery.SourceFileLoader("q1qamd", QAMD)
    q = importlib.util.module_from_spec(importlib.util.spec_from_loader("q1qamd", loader))
    loader.exec_module(q)
    return q


def steam_pages():
    q = qamd()
    pages = json.load(urllib.request.urlopen("http://%s:%d/json" % q.CDP, timeout=5))
    return q, [p for p in pages if p.get("type") == "page" and META.match(p.get("url", ""))]


def watch_steam(give):
    """Steam's own browser (the one always there) has nothing to open an oculus:// link with. Its debug port, which Steam
    opens to this headset alone, tells where a page wants to go. Only the page's navigation is asked for ("Page"), never what is
    typed or sent, and only of Meta's pages."""
    seen = {}

    def follow(q, page):
        try:
            ws = q.WS(page["webSocketDebuggerUrl"])
            ws.call("Page.enable")
            while True:
                event = ws.recv()
                if event and event.get("method", "").startswith("Page.") and found(json.dumps(event.get("params", {})), give):
                    return
        except Exception:
            seen.pop(page["id"], None)

    while True:
        try:
            q, pages = steam_pages()
            for page in pages:
                if page["id"] not in seen:
                    seen[page["id"]] = threading.Thread(target=follow, args=(q, page), daemon=True)
                    seen[page["id"]].start()
        except Exception:
            pass  # Steam starts again, or has no debug port: the other way stays
        time.sleep(1)


def in_front(*what):
    """The dashboard shows Steam's page, or a window of ours, by itself: Meta's page opened behind Encore's (2026-12-24)."""
    vrdash(*what)


def vrdash(*what):
    """Our program on SteamVR (src/steamvr-quest1/vrdash.cpp)."""
    env = dict(os.environ, LD_LIBRARY_PATH="/opt/steamvr/bin/linuxarm64")
    try:
        subprocess.run(["vrdash", *what], env=env, timeout=12, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, check=False)
    except (OSError, subprocess.SubprocessError):
        pass  # the user can press the tab; SteamVR learns of a game at its start


def browse(url):
    if not META.match(url):
        raise Refused("usage", "not one of Meta's pages")
    done, came = threading.Event(), []

    def give(address):
        if not done.is_set():
            came.append(True)
            say(address=address)
        done.set()

    listen(give)
    threading.Thread(target=watch_steam, args=(give,), daemon=True).start()
    subprocess.Popen(["steam", "steam://openurl/" + url], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL)
    in_front("steam")
    threading.Thread(target=lambda: (sys.stdin.buffer.read(), done.set()), daemon=True).start()
    done.wait(600)  # Meta's page is good for ten minutes
    if came:
        in_front("app", WINDOW)
    try:
        os.unlink(SOCKET)
    except FileNotFoundError:
        pass


def callback(url):
    if not CALLBACK.fullmatch(url):
        raise Refused("usage", "not an address of Meta's sign-in")
    with socket.socket(socket.AF_UNIX) as s:
        s.settimeout(5)
        s.connect(SOCKET)
        s.sendall(url.encode())


# --- Steam: its library follows what is installed, with nothing to press
STATE = os.path.join(DATA, "steam.json")  # what was added: {"app" or a game's number: Steam's number}
APP = "app"
STEAM = os.path.expanduser("~/.local/share/Steam")
# Steam's own functions, those that its page "Add a non-Steam game" and Decky's plugins call, in the page that holds them. Each
# may be gone in a new Steam: then `missing`, and the older way (a file and a steam:// link), which can add but not remove.
JS = """(async (op) => {
  const A = window.SteamClient && SteamClient.Apps, wait = (ms) => new Promise((r) => setTimeout(r, ms));
  if (!A || !A.AddShortcut || !A.RemoveShortcut) return {missing: true};
  if (op.remove !== undefined) { await A.RemoveShortcut(op.remove); return {ok: true}; }
  if (op.art) {
    if (A.SetCustomArtworkForApp) await A.SetCustomArtworkForApp(op.id, op.art, op.kind, op.type);
    return {ok: true};
  }
  if (op.icon) {
    if (A.SetShortcutIcon) await A.SetShortcutIcon(op.id, op.icon);
    return {ok: true};
  }
  const S = window.appStore, known = S && S.GetAppOverviewByAppID, has = (id) => S.GetAppOverviewByAppID(id);
  if (op.strays) {  // ours by the name that Steam makes of our program's path before the entry is given its own
    const all = (known && S.allApps) || [], out = all.filter((a) => a.display_name === 'encore"' && !op.strays.includes(a.appid));
    for (const a of out) await A.RemoveShortcut(a.appid);
    return {ok: true, removed: out.length};
  }
  const id = await A.AddShortcut(op.name, op.exe, op.dir, op.args);
  if (typeof id !== "number") return {missing: true};
  await wait(500);
  if (known) {  // a number is no proof: with nobody signed in Steam gives one too, and keeps nothing. A busy Steam takes its time
    for (let i = 0; i < 40 && !has(id); i++) await wait(500);
    if (!has(id)) { await A.RemoveShortcut(id); return {lost: true}; }
  }
  const set = async (f, v) => { if (A[f]) await A[f](id, v); };
  await set("SetShortcutName", op.name);
  await set("SetShortcutExe", op.exe);
  await set("SetShortcutStartDir", op.dir);
  await set(A.SetAppLaunchOptions ? "SetAppLaunchOptions" : "SetShortcutLaunchOptions", op.args);
  if (op.vr) await set("SetShortcutIsVR", true);
  if (op.tool) await set("SpecifyCompatTool", op.tool);
  return {id};
})(%s)"""


def steam_library():
    """ask(op): runs JS above in Steam's own page. ConnectionError when Steam is not up."""
    q = qamd()
    page = q.target()
    if not page:
        raise ConnectionError("Steam's interface is not up")
    ws = q.WS(page["webSocketDebuggerUrl"])
    return lambda **op: q.evaluate(ws, JS % json.dumps(op), wait=30) or {"missing": True}


def signed_in(steam=None):
    """Has somebody signed in to Steam on this headset? Its library is an account's: before the first one there is none to add to."""
    try:
        with open(os.path.join(steam or STEAM, "config/loginusers.vdf"), encoding="utf-8", errors="replace") as f:
            return '"AccountName"' in f.read()
    except OSError:
        return False


def never_kept(steam=None):
    """No account here has a list of non-Steam games. Steam writes one with the first entry and keeps it when that is taken out by
    hand: without one, what we noted as added was lost (2026-12-26: added at an installation's first start, before the sign-in)."""
    return not glob.glob(os.path.join(glob.escape(steam or STEAM), "userdata/*/config/shortcuts.vdf"))


def installed():
    """What encore-cli says is installed: {number: {"name"}}. Nothing before the engine is there."""
    if not stamp(ENGINE):
        return {}
    r = subprocess.run([os.path.join(LIB, "encore-run"), "status"], stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=60)
    for line in reversed(r.stdout.splitlines()):
        answer = json.loads(line)
        if answer.get("ok"):
            return {g["id"]: g for g in answer["installed"] if g.get("complete")}
        break
    raise Refused("stopped", "encore-cli did not say what is installed")


# Steam's places and what `encore-app --art` draws for each (src/encore/art.h); the numbers are Steam's (its ELibraryAssetType)
PLACES = ((0, "portrait.jpg"), (1, "hero.jpg"), (2, "logo.png"), (3, "wide.jpg"))
KINDS = ("landscape", "hero", "square", "portrait", "logo", "icon")  # encore-cli's, the pictures as they came
DRAWN = 1  # larger when encore-app draws them in another way: every entry gets them again


def art(key):
    """(the game's own pictures, encore-cli's folder; what is drawn from them for Steam)"""
    return os.path.join(DATA, "data", "art", key), os.path.join(DATA, "art", key)


def fingerprint(key):
    """Which pictures there are now: an entry gets its own again only when that changes."""
    own = art(key)[0]
    have = ["%s:%d" % (k, os.path.getsize(os.path.join(own, k))) for k in KINDS if os.path.isfile(os.path.join(own, k))]
    return " ".join(["%d" % DRAWN] + have)


def draw(key, name):
    own, to = art(key)
    os.makedirs(to, exist_ok=True)
    subprocess.run([os.path.join(LIB, "encore-app"), "--art", name, "" if key == APP else own, to], timeout=60, check=True,
                   stdin=subprocess.DEVNULL)


def dress(want, state, ask, draw=draw):
    """Gives its pictures to each entry that has not those that are here now, from the game's own; from its name while there is
    none. An entry whose pictures fail keeps what it has."""
    for key, game in want.items():
        number, to = state.get(key), art(key)[1]
        now, given = fingerprint(key), os.path.join(to, "given")
        try:
            with open(given, encoding="utf-8") as f:
                if f.read() == "%s %s" % (number, now):
                    continue
        except OSError:
            pass
        if number is None:
            continue  # Steam has no function for it (by_link)
        try:
            draw(key, " ".join(game["name"].split()))
            for kind, name in PLACES:
                path = os.path.join(to, name)
                if os.path.exists(path):
                    with open(path, "rb") as f:
                        ask(id=number, type=kind, kind=name[-3:], art=base64.b64encode(f.read()).decode())
            if os.path.exists(os.path.join(to, "icon.png")):
                ask(id=number, icon=os.path.join(to, "icon.png"))
            with open(given, "w", encoding="utf-8") as f:
                f.write("%s %s" % (number, now))
        except (OSError, subprocess.SubprocessError):
            continue


def fetch(keys):
    """encore-cli gets the pictures that are missing. It takes the time it takes: every entry is in Steam already."""
    if keys:
        subprocess.run([os.path.join(LIB, "encore-run"), "art"], input="".join(k + " all\n" for k in keys), text=True,
                       stdout=subprocess.DEVNULL, timeout=60 + 60 * len(keys), check=False)


# --- SteamVR: a game shows with its own name and picture (encore-cli tells it which entry a game is, src/questgames encore/helper.h)
VRMANIFEST = os.path.join(DATA, "encore.vrmanifest")
VRSETTINGS = os.path.expanduser("~/.local/share/Steam/config/steamvr.vrsettings")


def vr_key(key, number):
    """The game's application key, as encore-cli's (encore/rules.h): its Steam entry's, our own when it has none."""
    return "steam.app.%d" % number if number else "encore.app.%s" % key


def vr_key_of(key):
    """The same, of a game by its number alone, for encore-run: Steam's entry is looked up."""
    try:
        with open(STATE, encoding="utf-8") as f:
            number = json.load(f).get(key)
    except (OSError, ValueError, AttributeError):
        number = None
    return vr_key(key, number if isinstance(number, int) else None)


# SteamVR for arm64 reads the second alone, and left out every game without it: no name, no picture, no "Up next" (2026-12-25)
PROGRAM = {"binary_path_linux": "/usr/local/bin/encore", "binary_path_linux_arm": "/usr/local/bin/encore"}


def renew_manifest():
    """A manifest of an Encore before 2026-12-25 gets what it lacked, for a game that is started before Encore's window is opened."""
    try:
        with open(VRMANIFEST, encoding="utf-8") as f:
            manifest = json.load(f)
        old = [a for a in manifest["applications"] if any(a.get(k) != v for k, v in PROGRAM.items())]
        for app in old:
            app.update(PROGRAM)
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        return
    if old:
        write_manifest(json.dumps(manifest, indent=1) + "\n")


def write_manifest(text):
    with open(VRMANIFEST + ".new", "w", encoding="utf-8") as f:
        f.write(text)
    os.replace(VRMANIFEST + ".new", VRMANIFEST)


def vr_manifest(want, state):
    """SteamVR's manifest of the installed games; one that was uninstalled is not in it."""
    apps = []
    for key, game in want.items():
        if key == APP:
            continue
        app = {"app_key": vr_key(key, state.get(key)), "launch_type": "binary", **PROGRAM,
               "arguments": "play " + key, "strings": {"en_us": {"name": " ".join(game["name"].split())}}}
        picture = os.path.join(art(key)[1], "wide.jpg")
        if os.path.exists(picture):
            app["image_path"] = picture
        apps.append(app)
    return json.dumps({"applications": apps}, indent=1) + "\n"


def steamvr_runs():
    return subprocess.run(["pgrep", "-x", "vrserver"], stdout=subprocess.DEVNULL, check=False).returncode == 0


def forget_rate(key):
    """The 72 Hz that driver_quest1 wrote for a game (quest1_rate_lock.h) goes with it. SteamVR writes its settings again from its
    memory: while it runs, it is asked to; else the file is ours to change. What else was set for that game stays."""
    if steamvr_runs():
        vrdash("forget", key)
        return
    try:
        with open(VRSETTINGS, encoding="utf-8") as f:
            settings = json.load(f)
        del settings[key]["preferredRefreshRate"]
        if not settings[key]:
            del settings[key]
        with open(VRSETTINGS + ".new", "w", encoding="utf-8") as f:
            json.dump(settings, f, indent=3, ensure_ascii=False)
        os.replace(VRSETTINGS + ".new", VRSETTINGS)
    except (OSError, ValueError, KeyError, TypeError):
        pass  # nothing kept for it


def register(want, state):
    """Writes the manifest and has SteamVR read it again, when it changed. Without a SteamVR up, the next game's start does."""
    text = vr_manifest(want, state)
    try:
        with open(VRMANIFEST, encoding="utf-8") as f:
            old = f.read()
        if old == text:
            return
        now = {a["app_key"] for a in json.loads(text)["applications"]}
        for key in [a["app_key"] for a in json.loads(old)["applications"]]:
            if key not in now:
                forget_rate(key)
    except (OSError, ValueError, KeyError, TypeError):
        pass
    write_manifest(text)
    vrdash("manifest", VRMANIFEST)


def entry(key, name):
    """What Steam is told of an entry."""
    return {"name": name, "exe": '"/usr/local/bin/encore"', "dir": '"/usr/local/bin"', "args": "" if key == APP else "play " + key}


def drop_pictures(number):
    """Steam keeps the pictures of an entry that is removed (seen on the headset, 2027-01-01): each account's are in its folder "grid"."""
    mine = re.compile(r"%d(p|_hero|_logo|_icon)?\.\w+" % number)
    for grid in glob.glob(os.path.join(STEAM, "userdata", "*", "config", "grid")):
        for name in os.listdir(grid):
            if mine.fullmatch(name):
                with contextlib.suppress(OSError):
                    os.unlink(os.path.join(grid, name))


def follow(want, state, ask, by_link):
    """Brings Steam's library from `state` (what we added) to `want` ({key: {"name"}}); `state` is changed as it goes.
    An entry the user took out of Steam by hand stays out: it is still in `state`. Only our own entries are ever removed."""
    for key in [k for k in state if k not in want]:
        if state[key] is not None and ask(remove=state[key]).get("missing"):
            continue
        if state[key] is not None:
            drop_pictures(state[key])
        del state[key]
        shutil.rmtree(art(key)[1], ignore_errors=True)  # (encore-cli deleted the others with the game)
        yield
    for key, game in want.items():
        if key in state:
            continue
        name = " ".join(game["name"].split())
        new = ask(**entry(key, name))
        if new.get("missing"):
            by_link(key, name)
            state[key] = None
            yield
            continue
        if new.get("lost"):
            continue  # not noted: the next pass adds it
        state[key] = new["id"]
        yield


def entry_text(key, name):
    """The .desktop file of an entry. A game's name is Meta's text: no line of it may become another key."""
    return ("[Desktop Entry]\nType=Application\nName=%s\nExec=/usr/local/bin/encore%s\nIcon=encore\nCategories=Game;\nNoDisplay=true\n"
            % (" ".join(name.split()).replace("\\", "\\\\"), "" if key == APP else " play " + key))


def by_link(key, name):
    """What SteamOS's own "Add to Steam" does: Steam takes a .desktop file, only while a file of that name is in /tmp."""
    folder = os.path.join(DATA, "steam")
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, "encore-%s.desktop" % key)
    with open(path, "w", encoding="utf-8") as f:
        f.write(entry_text(key, name))
    os.chmod(path, 0o755)
    open("/tmp/addnonsteamgamefile", "w").close()
    subprocess.run(["steam", "steam://addnonsteamgame/" + urllib.parse.quote(path, safe="")], timeout=20, check=True,
                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(2)  # it reads the file before the next one comes


def wanted():
    """The entries that Steam's library is to have: the window's own and each installed game's."""
    return {APP: {"name": WINDOW}, **installed()}


def tidy(state, ask):
    """An entry that Steam made only after it was given up stayed beside the next one, as `encore"` (worn, 2026-12-27)."""
    ask(strays=[n for n in state.values() if n is not None])


def entries(end):
    """One pass: Steam's library as it is to be, with the pictures that are here. The games' keys."""
    import fcntl
    os.makedirs(DATA, exist_ok=True)
    with open(os.path.join(DATA, "steam.lock"), "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)  # one at a time; the second sees what the first did
        while True:
            try:
                if not signed_in():
                    raise ConnectionError("nobody is signed in")
                ask = steam_library()
                break
            except Exception as e:  # not up yet, or without its debug port: the next opening of Encore tries again
                if time.monotonic() >= end:
                    raise Refused("stopped", "Steam: %s" % e)
                time.sleep(5)
        try:
            with open(STATE, encoding="utf-8") as f:
                state = json.load(f)
        except (OSError, ValueError):
            state = {}
        if never_kept():
            state = {}
        want = wanted()
        tidy(state, ask)
        for _ in follow(want, state, ask, by_link):  # written at each step: an entry is never added twice
            with open(STATE + ".new", "w", encoding="utf-8") as f:
                json.dump(state, f)
            os.replace(STATE + ".new", STATE)
        dress(want, state, ask)
        register(want, state)
    return [k for k in want if k != APP]


def steam(wait):
    keys = entries(time.monotonic() + (600 if wait else 0))
    say(entries=True)  # from here on the app may end this for a newer list: what follows only makes entries prettier
    try:
        fetch(keys)  # without the lock: another pass does not wait for the network
    except subprocess.TimeoutExpired:
        pass  # what came is used, the rest at the next opening
    if keys:
        entries(time.monotonic())
    say(ok=True)


# Where files are looked for, and how deep: (folder, folders below it). A USB stick is /run/media/USER/NAME or /media/NAME.
def places():
    return ((os.path.expanduser("~"), 2), ("/run/media", 4), ("/media", 3))


def files(roots, most=100):
    """The APKs and ZIPs below `roots`, newest first. An APK's expansion files are found beside it by encore-cli: they are not
    listed. Hidden folders (Steam's, the settings) are not looked into, links to folders are not followed."""
    found, seen = {}, 0
    for root, depth in roots:
        for folder, below, names in os.walk(root):
            level = 0 if folder == root else os.path.relpath(folder, root).count(os.sep) + 1
            below[:] = sorted(d for d in below if not d.startswith(".")) if level < depth else []
            for name in names:
                seen += 1
                if name.startswith(".") or not name.lower().endswith((".apk", ".zip")):
                    continue
                path = os.path.join(folder, name)
                try:
                    st = os.stat(path)
                except OSError:
                    continue
                if st.st_size:
                    found[path] = (st.st_mtime, os.path.relpath(path, root).replace(os.sep, "/"), st.st_size)
            if seen > 20000:
                break
    newest = sorted(found.items(), key=lambda f: (-f[1][0], f[1][1]))[:most]
    return [{"path": path, "name": name, "size": size} for path, (_, name, size) in newest]


def main(argv):
    command, args = (argv or [""])[0], argv[1:]
    try:
        if command == "check":
            if not ready():
                raise Refused("engine", "the engine is not there")
            renew_manifest()
            say(ok=True)
        elif command == "get":
            get()
        elif command == "ready" and not args:
            make_ready()
        elif command == "renew" and not args:
            renew()
        elif command == "browse" and len(args) == 1:
            browse(args[0])
        elif command == "callback" and len(args) == 1:
            callback(args[0])
        elif command == "steam" and args in ([], ["wait"]):
            steam(bool(args))
        elif command == "vrkey" and len(args) == 1:
            print(vr_key_of(args[0]))
        elif command == "front" and not args:
            vrdash("app", WINDOW, "--wait", "10")
        elif command == "files" and not args:
            say(ok=True, files=files(places()))
        elif command == "remove":
            shutil.rmtree(os.path.join(DATA, "engine"), ignore_errors=True)
            say(ok=True)
        else:
            print(__doc__, file=sys.stderr)
            return 2
    except Refused as e:
        say(error=e.word, text=str(e))
        return 1
    except (OSError, subprocess.SubprocessError) as e:
        no_net = isinstance(e, OSError) and not getattr(e, "filename", None) and command == "get"
        full = getattr(e, "errno", None) == errno.ENOSPC
        say(error="space" if full else "offline" if no_net else "download" if command == "get" else "stopped", text=str(e))
        return 1
    return 0


if __name__ == "__main__":
    sys.stdout.flush()
    code = main(sys.argv[1:])
    sys.stdout.flush()
    os._exit(code)  # the threads that wait on a socket or on stdin do not hold the end
