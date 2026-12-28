#!/usr/bin/python3
# steamsize.py LABEL [restart]: what Steam and SteamVR's web UI hold, process by process, and how quick the menu is.
# Before and after a change: the same steps, the same waits. "restart" starts Steam anew first (through q1restart.sh when it is there) and
# says how long its scripts, its page and its bar took to be there (twice, if the bar did not come within 60 s the first time), and what the
# browser said of its graphics. Then the bar's popup is opened three times (popuplat.py, beside this file), 25 s pass, and the memory is read:
# MB in memory that is the process's share (Pss), its own (Anonymous), swapped (its share), in the GPU driver, of that in queues, and secure.
# On the headset, as root, nobody wearing it, no game.
import glob, json, os, re, subprocess, sys, time, urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
KGSL = '/sys/kernel/debug/kgsl/proc/%s/mem'

def read(p):
    try:
        with open(p, 'rb') as f: return f.read().decode('utf-8', 'replace')
    except OSError: return ''

def meminfo():
    return {m[1]: int(m[2]) / 1024 for m in re.finditer(r'(\S+?):\s+(\d+) kB', read('/proc/meminfo'))}

def kind(p, comm):
    args = read(f'/proc/{p}/cmdline').replace('\0', ' ')
    t = re.search(r'--type=(\S+)', args)
    if not t: return comm if 'webhelper' not in comm else comm + ' browser'
    u = re.search(r'--utility-sub-type=(\w+)', args)
    if t[1] != 'zygote': return f'{comm} {u[1] if u else t[1]}'
    # a page's process is a copy of the zygote and keeps its name: only a page has V8's heap
    if int((re.search(r'Threads:\s+(\d+)', read(f'/proc/{p}/status')) or [0, '1'])[1]) == 1: return comm + ' zygote'
    return comm + (' page' if '[anon:v8]' in read(f'/proc/{p}/smaps') else ' other service')

def kgsl(p):
    """(all but vrclient's ring, which is backed only where used; in queues; secure), MB"""
    a = q = s = 0
    for l in read(KGSL % p).splitlines()[1:]:
        f = l.split()
        if len(f) < 8 or not f[2].isdigit() or f[5] != 'gpumem': continue
        n = int(f[2]) / 1048576
        if 's' in f[4][5:]: s += n
        elif n != 256: a += n
        if f[6] == 'vk_queue': q += n
    return a, q, s

def table():
    rows = []
    for p in filter(str.isdigit, os.listdir('/proc')):
        comm = read(f'/proc/{p}/comm').strip()
        if comm not in ('steam', 'steamwebhelper', 'vrwebhelper'): continue
        m = read(f'/proc/{p}/smaps')
        if not m: continue
        n = [sum(map(int, re.findall(r'^%s:\s+(\d+)' % k, m, re.M))) / 1024 for k in ('Pss', 'Anonymous', 'SwapPss')]
        rows.append((kind(p, comm), *n, *kgsl(p)))
    rows.sort(key=lambda r: (r[0].split()[0], -r[1] - r[3]))
    print('   Pss   own  swap | GPU queues secure')
    for r in rows: print('%6.1f %5.1f %5.1f | %5.1f %5.1f %5.1f  %s' % (*r[1:], r[0]))
    t = [sum(r[i] for r in rows) for i in range(1, 7)]
    print('%6.1f %5.1f %5.1f | %5.1f %5.1f %5.1f  all %d processes' % (*t, len(rows)))
    k = int(read('/sys/class/kgsl/kgsl/page_alloc') or 0) / 1048576
    v = meminfo()
    print('available %.0f, free %.0f, swapped %.0f (in %.0f), GPU driver %.0f in all' % (
        v['MemAvailable'], v['MemFree'], v['SwapTotal'] - v['SwapFree'],
        sum(int((read(f + '/mm_stat').split() + ['0'] * 3)[2]) for f in glob.glob('/sys/block/zram*')) / 1048576, k))

def titles():
    try:
        return [x['title'] for x in json.load(urllib.request.urlopen('http://127.0.0.1:8080/json', timeout=3))]
    except (OSError, ValueError):
        return []

def restart():
    """Steam started anew. Whether its bar came within 60 s"""
    cmd = ['systemctl', 'restart', 'steam']
    if os.path.exists('/root/q1restart.sh'):
        cmd = ['sh', '/root/q1restart.sh', 'steamsize', sys.argv[1]] + cmd
    old = time.monotonic()
    subprocess.run(cmd, check=True, timeout=100, stdout=subprocess.DEVNULL)
    # steam.service's own start, not this command's end: systemd waits in ExecStartPost
    at = subprocess.run(['systemctl', 'show', '-p', 'ExecMainStartTimestampMonotonic', '--value', 'steam'], capture_output=True, text=True).stdout
    t0 = int(at) / 1e6
    if t0 < old: sys.exit('steam did not start anew')
    seen = {}
    while time.monotonic() < t0 + 60 and 'the bar' not in seen:
        now = time.monotonic() - t0
        for x in titles():
            k = 'its scripts' if x == 'SharedJSContext' else 'the bar' if 'gamepadui.bar ' in x else 'the page' if x == 'SteamVR' else None
            if k and k not in seen: seen[k] = now
        time.sleep(.1)
    print('after its start, s:', ', '.join('%s %.1f' % (k, v) for k, v in seen.items()) or 'nothing', flush=True)
    return 'the bar' in seen

def said(since):
    """What the browser said of its graphics and its connections since then (its log starts anew with it)"""
    log = os.path.expanduser('~steamos/.local/share/Steam/logs/')
    for l in read(log + 'steamwebhelper.log').splitlines():
        if re.search(r'vulkan|angle|\begl|q1-memtrim: (the|\d)|vkshim.*(fail|error)', l, re.I) and not re.search(r'steamid|token', l, re.I): print('  |', l[:200])
    late = [l for l in read(log + 'webhelper_js.txt')[-200000:].splitlines() if l[1:20] >= since]
    print('  | the UI to its client: %d failed connections' % sum('failed to reach open state' in l for l in late))

print('==', sys.argv[1], time.strftime('%T'), flush=True)
since = time.strftime('%F %T')
if 'restart' in sys.argv[2:]:
    ok = restart()
    if not ok:  # Steam and SteamVR started close together leave Steam without its VR pages at times: once more before it counts
        said(since)
        since = time.strftime('%F %T')
        ok = restart()
    said(since)
    if not ok:
        print('FAILED: no bar, twice')
        table()
        sys.exit(1)
    time.sleep(12)
r = subprocess.run([sys.executable, HERE + '/popuplat.py', '796', '3'], capture_output=True, text=True, timeout=60)
print('the popup, ms:', re.findall(r'popup drawn (\d+)', r.stdout) or (r.stdout + r.stderr)[-300:], flush=True)
time.sleep(25)
table()
