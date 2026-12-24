#!/usr/bin/python3
# spectcost.py LABEL [off|encode|session]: what the spectator's picture costs, in about 25 s (root, on the headset, the panels on: AGENTS.md
# section 6; gputrace.sh beside it). Prints, over the same seconds:
#   GPU      each context's own time (what preempts it taken out), in ms a frame of the panels and ms a second, and its longest batch
#   display  vrcompositor's new frames a second (the layer's log), Monado's warp, its late commits and missed vsyncs
#   pictures how many a second, their GPU time and copy (Monado's log), what the encoder took (venctest's, or venus's interrupts)
#   CPU      of each thread involved, in ms a second, how long it waited for a CPU, and where it ran
#   pages    how many eyes left Steam's page to Monado, and how many had it drawn (the layer's log)
# off: nobody asks for pictures. encode: venctest -M takes them as Steam's stream does, no PC needed (/root/venctest, built from
# src/v4l2shim/venctest.c). session: whatever runs, for a real one. The ways to compare are spect-knobs.patch's.
import collections, os, re, struct, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
LAYER = '/tmp/quest1-compat-vrcompositor.log'
SECONDS = 11
label, mode = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else 'session'
THREADS = ('Quest1 ', 'CVRStream', 'venctest', 'CGameStream', 'q1screencast', 'mdss_fb0')
PROGRAMS = ('vrcompositor', 'monado-service', 'steam', 'encore-engine', 'vrlink', 'venctest')

v = struct.unpack_from('<IIqqQI', open('/run/monado/quest1_vsync', 'rb').read(64))
period = v[3] / 1e6
since = time.strftime('%Y-%m-%d %H:%M:%S')
at = os.path.getsize(LAYER)


def threads():
    d = {}
    for p in filter(str.isdigit, os.listdir('/proc')):
        try:
            prog = open('/proc/%s/comm' % p).read().strip()
            for t in os.listdir('/proc/%s/task' % p):
                s = open('/proc/%s/task/%s/stat' % (p, t)).read()
                name, rest = s[s.index('(') + 1:s.rindex(')')], s[s.rindex(')') + 2:].split()
                run, wait = open('/proc/%s/task/%s/schedstat' % (p, t)).read().split()[:2]
                d[p, t] = (prog, name, int(run), int(wait), rest[36], rest[37], rest[38])  # CPU, real-time priority, policy
        except (OSError, ValueError, IndexError):
            pass
    return d


def venus():
    return sum(int(x) for l in open('/proc/interrupts') if 'vidc' in l for x in l.split()[1:9] if x.isdigit())


enc = None
if mode == 'encode':
    enc = subprocess.Popen(['runuser', '-u', 'steamos', '--', 'env', 'LD_PRELOAD=/usr/local/lib/libquest1_v4l2.so', 'timeout', '40',
                            '/root/venctest', '-M', '-c', 'hevc', '-b', '15000', '-n', str(40 * (SECONDS + 9))], stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True, errors='replace')
    time.sleep(4)
