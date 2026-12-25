#!/usr/bin/python3
"""startpages.py OUT [SECONDS]: what SteamVR's web pages do as a stream starts (their debugging port, 9333: /tmp/q1-webdebug made before SteamVR's start). As root on
the headset, cdplib.py beside it. It starts the stream (vrstream.sh), and says for each page, in the time before the press, up to vrlink's connection, and up to the end:
script, style, layout and all the work of its main thread, ms a second; how often each browser painted; and the functions of the dashboard's page (systemui) by
their own time. Measuring costs the pages something themselves: a start for this alone, no frame rates beside it."""
import collections, json, os, select, subprocess, sys, time, urllib.request
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cdplib

PORT = 9333
KEYS = ("TaskDuration", "ScriptDuration", "RecalcStyleDuration", "LayoutDuration")


def self_times(profile):
    """[(ms, "function file:line")], heaviest first, of a V8 CPU profile"""
    nodes = {n["id"]: n["callFrame"] for n in profile["nodes"]}
    ms = collections.Counter()
    for i, d in zip(profile["samples"], profile["timeDeltas"]):
        f = nodes[i]
        ms["%s %s:%d" % (f["functionName"] or "(anon)", f["url"].rsplit("/", 1)[-1].split("?")[0], f["lineNumber"] + 1)] += d / 1000
    return [(t, k) for k, t in ms.most_common()]


def paints(events):
    """{(process, name): how many, and their ms} of the trace's paints and frames"""
    out = collections.defaultdict(lambda: [0, 0.0])
    for e in events:
        if e.get("ph") in ("X", "I", "B", "i") and any(k in e.get("name", "") for k in ("OnPaint", "OnAcceleratedPaint", "RasterTask", "BeginFrame", "DrawFrame", "Commit")):
            a = out[(e.get("pid"), e["name"].split("::")[-1])]
            a[0] += 1
            a[1] += e.get("dur", 0) / 1000
    return dict(out)


def main():
    out = open(sys.argv[1], "a")
    secs = float(sys.argv[2]) if len(sys.argv) > 2 else 5
    say = lambda *a: (print(*a, flush=True), print(*a, file=out, flush=True))
    pages = [(p["title"][:40] or p["url"][-40:], cdplib.WS(p["webSocketDebuggerUrl"], PORT, 15)) for p in cdplib.pages(PORT) if p.get("type") == "page"]
    for _, w in pages:
        w.call("Performance.enable")
    systemui = next((w for t, w in pages if "systemui" in w.ev("location.pathname")), None)
    browser = cdplib.WS(json.load(urllib.request.urlopen("http://127.0.0.1:%d/json/version" % PORT, timeout=5))["webSocketDebuggerUrl"], PORT, 15)
    events, done = [], []
    browser.on_event = lambda m: events.extend(m["params"]["value"]) if m["method"] == "Tracing.dataCollected" else done.append(1) if m["method"] == "Tracing.tracingComplete" else None
    look = lambda: (time.monotonic(), [{x["name"]: x["value"] for x in w.call("Performance.getMetrics").get("metrics", [])} for _, w in pages])
    marks = [("before", look())]
    time.sleep(3)
    marks.append(("press to vrlink", look()))
    if systemui:
        systemui.call("Profiler.enable")
        systemui.call("Profiler.setSamplingInterval", {"interval": 500})
        systemui.call("Profiler.start")
    browser.call("Tracing.start", {"traceConfig": {"includedCategories": ["cef", "cc", "viz"], "recordMode": "recordAsMuchAsPossible"}})
    p = subprocess.Popen(["timeout", "50", "sh", "/root/b/vrstream.sh", "start"], stdout=subprocess.DEVNULL)
    t = time.monotonic()
    while time.monotonic() - t < 30 and subprocess.run(["pgrep", "-x", "vrlinkrunthread"], stdout=subprocess.DEVNULL).returncode:
        time.sleep(0.05)
    marks.append(("vrlink, %.0f s" % secs, look()))
    time.sleep(secs)
    marks.append(("", look()))
    profile = systemui.call("Profiler.stop")["profile"] if systemui else None
    browser.call("Tracing.end")
    end = time.monotonic() + 15
    while not done and time.monotonic() < end:
        if browser.buf or select.select([browser.s], [], [], 0.3)[0]:
            m = browser._recv()
            if "method" in m:
                browser.on_event(m)
    p.kill()
    for (name, (t0, a)), (_, (t1, b)) in zip(marks, marks[1:]):
        say("== %s (%.1f s): ms a second of each page's main thread: all, script, style, layout; layouts a second" % (name, t1 - t0))
        for (title, _), x, y in zip(pages, a, b):
            d = [1000 * (y.get(k, 0) - x.get(k, 0)) / (t1 - t0) for k in KEYS]
            if d[0] >= 3:
                say("   %-40s %5.0f %5.0f %5.0f %5.0f  %5.0f" % (title, *d, (y.get("LayoutCount", 0) - x.get("LayoutCount", 0)) / (t1 - t0)))
    say("== the trace, from the press on: process, event, how many, ms")
    for (pid, name), (n, ms) in sorted(paints(events).items(), key=lambda x: -x[1][1])[:14]:
        say("   %s %-40s %5d %7.0f" % (pid, name, n, ms))
    if profile:
        say("== systemui's functions from the press on, ms of their own")
        for ms, k in self_times(profile)[:28]:
            say("   %6.0f %s" % (ms, k))


if __name__ == "__main__":
    main()
