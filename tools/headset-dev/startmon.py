#!/usr/bin/python3
"""startmon.py NAME HZ[r]...: what a stream's start costs, in steps of 0.1 s, as root on the headset. One start for each HZ (the headset's rate before it;
the PC's own comes with its first word): the dashboard open, 4 s before, the press, until 8 s after the first picture; then the stream is ended.

A SteamVR's first stream is another case than its later ones (docs/streaming.md, "The headset's frame rate while a stream starts"). A layer built with
forget-size.patch is told before each start to forget the last one's picture size; "104r" leaves it alone: a real first one right after SteamVR's start.

Before: Monado built with tick-record.patch, the panels lit (AGENTS.md, section 6), /tmp/q1-webdebug made before Steam's start, vrstream.sh in /root/b, vset
(SteamVR's setting) and vrdash, schedrec.c built as /root/b/schedrec. A PC to stream from.

NAME.txt: for each start its events, the panels' new pictures (vrcompositor's: the menu, the controllers, the laser; the stream's), the longest gap, the worst
1 s and 5 s, who had the CPUs and the GPU. NAME.csv: every 0.1 s. NAME-HZ-TIME.ft: three seconds of vrcompositor's
frame loop, by the layer (quest1_display_frametrace.c)."""
import collections, os, re, shutil, struct, subprocess, sys, time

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


NAMES = ("vrcompositor", "vrwebhelper", "steamwebhelper", "vrserver", "vrdashboard", "monado-service", "vrlink", "q1apps", "steam", "trackingservice", "kswapd", "ksoftirqd", "kworker",
         "mdss", "kgsl", "pipewire", "wireplumber", "python3")


class Sched:
    """schedrec.c's record: how long each thread ran and waited for a CPU, every 0.1 s"""

    def __init__(self, text):
        self.who, self.at, self.v, now = {}, [], [], {}
        for l in text.splitlines():
            k, _, rest = l.partition(" ")
            if k == "n":
                tid, pid, name = rest.split(" ", 2)
                self.who[int(tid)] = tuple(name.partition("|")[::2])
            elif k == "t":
                now = dict(now)
                self.at.append((int(rest) / 1e9, now))
            elif k == "s":
                tid, run, wait = rest.split()
                now[int(tid)] = (int(run), int(wait))
            elif k == "v":
                self.v.append((self.at[-1][0], [int(x) for x in rest.split()]))

    def use(self, a, b, by=lambda proc, thread: proc):
        """{name: (% of a CPU, % of the time waiting for one)} between a and b"""
        x = [r for r in self.at if a - 0.06 <= r[0] <= b + 0.06]
        if len(x) < 2:
            return {}
        (t0, first_), (t1, last) = x[0], x[-1]
        out = collections.defaultdict(lambda: [0.0, 0.0])
        for tid, (run, wait) in last.items():
            r0, w0 = first_.get(tid, (0, 0))  # (one that began since: all of it. The first round has every thread there was)
            k = by(*self.who.get(tid, ("?", "?")))
            if k:
                out[k][0] += (run - r0) / (t1 - t0) / 1e7
                out[k][1] += (wait - w0) / (t1 - t0) / 1e7
        return dict(out)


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


def busiest(use, n=9, least=2):
    return ", ".join("%s %.0f" % (k, r) for k, (r, w) in sorted(use.items(), key=lambda x: -x[1][0])[:n] if r >= least)


