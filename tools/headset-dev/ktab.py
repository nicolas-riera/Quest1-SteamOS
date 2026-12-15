# ktab.py TRACE: from ktab.sh's kgsl trace, per context: batches a second, span (submit to retire on the GPU, other
# rings' time included), share of the GPU, and the time its ring was the active one per batch (from the preemption
# events; it also counts time the ring stayed active with nothing to run); per ring buffer: its slices of GPU time.
# Run it on the PC (heavy for the headset). docs/steam-gpu.md, 2026-12-15.
import re, sys, collections
sw = []; sub = {}; rows = []
p1 = re.compile(r"\s([\d.]+): adreno_preempt_done: done switch to id=(\d) from id=(\d)")
p2 = re.compile(r"\s([\d.]+): adreno_cmdbatch_(submitted|retired): ctx=(\d+) ctx_prio=(\d+) ts=(\d+)(.*)")
for l in open(sys.argv[1]):
    m = p1.search(l)
    if m: sw.append((float(m.group(1)), int(m.group(2)))); continue
    m = p2.search(l)
    if not m: continue
    t = float(m.group(1)); k = (m.group(3), m.group(5))
    if m.group(2) == "submitted": sub[k] = t; continue
    a = m.group(6); s = re.search(r"start=(\d+) retire=(\d+)", a); rb = int(re.search(r"rb_id=(\d+)", a).group(1))
    rows.append((t, m.group(3), int(m.group(4)), rb, (int(s.group(2)) - int(s.group(1))) / 19.2e6))
sw.sort(); rows.sort()
span_t = rows[-1][0] - rows[0][0]
iv = collections.defaultdict(list)
for (t, r), (t2, _) in zip(sw, sw[1:]): iv[r].append((t, t2))
def active(rb, a, b):
    return sum(min(y, b) - max(x, a) for x, y in iv[rb] if y > a and x < b)
prev = {}; per = collections.defaultdict(list)
for t, c, prio, rb, g in rows:
    a = active(rb, prev[rb], t) if rb in prev and iv[rb] else None
    prev[rb] = t
    per[(c, prio, rb)].append((g, a))
print("trace %.1f s, preemptions %d/s" % (span_t, len(sw) / span_t))
for k, v in sorted(per.items(), key=lambda x: -len(x[1])):
    g = sorted(x[0] for x in v); a = sorted(x[1] for x in v if x[1] is not None)
    big = [x for x in g if x > 0.002]
    s = "ctx %s prio %d rb %d: %d batches (%.0f/s), span median %.1f p90 %.1f max %.1f ms, GPU %.0f%%" % (
        k[0], k[1], k[2], len(g), len(g) / span_t, 1000 * g[len(g) // 2], 1000 * g[int(len(g) * .9)], 1000 * g[-1], 100 * sum(g) / span_t)
    if len(iv[k[2]]) > 10 and a:
        s += ", ring-active per batch p90 %.1f max %.1f ms" % (1000 * a[int(len(a) * .9)], 1000 * a[-1])
    print(s)
for rb in sorted(iv):
    sl = sorted(y - x for x, y in iv[rb]); n = len(sl)
    print("rb%d: %d slices, %.0f%% of time, median %.2f ms max %.2f" % (rb, n, 100 * sum(sl) / span_t, 1000 * sl[n // 2], 1000 * sl[-1]))
