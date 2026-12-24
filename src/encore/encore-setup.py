#!/usr/bin/python3
"""encore-setup: what the app Encore asks of the system (docs/quest-games.md). One JSON object a line, as encore-cli.

  encore-setup.py check            is the engine there, and this version of it
  encore-setup.py get              download the part that comes from Venture's own release, and put the engine together
  encore-setup.py browse URL       open Meta's page and give back the oculus:// address it ends on
  encore-setup.py callback URL     (the desktop's handler of oculus:// links) give that address to the one that waits
  encore-setup.py steam ID NAME    add a game to Steam's library
  encore-setup.py remove           delete the engine (the games and the account stay)

The engine is two programs of ours (src/questgames, GPL-3.0-or-later, installed with the system) beside files that
Venture's release of the same version has: the Java half, the JRE, ANGLE, FFmpeg, SQLite. They are not in our releases: 67 MB
that only those who use Encore download, checked against the hash below."""
import hashlib
import importlib.machinery
import importlib.util
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tarfile
import threading
import time
import urllib.parse
import urllib.request

VERSION = "0.3.2.1"
URL = "https://github.com/Villagers654/Venture/releases/download/v%s/Venture-%s-linux-aarch64.tar.gz" % (VERSION, VERSION)
SHA256 = "4f956ca160a177ef8f100cf72c16f12187ccb09becdcb5867c0883b7c66df332"
SIZE = 67427092
NEEDED = re.compile(r"(java/.+|licenses/.+|LICENSE|venture-(framework|java-bridge)\.jar|lib(EGL|GLESv2)\.so|"
                    r"lib(avcodec|avformat|avutil|swresample|swscale)\.so\.\d+|libsqlite3\.so\.0)\Z")
OURS = ("encore-engine", "encore-cli")

LIB = os.environ.get("ENCORE_LIB", "/usr/local/lib/encore")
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
    """This version of the engine: the release it is made from and our two programs."""
    h = hashlib.sha256(SHA256.encode())
    for name in OURS:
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


def ready():
    now = stamp(ENGINE)
    return len(now) == 2 and now[1] == identity()


def assemble(source, target):
    """target: the release's files (source), as links, and our two programs, copied: they find the rest beside themselves."""
    new = target + ".new"
    shutil.rmtree(new, ignore_errors=True)
    shutil.copytree(source, new, copy_function=os.link)
    for name in OURS:
        shutil.copy2(os.path.join(LIB, name), os.path.join(new, name))
        os.chmod(os.path.join(new, name), 0o755)
    with open(os.path.join(new, "encore.stamp"), "w", encoding="ascii") as f:
        f.write("%s %s\n" % (VERSION, identity()))
    shutil.rmtree(target, ignore_errors=True)
    os.rename(new, target)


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
    for name in ("venture-framework.jar", "java/jdk/lib/server/libjvm.so", "libGLESv2.so"):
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


def steam_pages():
    loader = importlib.machinery.SourceFileLoader("q1qamd", QAMD)
    q = importlib.util.module_from_spec(importlib.util.spec_from_loader("q1qamd", loader))
    loader.exec_module(q)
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


def browse(url):
    if not META.match(url):
        raise Refused("usage", "not one of Meta's pages")
    done = threading.Event()

    def give(address):
        if not done.is_set():
            say(address=address)
        done.set()

    listen(give)
    threading.Thread(target=watch_steam, args=(give,), daemon=True).start()
    subprocess.Popen(["steam", "steam://openurl/" + url], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL)
    threading.Thread(target=lambda: (sys.stdin.buffer.read(), done.set()), daemon=True).start()
    done.wait(600)  # Meta's page is good for ten minutes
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


# --- Steam
def entry_text(game, name):
    """The .desktop file of a game. Its name is Meta's text: no line of it may become another key."""
    name = " ".join(name.split())
    return ("[Desktop Entry]\nType=Application\nName=%s\nExec=/usr/local/bin/encore play %s\nIcon=encore\n"
            "Categories=Game;\nNoDisplay=true\n" % (name.replace("\\", "\\\\"), game))


def to_steam(game, name):
    if not re.fullmatch(r"[1-9]\d{4,19}", game):
        raise Refused("usage", "not the number of a game")
    folder = os.path.join(DATA, "steam")
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, "encore-%s.desktop" % game)
    with open(path, "w", encoding="utf-8") as f:
        f.write(entry_text(game, name))
    os.chmod(path, 0o755)
    # what SteamOS's own "Add to Steam" does: Steam takes the file only while this one exists
    open("/tmp/addnonsteamgamefile", "w").close()
    subprocess.run(["steam", "steam://addnonsteamgame/" + urllib.parse.quote(path, safe="")], timeout=20, check=True,
                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    say(ok=True)


def main(argv):
    command, args = (argv or [""])[0], argv[1:]
    try:
        if command == "check":
            if not ready():
                raise Refused("engine", "the engine is not there")
            say(ok=True)
        elif command == "get":
            get()
        elif command == "browse" and len(args) == 1:
            browse(args[0])
        elif command == "callback" and len(args) == 1:
            callback(args[0])
        elif command == "steam" and len(args) == 2:
            to_steam(*args)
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
        say(error="offline" if no_net else "download" if command == "get" else "stopped", text=str(e))
        return 1
    return 0


if __name__ == "__main__":
    sys.stdout.flush()
    code = main(sys.argv[1:])
    sys.stdout.flush()
    os._exit(code)  # the threads that wait on a socket or on stdin do not hold the end
