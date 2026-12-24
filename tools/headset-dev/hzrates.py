#!/usr/bin/env python3
"""hzrates.py: the panels alone at each refresh rate, measured at the display engine and at the panel (docs/direct-scanout.md,
"90 Hz", "104 Hz", "60 Hz").

    hzrates.py [SECONDS [HZ...]]     as root on the headset, with SteamVR and Monado stopped

Each part takes SECONDS (10; 60 at most) and shows a dim still picture: a grey ramp, the three colours, thin lines, the same for
both eyes. The parts are 72 Hz, then the rates asked for (60 80 90 104 by default, those the panels take), then 72 again. It holds the
panels itself, because 104 Hz needs them powered down and up, and a frame somebody else commits meanwhile wedges the display
driver: it does not start while another program has /dev/fb0. After the first part that is not right it goes no further up.

At the end, at Ctrl-C or an error the panels are powered down, to come up at 72. Should this program be killed, or hang, a
process of its own does that after the time it may take. Only the display controller and the DSI link are touched, nothing is written
to the panels but their usual power-up.

What it prints for each part:
  vsync    the display engine's: rate, and the spread of its periods
  te       the left panel's own signal: rate, and where it falls after the vsync. None: the panel does not follow
  underrun frames the display engine could not feed in time
  clocks   60 to 90: pclk 106.4 MHz, byte 79.8. 104: 133.1 and 99.8. mdp 275 (Samsung's panels)
"""
import fcntl
import glob
import mmap
import os
import statistics
import struct
import subprocess
import sys
import time

FB = "/sys/class/graphics/fb0/"
TE = "/sys/bus/spi/devices/spi12.0/control/te_timestamp"
DBG = "/sys/kernel/debug/"
BACKLIGHT = "/sys/class/leds/lcd-backlight/brightness"
FBIOGET_VSCREENINFO, FBIOGET_FSCREENINFO, FBIOPAN_DISPLAY, FBIOBLANK = 0x4600, 0x4602, 0x4606, 0x4611
VSYNC_CTRL = 0x40046DA0  # MSMFB_OVERLAY_VSYNC_CTRL
UNBLANK, POWERDOWN = 0, 4


def read(path):
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return ""


def write(path, text):
    with open(path, "w") as f:
        f.write(str(text))


def rates(info):
    """The rates of fb0/msm_fb_panel_info, as Monado reads them (quest1_refresh.h)."""
    d = dict(line.split("=", 1) for line in info.split("\n") if "=" in line)
    if d.get("dyn_fps_en") != "1":
        return [72]
    return ([72] + [60] * (0 < int(d.get("min_fps", 0)) <= 60) + [hz for hz in (80, 90) if int(d.get("max_fps", 0)) >= hz] +
            [104] * (d.get("power_on_fps") == "104"))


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


def right(hz, vsync, te, under):
    """Whether a part is as it should be: both signals at the rate (0.25 % under its name, the DSI clock's spread), no underrun."""
    real = 1e9 / (13.924e6 * 72 / hz)
    return bool(vsync and te) and abs(vsync[0] - real) < 0.1 and abs(te[0] - real) < 0.1 and under == 0


def holders(proc="/proc"):
    """The programs that have the framebuffer open."""
    out = set()
    for link in glob.glob(proc + "/[0-9]*/fd/*"):
        try:
            if os.readlink(link) == "/dev/fb0":
                pid = link.split("/")[-3]
                if int(pid) != os.getpid():
                    out.add("%s (%s)" % (read("%s/%s/comm" % (proc, pid)).strip(), pid))
        except OSError:
            pass
    return sorted(out)


