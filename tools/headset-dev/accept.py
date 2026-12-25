#!/usr/bin/python3
"""accept.py [SECONDS] [SCENE...]: a stream as somebody uses it, one scene after the other, SECONDS each (8), as root on the headset.
Nothing is handed over for a worn check before all of them hold (2026-12-24: a bench at 104 had the walls off, no room view and a still head;
worn it was "10 fps").

Each of: the menu closed, the dashboard with the PC's page, with Steam's page used (home, library, scrolling, the quick settings), opened and
closed, SteamVR's settings scrolled; then the same with the room view, and all of it again with a spectator (the hardware encoder at work).
SCENE keeps the scenes whose name has it ("_" for a space): accept.py 7 passthrough,_Steam_used spect

Before: a stream runs (vrstream), the panels lit (AGENTS.md, section 6), the head moving (headrec.py turns, headplay), `/tmp/q1-webdebug` made before SteamVR started, the play area's walls as the owner has them.
`cdplib.py` and `vrsettings.py` beside it; the spectator needs src/v4l2shim/venctest.c built as /usr/local/bin/q1-venctest-bench.

accept.py alone [SECONDS] [SCENE...]: the headset by itself, no stream and no PC: vrcompositor's own frames, with the menu closed, Steam's page still
and used, SteamVR's settings, the room view, the desktop (Plasma) still, with a terminal that never stops, and closed. Before: the same but the stream.

A line each: new pictures a second (mean, least of 2 s), late commits, the warp's GPU time, page faults of the GPU, vrcompositor's own rate, the
spectator's. FAIL: more than 2 under the panels' rate, or 8 in some 2 s, or the scene could not be set up: it is then not measured.

And the controllers' own rate, with a menu open (closed, a stream has the PC's): how often a second the panels show them, and their laser, somewhere
new. They are made to move all along. Under 97 % of the panels' rate is a FAIL. Until 2026-12-25 this was not looked at: a menu over a
stream, worn, had them at 30 of 90 while each scene here said "ok", as the stream's pictures held 89."""
import json
import math
import os
import re
import subprocess
import sys
import time

VRLINK = "/tmp/steamvr/logs/vrlink.txt"
LAYER = "/tmp/quest1-compat-vrcompositor.log"
HIDDEN = "/run/user/1000/quest1-dashboard-hidden"
ROOM = "/dev/shm/quest1-roomview.shown"
SPECTATED = "/tmp/quest1-spectator"
SETTINGS = "/home/steamos/.local/share/Steam/config/steamvr.vrsettings"
USER = ["runuser", "-u", "steamos", "--", "env", "XDG_RUNTIME_DIR=/run/user/1000", "HOME=/home/steamos",
        "LD_LIBRARY_PATH=/opt/steamvr/bin/linuxarm64"]


def mean(xs):
    return sum(xs) / len(xs) if xs else 0.0


def read_rates(journal):
    """Monado's reports of 2 s: {new: pictures a second of each, late, warp (ms), warp_max, own: vrcompositor's rate or None, spectator}.
    The first report is left out: it began before the scene."""
    w = re.findall(r"direct: ([\d.]+)/s warped \(([\d.]+)/s.*?gpu ([\d.]+) ms avg \(max ([\d.]+)\).*?late (\d+)", journal)[1:]
    pics = re.findall(r"pictures by themselves: ([\d.]+)/s shown", journal)[1:]
    new = [float(x[1]) for x in w]
    r = dict(new=new, late=sum(int(x[4]) for x in w), warp=mean([float(x[2]) for x in w]), warp_max=max([float(x[3]) for x in w] or [0]),
             own=None, ctrls=ctrl_rates(journal, new), spectator=[(float(a), float(b)) for a, b in re.findall(r"spectator: ([\d.]+) frames/s, gpu ([\d.]+)", journal)])
    # a stream's pictures, when they go to Monado by themselves, are what must hold the rate; vrcompositor's frames are said beside
    if pics and len(pics) >= len(w) - 1:
        r["own"], r["new"] = mean(new), [float(x) for x in pics]
    return r


