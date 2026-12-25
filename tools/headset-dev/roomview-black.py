#!/usr/bin/python3
"""roomview-black.py SECONDS [--snap] [--quiet]: every time the room view goes black while it is on, and the late picture before it. Read-only, as root on
the headset: `python3 -u - 60 < roomview-black.py` over ssh needs no file there.

vrcompositor (2.19.3) draws the room view only while it took a picture of the cameras within the last 0.2 s (docs/passthrough.md, "Black for a late
picture"). Its two times are read in its memory (/proc/PID/mem, nothing is stopped or written; no debugger), beside the records' states that
q1-ptprovider and it share. A line for each:
  late    a picture taken more than 0.15 s after the one before
  BLACK   it stopped drawing the room view: how long after the last picture, and for how long (then its fade, 0.25 s)
and at the end the counts, the times between two pictures, and how long the provider's threads waited for a CPU.
--snap: at a black, the brightness of the panels' middle (a snapshot, deleted at once), beside the one before. It loads the headset.
Another SteamVR: it says so and ends (the addresses are checked first)."""
import mmap
import os
import struct
import subprocess
import sys
import time

LIMIT = 0.2
K_AT, K_CODE_AT, POINTER = 0x46F8F0, 0x1777A8, 0x5E0D00  # 2.19.3: the limit, "fcmpe d1, d0" that applies it, the graphics device's holder
SNAP = "/tmp/quest1-snap"


def find(name):
    for p in os.listdir("/proc"):
        try:
            if p.isdigit() and open("/proc/%s/comm" % p).read().strip() == name:
                return int(p)
        except OSError:
            pass


class Compositor:
    def __init__(self):
        self.pid = find("vrcompositor")
        if not self.pid:
            sys.exit("no vrcompositor runs")
        base = min(int(l.split("-")[0], 16) for l in open("/proc/%d/maps" % self.pid) if l.rstrip().endswith("/vrcompositor"))
        self.mem = os.open("/proc/%d/mem" % self.pid, os.O_RDONLY)
        if self.get("<d", base + K_AT) != LIMIT or self.get("<I", base + K_CODE_AT) != 0x1E602030:
            sys.exit("another vrcompositor than 2.19.3's: its addresses are not known")
        app = self.get("<Q", self.get("<Q", base + POINTER))
        device = self.get("<Q", app + 424) or self.get("<Q", self.get("<Q", app + 448) + 8)  # (as 0x173578 does)
        self.camera = self.get("<Q", device + 0x34430)

    def get(self, fmt, at):
        return struct.unpack(fmt, os.pread(self.mem, struct.calcsize(fmt), at))[0]

    def state(self):
        """(when the room view appeared or 0, when it took the last picture, is it on, how old that picture is: since its capture)"""
        # 792 imported, 793 usable, 808 appeared, 816 took, 830 wanted, 842 started, 1224 the picture's capture
        b = os.pread(self.mem, 1232 - 792, self.camera + 792)
        return (struct.unpack_from("<d", b, 16)[0], struct.unpack_from("<d", b, 24)[0], bool(b[1] and b[842 - 792]),
                time.monotonic() - struct.unpack_from("<d", b, 1224 - 792)[0])


def records():
    for n in os.listdir("/dev/shm"):
        p = "/dev/shm/" + n
        if "-Shm_" in n and os.path.getsize(p) == 0x6200:
            with open(p, "rb") as f:
                m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
            return lambda: " ".join("".join(str(struct.unpack_from("<I", m, 0x14 + 0x44 + c * 0x1040 + k * 0x104)[0]) for k in range(4)) for c in range(2))
    return lambda: "?"


def waits(pid):
    """{thread: seconds it was ready and had no CPU}"""
    r = {}
    try:
        for t in os.listdir("/proc/%d/task" % pid):
            at = "/proc/%d/task/%s/" % (pid, t)
            r[t + " " + open(at + "comm").read().strip()] = int(open(at + "schedstat").read().split()[1]) * 1e-9
    except (OSError, TypeError):
        pass
    return r


def doing(pid):
    """what the provider's main thread is at: R (runs, or waits for a CPU), or where it sleeps in the kernel"""
    try:
        state = open("/proc/%d/stat" % pid).read().rsplit(")", 1)[1].split()[0]
        return "R" if state == "R" else open("/proc/%d/wchan" % pid).read() or state
    except (OSError, TypeError, IndexError):
        return "?"


