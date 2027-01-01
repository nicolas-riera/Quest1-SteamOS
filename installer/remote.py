#!/usr/bin/env python3
"""The PC's side of an install or update without the Windows app, for Linux, WSL and tests: drives installer/agent.py in
the micro Linux (`fastboot boot installer.img`) and lends the headset its way to the internet. This side only makes
outgoing connections and keeps nothing but the boot image. Standard library only.

    remote.py status
    remote.py install --accept-wipe [--logs on|off]     erases the headset's userdata
    remote.py install --accept-wipe --replace [--logs on|off]  changes a dual-boot headset to SteamOS only
    remote.py install --beside [--size GiB] [--logs on|off]  installs SteamOS in a file beside Horizon OS
    (install, update: --channel test takes the version being tested instead of the last release)
    remote.py update | rollback | repair | boot                  (boot: only the boot image of the version in use)
        [--agent http://192.168.77.1:8077] [--boot FILE]

At the end it writes the version's boot image to --boot (default boot.img) and says which slot to flash it to."""
import argparse, http.client, json, socket, sys, threading, time
from urllib.parse import urlparse


class Agent:
    def __init__(self, url):
        u = urlparse(url)
        self.host, self.port = u.hostname, u.port or 80

    def req(self, method, path, body=None, timeout=60):
        c = http.client.HTTPConnection(self.host, self.port, timeout=timeout)
        try:
            c.request(method, path, body=json.dumps(body) if body is not None else None)
            r = c.getresponse()
            data = r.read()
        finally:
            c.close()
        if r.status >= 300:
            raise RuntimeError("agent %s %s: %d %s" % (method, path, r.status, data.decode(errors="replace")))
        return data

    def json(self, method, path, body=None):
        return json.loads(self.req(method, path, body))


def splice(a, b):
    def pump(src, dst):
        try:
            for chunk in iter(lambda: src.recv(1 << 16), b""):
                dst.sendall(chunk)
        except OSError:
            pass
        for x in (src, dst):
            try:
                x.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
    t = threading.Thread(target=pump, args=(b, a), daemon=True)
    t.start()
    pump(a, b)
    t.join()
    a.close()
    b.close()


def tunnel_once(ag):
    """One connection lent to the headset: it says where to, we connect there."""
    s = socket.create_connection((ag.host, ag.port), timeout=30)
    try:
        s.sendall(b"GET /tunnel HTTP/1.1\r\nHost: headset\r\nUpgrade: q1tunnel\r\nConnection: Upgrade\r\n\r\n")
        buf = b""
        while b"\r\n\r\n" not in buf:
            b = s.recv(4096)
            if not b:
                raise OSError("tunnel refused")
            buf += b
        head, buf = buf.split(b"\r\n\r\n", 1)
        if b" 101 " not in head.split(b"\r\n")[0]:
            raise OSError("tunnel refused")
        s.settimeout(None)  # idle until the headset needs it
        while b"\n" not in buf:
            b = s.recv(4096)
            if not b:
                raise OSError("tunnel closed")
            buf += b
    except OSError:
        s.close()
        raise
    target, buf = buf.split(b"\n", 1)
    host, port = target.decode().rsplit(":", 1)
    try:
        t = socket.create_connection((host.strip("[]"), int(port)), timeout=30)
        t.settimeout(None)
    except OSError:
        s.sendall(b"NO\n")
        s.close()
        return
    s.sendall(b"OK\n")
    if buf:
        t.sendall(buf)
    threading.Thread(target=splice, args=(s, t), daemon=True).start()


def tunnels(ag, n=4):
    def worker():
        while True:
            try:
                tunnel_once(ag)
            except OSError:
                time.sleep(1)
    for _ in range(n):
        threading.Thread(target=worker, daemon=True).start()


def follow(ag, path, body):
    """Starts a job on the headset and passes its output through until it ends; returns the agent's last state."""
    n = ag.json("GET", "/events?from=0")["total"]
    ag.json("POST", path, body)
    misses = 0
    while True:
        try:
            js = ag.json("GET", "/events?from=%d" % n)
            misses = 0
        except OSError:  # a busy headset answers late, a cable moves: the work goes on there
            misses += 1
            if misses > 60:
                raise
            time.sleep(2)
            continue
        for l in js["lines"]:
            print(l, flush=True)
        n = js["next"]
        if js["state"] in ("done", "failed") and not js["lines"]:
            return js
        if not js["lines"]:
            time.sleep(1)


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("command", choices=["status", "install", "update", "rollback", "repair", "boot"])
    ap.add_argument("--agent", default="http://192.168.77.1:8077")
    ap.add_argument("--accept-wipe", action="store_true", help="install: everything on the headset is erased")
    ap.add_argument("--beside", action="store_true", help="install: put SteamOS in a file beside Horizon OS (no wipe)")
    ap.add_argument("--replace", action="store_true", help="install: change a dual-boot headset to SteamOS only (formats userdata)")
    ap.add_argument("--size", type=float, default=24.0, help="install --beside: SteamOS image size in GiB")
    ap.add_argument("--logs", choices=("on", "off"), default="on", help="install: our logs (on unless asked off)")
    ap.add_argument("--channel", choices=("stable", "test"), default="stable", help="the last release, or the version being tested")
    ap.add_argument("--boot", default="boot.img", help="where the boot image to flash goes")
    a = ap.parse_args()
    ag = Agent(a.agent)
    if a.command == "status":
        print(json.dumps(ag.json("GET", "/info"), indent=1))
        return
    body = {"time": time.time(), "channel": a.channel}
    if a.command == "install":
        if a.beside:
            if a.accept_wipe:
                sys.exit("--beside keeps Horizon OS and does not take --accept-wipe")
            if a.replace:
                sys.exit("--replace changes a dual-boot headset to SteamOS only; it does not combine with --beside")
            body.update(mode="beside", size=a.size, logs=a.logs)
        else:
            if not a.accept_wipe:
                sys.exit("this erases everything on the headset: --accept-wipe")
            body.update(wipe=True, logs=a.logs)
            if a.replace:
                body["replace"] = True
    tunnels(ag)
    js = follow(ag, "/" + a.command, body)
    if js["state"] == "failed":
        sys.exit((js.get("error") or {}).get("message") or "failed on the headset")
    res = js.get("result") or {}
    if not res.get("boot"):
        print("nothing to flash")
        return
    with open(a.boot, "wb") as f:
        f.write(ag.req("GET", "/boot.img", timeout=300))
    if a.command == "install" and a.beside:
        print("SteamOS is in userdata/steamos/holo.img beside Horizon OS; no partition was flashed or erased. "
              "Flash %s to both boot slots so the selector starts it (or use the app)." % a.boot)
    elif a.command == "install":
        print("flash %s to boot_a and boot_b, erase system_a and system_b, set_active the slot in use" % a.boot)
    elif res.get("slot"):
        print("flash %s to boot_%s" % (a.boot, res["slot"]))


if __name__ == "__main__":
    main()
