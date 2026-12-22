#!/usr/bin/env python3
# kgslwatch.py: kgsl contexts made and gone, and every pause of 2 s or more of a context with work queued, to
# /root/kgslwatch.log; a pause of 10 s or more stops the kgsl trace and saves it (/root/kgsltraceN.txt, 3 at most)
# with dmesg, so the trace holds the seconds before it. As root, in the background (systemd-run, a RuntimeMaxSec).
# The kernel's per-CPU trace buffer is left at its size (AGENTS.md). docs/steam-gpu.md, 2026-12-15.
import re, signal, sys, time, glob, subprocess
signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))  # systemd's stop: through the `finally` that turns the events off
D = "/sys/kernel/debug/kgsl/kgsl-3d0/ctx"
T = "/sys/kernel/debug/tracing"
LOG = open("/root/kgslwatch.log", "a", buffering=1)
EV = ["adreno_cmdbatch_submitted", "adreno_cmdbatch_retired", "adreno_cmdbatch_queued", "adreno_cmdbatch_sync",
      "adreno_preempt_trigger", "adreno_preempt_done", "adreno_hw_preempt_token_submit",
      "adreno_hw_preempt_trig_to_comp", "adreno_hw_preempt_trig_to_comp_int", "adreno_hw_preempt_clear_to_trig",
      "adreno_hw_preempt_comp_to_clear", "adreno_drawctxt_switch", "adreno_drawctxt_wait_start",
      "adreno_drawctxt_wait_done", "adreno_drawctxt_sleep", "adreno_drawctxt_wake", "adreno_cmdbatch_fault",
      "adreno_gpu_fault", "kgsl_context_create", "kgsl_context_detach", "kgsl_context_destroy"]
def w(p, v):
    with open(p, "w") as f: f.write(v)
def trace(on):
    if on:
        w(T + "/trace", "")
        for e in EV: w("%s/events/kgsl/%s/enable" % (T, e), "1")
    w(T + "/tracing_on", "1" if on else "0")
def stop_all():
    w(T + "/tracing_on", "0")
    for e in EV: w("%s/events/kgsl/%s/enable" % (T, e), "0")
def ctxs():
    out = {}
    for p in glob.glob(D + "/*"):
        try: s = open(p).read(600)
        except OSError: continue
        m = re.search(r"id: (\d+) type: (\w+) priority: (\d+) process: (\S+) \((\d+)\)", s)
        t = re.search(r"queued: (\d+) consumed: (\d+) retired: (\d+) global:(\d+)", s)
        if not m or not t: continue
        # (the "priv: detached" of this kernel's debugfs shows on live contexts too: not used)
        out[int(m.group(1))] = (m.group(4), int(m.group(5)), int(m.group(3)), False,
                                 int(t.group(1)), int(t.group(3)), int(t.group(4)))
    return out
def ts(): return time.strftime("%H:%M:%S") + ".%03d" % (int(time.time() * 1000) % 1000)
dumps = 0
trace(True)
LOG.write("%s start\n" % ts())
prev = {}; stuck = {}; last = time.time()
try:
    while True:
        time.sleep(0.5)
        now = time.time(); c = ctxs()
        for i, v in c.items():
            p = prev.get(i)
            if p is None or p[1] != v[1]:
                LOG.write("%s new ctx %d %s(%d) prio %d\n" % (ts(), i, v[0], v[1], v[2]))
        for i in set(prev) - set(c):
            LOG.write("%s gone ctx %d %s(%d)\n" % (ts(), i, prev[i][0], prev[i][1]))
        for i, v in c.items():
            if v[4] > v[5]:
                s = stuck.get(i)
                if s is None or s[0] != v[5]:
                    if s is not None and now - s[1] >= 2.0:
                        LOG.write("%s pause ctx %d %s(%d) %.1f s (q %d r %d)\n" % (ts(), i, v[0], v[1], now - s[1], v[4], v[5]))
                    stuck[i] = (v[5], now)
                elif now - s[1] >= 10.0 and not (len(s) > 2):
                    stop_all() if dumps >= 3 else w(T + "/tracing_on", "0")
                    LOG.write("%s STUCK ctx %d %s(%d) prio %d q %d r %d for %.1f s\n" % (ts(), i, v[0], v[1], v[2], v[4], v[5], now - s[1]))
                    for j, u in sorted(c.items()):
                        LOG.write("    ctx %d %s(%d) prio %d q %d r %d global %d\n" % ((j,) + u[:3] + u[4:]))
                    if dumps < 3:
                        dumps += 1
                        subprocess.run("cat %s/trace > /root/kgsltrace%d.txt" % (T, dumps), shell=True)
                        subprocess.run("dmesg -T | tail -60 > /root/kgsldmesg%d.txt" % dumps, shell=True)
                        LOG.write("%s saved /root/kgsltrace%d.txt\n" % (ts(), dumps))
                        if dumps < 3: trace(True)
                    stuck[i] = s + (1,)
            else:
                s = stuck.pop(i, None)
                if s is not None and now - s[1] >= 2.0:
                    LOG.write("%s pause ctx %d %s(%d) %.1f s (drained)\n" % (ts(), i, v[0], v[1], now - s[1]))
        prev = c
        if now - last > 60:
            last = now
            LOG.write("%s alive: %d contexts\n" % (ts(), len(c)))
finally:
    stop_all()
    LOG.write("%s end\n" % ts())