a, i0, t0 = threads(), venus(), time.time()
time.sleep(SECONDS - 1)
b, i1, t1 = threads(), venus(), time.time()
subprocess.run(['timeout', '10', 'sh', HERE + '/gputrace.sh', '1'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

# the GPU: at each moment the innermost batch runs, the others wait (preemption nests)
names, ev = {}, []
for l in open('/tmp/gpu.trace', errors='replace'):
    m = re.search(r'^\s*(.*)-(\d+)\s+\[.*adreno_cmdbatch_queued: ctx=(\d+)', l)
    if m:
        try:
            pid = re.search(r'Tgid:\s*(\d+)', open('/proc/%s/status' % m.group(2)).read()).group(1)
            prog = open('/proc/%s/comm' % pid).read().strip()
        except (OSError, AttributeError):
            prog = '?'
        names.setdefault(int(m.group(3)), '%s/%s' % (prog, m.group(1).strip()))
    m = re.search(r'adreno_cmdbatch_retired: ctx=(\d+) .*?start=(\d+) retire=(\d+)', l)
    if m:
        ev.append((int(m.group(2)), int(m.group(3)), int(m.group(1))))
own, longest, count = collections.Counter(), collections.Counter(), collections.Counter()
print('== %s (%s), %.2f ms a frame of the panels (%d Hz)' % (label, mode, period, v[5]))
if ev:
    F = 19.2e3  # ticks a ms
    edges = sorted([(s, 1, k) for k, (s, r, c) in enumerate(ev)] + [(r, 0, k) for k, (s, r, c) in enumerate(ev)])
    live, last = {}, edges[0][0]
    for t, start, k in edges:
        if live:
            own[ev[max(live, key=lambda x: ev[x][0])][2]] += t - last
        last = t
        if start:
            live[k] = 1
        else:
            live.pop(k, None)
    span = (edges[-1][0] - edges[0][0]) / F
    for s, r, c in ev:
        longest[c] = max(longest[c], r - s)
        count[c] += 1
    print('GPU busy %.0f %%' % (100 * sum(own.values()) / F / span))
    for c, x in own.most_common(9):
        print('  %-34s %5.2f ms a frame %6.1f ms/s %5.0f batches/s, longest %.2f ms' % (
            names.get(c, 'context %d' % c), x / F / span * period, x / F / span * 1000, count[c] * 1000 / span, longest[c] / F))

log = open(LAYER, errors='replace')
log.seek(at if os.path.getsize(LAYER) >= at else 0)
log = log.read()
fps = [float(x) for x in re.findall(r'display: ([\d.]+) fps', log)]
j = subprocess.run(['journalctl', '-u', 'monado', '--since', since, '--no-pager', '-o', 'cat'], stdout=subprocess.PIPE, text=True,
                   errors='replace').stdout
w = re.findall(r'direct: ([\d.]+)/s warped \(([\d.]+)/s.*?gpu ([\d.]+) ms avg \(max ([\d.]+)\).*?late (\d+).*?vsyncs missed (\d+)', j)
mean = lambda x: sum(x) / len(x) if x else 0
print('display  %.1f fps (least %.1f) | warp %.1f/s, new %.1f/s, %.2f ms (max %.1f), late %d, missed %d' % (
    mean(fps), min(fps or [0]), mean([float(x[0]) for x in w]), mean([float(x[1]) for x in w]), mean([float(x[2]) for x in w]),
    max([float(x[3]) for x in w] or [0]), sum(int(x[4]) for x in w), sum(int(x[5]) for x in w)))
for x in re.findall(r'spectator: (.*)', j)[-4:]:
    print('pictures ' + x)
for x in re.findall(r'page: (of the eyes.*|a head-locked.*)', log)[-2:]:
    print('pages    ' + x)
dt = t1 - t0
print('encoder  %.0f interrupts of venus a second' % ((i1 - i0) / dt))
total = collections.Counter()
for k, x in b.items():
    if k in a:
        total[x[0]] += x[2] - a[k][2]
print('CPU      ' + ', '.join('%s %.0f' % (p, total[p] / 1e6 / dt) for p in PROGRAMS if total[p]) + ' ms/s')
rows = [(x[2] - a[k][2], x[3] - a[k][3], x) for k, x in b.items() if k in a and x[1].startswith(THREADS)]
for run, wait, x in sorted(rows, key=lambda r: -r[0])[:12]:
    if run > 0.2e6 * dt:
        print('  %-14s %-16s %6.1f ms/s, waited %5.1f, CPU %s, %s' % (x[0], x[1], run / 1e6 / dt, wait / 1e6 / dt, x[4],
                                                                       'FIFO ' + x[5] if x[6] != '0' else 'normal'))
if enc:
    print('venctest ' + ' | '.join(l for l in enc.communicate(timeout=45)[0].splitlines() if 'frames in' in l or 'uest1' in l or 'venctest:' in l))
