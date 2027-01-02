#!/usr/bin/env python3
"""Installer agent: runs in the micro Linux the PC app fastboot-boots on the headset (tools/build-boot.sh installer) and
lets the app start an install or an update there, over the USB network (http://192.168.77.1:8077). Standard library only.

The headset does the work itself (installer/update.py, on its own storage); the PC gives it power, a way to the internet
and, at the end, flashes the boot image with fastboot. Nothing is written to userdata before POST /install says the user
accepted the wipe, or POST /update asks for an update of the SteamOS that is there.

    GET  /info                 {"agent", "serial": the headset's own number, "userdata": bytes, "mem": bytes, "battery": %, "slot": "a"|"b", "system":
                                "steamos" | "partial" (an install that was interrupted) | null, "version", "commit",
                                "release": its tag, "previous", "horizon": {"build", "date"} of Meta's system when no SteamOS is there, "job", "state", "rc", "error", "result"}
    GET  /info also has "layout": "file" (file-backed SteamOS beside Horizon OS), "whole" (whole-device SteamOS),
                               "horizon" (Horizon OS userdata only) or "unknown" (blank or unrecognised medium)
    POST /install              body {"wipe": true, "logs": "on"|"off", "time": the PC's Unix time}: format userdata and
                               install; one that was interrupted goes on. "wipe" is the user's explicit yes.
                               body {"mode": "beside", "size": GiB}: install SteamOS in userdata/steamos/holo.img beside
                               Horizon OS without formatting userdata; size 16..1024 GiB (default 24).
                               body {"wipe": true, "replace": true}: deliberately change a dual-boot headset to a
                               whole-device SteamOS, formatting userdata (Horizon OS data is lost).
                               /update and /repair take "channel": "test", or "base": "http://127.0.0.1:PORT/", a version
                               built on the PC, which serves it there
    POST /update               body {"time"}: update the SteamOS on userdata to the published version
    POST /rollback             body {"time"}: the version before is the one to boot
    POST /repair               body {"time"}: the version in use made again, all of it, the user's files kept
    POST /stock                body {"wipe": true, "time"}: Meta's last system again, userdata emptied (installer/blocks.py)
    POST /boot                 nothing changes: "result" then names the boot image of the version in use
    GET  /boot.img             the boot image of the version the last job made (its slot is in "result")
    GET  /led                  {"rgb": [r, g, b]}: the power LED, as it is right now
    GET  /parts                what a backup holds: {"id": this headset (a hash), "slot", "chunk", "parts": [{"name", "size",
                               "used"}], "mark": another one once Android ran, "kept": [{"name", "size"}], read only}; GET /chunk?part=NAME&n=N is
                               one piece of it (installer/blocks.py)
    POST /restore              body {"wipe": true}: userdata is emptied; then PUT /chunk?part=NAME&n=N for each piece, and
                               then
                               POST /copied (a backup's end is told so too)
    GET  /tunnel               (Upgrade) a connection the app lends for one download: we send "host:port\n",
                               the app connects there and answers "OK\n", then it carries the bytes
    GET  /events?from=N        {"next": M, "lines": [...], "state"}: the running job's output from line N (the
                               "@step"/"@progress" lines drive the app's progress bars)
    POST /reboot               body {"target": "bootloader" | "" (Android/SteamOS) | "horizon" (one-shot
                               restart into Horizon OS on a dual-boot headset; writes boot-next)}

Development: python3 agent.py --listen 127.0.0.1 --port 8077 --userdata FILE_OR_LOOP_DEVICE [--args "--tree DIR ..."]"""
import argparse, colorsys, contextlib, json, math, os, queue, re, shlex, socket, struct, subprocess, sys, tempfile, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

VERSION = 2
A = None
B = None  # the partitions, for a backup (installer/blocks.py)
state = {"job": None, "state": "idle", "rc": None}
lines, lock, erasing = [], threading.Lock(), threading.Lock()


def userdata_dev():
    for d in sorted(os.listdir("/sys/class/block")):
        try:
            if "PARTNAME=userdata\n" in open("/sys/class/block/%s/uevent" % d).read():
                return "/dev/" + d
        except OSError:
            pass
    return None


