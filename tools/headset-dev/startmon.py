#!/usr/bin/python3
"""startmon.py NAME HZ[r]...: what a stream's start costs, in steps of 0.1 s, as root on the headset. One start for each HZ (the headset's rate before it;
the PC's own comes with its first word): the dashboard open, 4 s before, the press, until 8 s after the first picture; then the stream is ended.

A SteamVR's first stream is another case than its later ones (docs/streaming.md, "The headset's frame rate while a stream starts"). A layer built with
forget-size.patch is told before each start to forget the last one's picture size; "104r" leaves it alone: a real first one right after SteamVR's start.

Before: Monado built with tick-record.patch, the panels lit (AGENTS.md, section 6), /tmp/q1-webdebug made before Steam's start, vrstream.sh in /root/b, vset
(SteamVR's setting) and vrdash. A PC to stream from.

NAME.txt: for each start its events, the panels' new pictures (vrcompositor's: the menu, the controllers, the laser; the stream's), the longest gap, the worst
1 s and 5 s, who had the CPUs and the GPU. NAME.csv: every 0.1 s."""
import collections, json, mmap, os, re, struct, subprocess, sys, threading, time

TICKS, REC, RECS = "/dev/shm/q1-ticks", struct.Struct("<qqQII"), 32768
T = "/sys/kernel/debug/tracing/instances/q1start"
USER = ["runuser", "-u", "steamos", "--", "env", "XDG_RUNTIME_DIR=/run/user/1000", "HOME=/home/steamos", "LD_LIBRARY_PATH=/opt/steamvr/bin/linuxarm64"]
STEP = 0.1


def bins(times, start, end, step=STEP):
    """How many of `times` in each step from `start` to `end`."""
    n = [0] * max(1, round((end - start) / step))
    for t in times:
        k = int((t - start) / step)
        if start <= t and k < len(n):
            n[k] += 1
    return n


def worst(times, start, end, span):
    """The fewest a second in any `span` seconds between start and end (the whole when it is shorter)."""
    if end - start <= span:
        return len([t for t in times if start <= t < end]) / max(end - start, 1e-9)
    b = bins(times, start, end)
    k = round(span / STEP)
    return min(sum(b[i:i + k]) for i in range(len(b) - k + 1)) / span


def gaps(times, start, end):
    """(longest time without one, when it began)"""
    t = [start] + [x for x in times if start < x < end] + [end]
    return max((b - a, a) for a, b in zip(t, t[1:]))


def under(ticks, times, start, end):
    """Seconds in which fewer than 0.85 of the rate's were new. `ticks`: (time, hz)"""
    n, hz, s = bins(times, start, end), 72, 0.0
    for i, k in enumerate(n):
        hz = next((h for t, h in ticks if start + i * STEP <= t < start + (i + 1) * STEP), hz)
        s += STEP if k < 0.85 * hz * STEP else 0
    return s


def read_ticks():
    with open(TICKS, "rb") as f:
        m = f.read()
    n = struct.unpack_from("<Q", m)[0]
    r = [REC.unpack_from(m, 8 + i % RECS * REC.size) for i in range(max(0, n - RECS), n)]
    return [(v / 1e9, d / 1e9, frame, flags, hz) for v, d, frame, flags, hz in r]


def sh(*a, t=30):
    try:
        return subprocess.run(a, capture_output=True, text=True, errors="replace", timeout=t).stdout
    except subprocess.TimeoutExpired:
        return ""


def first(path):
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return ""