def ctrl_rates(journal, frames):
    """How often a second the panels showed the controllers somewhere new, for each report of 2 s: pictures of their own (the layer's) with a hand that has
    moved, and for the ticks that had none of these, vrcompositor's frames, which they are in then (`frames`: new ones a second)."""
    reports, own = [], None
    for line in journal.splitlines():
        m = re.search(r"direct: ([\d.]+)/s warped", line)
        if m:
            reports.append([float(m[1]), None])
        m = re.search(r"controllers by themselves: ([\d.]+)/s new \(([\d.]+)/s with a hand moved\), ([\d.]+)/s shown again", line)
        if m and reports:
            reports[-1][1] = [float(x) for x in m.groups()]
    out = []
    for (ticks, own), frame in zip(reports[1:], frames):
        new, moved, again = own or (0, 0, 0)
        out.append(moved + frame * max(0.0, 1 - (new + again) / ticks) if ticks else 0.0)
    return out


def ctrls_hold(rates, rate):
    return bool(rates) and mean(rates) >= 0.97 * rate


def worst(rates, reports=3):
    """the least of 5 s or so in a row (reports are 2 s each)"""
    return min(mean(rates[i:i + reports]) for i in range(max(1, len(rates) - reports + 1))) if rates else 0.0


def holds(new, rate):
    return bool(new) and mean(new) >= rate - 2 and min(new) >= rate - 8


def sh(*a, t=25):
    try:
        return subprocess.run(a, capture_output=True, text=True, errors="replace", timeout=t).stdout
    except subprocess.TimeoutExpired:
        return "TIMEOUT"


def as_user(script):
    sh(*USER, "sh", "-c", script)


# (each hand connected, and moving where the driver knows how: one before 2026-12-25 takes the first word of the two)
HANDS = r"left connected 900\nleft moving 900\nright connected 900\nright moving 900\n"


def hands():
    as_user('printf "%s" > /tmp/quest1-ctrl-press' % HANDS)


def press():
    as_user(r'printf "%sleft system 1 0.12\n" > /tmp/quest1-ctrl-press' % HANDS)


def press_twice():
    # from one shell: two spawns under load came 0.6 s apart, and SteamVR saw two presses (2026-12-24)
    as_user(r'P="%sleft system 1 0.1\n"; printf "$P" > /tmp/quest1-ctrl-press; sleep .2; printf "$P" > /tmp/quest1-ctrl-press' % HANDS)


def room_on():
    try:
        return time.time() - os.stat(ROOM).st_mtime < 2.5
    except OSError:
        return False


def moved(places, seconds):
    """A page scrolled up and down: it was at this many places. 60 px a step, and drawn at some of them only, but one that stands still has a few in all."""
    return places >= min(10, 2 * seconds)


def until(is_on, on, do, wait):
    for _ in range(4):
        if is_on() == on:
            return True
        do()
        time.sleep(wait)
    return is_on() == on


def room(on):
    return until(room_on, on, press_twice, 3.5)


def dash(on):
    return until(lambda: not os.path.exists(HIDDEN), on, press, 2.5)


# A hand in Steam: home and library in turn, scrolled, the pointer over the tiles, the quick settings opened and closed. (2026-12-25: until then
# this called vrdash with names it does not know, and no page ever changed.)
class Hand:
    def __init__(self, cdplib):
        pages = cdplib.pages()

        def sock(ok):
            return cdplib.WS([p for p in pages if ok(p["title"])][0]["webSocketDebuggerUrl"])
        self.js = sock(lambda t: "SharedJSContext" in t)
        self.page = sock(lambda t: t == "SteamVR")
        self.bar = sock(lambda t: "gamepadui.bar (" in t)
        self.w, self.h = self.page.ev("[innerWidth,innerHeight]")
        self.k, self.seen = 0, set()

    def go(self, path):
        self.js.ev("SteamUIStore.WindowStore.VRGamepadUIMainWindowInstance.Navigate(%s)" % json.dumps(path))

    @staticmethod
    def mouse(ws, kind, x, y, **more):
        ws.call("Input.dispatchMouseEvent", dict(type=kind, x=x, y=y, **more))

    def quick(self):
        """the clock of the bar: opens the quick settings, or closes them"""
        x = self.bar.ev("(()=>{const e=[...document.querySelectorAll('button')].find(e=>/^\\s*\\d+:\\d\\d/.test(e.innerText));"
                        "if(!e)return 0;const r=e.getBoundingClientRect();return r.x+r.width/2})()")
        if x:
            self.mouse(self.bar, "mouseMoved", x, 40)
            for kind in ("mousePressed", "mouseReleased"):
                self.mouse(self.bar, kind, x, 40, button="left", clickCount=1)

    def step(self):
        self.k += 1
        if self.k % 8 == 0:
            self.quick()
            time.sleep(1)
            self.quick()
            return
        if self.k % 2:
            self.go("/library" if self.k % 4 == 1 else "/library/home")
            time.sleep(.4)
        for i in range(30):
            if i % 2:
                self.mouse(self.page, "mouseWheel", self.w / 2, self.h * .6, deltaX=0, deltaY=90 if self.k % 2 else -90)
            else:
                self.mouse(self.page, "mouseMoved", self.w * (.5 + .35 * math.sin(i / 5)), self.h * (.55 + .2 * math.sin(i / 7)))
            time.sleep(.033)
        self.seen.add(self.js.ev("SteamUIStore.WindowStore.VRGamepadUIMainWindowInstance.BrowserWindow.location.pathname") or "?")


