#!/usr/bin/python3
# jsprof.py X [SECONDS] [TOP]: V8 CPU profile of Steam's UI renderer (SharedJSContext's isolate runs the JS of every
# Steam VR window) around one click at CSS x=X of Steam's VR bar; prints the functions by self time and by total
# time (name, script file, line). Script URLs are cut to their file name. Run on the headset as root; needs Steam's
# CEF remote debugging (127.0.0.1:8080) and popuplat.py next to it.
import collections, os, sys, time
src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'popuplat.py')).read().replace('\nmain()\n', '\n')
ns = {}; exec(compile(src, 'popuplat', 'exec'), ns)
x = float(sys.argv[1])
secs = float(sys.argv[2]) if len(sys.argv) > 2 else 2.5
top = int(sys.argv[3]) if len(sys.argv) > 3 else 30
ps = ns['pages']()
ctx = ns['WS'](next(p for p in ps if p['title'] == 'SharedJSContext')['webSocketDebuggerUrl'])
bar = ns['WS'](next(p for p in ps if 'gamepadui.bar (' in p['title'])['webSocketDebuggerUrl'])
ctx.call('Profiler.enable'); ctx.call('Profiler.setSamplingInterval', {'interval': 250}); ctx.call('Profiler.start')
time.sleep(0.3)
for t in ('mouseMoved', 'mousePressed', 'mouseReleased'):
    bar.call('Input.dispatchMouseEvent', {'type': t, 'x': x, 'y': 40, 'button': 'left', 'clickCount': 1})
time.sleep(secs)
prof = ctx.call('Profiler.stop')['profile']
nodes = {n['id']: n for n in prof['nodes']}
parent = {}
for n in prof['nodes']:
    for c in n.get('children', []):
        parent[c] = n['id']
dt = collections.Counter()
for sid, d in zip(prof['samples'], prof['timeDeltas']):
    dt[sid] += d / 1000
def key(n):
    cf = n['callFrame']
    return f"{cf['functionName'] or '(anon)'} {cf['url'].rsplit('/', 1)[-1].split('?')[0]}:{cf['lineNumber'] + 1}"
selft = collections.Counter(); tot = collections.Counter()
for nid, ms in dt.items():
    selft[key(nodes[nid])] += ms
    seen = set(); i = nid
    while i is not None:
        k = key(nodes[i])
        if k not in seen:
            tot[k] += ms; seen.add(k)
        i = parent.get(i)
busy = sum(ms for nid, ms in dt.items() if nodes[nid]['callFrame']['functionName'] not in ('(idle)', '(program)'))
print(f'profile {sum(dt.values()):.0f} ms, non-idle {busy:.0f} ms')
print('--- self'); [print(f'{v:7.1f}  {k}') for k, v in selft.most_common(top)]
print('--- total'); [print(f'{v:7.1f}  {k}') for k, v in tot.most_common(top)]