def size_of(path):
    with open(path, "rb") as f:
        return f.seek(0, 2)


def battery():
    """The headset's charge in % (None elsewhere): the app waits for enough of it before it writes."""
    try:
        with open("/sys/class/power_supply/battery/capacity") as f:
            return int(f.read())
    except (OSError, ValueError):
        return None


def mem_total():
    for l in open("/proc/meminfo"):
        if l.startswith("MemTotal:"):
            return int(l.split()[1]) * 1024
    return 0


system = {}  # what userdata holds, looked at again after each job


def horizon():
    """Meta's system in the slot in use: {"build", "date"} as its own file says them, {} when there is none (SteamOS erases it). The app
    looks at the version under Android, and a headset that comes from its boot menu never showed it: an old one was then installed on, and
    its sensors, whose firmware only Horizon OS updates, stayed too old for SteamOS (issue #261)."""
    import bootimg
    top = tempfile.mkdtemp(prefix="quest1-horizon-")
    try:
        dev = B.dev("system_" + (bootimg.cmdline_slot() or "a"))
        if subprocess.run(["mount", "-t", "ext4", "-o", "ro,noload", dev, top], stderr=subprocess.DEVNULL).returncode:
            return {}
        try:
            for name in ("system/build.prop", "build.prop"):
                found = build_of(os.path.join(top, name))
                if found:
                    return found
        finally:
            subprocess.run(["umount", top])
    except Exception:  # (nothing here is worth an installer that does not start)
        pass
    finally:
        with contextlib.suppress(OSError):
            os.rmdir(top)
    return {}