def brightness():
    """the mean of a patch in the middle of each eye, 0 to 255, or None: no picture of it stays"""
    ppm = SNAP + ".ppm"
    try:
        if os.path.exists(ppm):
            os.unlink(ppm)
        subprocess.run(["runuser", "-u", "steamos", "--", "touch", SNAP], timeout=2)
        for _ in range(60):
            if os.path.exists(ppm) and os.path.getsize(ppm) > 12000000:
                break
            time.sleep(0.01)
        else:
            return None
        with open(ppm, "rb") as f:
            head = f.read(32).split(b"\n")
            w, h = map(int, head[1].split()[:2])
            at = len(head[0]) + len(head[1]) + len(head[2]) + 3
            total = n = 0
            for y in range(h * 2 // 5, h * 3 // 5, 16):
                f.seek(at + y * w * 3)
                row = f.read(w * 3)
                for eye in range(2):
                    patch = row[(w // 2 * eye + w // 5) * 3:(w // 2 * eye + w * 3 // 10) * 3:7]
                    total, n = total + sum(patch), n + len(patch)
        return total / n
    except (OSError, ValueError, IndexError, subprocess.SubprocessError):
        return None
    finally:
        for p in (ppm, SNAP):
            try:
                os.unlink(p)
            except OSError:
                pass


def follow(samples, say, provider=lambda: "?"):
    """samples: (time, appeared, took, on, states, age); returns the counts. provider(): what it does, asked while a picture is late. vrcompositor's clock starts elsewhere: placed by the
    smallest difference seen."""
    took = offset = black = None
    gaps, blacks, late, ages, dark = [], [], 0, [], 0
    seconds_on = last = switched = 0
    opened, at = None, {}
    for now, appeared, t, on, states, age in samples:
        if t:
            offset = now - t if offset is None else min(offset, now - t)
        seconds_on += (now - last) if on and last else 0
        last = now
        if not on:
            switched += opened is not None
            took = black = opened = None
            continue
        if opened is None:  # the room view was turned on: dark until its first picture, not a fault
            opened = t
        if t == opened and black is None:
            continue
        ages.append(age)
        dark += not appeared
        if now - offset - t > 0.09:
            what = provider()
            at[what] = at.get(what, 0) + 1
        if took is not None and t != took:
            gaps.append(t - took)
            if t - took > 0.15:
                late += 1
                say("late", now, "the next picture %.0f ms after the last one; the provider meanwhile: %s" % (
                    (t - took) * 1e3, ", ".join("%s %d" % x for x in sorted(at.items(), key=lambda x: -x[1])) or "?"))
            at = {}
        # black: it forgot when the room view appeared, though pictures had come (a picture sets both)
        if not appeared and t and black is None:
            black = now
            say("BLACK", now, "nothing drawn: the last picture is %.0f ms old; records %s" % ((now - offset - t) * 1e3, states))
        elif appeared and black is not None:
            blacks.append(now - black)
            say("back", now, "after %.0f ms of black, its fade begins" % ((now - black) * 1e3))
            black = None
        took = t
    return dict(on=seconds_on, blacks=blacks, late=late, switched=switched, gaps=sorted(gaps), ages=sorted(ages), dark=dark, black_now=black is not None)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("-")]
    seconds, snap, quiet = float(args[0]) if args else 60, "--snap" in sys.argv, "--quiet" in sys.argv
    c, states, provider = Compositor(), records(), find("q1-ptprovider")
    before, lit = waits(provider), [brightness() if snap else None]
    end = time.monotonic() + seconds

    def say(what, now, text):
        if not quiet or what == "BLACK":
            print("%s.%03d %-5s %s" % (time.strftime("%H:%M:%S"), time.time() % 1 * 1000, what, text), flush=True)
        if snap and what == "BLACK":
            dark = brightness()
            print("      the panels' middle: %s, %s before" % tuple("no snapshot" if x is None else "%.1f" % x for x in (dark, lit[0])), flush=True)

    def samples():
        while time.monotonic() < end:
            try:
                appeared, took, on, age = c.state()
            except (OSError, struct.error):
                print("vrcompositor ended", flush=True)
                return
            yield time.clock_gettime(time.CLOCK_MONOTONIC_RAW), appeared, took, on, states(), age
            time.sleep(0.012)
    r = follow(samples(), say, lambda: doing(provider))
    g = r["gaps"]
    print("room view on %.0f of %.0f s: %d black (%.0f ms in all), %d late pictures, %d pictures taken (%.1f a second), switched off %d times" % (
        r["on"], seconds, len(r["blacks"]) + r["black_now"], sum(r["blacks"]) * 1e3, r["late"], len(g), len(g) / max(r["on"], 0.1), r["switched"]))
    if g:
        print("between two taken: median %.0f ms, 95 %% %.0f, longest %.0f; its limit is %.0f" % (g[len(g) // 2] * 1e3, g[len(g) * 95 // 100] * 1e3, g[-1] * 1e3, LIMIT * 1e3))
    a = r["ages"]
    if a:
        print("the picture shown, since its capture: median %.0f ms, 95 %% %.0f, worst %.0f; older than 0.2 s %.2f %% of the time, nothing drawn %.2f %%" % (
            a[len(a) // 2] * 1e3, a[len(a) * 95 // 100] * 1e3, a[-1] * 1e3, 100 * sum(x > LIMIT for x in a) / len(a), 100 * r["dark"] / len(a)))
    after = waits(provider)
    print("the provider's threads without a CPU:", ", ".join("%s %.0f ms/s" % (k.split(" ", 1)[1], (v - before.get(k, v)) / seconds * 1e3) for k, v in after.items()))


if __name__ == "__main__":
    main()
