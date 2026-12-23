#!/usr/bin/env python3
"""hz90.py: the panels at 72, 90 and 72 Hz again, measured at the display engine and at the panel (docs/direct-scanout.md, "90 Hz").

    hz90.py [SECONDS]     as root on the headset, the panels lit (worn, or Monado's bench drop-in at the lowest brightness)

Each part takes SECONDS (10; 60 at most). It writes fb0/dynamic_fps itself, for a Monado that does not know the rate or to look at
the panels without SteamVR's setting; something must commit frames meanwhile, or the kernel never takes the rate. 72 Hz comes back
whatever happens: at the end, at Ctrl-C or an error, and by a process of its own should this one be killed.

What it prints for each part:
  vsync    the display engine's: rate, and the spread of its periods
  te       the left panel's own signal: rate, and where it falls after the vsync. None at 90: the panel does not follow
  underrun frames the display engine could not feed in time
  clocks   pclk 106.4 MHz and byte 79.8 at both rates (the rate comes from the front porch), mdp 275 at both with
           kernel/panel-90hz.patch (200 without)
"""
import os
import statistics
import subprocess
import sys
import time

FB = "/sys/class/graphics/fb0/"
TE = "/sys/bus/spi/devices/spi12.0/control/te_timestamp"
DBG = "/sys/kernel/debug/"


def read(path):
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return ""


def info():
    return dict(line.split("=", 1) for line in read(FB + "msm_fb_panel_info").split("\n") if "=" in line)


def underruns(stat):
    return sum(int(line.split("underrun:")[1]) for line in stat.split("\n") if "underrun:" in line)


def periods(stamps):
    """The distinct times of a signal polled faster than it comes: (rate in Hz, median period, 99 % spread), None: too few.
    A gap of several periods is this script not running, not the signal."""
    t = sorted(set(stamps))
    d = [b - a for a, b in zip(t, t[1:])]
    if len(d) < 20:
        return None
    p = statistics.median(d)
    one = sorted(abs(x - p) for x in d if x < 1.5 * p)
    mean = statistics.fmean(x for x in d if x < 1.5 * p)
    return 1e9 / mean, p, one[int(len(one) * 0.99)]


def phase(te, vsync, period):
    """Where the panel's signal falls after the vsync before it, in ms (median)"""
    v = sorted(set(vsync))
    out, i = [], 0
    for t in sorted(set(te)):
        while i + 1 < len(v) and v[i + 1] <= t:
            i += 1
        if v and 0 <= t - v[i] < 2 * period:
            out.append(t - v[i])
    return statistics.median(out) / 1e6 if out else None


def clocks():
    c = {n: int(read(DBG + "clk/%s/rate" % f) or 0) / 1e6
         for n, f in (("pclk", "pclk0_clk_src"), ("byte", "byte0_clk_src"), ("mdp", "mdp_clk_src"))}
    return " ".join("%s %.1f" % kv for kv in c.items())


def measure(name, seconds):
    time.sleep(1)  # the change itself
    u0, vs, te = underruns(read(DBG + "mdp/stat")), [], []
    fv, ft = os.open(FB + "vsync_event", os.O_RDONLY), os.open(TE, os.O_RDONLY)
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        v = os.pread(fv, 64, 0)
        if v.startswith(b"VSYNC="):
            vs.append(int(v[6:].split()[0]))
        te.append(int(os.pread(ft, 32, 0) or 0))
        time.sleep(0.002)
    os.close(fv)
    os.close(ft)
    u1 = underruns(read(DBG + "mdp/stat"))
    v, t = periods(vs), periods(te)
    print("%s: kernel says %s" % (name, read(FB + "dynamic_fps").strip() or "off"))
    print("  vsync    " + ("%.3f Hz, period %.4f ms, 99 %% within %.0f us" % (v[0], v[1] / 1e6, v[2] / 1e3) if v else "NONE"))
    print("  te       " + ("%.3f Hz, 99 %% within %.0f us, %.2f ms after the vsync" % (t[0], t[2] / 1e3, phase(te, vs, v[1]) or -1)
                           if t and v else "NONE: the panel gives no signal"))
    print("  underrun %d" % (u1 - u0))
    print("  clocks   " + clocks(), flush=True)
    return bool(v and t) and u1 == u0


def write(hz):
    with open(FB + "dynamic_fps", "w") as f:
        f.write("%d" % hz)


def main():
    seconds = min(60, int(sys.argv[1]) if len(sys.argv) > 1 else 10)
    i = info()
    print("%s, %s to %s Hz, dynamic %s" % (i.get("panel_name"), i.get("min_fps"), i.get("max_fps"), i.get("dyn_fps_en")))
    if i.get("dyn_fps_en") != "1" or int(i.get("max_fps", 0)) < 90:
        return "these panels, or this kernel, take no 90 Hz"
    if "= 1" not in read(FB + "show_blank_event"):
        return "the panels are off"
    guard = subprocess.Popen(["sh", "-c", "sleep %d; echo 72 > %sdynamic_fps" % (3 * seconds + 20, FB)], start_new_session=True)
    ok = False
    try:
        ok = measure("72 Hz", seconds)
        write(90)
        ok = measure("90 Hz", seconds) and ok
    finally:
        write(72)
        ok = measure("72 Hz again", min(5, seconds)) and ok
        guard.kill()
    print("ok" if ok else "NOT OK")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