def build_of(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            p = dict(l.strip().split("=", 1) for l in f if "=" in l and not l.startswith("#"))
    except OSError:
        return {}
    first = lambda *names: next((p[n] for n in names if p.get(n)), "")
    build = first("ro.build.fingerprint", "ro.system.build.fingerprint")
    return {"build": build, "date": first("ro.build.date.utc", "ro.system.build.date.utc")} if build else {}


def look():
    import update
    kind, more, layout = update.look_with_layout(A.userdata)
    system.clear()
    system.update({"system": kind}, **more)
    # What /info says of the layout: whole-device SteamOS, a file-backed SteamOS beside Horizon OS,
    # Horizon OS only, or an unknown/blank medium.
    system["layout"] = layout
    if kind is None:
        system["horizon"] = horizon()


# --- the power LED: fades white <-> blue while the headset works, then steady --------------------------------
# The panels are off for the whole install (micro-init, burn-in), so the LED is the only sign on the headset that
# it runs. The PMI8998's RGB LED (docs/power-led.md): 0..255 per channel, scaled to Meta's 70/255 like
# q1-led's default; the kernel's charging triggers are set to none first, or they fight the writes.
LEDS = "/sys/class/leds"
LED_TOP = 70
LED_WHITE, LED_BLUE = (LED_TOP, LED_TOP, LED_TOP), (0, 20, LED_TOP)
LED_DONE, LED_FAILED = (0, LED_TOP, 0), (LED_TOP, 0, 0)
LED_FADE_S = 1.2   # white, blue and white again
LED_RAINBOW_S = 3.0  # all the colours once: a press of the power button while the fade runs, for fun (another one: the fade)
LED_TICK_S = 0.04  # 25 colours a second: smooth to the eye, three small writes each
led_rainbow = False
led_works = 0  # how many fades run: a press counts only then
led_now = LED_WHITE  # what was written last: the app's bar shows it (GET /led)


def led_set(rgb):
    global led_now
    led_now = rgb
    for ch, v in zip(("red", "green", "blue"), rgb):
        try:
            with open("%s/%s/brightness" % (LEDS, ch), "w") as f:
                f.write(str(v))
        except OSError:  # no such LED (development on a PC): nothing to show
            pass


def led_take():
    for ch in ("red", "green", "blue"):
        try:
            with open("%s/%s/trigger" % (LEDS, ch), "w") as f:
                f.write("none")
        except OSError:
            pass


def led_colour(t):
    """The fade's colour t seconds after its start."""
    if led_rainbow:
        return tuple(round(LED_TOP * v) for v in colorsys.hsv_to_rgb(t / LED_RAINBOW_S % 1, 1, 1))
    k = 0.5 - 0.5 * math.cos(2 * math.pi * t / LED_FADE_S)
    return tuple(round(a + (b - a) * k) for a, b in zip(LED_WHITE, LED_BLUE))


def led_fade(done):
    """From white to blue and back until done is set (the work's end), then steady: green if it worked, red if not."""
    global led_works
    led_take()
    start = time.monotonic()
    led_works += 1
    while True:
        led_set(led_colour(time.monotonic() - start))
        if done.wait(LED_TICK_S):
            break
    led_works -= 1
    led_set(LED_DONE if state["rc"] in (0, 7) else LED_FAILED)  # 7: up to date already


EVENT = struct.Struct("llHHi")  # struct input_event: two longs of time, type, code, value
EV_KEY, KEY_POWER = 1, 116


def power_key():
    """The power button's input device (qpnp_pon), None on anything that has none."""
    try:
        for ev in sorted(os.listdir("/sys/class/input")):
            if ev.startswith("event"):
                with open("/sys/class/input/%s/device/name" % ev) as f:
                    if f.read().strip() == "qpnp_pon":
                        return "/dev/input/" + ev
    except OSError:
        pass
    return None


def power_presses(f):
    """Each press of the power button turns the rainbow on or off, for as long as f gives events."""
    global led_rainbow
    while True:
        e = f.read(EVENT.size)
        if not e or len(e) < EVENT.size:
            return
        if EVENT.unpack(e)[2:] == (EV_KEY, KEY_POWER, 1) and led_works:
            led_rainbow = not led_rainbow


def power_watch():
    path = power_key()
    if path:
        try:
            with open(path, "rb", buffering=0) as f:
                power_presses(f)
        except OSError as e:
            print("power button: %s" % e, flush=True)


JOBS = ("install", "update", "rollback", "boot", "repair", "stock", "backup", "restore")
copying = None  # a backup or a restore: the PC asks for the pieces, so its end is the PC's to tell


def copy_job(name):
    """The LED fades while the PC copies; it stops by itself when the PC has asked for nothing for a while."""
    global copying
    if copying:
        copying["last"] = time.monotonic()
        return
    done = threading.Event()
    copying = {"done": done, "last": time.monotonic()}
    state.update(job=name, state="copying", rc=0, result=None, error=None)
    threading.Thread(target=led_fade, args=(done,), daemon=True).start()

    def watch():
        while not done.wait(5):
            if time.monotonic() - copying["last"] > 30:
                copy_end()
    threading.Thread(target=watch, daemon=True).start()


def copy_end():
    global copying
    if copying:
        copying["done"].set()
        copying = None
        state.update(state="done")


def run_job(name, cmd, env=None):
    with lock:
        lines.append("@agent " + json.dumps({"job": name, "cmd": cmd}))
    done = threading.Event()
    if name in JOBS:
        threading.Thread(target=led_fade, args=(done,), daemon=True).start()
    try:
        run_proc(cmd, env)
    except Exception as e:  # else the job runs for ever for the app, and no other one starts until the headset restarts
        with lock:
            lines.append("the job ended: %s" % e)
        state.update(rc=-1, error=state.get("error") or {"message": str(e)}, state="failed")
    finally:
        done.set()


def run_proc(cmd, env):
    # stdin /dev/null: the micro Linux's init may have none, and pacman's hooks then get no targets
    p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                         errors="replace", env=dict(os.environ, **(env or {})))
    for l in p.stdout:
        with lock:
            lines.append(l.rstrip("\n"))
        for kind in ("result", "error"):
            if l.startswith("@%s {" % kind):
                try:
                    state[kind] = json.loads(l.split(" ", 1)[1])
                except ValueError:  # another process of the job wrote into the line: it is in the output as it came
                    pass
    rc = p.wait()
    if A:
        try:
            look()
        except Exception as e:  # what the app is told of userdata is then what it was
            lines.append("looking at userdata: %s" % e)
    state["rc"] = rc
    state["state"] = "done" if rc in (0, 7) else "failed"  # 7: up to date already (installer/update.py)


