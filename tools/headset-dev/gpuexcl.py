# gpuexcl.py [trace]: per GPU context, its exclusive time (its batches minus the parts other contexts' batches overlap:
# preemption) and its span, in ms per 72 Hz vsync; the GPU's total busy share (union of all batches)
import re, sys, collections
f = sys.argv[1] if len(sys.argv) > 1 else '/tmp/gpu.trace'
R = re.compile(r'adreno_cmdbatch_retired: ctx=(\d+) .*?start=(\d+) retire=(\d+)')
txt = open(f).read()
ev = [(int(c), int(s), int(r)) for c, s, r in R.findall(txt)]
names = {}
for l in txt.splitlines():
    m = re.search(r'^\s*(.*)-(\d+)\s+\[.*adreno_cmdbatch_queued: ctx=(\d+)', l)
    if m:
        n = m.group(1).strip()
        if n.startswith('<'):  # the trace's comm cache missed it: the process's name now (its thread's, then its own)
            for f in ('/proc/%s/comm' % m.group(2), '/proc/%s/task/%s/comm' % (m.group(2), m.group(2))):
                try:
                    n = open(f).read().strip() + '(' + m.group(2) + ')'
                    break
                except OSError:
                    pass
        names[int(m.group(3))] = n
F = 19.2e3
t0 = min(s for _, s, _ in ev); t1 = max(r for _, _, r in ev)
span = (t1 - t0) / F
vs = span / (1000 / 72.0)
# elementary segments: at each point in time, which contexts have a batch in flight; the innermost (latest started)
# runs (preemption nests), the others wait
pts = sorted(set([s for _, s, _ in ev] + [r for _, _, r in ev]))
excl = collections.Counter(); spanc = collections.Counter(); busy = 0
byc = collections.defaultdict(list)
for c, s, r in ev:
    byc[c].append((s, r)); spanc[c] += r - s
import bisect
act = sorted(ev, key=lambda e: e[1])
for i in range(len(pts) - 1):
    a, b = pts[i], pts[i + 1]
    live = [(s, c) for c, s, r in act if s <= a and r >= b]
    if not live: continue
    busy += b - a
    excl[max(live)[1]] += b - a
print('span %.0f ms, GPU busy %.0f%% (%.2f ms a vsync)' % (span, 100 * busy / F / span, busy / F / vs))
for c, e in excl.most_common():
    print('  %-18s excl %5.2f ms/vsync  span %5.2f  batches/s %.0f' % (names.get(c, 'ctx%d' % c), e / F / vs, spanc[c] / F / vs, len(byc[c]) * 1000 / span))
