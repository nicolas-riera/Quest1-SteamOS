#!/usr/bin/python3
# steamweight.py LABEL [seconds]: what each program takes over an interval: CPU per process (Chromium's by their kind) and
# per thread with its wakeups, the GPU busy, and their memory (PSS, swapped, the GPU driver's). On the headset, as root.
# docs/performance.md, "What Steam weighs at rest".
import os, sys, time, collections

def read(p):
    try:
        with open(p, 'rb') as f: return f.read().decode('utf-8', 'replace')
    except OSError: return ''

def group(p):
    comm = read(f'/proc/{p}/comm').strip()
    cmd = read(f'/proc/{p}/cmdline').split('\0')
    if 'webhelper' in comm:
        kind = next((a[7:] for a in ' '.join(cmd).split() if a.startswith('--type=')), 'browser')
        return f'{comm} {kind}'
    return comm

def snap():
    d = {}
    for p in os.listdir('/proc'):
        if not p.isdigit(): continue
        g = group(p)
        try: tasks = os.listdir(f'/proc/{p}/task')
        except OSError: continue
        for t in tasks:
            s = read(f'/proc/{p}/task/{t}/stat')
            if not s: continue
            r = s.rsplit(')', 1); f = r[1].split()
            d[t] = (g, p, r[0].split('(', 1)[1], int(f[11]) + int(f[12]))
    return d

def gpu():
    return sum(float(x) for x in read('/sys/class/kgsl/kgsl-3d0/gpu_clock_stats').split())

def switches(t_of):
    n = {}
    for t, p in t_of.items():
        for l in read(f'/proc/{p}/task/{t}/status').splitlines():
            if l.startswith('voluntary'): n[t] = int(l.split()[1])
    return n

label, T = sys.argv[1], float(sys.argv[2]) if len(sys.argv) > 2 else 30
a, g0, t0 = snap(), gpu(), time.time()
sa = switches({t: v[1] for t, v in a.items()})
time.sleep(T)
b, g1, t1 = snap(), gpu(), time.time()
sb = switches({t: v[1] for t, v in b.items()})
hz, dt = os.sysconf('SC_CLK_TCK'), t1 - t0
rows = [((v[3] - a[t][3]) * 100 / hz / dt, v[0], v[2], (sb.get(t, 0) - sa.get(t, 0)) / dt) for t, v in b.items() if t in a]
by = collections.Counter()
for c, g, _, _ in rows: by[g] += c
print(f'== {label}: {dt:.0f} s; all {sum(by.values()):.0f} % of one core (this script counted); GPU busy {(g1 - g0) / dt / 1e4:.0f} %')
print('-- CPU by process, % of one core')
for g, c in by.most_common(16): print(f'{c:6.1f} {g}')
print('-- threads over 1 % (wakeups a second)')
for c, g, n, w in sorted(rows, reverse=True)[:45]:
    if c >= 1: print(f'{c:6.1f} {w:6.0f} {g} / {n}')
pss, swap, gl, num = collections.Counter(), collections.Counter(), collections.Counter(), collections.Counter()
for p in os.listdir('/proc'):
    if not p.isdigit(): continue
    s = read(f'/proc/{p}/smaps')
    if not s: continue
    g = group(p); num[g] += 1
    for l in s.splitlines():
        if l.startswith('Pss:'): pss[g] += int(l.split()[1])
        elif l.startswith('SwapPss:') or (l.startswith('Swap:') and False): swap[g] += int(l.split()[1])
    for l in read(f'/sys/class/kgsl/kgsl/proc/{p}/kernel').splitlines(): gl[g] += int(l) // 1024
print('-- memory, MB: PSS, swapped, the GPU driver\'s (processes)')
for g, k in (pss + swap + gl).most_common(16): print(f'{pss[g] // 1024:5d} {swap[g] // 1024:5d} {gl[g] // 1024:5d} {g} ({num[g]})')
m = dict(l.split(':') for l in read('/proc/meminfo').splitlines())
print('MemAvailable', int(m['MemAvailable'].split()[0]) // 1024, 'MB; swap used', (int(m['SwapTotal'].split()[0]) - int(m['SwapFree'].split()[0])) // 1024, 'MB')