def start_job(name, *args, program="update.py"):
    if state["state"] == "running" or copying:
        return False
    state.update(job=name, state="running", rc=None, result=None, error=None)
    px = "http://%s:%d" % PROXY
    env = {"http_proxy": px, "https_proxy": px, "HTTP_PROXY": px, "HTTPS_PROXY": px} if A.tunnel else {}
    cmd = [sys.executable, "-u", os.path.join(HERE, program), *args, "--device", A.userdata, "--no-boot"]
    cmd += shlex.split(A.args) if program == "update.py" else []
    threading.Thread(target=run_job, args=(name, cmd, env), daemon=True).start()
    return True


# --- the way out: tunnels the PC opens to us (GET /tunnel), used by a local proxy for the downloads -------------
# The headset has no route to the internet and the PC must not have to accept connections (firewall prompts on
# the USB network), so the PC keeps a few connections open to the agent; for each connection made
# through the proxy, one tunnel gets "host:port\n", the PC connects there, answers "OK\n", and bytes flow.
tunnels = queue.Queue()
PROXY = ("127.0.0.1", 3128)


def take_tunnel(timeout=60):
    """A tunnel that is still open: those whose PC side went away (the app restarted, a run was killed) are
    dropped here instead of failing the request that would use them. queue.Empty when none comes."""
    end = time.monotonic() + timeout  # (the PC sets the wall clock meanwhile)
    while True:
        t, done = tunnels.get(timeout=max(0.1, end - time.monotonic()))
        try:
            alive = t.recv(1, socket.MSG_PEEK | socket.MSG_DONTWAIT) != b""  # the PC never speaks first
        except BlockingIOError:
            alive = True
        except OSError:
            alive = False
        if alive:
            return t, done
        done.set()


def splice(a, b):
    def pump(src, dst):
        try:
            for chunk in iter(lambda: src.recv(1 << 16), b""):
                dst.sendall(chunk)
        except OSError:
            pass
        for s in (src, dst):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
    t = threading.Thread(target=pump, args=(b, a), daemon=True)
    t.start()
    pump(a, b)
    t.join()


def proxy_client(c):
    try:
        head = b""
        while b"\r\n\r\n" not in head and len(head) < 65536:
            b = c.recv(4096)
            if not b:
                return
            head += b
        line = head.split(b"\r\n", 1)[0].decode("latin-1").split()
        if line[0] == "CONNECT":
            target, rest = line[1], b""
        else:  # plain http: the server gets the path, some do not take a whole address
            u = urlparse(line[1])
            first = "%s %s %s" % (line[0], u.path + ("?" + u.query if u.query else "") or "/", line[2])
            target, rest = "%s:%d" % (u.hostname, u.port or 80), first.encode("latin-1") + head[head.index(b"\r\n"):]
        with lock:
            lines.append("@tunnel " + json.dumps({"to": target}))
        try:
            t, done = take_tunnel()
        except queue.Empty:
            c.sendall(b"HTTP/1.1 503 No tunnel from the PC\r\n\r\n")
            return
        try:
            t.sendall(target.encode() + b"\n")
            t.settimeout(45)  # the PC gives up after 30 s; a cable pulled and put back leaves tunnels nobody answers
            ok = t.recv(3)
            t.settimeout(None)
            if ok != b"OK\n":
                c.sendall(b"HTTP/1.1 502 Unreachable\r\n\r\n")
                return
            if line[0] == "CONNECT":
                c.sendall(b"HTTP/1.1 200 Connection established\r\n\r\n")
            else:
                t.sendall(rest)
            for x in (c, t):  # an answer in two parts would wait for the first one's acknowledgement
                x.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            splice(c, t)
        finally:
            done.set()
    finally:
        c.close()


