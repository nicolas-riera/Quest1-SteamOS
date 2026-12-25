#!/usr/bin/python3
"""soak.py MINUTES [LOG]: a stream used for long, as root on the headset: does it stay as fast, does anything grow. accept.py's bench and what it needs.

Each minute or so the menu closed, the dashboard, Steam's pages used, the room view, SteamVR's settings, in turn, and a line: new pictures a second (mean, least
of 2 s), late commits, page faults of the GPU, and for vrcompositor, Monado, vrlink, vrserver and Steam's web helpers together: open files, threads, memory
(resident + swapped), GPU memory; the system's memory, the battery, the heat. It stops at 15 % of battery, or when the stream or one of them ends.
At the end what grew by the hour, the first ten minutes left out: they are caches filling."""
import glob
import os
import re
import sys
import time

import accept

WARM = 10  # minutes
#: by the hour: more than this is a leak to look for
GROWS = {"files": 30, "threads": 10, "MB": 60, "GPU MB": 40}


def slope(points):
    """Least squares: [(hours, value)] -> value an hour"""
    n = len(points)
    if n < 2:
        return 0.0
    mx, my = sum(x for x, _ in points) / n, sum(y for _, y in points) / n
    over = sum((x - mx) ** 2 for x, _ in points)
    return sum((x - mx) * (y - my) for x, y in points) / over if over else 0.0


def verdicts(samples, warm=WARM):
    """samples: [(minutes, {name: {files, threads, MB, GPU MB}})] -> [(name, what, an hour, too much)]"""
    late = [s for s in samples if s[0] >= warm]
    out = []
    if len(late) < 10:
        return out
    for name in late[-1][1]:
        for what, most in GROWS.items():
            by = slope([(m / 60, v[name][what]) for m, v in late if name in v])
            out.append((name, what, by, by > most))
    return out


def read(path):
    try:
        with open(path, errors="replace") as f:
            return f.read().strip()
    except OSError:
        return ""


def one(pid):
    status = dict(re.findall(r"^(VmRSS|VmSwap|Threads):\s+(\d+)", read("/proc/%s/status" % pid), re.M))
    if "VmRSS" not in status:
        return None
    try:
        files = len(os.listdir("/proc/%s/fd" % pid))
    except OSError:
        files = 0
    gpu = sum(int(read("/sys/class/kgsl/kgsl/proc/%s/%s" % (pid, k)) or 0) for k in ("kernel", "ion"))
    return {"files": files, "threads": int(status["Threads"]), "MB": (int(status["VmRSS"]) + int(status.get("VmSwap", 0))) / 1024, "GPU MB": gpu / 2 ** 20}


def total(pids):
    each = [x for x in map(one, pids) if x]
    return {k: sum(x[k] for x in each) for k in GROWS} if each else None


def programs():
    """{name: its processes}. vrlink's threads have names of their own: its process is their group."""
    out = {n: accept.sh("pgrep", "-x", c).split()[:1] for n, c in (("vrcompositor", "vrcompositor"), ("monado", "monado-service"), ("vrserver", "vrserver"))}
    for t in glob.glob("/proc/[0-9]*/task/*/comm"):
        if read(t) == "vrlinkrunthread":
            out["vrlink"] = [t.split("/")[2]]
            break
    return {k: v for k, v in out.items() if v}


def use(bench):
    accept.room(False)
    accept.dash(False)
    time.sleep(10)
    accept.dash(True)
    if bench.window(True):
        for _ in range(4):
            bench.use_steam()
    accept.room(True)
    for _ in range(3):
        bench.use_steam()
    if bench.settings():
        for _ in range(3):
            bench.ui.act("scroll", 1.0)
    if bench.ui:
        bench.settings(False)
    accept.dash(False)
    time.sleep(5)


def main():
    minutes, log = int(sys.argv[1]), open(sys.argv[2] if len(sys.argv) > 2 else "/userdata/soak.log", "w")

    def say(text):
        print(text, flush=True)
        log.write(text + "\n")
        log.flush()
    if not accept.sh("pgrep", "-x", "vrlinkrunthread").strip():
        sys.exit("no stream runs")
    bench, who, samples, start, ended = accept.Bench(0, [], 0), programs(), [], time.time(), ""
    while not ended and time.time() - start < minutes * 60:
        since = time.strftime("%Y-%m-%d %H:%M:%S")
        try:
            use(bench)
        except Exception as e:  # a page of Steam's that went away: the next round opens it again
            say("the bench: %s: %s" % (type(e).__name__, str(e)[:120]))
            bench.hand = bench.ui = None
        r = accept.read_rates(accept.sh("journalctl", "-u", "monado", "--since", since, "--no-pager", "-o", "cat"))
        faults = accept.sh("journalctl", "-k", "--since", since, "--no-pager").count("PAGE FAULT")
        now = {name: total(pids) for name, pids in who.items()}
        ended = "".join(name + " ended " for name, v in now.items() if not v)
        if not accept.sh("pgrep", "-x", "vrlinkrunthread").strip():
            ended += "the stream ended"
        now = {k: v for k, v in now.items() if v}
        web = total(accept.sh("pgrep", "-x", "steamwebhelper").split())
        if web:
            now["Steam's pages"] = web
        at = (time.time() - start) / 60
        samples.append((at, now))
        mem = {k: int(v) >> 10 for k, v in re.findall(r"^(\w+):\s+(\d+)", read("/proc/meminfo"), re.M)}
        battery = int(read("/sys/class/power_supply/battery/capacity") or 0)
        say("%5.1f min | %5.1f fps, least %5.1f, late %d | faults %d | %s | free %d, swapped %d MB | %d %%, %.1f C" % (
            at, accept.mean(r["new"]), min(r["new"] or [0]), r["late"], faults,
            " | ".join("%s %d files %d thr %d+%d MB" % (k, v["files"], v["threads"], v["MB"], v["GPU MB"]) for k, v in now.items()),
            mem["MemAvailable"], mem["SwapTotal"] - mem["SwapFree"], battery, int(read("/sys/class/power_supply/battery/temp") or 0) / 10))
        if battery < 15:
            ended = ended or "the battery is low"
    for name, what, by, much in verdicts(samples):
        if much or abs(by) > GROWS[what] / 3:
            say("%s %s: %+.0f %s an hour" % ("GROWS" if much else "     ", name, by, what))
    say("DONE after %.0f min%s" % ((time.time() - start) / 60, ": " + ended if ended else ""))


if __name__ == "__main__":
    main()
