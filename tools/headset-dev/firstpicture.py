#!/usr/bin/python3
"""firstpicture.py NAME...: how long a SteamVR's first stream takes to its first picture, and where the time goes. One start each, as root on the headset with the panels lit,
Monado built with tick-record.patch, vrstream.sh in /root/b, a PC to stream from. NAME is only written in the line. startmon.py measures the frames in that time.

"First frame decoded" is not the end of it: a decoder may give one frame and lose the stream again, for 3.6 s once (2026-12-25), and starts compared by it looked 3 to 8 s
apart that were not. So the time that counts here is that of the picture that stays. And a PC whose SteamVR is not running yet sends its first packet only 3 to 7 s after vrlink's
start, whatever the headset does: the first packet has a column of its own, and the first start of a row is to be thrown away."""
import os, re, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import startmon

HOLD, HOLE = 1.5, 0.4  # a picture stays when none is missing for HOLE seconds in the HOLD after it


def stays(pictures, end):
    """When the stream's pictures began for good: the first one with no hole in the HOLD seconds after it. None when there is none, or it is too early to say"""
    t = sorted(pictures)
    for i, a in enumerate(t):
        if a + HOLD > end:
            return None
        if startmon.gaps(t[i:], a, a + HOLD)[0] < HOLE:
            return a
    return None


def steps(lines):
    """{what: seconds} from vrlink's start, of the journal's [(time, line)]; "requests": how many times vrlink asked the PC to begin again, by the highest number"""
    run = next((t for t, l in lines if "views for vrcompositor in" in l), None)
    if run is None:
        return None
    out = {"run": run, "requests": 0, "decoders": 0, "made again": 0}
    for t, l in lines:
        m = re.search(r"decoder: first frame, (\d+) ms after the first packet", l)
        if m and "decoded" not in out:
            out["decoded"], out["packet"] = t - run, t - run - int(m[1]) / 1000
        m = re.search(r"reset request (\d+) after", l)
        if m:
            out["requests"] = max(out["requests"], int(m[1]))
        out["decoders"] += "decoder: bitstream:" in l
        out["made again"] += "first sequence: insufficient" in l
    return out


def one(name):
    subprocess.run(["sh", "/root/b/vrstream.sh", "stop"])
    startmon.sh(*startmon.USER, "/usr/local/bin/vrdash", "show")
    time.sleep(1)
    offset, press = time.time() - time.monotonic(), time.monotonic()
    p = subprocess.Popen(["timeout", "40", "sh", "/root/b/vrstream.sh", "start"], stdout=subprocess.DEVNULL)
    pic = lambda: [v for v, d, n, f, h in startmon.read_ticks() if f & 2 and f & 4 and v > press]
    good = None
    while good is None and time.monotonic() - press < 25:
        time.sleep(0.25)
        good = stays(pic(), time.monotonic())
    p.kill()
    ticks, first = startmon.read_ticks(), min(pic(), default=None)
    j = [(float(l.split()[0]) - offset, l) for l in startmon.sh("journalctl", "-o", "short-unix", "--no-pager", "--since", "@%.3f" % (press + offset)).splitlines() if re.match(r"\d+\.", l)]
    s = steps(j)
    if not s or good is None:
        print("%-9s NO PICTURE that stayed within 25 s; vrlink %s" % (name, "ran" if s else "never ran"), flush=True)
        return
    new = [v for v, d, n, f, h in ticks if f & 3 and f & 4]
    at = lambda k: "%5.2f" % s[k] if k in s else "  -  "
    print("%-9s from vrlink's start: first packet %s, first frame decoded %s, first picture %5.2f, the picture that stays %5.2f s | vrlink's requests %d, decoders %d, made again %d | new frames %.1f/s until it stays" % (
        name, at("packet"), at("decoded"), first - s["run"], good - s["run"], s["requests"], s["decoders"], s["made again"], len([x for x in new if s["run"] <= x < good]) / (good - s["run"])), flush=True)


if __name__ == "__main__":
    for a in sys.argv[1:]:
        one(a)
