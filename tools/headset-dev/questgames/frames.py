#!/usr/bin/env python3
"""frames.py FILE... [--frames N] [--app NAME]: what holds a VR app's frames, from the traces of `try.sh trace`.

FILE: /tmp/quest1-apptrace-*.txt, the app's (encore-engine), vrcompositor's (both from our Vulkan layer built with app-trace.patch) and
the engine's own (encore/trace.h), all on one clock. Prints how long each call takes, for each semaphore that the app waits for who
signals it and how long that took, then N frames event by event."""
import re
import sys
from collections import defaultdict


def read(path):
    process = re.sub(r"^.*quest1-apptrace-|-\d+\.txt$", "", path)
    events = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            p = line.split()
            if len(p) == 7:
                events.append((int(p[0]) / 1e6, process, int(p[1]), p[2], p[3], int(p[4]), int(p[5]), p[6]))
    return events


def stats(values):
    v = sorted(values)
    return "%4d x  mean %6.2f  median %6.2f  worst %6.2f ms" % (len(v), sum(v) / len(v), v[len(v) // 2], v[-1])


def calls(events):
    """The engine's calls: +name ... -name on a thread."""
    open_, out = defaultdict(list), defaultdict(list)
    for t, _, tid, _, what, *_ in events:
        if what[0] == "+":
            open_[tid, what[1:]].append(t)
        elif what[0] == "-" and open_[tid, what[1:]]:
            out[what[1:]].append((open_[tid, what[1:]].pop(), t))
    return out


def waits(events, app):
    """Each wait of the app for a semaphore's value: (semaphore, value, where, begin, end, who signalled it, when)."""
    signals = defaultdict(list)
    for t, process, _, name, what, a, b, caller in events:
        if what in ("cpu-signal", "gpu-signal"):
            signals[a].append((b, t, "%s %s %s" % (process, what, caller if what == "cpu-signal" else "")))
    out, begun = [], {}
    for t, process, tid, name, what, a, b, caller in events:
        if process != app:
            continue
        if what in ("work-wait", "cpu-wait"):
            begun[tid] = (a, b, what if what == "work-wait" else what + " " + caller, t)
        elif what in ("work-waited", "cpu-waited") and tid in begun:
            sem, value, where, since = begun.pop(tid)
            by = min(((s, who) for v, s, who in signals[sem] if v >= value and s > since - 100), default=(None, "nobody seen"))
            out.append((sem, value, where, since, t, by[1], by[0]))
    return out


def main(argv):
    frames, app, files = 2, "encore-engine", []
    it = iter(argv)
    for a in it:
        if a == "--frames":
            frames = int(next(it))
        elif a == "--app":
            app = next(it)
        else:
            files.append(a)
    events = sorted(e for f in files for e in read(f))
    if not events:
        sys.exit("frames.py: no events")
    print("== files:", ", ".join(sorted({e[1] for e in events})))
    engine = calls([e for e in events if e[1] == "engine"])
    print("== the engine's calls")
    for what, spans in sorted(engine.items(), key=lambda x: -sum(b - a for a, b in x[1])):
        print("%-46s %s" % (what, stats([b - a for a, b in spans])))
    submitted = {}
    phases = defaultdict(list)
    for t, process, _, _, what, a, _, _ in events:
        if process != app:
            continue
        if what == "submit":
            submitted[a] = t
        elif what in ("work", "in-driver", "gpu-done") and a in submitted:
            phases[what].append(t - submitted[a])
    print("== the app's submissions, from vkQueueSubmit on")
    for what, text in (("work", "taken by the layer's thread"), ("in-driver", "given to the driver"), ("gpu-done", "done")):
        if phases[what]:
            print("%-46s %s" % (text, stats(phases[what])))
    print("== every program's submissions: a second, done a second, the furthest behind; from the driver to done")
    for process in sorted({e[1] for e in events}):
        mine = [e for e in events if e[1] == process]
        given = {a: t for t, _, _, _, what, a, _, _ in mine if what == "in-driver"}
        done = [(t, a) for t, _, _, _, what, a, _, _ in mine if what == "gpu-done"]
        made = [(t, a) for t, _, _, _, what, a, _, _ in mine if what == "submit"]
        if not made or not done:
            continue
        s = max(mine[-1][0] - mine[0][0], 1) / 1000
        took = [t - given[a] for t, a in done if a in given]
        print("%-16s %5.0f %5.0f %5d   %s" % (process, len(made) / s, len(done) / s, max(max(a for q, a in made if q <= t) - n
              for t, n in done if t >= made[0][0]) if done[-1][0] >= made[0][0] else 0, stats(took) if took else ""))
    print("== what the app waits for (a semaphore, where, who signals it)")
    by = defaultdict(list)
    for sem, _, where, since, until, who, _ in waits(events, app):
        by[sem, where, who].append(until - since)
    for (sem, where, who), v in sorted(by.items(), key=lambda x: -sum(x[1])):
        print("%-8d %-40s <- %-46s %s" % (sem, where, who, stats(v)))
    ends = [t for t, process, _, _, what, *_ in events if process == "engine" and what == "+xr_end_frame"]
    if not ends:  # a program without the engine's trace
        ends = [e[0] for e in events if e[1] == app and e[4] == "submit"][::8]
    at = len(ends) // 2
    if len(ends) < 2:
        return
    first, last = ends[at - 1], ends[min(at - 1 + frames, len(ends) - 1)]
    print("== %d frames, from one xrEndFrame on (ms)" % frames)
    for t, process, tid, name, what, a, b, caller in events:
        if first <= t <= last:
            print("%8.2f %-14s %-16s %-34s %s %s %s" % (t - first, process[:14], name[:16], what, a or "", b or "", "" if caller == "-" else caller))


if __name__ == "__main__":
    main(sys.argv[1:])