class Sampler(threading.Thread):
    """CPU of each process, page faults and swap, clocks, every 0.1 s."""

    def __init__(self):
        super().__init__(daemon=True)
        self.rows, self.names, self.end, self.sets = [], {}, False, {}

    def run(self):
        page = os.sysconf("SC_CLK_TCK")
        n, pids = 0, []
        while not self.end:
            t = time.monotonic()
            if n % 5 == 0:
                pids = [p for p in os.listdir("/proc") if p.isdigit()]
            cpu = {}
            for p in pids:
                s = first("/proc/%s/stat" % p)
                if s:
                    name, _, rest = s.partition("(")[2].rpartition(")")
                    f = rest.split()
                    cpu[p] = (int(f[11]) + int(f[12])) / page
                    if p not in self.names:
                        self.names[p] = name
                        self.sets[p] = first("/proc/%s/cpuset" % p).strip()
            v = dict(x.split() for x in first("/proc/vmstat").splitlines() if x.startswith(("pgmajfault", "pswpin", "pswpout", "allocstall")))
            mem = re.search(r"MemAvailable:\s+(\d+)", first("/proc/meminfo"))
            stat = [[int(y) for y in x.split()[1:]] for x in first("/proc/stat").splitlines() if re.match(r"cpu\d", x)]
            clocks = [int(first("/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq" % c) or 0) // 1000 for c in (0, 4)]
            gpu = int(first("/sys/class/kgsl/kgsl-3d0/gpuclk") or 0) // 1000000
            self.rows.append((t, cpu, {k: int(x) for k, x in v.items()}, int(mem.group(1)) // 1024, stat, clocks, gpu))
            n += 1
            time.sleep(max(0.01, STEP - (time.monotonic() - t)))


class Gpu:
    """The kgsl batches, in a trace instance of its own (its buffer smaller than the default, never larger: AGENTS.md, section 2)."""
    EVENTS = ["kgsl/adreno_cmdbatch_queued", "kgsl/adreno_cmdbatch_retired"]

    def put(self, name, text):
        with open(os.path.join(T, name), "w") as f:
            f.write(text)

    def __enter__(self):
        os.makedirs(T, exist_ok=True)
        self.put("buffer_size_kb", "512")
        try:
            self.put("trace_clock", "mono")
        except OSError:
            pass
        for e in self.EVENTS:
            self.put("events/%s/enable" % e, "1")
        self.put("tracing_on", "1")
        self.file = open("/run/q1start.trace", "w")
        self.cat = subprocess.Popen(["cat", T + "/trace_pipe"], stdout=self.file)
        return self

    def __exit__(self, *_):
        self.put("tracing_on", "0")
        for e in self.EVENTS:
            self.put("events/%s/enable" % e, "0")
        self.cat.terminate()
        self.cat.wait()
        self.file.close()
        os.rmdir(T)

    @staticmethod
    def batches(text):
        """[(when it ended, ms, who)]"""
        who = {c: n.strip() for n, c in re.findall(r"(?m)^\s*(.+)-\d+\s+\[\d+\].*adreno_cmdbatch_queued: ctx=(\d+)", text)}
        return [(float(t), (int(e) - int(s)) / 19200, who.get(c, "ctx" + c))
                for t, c, s, e in re.findall(r"\s([\d.]+): adreno_cmdbatch_retired: ctx=(\d+) .*?start=(\d+) retire=(\d+)", text)]


EVENTS = [("vrlink runs", r"views for vrcompositor in"), ("old way", r"scene mode: a stream's or an app's frames"), ("buffers", r"composited by Monado: buffer 0"),
          ("first frame decoded", r"decoder: first frame"), ("first picture", r"empty submits ended"), ("NV12 pipelines", r"NV12 frames copied as RGBA"),
          ("panels' rate", r"refresh rate: (\d+) Hz asked"), ("panels dark", r"powered down and up in (\d+) ms")]


def journal(since, offset):
    out = []
    for l in sh("journalctl", "-o", "short-unix", "--no-pager", "--since", "@%.3f" % since).splitlines():
        for name, r in EVENTS:
            m = re.search(r, l)
            if m:
                out.append((float(l.split()[0]) - offset, name + (" " + m.group(1) if m.groups() else "")))
    return out


def shares(rows, names, a, b, sets=None):
    """CPU by name between a and b, in % of one CPU"""
    r = [x for x in rows if a <= x[0] < b]
    if len(r) < 2:
        return []
    c = collections.Counter()
    for p, v in r[-1][1].items():
        c[(sets or names).get(p, "?")] += v - r[0][1].get(p, 0 if sets is None and p not in rows[0][1] else v)
    return [(n, 100 * v / (r[-1][0] - r[0][0])) for n, v in c.most_common(9) if v > 0]


def one(hz, real, out, csv):
    subprocess.run(["sh", "/root/b/vrstream.sh", "stop"])
    sh(*USER, "/usr/local/bin/vset", "steamvr", "preferredRefreshRate", str({72: 71.818, 80: 79.798, 90: 89.773, 104: 103.738}[hz]))
    if not real:
        time.sleep(11.5)  # (the layer frees the last stream's buffers after 10 s)
        sh("runuser", "-u", "steamos", "--", "touch", "/tmp/q1-forget-size")
    sh(*USER, "/usr/local/bin/vrdash", "show")
    time.sleep(2.5)
    offset = time.time() - time.monotonic()
    s = Sampler()
    with Gpu():
        s.start()
        t0 = time.monotonic()
        time.sleep(4)
        press = time.monotonic()
        p = subprocess.Popen(["timeout", "60", "sh", "/root/b/vrstream.sh", "start"], stdout=subprocess.DEVNULL)
        pic = None
        while time.monotonic() - press < 24 and (pic is None or time.monotonic() - pic < 8):
            time.sleep(0.25)
            if pic is None:
                pic = next((v for v, d, n, f, h in read_ticks()[-60:] if f & 2 and v > press), None)
        end = time.monotonic()
        s.end = True
        s.join()
    p.kill()
    ticks = [x for x in read_ticks() if t0 <= x[0] < end]
    ev = [e for e in journal(press - 1 + offset, offset) if e[0] < end]
    run = next((t for t, n in ev if n == "vrlink runs"), None)
    new = [v for v, d, n, f, h in ticks if f & 3 and f & 4]
    vrc = [v for v, d, n, f, h in ticks if f & 1 and f & 4]
    gpu = Gpu.batches(first("/run/q1start.trace"))
    os.remove("/run/q1start.trace")
    rates = [(v, h) for v, d, n, f, h in ticks]
    say = lambda *a: (print(*a, flush=True), print(*a, file=out, flush=True))
    say("## %d Hz%s  vrlink %s  first picture %s" % (hz, " (SteamVR's first)" if real else "", "+%.2f s" % (run - press) if run else "never", "+%.2f s" % (pic - press) if pic else "never"))
    seen = {}
    say("   " + "; ".join("%s %+.2f" % (n, t - press) for t, n in ev if seen.setdefault(n, t) == t))
    parts = [("before", t0, press), ("press to vrlink", press, run or end)] + ([("vrlink to picture", run, pic or end)] if run else []) + ([("after it", pic, end)] if pic else [])
    for name, a, b in parts:
        if b - a < 0.2:
            continue
        g, at = gaps(new, a, b)
        mem = [r for r in s.rows if a <= r[0] < b] or s.rows[-1:]
        d = lambda k: mem[-1][2].get(k, 0) - mem[0][2].get(k, 0)
        say("%-18s %5.1f s  new %5.1f/s, worst 1 s %5.1f, worst 5 s %5.1f, longest gap %3.0f ms at %+.2f; menu and controllers %5.1f/s, worst 1 s %5.1f; under the rate %.1f s; late %d" % (
            name, b - a, len([x for x in new if a <= x < b]) / (b - a), worst(new, a, b, 1), worst(new, a, b, 5), g * 1000, at - press, len([x for x in vrc if a <= x < b]) / (b - a),
            worst(vrc, a, b, 1), under(rates, new, a, b), len([1 for v, dd, n, f, h in ticks if a <= v < b and f & 24])))
        say("     cpu %s | sets %s" % (", ".join("%s %.0f" % x for x in shares(s.rows, s.names, a, b)), ", ".join("%s %.0f" % x for x in shares(s.rows, s.names, a, b, s.sets)[:4])))
        c = collections.Counter()
        for t, ms, who in gpu:
            if a <= t < b:
                c[who] += ms
        say("     gpu %s | faults %d, swap in %d out %d pages, stalls %d, %d..%d MB free, clocks %s, gpu %s MHz" % (
            ", ".join("%s %.0f%%" % (w, ms / (b - a) / 10) for w, ms in c.most_common(6)), d("pgmajfault"), d("pswpin"), d("pswpout"), d("allocstall"),
            min(r[3] for r in mem), max(r[3] for r in mem), "/".join(str(min(r[5][k] for r in mem)) for k in (0, 1)), min(r[6] for r in mem)))
    n1, n2, ns = bins(new, t0, end), bins(vrc, t0, end), len(bins(new, t0, end))
    for i in range(ns):
        a = t0 + i * STEP
        c = collections.Counter()
        for t, ms, who in gpu:
            if a <= t < a + STEP:
                c[who] += ms
        near = shares(s.rows, s.names, a - 0.12, a + 0.12)
        print("%d;%+.1f;%d;%d;%s;%s;%s" % (hz, a - press, n1[i], n2[i], ",".join("%s %.0f" % x for x in near[:5]), ",".join("%s %.0f" % x for x in c.most_common(4)),
                                          ",".join(n for t, n in ev if a <= t < a + STEP)), file=csv, flush=True)
    # each power-up's vsyncs as they came, ms after the last one before it: the rate that Monado had (hz), the time since the vsync before
    for (a, *_x), b in zip(ticks, ticks[1:]):
        if b[0] - a > 0.3:
            print("%d;power-up at %+.2f;%s" % (hz, b[0] - press, " ".join("%d:%.2f" % (y[4], (y[0] - x[0]) * 1000) for x, y in zip(ticks, ticks[1:]) if b[0] <= x[0] < b[0] + 2)), file=csv, flush=True)
    subprocess.run(["sh", "/root/b/vrstream.sh", "stop"])
    return press, new, ticks


if __name__ == "__main__":
    with open(sys.argv[1] + ".txt", "a") as o, open(sys.argv[1] + ".csv", "a") as f:
        for a in sys.argv[2:]:
            one(int(a.rstrip("r")), a.endswith("r"), o, f)