VISIBLE = "JSON.stringify([...FrameStore.frames].filter(f=>f.isCurrentlyVisible).map(f=>f.isRemoteFrame))"


# SteamVR's settings: the page of them with the most to scroll, opened. Until 2026-12-25 it was the one that was there, 105 px longer than its window,
# and only scrolled down: "VR settings scrolled" was a page that stood still after its first second.
LONGEST = """(async () => {
    const wait = (ms) => new Promise((r) => setTimeout(r, ms)), room = () => Math.max(0, ...[...document.querySelectorAll('*')].filter((e) =>
        /auto|scroll/.test(getComputedStyle(e).overflowY) && e.clientHeight > 200).map((e) => e.scrollHeight - e.clientHeight));
    let best = -1, most = 0;
    const buttons = () => document.querySelectorAll('.SettingsSidebarButton');
    for (let i = 0; i < buttons().length; i++) {
        buttons()[i].click();
        await wait(350);
        if (room() > most) { most = room(); best = i; }
    }
    if (best >= 0) { buttons()[best].click(); await wait(600); }
    return room();
})()"""


class Desktop:
    """SteamOS's desktop mode, opened as Steam's "+" menu does (steamos-nested-desktop, docs/desktop.md)"""
    UNIT = "q1-accept-desktop"

    @staticmethod
    def shell():
        """the environment of the desktop's own shell, once it is there"""
        for p in sh("pgrep", "-x", "plasmashell").split():
            try:
                with open("/proc/%s/environ" % p, "rb") as f:
                    env = dict(x.split("=", 1) for x in f.read().decode("utf-8", "replace").split("\0") if "=" in x)
            except OSError:
                continue
            if env.get("XDG_RUNTIME_DIR", "").endswith("nested_plasma"):
                return env
        return None

    def open(self):
        sh("systemctl", "reset-failed", self.UNIT)
        sh("systemd-run", "-q", "--unit", self.UNIT, "--uid=steamos", "--gid=steamos", "-p", "KillMode=mixed", "-E", "HOME=/home/steamos", "-E", "DISPLAY=:1",
           "-E", "XDG_RUNTIME_DIR=/run/user/1000", "-E", "DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus", "/usr/local/bin/steamos-nested-desktop")
        return sh("systemctl", "is-active", self.UNIT).strip() == "active"

    def ready(self, wait):
        for _ in range(wait):
            if self.shell():
                return True
            time.sleep(1)
        return False

    def run(self, *command):
        env = self.shell()
        if not env:
            return False
        subprocess.Popen(["runuser", "-u", "steamos", "--", "env", "-i"] + ["%s=%s" % x for x in env.items()] + list(command),
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
        time.sleep(4)
        return True

    def close(self):
        sh("systemctl", "stop", self.UNIT)


class Bench:
    def __init__(self, seconds, want, rate):
        self.seconds, self.want, self.rate = seconds, want, rate
        self.hand = self.ui = None
        self.results = []

    def settings_page(self):
        if self.ui is None:
            import vrsettings
            try:
                self.ui = vrsettings.Page("systemui.html")
            except (Exception, SystemExit) as e:
                print("no settings page:", e)
        return self.ui

    def window(self, local):
        """the dashboard's window: the headset's own Steam, or the PC's, which a stream shows first (until 2026-12-25 every scene saw that alone)"""
        ui, goal = self.settings_page(), "[false]" if local else "[true]"
        if not ui:
            return False
        ui.page.ev('window.Dashboard.switchToFrameInternal([...FrameStore.frames].find(f=>f.isRemoteFrame==%s&&f.title=="Steam"),'
                   'undefined,"bench")' % ("false" if local else "true"))
        for _ in range(12):
            time.sleep(.4)
            if ui.page.ev(VISIBLE) == goal:
                return True
        print("window:", ui.page.ev(VISIBLE))
        return False

    def settings(self, on=True):
        if not self.settings_page() or (on and not self.window(True)):
            return False
        why = self.ui.settings(on)
        if not why and on:
            room_ = self.ui.page.ev(LONGEST)
            why = "" if room_ and room_ > 300 else "no page of them scrolls (%s px)" % room_
        if why:
            print("settings:", why)
        return not why

    def use_steam(self):
        if self.hand is None:
            import cdplib
            self.hand = Hand(cdplib)
        self.hand.step()

    def measure(self, what, during):
        at, since, t0 = os.path.getsize(LAYER), time.strftime("%Y-%m-%d %H:%M:%S"), time.time()
        off = len(re.findall("Room view disabled", open(VRLINK, errors="replace").read())) if os.path.exists(VRLINK) else 0
        while time.time() - t0 < self.seconds:
            during() if during else time.sleep(.5)
        r = read_rates(sh("journalctl", "-u", "monado", "--since", since, "--no-pager", "-o", "cat"))
        faults = sh("journalctl", "-k", "--since", since, "--no-pager").count("PAGE FAULT")
        with open(LAYER, errors="replace") as f:
            f.seek(at if os.path.getsize(LAYER) >= at else 0)
            cleared = re.findall(r"of the former (\d+) %", f.read())
        ok = holds(r["new"], self.rate)
        more = "" if r["own"] is None else " | vrcompositor %.1f" % r["own"]
        if "menu closed" not in what:
            more += " | controllers %.1f, worst 5 s %.1f" % (mean(r["ctrls"]), worst(r["ctrls"]))
            if not ctrls_hold(r["ctrls"], self.rate):
                more += " (FAIL)"
                ok = False
        if os.path.exists(VRLINK):
            more += " | room off %d x" % (len(re.findall("Room view disabled", open(VRLINK, errors="replace").read())) - off)
        if r["spectator"]:
            more += " | spectator " + " ".join("%.1f/s %.2f ms" % x for x in r["spectator"])
        print("%-4s %-46s %5.1f fps, least %5.1f | late %3d | warp %.2f ms (max %.1f) | cleared %s %% | faults %d%s" % (
            "ok" if ok else "FAIL", what, mean(r["new"]), min(r["new"] or [0]), r["late"], r["warp"], r["warp_max"], "/".join(cleared[-2:]) or "-",
            faults, more), flush=True)
        return ok

    def scene(self, name, prepare, during=None):
        if self.want and not any(x in name for x in self.want):
            return
        ready = prepare()
        time.sleep(1.5)
        if not ready:
            print("FAIL could not set up, not measured: " + name, flush=True)
            self.results.append(False)
            return
        scrolls = "settings scrolled" in name
        if scrolls:
            import vrsettings
            self.ui.page.ev(vrsettings.WATCH)
        ok = self.measure(name, during)
        if scrolls:
            places = self.ui.page.ev("(() => { const s = window.q1seen; s.stop(); delete window.q1seen; return s.tops.size; })()") or 0
            if not moved(places, self.seconds):
                print("FAIL the page did not scroll all along (%d places): %s" % (places, name), flush=True)
                ok = False
        if name.startswith("passthrough") and not room_on():
            print("FAIL the room view went off during: " + name, flush=True)
            ok = False
        self.results.append(ok)

    def scenes(self, tag=""):
        def toggle():
            press()
            time.sleep(1.6)

        def scroll():
            self.ui.act("scroll", 2.0)  # a second down, a second up (one second at a time it only ever went down, and then stood still)
        for view, on in (("", False), ("passthrough, ", True)):
            self.scene((view or "stream, ") + "menu closed" + tag, lambda: dash(False) and room(on))
            self.scene((view or "dashboard, ") + "the PC's page" + tag, lambda: room(on) and dash(True) and self.window(False))
            self.scene((view or "dashboard, ") + "Steam used" + tag, lambda: room(on) and dash(True) and self.window(True), self.use_steam)
            if not on:
                self.scene("dashboard opened and closed" + tag, lambda: room(False), toggle)
            self.scene((view or "dashboard, ") + "VR settings scrolled" + tag, lambda: room(on) and dash(True) and self.settings(), scroll)
            if self.ui:
                self.settings(False)

    def alone(self):
        """what somebody does without a PC"""
        def scroll():
            self.ui.act("scroll", 2.0)
        for view, on in (("", False), ("passthrough, ", True)):
            self.scene(view + "menu closed", lambda: dash(False) and room(on))
            self.scene(view + "Steam still", lambda: room(on) and dash(True) and self.window(True))
            self.scene(view + "Steam used", lambda: room(on) and dash(True) and self.window(True), self.use_steam)
            self.scene(view + "VR settings scrolled", lambda: room(on) and dash(True) and self.settings(), scroll)
            if self.ui:
                self.settings(False)
        d = Desktop()
        try:
            self.scene("the desktop opens", lambda: room(False) and dash(True) and d.open())
            self.scene("desktop still", lambda: d.ready(40))
            self.scene("desktop, a terminal that scrolls", lambda: d.ready(5) and d.run("konsole", "-e", "sh", "-c", "while :; do ls -l /usr/lib; done"))
            self.scene("desktop, menu closed", lambda: dash(False))
        finally:
            d.close()
        self.scene("Steam used after the desktop", lambda: dash(True) and self.window(True), self.use_steam)

    def with_spectator(self):
        log = open("/tmp/q1-accept-spectator.log", "w")
        p = subprocess.Popen(["runuser", "-u", "steamos", "--", "env", "LD_PRELOAD=/usr/local/lib/libquest1_v4l2.so", "timeout", "170",
                              "/usr/local/bin/q1-venctest-bench", "-M", "-c", "hevc", "-b", "15000", "-n", "9000"], stdout=log, stderr=log)
        time.sleep(3)
        try:
            if p.poll() is None:
                self.scenes(" + spectator")
            alive = p.poll() is None
            print("the spectator", "ran" if alive else "ENDED EARLY: /tmp/q1-accept-spectator.log")
            self.results.append(alive)
        finally:
            p.terminate()
            p.wait(10)
            log.close()
            # (stopped so, it leaves its request: Monado went on making the picture, and every scene after "without a spectator" had one, 2026-12-25)
            if os.path.exists(SPECTATED):
                os.remove(SPECTATED)


def main():
    args = sys.argv[1:]
    alone = args[:1] == ["alone"]
    args = args[alone:]
    seconds = int(args.pop(0)) if args and args[0].isdigit() else 8
    want = [a.replace("_", " ") for a in args]
    if bool(sh("pgrep", "-x", "vrlinkrunthread").strip()) == alone:
        sys.exit("a stream runs" if alone else "no stream runs")
    m = re.findall(r"panels run at ([\d.]+) Hz", sh("journalctl", "-u", "monado", "-b", "--no-pager", "-o", "cat", "-g", "panels run at"))
    b = Bench(seconds, want, float(m[-1]) if m else 104)
    if os.path.exists(SPECTATED):
        print("a spectator's picture is made already (%s): the scenes without one have it too" % SPECTATED, flush=True)
    with open(SETTINGS, errors="replace") as f:
        walls = re.findall(r'CollisionBoundsFadeDistance"\s*:\s*([\d.]+)', f.read())
    with open("/sys/class/power_supply/battery/capacity") as f:
        print("the panels at %.1f Hz, walls %s, battery %s" % (b.rate, "/".join(walls) or "as SteamVR has them", f.read().strip()), flush=True)
    hands()
    time.sleep(2)
    if alone:
        b.alone()
    else:
        b.scenes()
    if alone:
        pass
    elif not want or any("spect" in x for x in want):
        b.with_spectator()
    room(False)
    if b.hand:
        print("Steam's pages seen:", " ".join(sorted(b.hand.seen)))
    print("%d of %d held" % (sum(b.results), len(b.results)))
    sys.exit(0 if b.results and all(b.results) else 1)


if __name__ == "__main__":
    main()