def one(hz, real, out, csv):
    subprocess.run(["sh", "/root/b/vrstream.sh", "stop"])
    sh(*USER, "/usr/local/bin/vset", "steamvr", "preferredRefreshRate", str({72: 71.818, 80: 79.798, 90: 89.773, 104: 103.738}[hz]))
    if not real:
        time.sleep(11.5)  # (the layer frees the last stream's buffers after 10 s)
        sh("runuser", "-u", "steamos", "--", "touch", "/tmp/q1-forget-size")
    sh(*USER, "/usr/local/bin/vrdash", "show")
    time.sleep(2.5)
    offset = time.time() - time.monotonic()
    rec = subprocess.Popen(["/root/b/schedrec", "45", "/run/q1start.sched", *NAMES])
    with Gpu():
        t0 = time.monotonic()
        time.sleep(4)
        press = time.monotonic()
        p = subprocess.Popen(["timeout", "60", "sh", "/root/b/vrstream.sh", "start"], stdout=subprocess.DEVNULL)
        pic = None
        time.sleep(0.35)  # (the layer's trace begins with the next full second and lasts three: around vrlink's connection)
        sh("runuser", "-u", "steamos", "--", "touch", "/tmp/quest1-frametrace")
        while time.monotonic() - press < 24 and (pic is None or time.monotonic() - pic < 8):
            time.sleep(0.25)
            if pic is None:
                pic = next((v for v, d, n, f, h in read_ticks()[-60:] if f & 2 and v > press), None)
        end = time.monotonic()
    p.kill()
    rec.wait(60)
    s = Sched(first("/run/q1start.sched"))
    os.remove("/run/q1start.sched")
    try:
        shutil.move("/tmp/quest1-frametrace.txt", "%s-%d-%s.ft" % (out.name[:-4], hz, time.strftime("%H%M%S")))
    except OSError:
        pass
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
        mem = [v for t, v in s.v if a <= t < b] or [s.v[-1][1]]
        d = lambda k: mem[-1][k] - mem[0][k]
        say("%-18s %5.1f s  new %5.1f/s, worst 1 s %5.1f, worst 5 s %5.1f, longest gap %3.0f ms at %+.2f; menu and controllers %5.1f/s, worst 1 s %5.1f; under the rate %.1f s; late %d" % (
            name, b - a, len([x for x in new if a <= x < b]) / (b - a), worst(new, a, b, 1), worst(new, a, b, 5), g * 1000, at - press, len([x for x in vrc if a <= x < b]) / (b - a),
            worst(vrc, a, b, 1), under(rates, new, a, b), len([1 for v, dd, n, f, h in ticks if a <= v < b and f & 24])))
        say("     cpu %s" % busiest(s.use(a, b)))
        say("     vrcompositor's threads, run+wait: " + ", ".join("%s %.0f+%.0f" % (k, *v) for k, v in sorted(s.use(a, b, lambda p, t: t if p == "vrcompositor" else None).items(), key=lambda x: -sum(x[1]))[:7]))
        say("     vrwebhelper's, run+wait: " + ", ".join("%s %.0f+%.0f" % (k, *v) for k, v in sorted(s.use(a, b, lambda p, t: t if p == "vrwebhelper" else None).items(), key=lambda x: -sum(x[1]))[:7]))
        c = collections.Counter()
        for t, ms, who in gpu:
            if a <= t < b:
                c[who] += ms
        say("     gpu %s | faults %d, swap in %d out %d pages, %d..%d MB free, clocks %d..%d / %d..%d, gpu %d MHz" % (
            ", ".join("%s %.0f%%" % (w, ms / (b - a) / 10) for w, ms in c.most_common(6)), d(0), d(1), d(2), min(r[3] for r in mem), max(r[3] for r in mem),
            min(r[4] for r in mem), max(r[4] for r in mem), min(r[5] for r in mem), max(r[5] for r in mem), min(r[6] for r in mem)))
    n1, n2, ns = bins(new, t0, end), bins(vrc, t0, end), len(bins(new, t0, end))
    for i in range(ns):
        a = t0 + i * STEP
        c = collections.Counter()
        for t, ms, who in gpu:
            if a <= t < a + STEP:
                c[who] += ms
        w = s.use(a, a + STEP, lambda p, t: t if p == "vrcompositor" else None)
        print("%d;%+.1f;%d;%d;%s | waits %s;%s;%s" % (hz, a - press, n1[i], n2[i], busiest(s.use(a, a + STEP), 6), ", ".join("%s %.0f" % (k, v[1]) for k, v in sorted(w.items(), key=lambda x: -x[1][1])[:3] if v[1] > 5), ",".join("%s %.0f" % x for x in c.most_common(4)),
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