def proxy_server():
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(PROXY)
    s.listen(128)
    while True:
        c, _ = s.accept()
        threading.Thread(target=proxy_client, args=(c,), daemon=True).start()


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def reply(self, code, obj=None, headers=None):
        body = json.dumps(obj).encode() if obj is not None else b""
        self.send_response(code)
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        return json.loads(self.rfile.read(n) or b"{}")

    def foreign(self):
        """A web page open in the PC's browser, which could start a wipe, take a tunnel or hold the work up: told so. A browser names the
        page in Origin, not for a plain GET; the languages it always says, and our programs never. A page whose own name was made to lead
        here (DNS rebinding) asks for that name: the app asks for an address, or for "headset" (its tunnels)."""
        host = (self.headers.get("Host") or "").rsplit(":", 1)[0]
        if not any(self.headers.get(h) for h in ("Origin", "Referer", "Sec-Fetch-Site", "Accept-Language")) \
                and re.fullmatch(r"[0-9.]*|localhost|headset|\[[0-9a-fA-F:.]+\]", host):
            return False
        self.close_connection = True
        with contextlib.suppress(OSError, ValueError):  # (closed with something unread, Windows drops the answer too)
            self.rfile.read(min(int(self.headers.get("Content-Length") or 0), 1 << 16))
        self.reply(403, {"error": "not for web pages"})
        return True

    def do_GET(self):
        import bootimg
        if self.foreign():
            return
        u = urlparse(self.path)
        if u.path == "/led":
            return self.reply(200, {"rgb": led_now})
        if u.path in ("/parts", "/chunk"):
            if state["state"] == "running":
                return self.reply(409, {"error": "a job is running"})
            if system.get("layout") == "file":
                return self.reply(409, {"error": "backup of a dual-boot headset is not supported yet"})
            try:
                if u.path == "/parts":
                    return self.reply(200, B.parts())
                q = parse_qs(u.query)
                data = B.read(q["part"][0], int(q["n"][0]))
            except (OSError, ValueError, KeyError, B.Error) as e:
                return self.reply(400, {"error": str(e)})
            copy_job("backup")
            return self.send(data)
        if u.path == "/tunnel":  # the PC's way in for our downloads: kept until a proxy client used it
            self.send_response(101)
            self.send_header("Upgrade", "q1tunnel")
            self.send_header("Connection", "Upgrade")
            self.end_headers()
            self.wfile.flush()
            done = threading.Event()
            tunnels.put((self.connection, done))
            done.wait()
            self.close_connection = True
            return
        if u.path == "/info":
            return self.reply(200, {"agent": VERSION, "serial": B.number() if B else "", "userdata": size_of(A.userdata), "mem": mem_total(),
                                    "battery": battery(), "slot": bootimg.cmdline_slot(), **system, **state})
        if u.path == "/events":
            n = int(parse_qs(u.query).get("from", ["0"])[0])
            with lock:
                chunk = lines[n:n + 2000]
            return self.reply(200, {"next": n + len(chunk), "total": len(lines), "lines": chunk, **state})
        if u.path == "/boot.img":
            data = self.boot_image()
            if data is None:
                return self.reply(409, {"error": "no boot image"})
            return self.send(data)
        self.reply(404, {"error": "not found"})

    def send(self, data):
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_PUT(self):
        """A piece of a backup, back to where it was read (POST /restore came first: the user's yes)."""
        if self.foreign():
            return
        u, n = urlparse(self.path), int(self.headers.get("Content-Length") or 0)
        if u.path != "/chunk" or n > (5 << 20):
            self.close_connection = True
            return self.reply(404, {"error": "not found"})
        data = self.rfile.read(n)
        if state["state"] == "running":
            return self.reply(409, {"error": "a job is running"})
        if system.get("layout") == "file":
            return self.reply(409, {"error": "restore of a dual-boot headset is not supported yet"})
        try:
            q = parse_qs(u.query)
            B.write(q["part"][0], int(q["n"][0]), data)
        except (OSError, ValueError, KeyError, B.Error) as e:
            return self.reply(400, {"error": str(e)})
        copy_job("restore")
        self.reply(200, {"ok": True})

    @staticmethod
    def boot_image():
        import argparse as ap
        import bootimg
        import update
        res = state.get("result") or {}
        rel = res.get("boot")
        if state["state"] == "running":
            return None
        if system.get("layout") == "file" and not rel:
            # result() announces no boot path when the version's own image lacks the selector (expecting
            # the app to flash the one already in a slot). Serve that slot's selector here, or a version
            # built from an older tree would fail with "the headset made no boot image" despite a slot
            # holding the selector.
            cur = bootimg.slot()
            if cur is not None and bootimg.has_selector(cur):
                return cur.rstrip(b"\0")
            return None
        if not rel:
            return None
        if system.get("layout") == "file":
            # the image lives inside Horizon OS's mounted userdata
            t = tempfile.mkdtemp(prefix="quest1-bootimg-")
            m2 = None
            loop = None
            try:
                if subprocess.run(["mount", "-t", "ext4", "-o", "ro,noload", A.userdata, t], stderr=subprocess.DEVNULL).returncode:
                    return None
                img = os.path.join(t, "steamos", "holo.img")
                lp = subprocess.run(["losetup", "-f", "--show", img], capture_output=True, text=True)
                if lp.returncode:
                    return None
                loop = lp.stdout.strip()
                m2 = tempfile.mkdtemp(prefix="quest1-bootimg2-")
                if subprocess.run(["mount", "-t", "ext4", "-o", "ro,noload", loop, m2], stderr=subprocess.DEVNULL).returncode:
                    return None
                with open(os.path.join(m2, rel), "rb") as f:
                    data = f.read()
                if bootimg.has_selector(data):
                    return data
                # an older version's stock boot image: keep the selector already in a slot (either one:
                # Meta's updater writes the inactive slot, so the selector may not be the slot that booted)
                cur = bootimg.slot()
                if cur is not None and bootimg.has_selector(cur):
                    return cur.rstrip(b"\0")
                return None
            finally:
                if m2:
                    subprocess.run(["umount", m2], stderr=subprocess.DEVNULL)
                    with contextlib.suppress(OSError):
                        os.rmdir(m2)
                if loop:
                    subprocess.run(["losetup", "-d", loop], stderr=subprocess.DEVNULL)
                subprocess.run(["umount", t], stderr=subprocess.DEVNULL)
                with contextlib.suppress(OSError):
                    os.rmdir(t)
        with update.mounted(ap.Namespace(top=None, device=A.userdata)) as sr:
            with open(sr.p(rel), "rb") as f:
                return f.read()

    def do_POST(self):
        if self.foreign():
            return
        u = urlparse(self.path)
        b = self.body()
        t = b.get("time")
        if t and abs(time.time() - t) > 60:  # no clock at boot (1970): the servers' certificates would not be valid yet
            time.clock_settime(time.CLOCK_REALTIME, t)
        if u.path in ("/restore", "/stock") and b.get("wipe") is not True:
            return self.reply(403, {"error": "the user has not accepted the wipe"})
        if u.path == "/restore":
            if state["state"] == "running":
                return self.reply(409, {"error": "a job is running"})
            if system.get("layout") == "file":
                return self.reply(409, {"error": "a restore would overwrite Horizon OS; not allowed in dual-boot layout"})
            copy_job("restore")
            system.clear()  # from here on nothing on it starts, and there is nothing left to keep, whatever happens
            system["system"] = "partial"
            try:
                with erasing:  # (asked twice when the cable was pulled during the first)
                    B.erase()
            except (OSError, B.Error) as e:
                return self.reply(500, {"error": str(e)})
            return self.reply(200, {"ok": True})
        if u.path == "/copied":
            copy_end()
            return self.reply(200, {"ok": True})
        if u.path in ("/install", "/update", "/rollback", "/boot", "/repair", "/stock"):
            name, source = u.path[1:], ["--channel", "test"] if b.get("channel") == "test" else []
            if re.fullmatch(r"http://127\.0\.0\.1:\d{1,5}/", str(b.get("base", ""))):  # a version built on the PC, which serves it
                source = ["--base", b["base"]]
            if name == "install":
                if b.get("mode") == "beside":
                    # non-destructive: the image is created inside Horizon OS's userdata, nothing outside it is formatted
                    if b.get("wipe") is True:
                        return self.reply(400, {"error": "beside does not accept wipe"})
                    size = b.get("size", 24)
                    try:
                        size = float(size)
                        if not (16 <= size <= 1024):
                            raise ValueError
                    except (TypeError, ValueError):
                        return self.reply(400, {"error": "size must be a number of GiB between 16 and 1024"})
                    ok = start_job(name, "fresh", "--beside", "--size", str(size), "--logs", "off" if b.get("logs") == "off" else "on", *source)
                else:
                    if b.get("wipe") is not True:
                        return self.reply(403, {"error": "the user has not accepted the wipe"})
                    replace = b.get("replace") is True
                    if not replace and (system.get("system") in ("both", "both-partial") or system.get("layout") == "file"):
                        return self.reply(409, {"error": "this headset also holds Horizon OS; use mode=beside or replace"})
                    extra = ["--replace"] if replace else []
                    ok = start_job(name, "fresh", "--accept-wipe", *extra, "--logs", "off" if b.get("logs") == "off" else "on", *source)
            elif name == "stock":
                if system.get("layout") == "file":
                    return self.reply(409, {"error": "this headset also holds Horizon OS; return to stock is not allowed"})
                ok = start_job(name, "stock", "--accept-wipe", program="blocks.py")
            elif system.get("system") not in ("steamos", "both", "both-partial"):
                return self.reply(409, {"error": "no SteamOS on this headset"})
            else:
                ok = start_job(name, *{"update": ["install"], "repair": ["install", "--again", "--whole"]}.get(name, [name]), *source)
            if not ok:
                return self.reply(409, {"error": "a job is running"})
            return self.reply(202, {"job": name, "state": "running"})
        if u.path == "/reboot":
            if state["state"] == "running" or erasing.locked():
                return self.reply(409, {"error": "a job is running"})
            target = b.get("target") or ""
            if target == "horizon" and system.get("layout") == "file":
                # the one-shot the selector consumes at the next boot: restart into Horizon OS once, the
                # boot after that goes on with the saved choice. Only a file-backed (dual) headset asks
                # for this; the selector's boot-next is consumed before it is acted on (initrd/init).
                # The userdata is mounted by Horizon OS normally; under SteamOS the agent mounts it the
                # same way q1-pc does: the plain rw mount at the well-known place.
                ud = userdata_dev()
                top = tempfile.mkdtemp(prefix="quest1-bootnext-")
                wrote = False
                try:
                    if ud and subprocess.run(["mount", ud, top], stderr=subprocess.DEVNULL).returncode == 0:
                        try:
                            d = os.path.join(top, "steamos")
                            os.makedirs(d, exist_ok=True)
                            with open(os.path.join(d, "boot-next"), "w") as f:
                                f.write("horizon\n")
                            subprocess.run(["sync"])
                            wrote = True
                        finally:
                            subprocess.run(["umount", top], stderr=subprocess.DEVNULL)
                except OSError:
                    pass
                with contextlib.suppress(OSError):
                    os.rmdir(top)
                if not wrote:
                    return self.reply(500, {"error": "the one-shot choice could not be written to the headset's storage; it is not restarted"})
            self.reply(200, {"reboot": target})
            subprocess.run(["sync"])
            time.sleep(0.5)
            os.execv("/bin/rb", ["rb"] + ([target] if target else [])) if os.path.exists("/bin/rb") else subprocess.run(["reboot", "-f"])
            return
        self.reply(404, {"error": "not found"})


def main():
    global A, B
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--listen", default="192.168.77.1")
    ap.add_argument("--port", type=int, default=8077)
    ap.add_argument("--userdata", help="device (default: the partition named userdata)")
    ap.add_argument("--no-tunnel", dest="tunnel", action="store_false", help="development: this machine's own network")
    ap.add_argument("--args", default="", help="development: more arguments for update.py")
    ap.add_argument("--parts", help="development: a folder with files in place of the partitions (boot_a, system_a...)")
    A = ap.parse_args()
    if A.parts:
        import bootimg
        bootimg.PARTS = A.parts
    A.userdata = A.userdata or userdata_dev()
    if not A.userdata:
        sys.exit("no userdata partition")
    import blocks
    B = blocks.Blocks(A.userdata)
    B.Error = blocks.Error
    look()
    threading.Thread(target=proxy_server, daemon=True).start()
    threading.Thread(target=power_watch, daemon=True).start()
    ThreadingHTTPServer((A.listen, A.port), H).serve_forever()


if __name__ == "__main__":
    main()