def picture(width, height, stride, order=(0, 1, 2)):
    """Rows for one eye twice, dim: a ramp of 32 greys, bars of the three colours, lines one, two and four pixels apart.
    `order`: the bytes of red, green and blue in a pixel's four."""
    half = width // 2
    rows = []

    def pixel(*rgb):
        p = bytearray(b"\xff" * 4)
        for at, c in zip(order, rgb):
            p[at] = c
        return p
    for band in range(5):
        row = bytearray()
        for x in range(half):
            if band == 0:
                c = (x * 32 // half) * 4
                row += pixel(c, c, c)
            elif band == 1:
                k = x * 3 // half
                row += pixel(*(90 if k == i else 0 for i in range(3)))
            else:
                c = 90 if x >> (band - 2) & 1 else 0
                row += pixel(c, c, c)
        rows.append(bytes(row * 2).ljust(stride, b"\0"))
    return b"".join(rows[min(4, y * 5 // height)] for y in range(height))


class Panels:
    def __init__(self):
        self.fd = os.open("/dev/fb0", os.O_RDWR | os.O_CLOEXEC)
        self.lit = False
        self.mem = None

    def on(self, hz):
        """Powered up at 72 or, on the faster link, at 104; the others are 72's power-up and then live."""
        if read(FB + "power_on_fps"):
            write(FB + "power_on_fps", 104 if hz == 104 else 72)
        fcntl.ioctl(self.fd, FBIOBLANK, UNBLANK)
        self.lit = True
        fix = fcntl.ioctl(self.fd, FBIOGET_FSCREENINFO, bytes(80))
        size, stride = struct.unpack_from("I", fix, 24)[0], struct.unpack_from("I", fix, 48)[0]
        self.var = bytearray(fcntl.ioctl(self.fd, FBIOGET_VSCREENINFO, bytes(160)))
        width, height = struct.unpack_from("II", self.var, 0)
        if self.mem is None:
            bits, red, green, blue = (struct.unpack_from("I", self.var, at)[0] for at in (24, 32, 44, 56))
            if bits != 32:
                raise OSError("the framebuffer has %d bits a pixel" % bits)
            self.mem = mmap.mmap(self.fd, size)
            self.mem[:stride * height] = picture(width, height, stride, (red // 8, green // 8, blue // 8))
        struct.pack_into("II", self.var, 16, 0, 0)  # the first picture of the buffer
        self.show()
        if hz != 104:
            # a live rate outlives a power-down: SteamVR's 90 was still there, and "72" measured 89.8 (2026-12-23)
            write(FB + "dynamic_fps", 72)
        fcntl.ioctl(self.fd, VSYNC_CTRL, struct.pack("I", 1))
        write(BACKLIGHT, 254)
        write(BACKLIGHT, 255)  # mdss leaves its own default after a power-up

    def show(self):
        fcntl.ioctl(self.fd, FBIOPAN_DISPLAY, bytearray(self.var))

    def off(self):
        if self.lit:
            time.sleep(0.1)  # the last picture on its way
            fcntl.ioctl(self.fd, FBIOBLANK, POWERDOWN)
            self.lit = False


def measure(panels, hz, seconds):
    """One part. The picture is committed again now and then: a live rate is taken after a commit."""
    time.sleep(1)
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
    under = underruns(read(DBG + "mdp/stat")) - u0
    v, t = periods(vs), periods(te)
    ok = right(hz, v, t, under)
    print("%d Hz: %s (the kernel says %s)" % (hz, "ok" if ok else "NOT OK", read(FB + "dynamic_fps").strip() or "off"))
    print("  vsync    " + ("%.3f Hz, period %.4f ms, 99 %% within %.0f us" % (v[0], v[1] / 1e6, v[2] / 1e3) if v else "NONE"))
    print("  te       " + ("%.3f Hz, 99 %% within %.0f us, %.2f ms after the vsync" % (t[0], t[2] / 1e3, phase(te, vs, v[1]) or -1)
                           if t and v else "NONE: the panel gives no signal"))
    print("  underrun %d" % under)
    print("  clocks   " + " ".join("%s %.1f" % (n, int(read(DBG + "clk/%s/rate" % f) or 0) / 1e6) for n, f in
                                   (("pclk", "pclk0_clk_src"), ("byte", "byte0_clk_src"), ("mdp", "mdp_clk_src"))), flush=True)
    return ok


def main():
    seconds = min(60, int(sys.argv[1]) if len(sys.argv) > 1 else 10)
    takes = rates(read(FB + "msm_fb_panel_info"))
    asked = [int(a) for a in sys.argv[2:]] or [60, 80, 90, 104]
    parts = [72] + [hz for hz in asked if hz in takes and hz != 72]
    print("the panels take %s Hz: %s" % (takes, " ".join(str(p) for p in parts + [72])), flush=True)
    if len(parts) < 2:
        return "nothing to try: these panels, or this kernel, do not take %s Hz" % asked
    busy = holders()
    if busy:
        return "/dev/fb0 is in use: %s. Stop SteamVR and Monado first" % ", ".join(busy)
    limit = (len(parts) + 1) * (seconds + 4) + 10
    guard = subprocess.Popen(["sh", "-c", "sleep %d; kill -9 %d; sleep 1; echo 72 > %spower_on_fps; echo 4 > %sblank" %
                              (limit, os.getpid(), FB, FB)], start_new_session=True)
    panels, ok = Panels(), True
    try:
        now = None
        for hz in parts + [72]:
            if not ok and hz != 72:
                continue
            if now is None or 104 in (hz, now):
                panels.off()
                panels.on(hz)
                now = 104 if hz == 104 else 72
            if hz != now:
                write(FB + "dynamic_fps", hz)
                now = hz
            for _ in range(3):
                panels.show()
                time.sleep(0.05)
            ok = measure(panels, hz, seconds if hz != 72 else min(seconds, 5)) and ok
    finally:
        try:
            if read(FB + "power_on_fps"):
                write(FB + "power_on_fps", 72)
        finally:
            panels.off()
            guard.kill()
    print("ok" if ok else "NOT OK")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
