#!/usr/bin/python3
# uibench.py ROUNDS [NAME=COMMAND...] [SCENARIO...]: how Steam's VR UI answers what a person does: per interaction, the time from the
# input to the first and to the last frame that shows it, as uploaded into the page's SteamVR overlay, how evenly the
# frames between them came, and what the CPUs did meanwhile. Run as root on the headset, panels on
# (docs/performance.md; AGENTS.md section 6), the dashboard shown, on Steam's library home, Steam up for a minute.
#   hover   the pointer goes to another tile of the home page (the focus moves)
#   scroll  the wheel turned for 0.7 s over the home page, then back up
#   tab     the home page's second tab, then its first
#   page    a game's page from its tile, then back
#   quick   the bar's quick settings opened, then closed
#   dash    the dashboard closed and opened again with the controller's button (simulated through the driver)
# NAME=COMMAND: settings to compare on one boot, each a shell command run as root before its part of every round, in an
# order that turns from round to round (e.g. "off=echo 0 > /sys/..." "on=echo 1 > /sys/..."); the first is run at the end.
# Needs Steam's CEF debugging port (127.0.0.1:8080) and the probe of uibench-probe.patch in libquest1_memtrim.so (bind
# mounted over the installed one, Steam restarted). The probe writes, while /tmp/q1-ui exists, a hash of each cell of a
# 32x18 grid of every frame uploaded: what repeats by itself (the focused tile's pulse, a spinner) is told from what the
# input changed by the cells it touches before the input and long after it.
import collections, json, os, statistics, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

FLAG, LOG = '/tmp/q1-ui', '/tmp/q1ui.log'
CELLS = 18 * 32


def parse(lines):
    """[(t0, t1, texture, (w, h), [cell hashes])] of the probe's lines"""
    out = []
    for l in lines:
        f = l.split()
        if len(f) == 6 and len(f[5]) == CELLS * 4:
            out.append((float(f[0]), float(f[1]), int(f[2]), (int(f[3]), int(f[4])),
                        [f[5][i:i + 4] for i in range(0, CELLS * 4, 4)]))
    return out


def changes(frames, last=None):
    """[(time shown, texture, set of cells that changed since that texture's frame before)]; `last` {texture: cells} is
    updated. A texture's first frame has every cell changed."""
    last = {} if last is None else last
    out = []
    for t0, t1, tex, _, cells in frames:
        old = last.get(tex)
        out.append((t1, tex, {i for i in range(CELLS) if not old or old[i] != cells[i]}))
        last[tex] = cells
    return out


def answer(ch, t_in, settle_ms=2500, few=2):
    """What an input at t_in changed: (first ms, last ms, frames, longest gap ms, total frames), or None. Cells that also
    changed by themselves in the second before the input don't count, nor, for the last frame, those that still change once
    the page has had settle_ms to settle; neither does a frame with less than `few` other cells changed (a clock's digit)."""
    before, after = collections.defaultdict(set), collections.defaultdict(set)
    for t, tex, cells in ch:
        if t < t_in and len(cells) < CELLS:  # (all: the first frame of that texture)
            before[tex] |= cells
        elif t > t_in + settle_ms:
            after[tex] |= cells
    new = [(t, len(cells - before[tex]), len(cells - before[tex] - after[tex])) for t, tex, cells in ch
           if t_in <= t <= t_in + settle_ms]
    shown = [t for t, n, _ in new if n >= few]
    if not shown:
        return None
    last = max([t for t, _, n in new if n >= few], default=shown[0])
    # between the first and the last, every frame uploaded counts for the evenness, the pulse's included
    between = sorted({t for t, _, _ in ch if shown[0] <= t <= last})
    gaps = [b - a for a, b in zip(between, between[1:])] or [0]
    return shown[0] - t_in, last - t_in, len([t for t in shown if t <= last]), max(gaps), len(between)


def now_ms():
    return time.monotonic_ns() / 1e6


class Load:
    """CPU per process and thread, memory traffic between start and stop"""

    def __init__(self, pids):
        self.pids = pids

    def _snap(self):
        s = {}
        for name, (pid, tid) in self.pids.items():
            try:
                if tid:
                    a = open('/proc/%s/task/%s/schedstat' % (pid, tid)).read().split()
                    s[name] = (int(a[0]) / 1e6, int(a[1]) / 1e6)
                else:
                    a = open('/proc/%s/stat' % pid).read().rsplit(')', 1)[1].split()
                    s[name] = ((int(a[11]) + int(a[12])) * 1000 / os.sysconf('SC_CLK_TCK'), 0)
            except OSError:
                s[name] = (0, 0)
        vm = dict(l.split() for l in open('/proc/vmstat'))
        s['swapin'] = (int(vm['pswpin']) * 4 / 1024, 0)
        s['majflt'] = (int(vm['pgmajfault']), 0)
        idle = [l.split() for l in open('/proc/stat') if l[:3] == 'cpu' and l[3].isdigit()]
        s['big idle'] = (sum(int(l[4]) + int(l[5]) for l in idle if int(l[0][3:]) >= 4) * 10, 0)
        return s

    def start(self):
        self.t = now_ms()
        self.a = self._snap()

    def stop(self):
        b = self._snap()
        dt = now_ms() - self.t
        d = {k: (b[k][0] - self.a[k][0], b[k][1] - self.a[k][1]) for k in b}
        d['big busy %'] = (100 - 100 * d.pop('big idle')[0] / (4 * dt), 0)
        return d


def main():
    import cdplib
    pl = {}
    src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'popuplat.py')).read()
    exec(compile(src.rsplit('\nmain()', 1)[0], 'popuplat.py', 'exec'), pl)
    rounds = int(sys.argv[1]) if len(sys.argv) > 1 else 5
    variants = [a.split('=', 1) for a in sys.argv[2:] if '=' in a] or [['', 'true']]
    which = [a for a in sys.argv[2:] if '=' not in a] or ['hover', 'scroll', 'tab', 'page', 'quick']
    pages = {p['title']: p for p in cdplib.pages()}
    main_ws = cdplib.WS(pages['SteamVR']['webSocketDebuggerUrl'])
    bar = cdplib.WS(next(p for t, p in pages.items() if 'gamepadui.bar (' in t)['webSocketDebuggerUrl'])
    js = cdplib.WS(pages['SharedJSContext']['webSocketDebuggerUrl'])

    def mouse(ws, kind, x, y, **k):
        ws.call('Input.dispatchMouseEvent', dict({'type': kind, 'x': x, 'y': y}, **k))

    def click(ws, x, y):
        mouse(ws, 'mouseMoved', x, y)
        mouse(ws, 'mousePressed', x, y, button='left', clickCount=1)
        time.sleep(0.06)  # a trigger pull
        mouse(ws, 'mouseReleased', x, y, button='left', clickCount=1)

    def find(ws, expr):
        r = ws.ev('JSON.stringify((()=>{const ok=e=>{const r=e.getBoundingClientRect();return r.width>8&&r.height>8&&r.top>=0'
                  '&&r.bottom<=innerHeight&&r.left>=0&&r.right<=innerWidth};const c=e=>{const r=e.getBoundingClientRect();'
                  'return [r.x+r.width/2,r.y+r.height/2,r.width,r.height]};' + expr + '})())')
        return json.loads(r) if r else None

    HOME = '/routes/library/home'
    BACK = ("const e=[...document.querySelectorAll('*')].filter(e=>/^back$/i.test(e.innerText)&&ok(e)).pop();"  # the innermost
            "return e?c(e):null")

    def home():
        """The library home, from a page a round left open; then its tiles and tabs"""
        for _ in range(5):
            if js.ev('location.pathname') == HOME:
                break
            b = find(main_ws, BACK)
            if b:
                click(main_ws, b[0], b[1])
            time.sleep(3)
        else:
            sys.exit('not on the library home: ' + str(js.ev('location.pathname')))
        # the wheel does not always bring it back to its top
        main_ws.ev("(()=>{for(const e of document.querySelectorAll('*'))if(e.scrollTop>0)e.scrollTop=0;return 1})()")
        time.sleep(1)
        t = find(main_ws, "return [...document.querySelectorAll('[role=link]')].filter(ok)"
                          ".filter(e=>e.querySelector('img')).map(c).filter(r=>r[2]>60&&r[2]<500)") or []
        # one row of tiles, left to right
        if t:
            y = statistics.median(r[1] for r in t)
            t = sorted({(round(r[0]), round(r[1])) for r in t if abs(r[1] - y) < 40})
        g = find(main_ws, "return [...document.querySelectorAll('[role=tab]')].filter(ok).map(c)") or []
        if len(t) < 3 or len(g) < 2:
            sys.exit('%d tiles and %d tabs on the home page: 3 and 2 at least' % (len(t), len(g)))
        return t, g

    rp = pl['renderer_pid']()
    pids = {'renderer main': (rp, rp), 'renderer compositor': (rp, pl['thread'](rp, 'Compositor'))}
    for p in os.listdir('/proc'):
        if p.isdigit():
            try:
                cmd = open('/proc/%s/cmdline' % p, 'rb').read().split(b'\0')
                comm = open('/proc/%s/comm' % p).read().strip()
            except OSError:
                continue
            if cmd[0].endswith(b'steamwebhelper') and b'--type=gpu-process' in cmd:
                pids['gpu process'] = (p, None)
            elif cmd[0].endswith(b'steamwebhelper') and not any(a.startswith(b'--type=') for a in cmd):
                pids['browser'] = (p, None)
            elif comm in ('vrcompositor', 'vrserver', 'monado-service'):
                pids[comm] = (p, None)
    res = collections.defaultdict(list)
    fps = collections.defaultdict(list)
    variant = ''
    vrlog = '/tmp/quest1-compat-vrcompositor.log'

    def run(name, act, wait=4.0):
        """One interaction: a second of what the page does by itself, the input, then `wait` seconds"""
        subprocess.run(['runuser', '-u', 'steamos', '--', 'sh', '-c', ': > %s; touch %s' % (LOG, FLAG)])
        time.sleep(1.0)
        load = Load(pids)
        load.start()
        t = now_ms()
        act()
        time.sleep(max(0, 1.5 - (now_ms() - t) / 1e3))
        d = load.stop()
        time.sleep(max(0, wait - (now_ms() - t) / 1e3))
        os.unlink(FLAG)
        a = answer(changes(parse(open(LOG))), t)
        if a:
            res[name, variant].append((a, d))
        print('%s %-6s %-12s %s' % (time.strftime('%T'), variant, name, 'first %4.0f  last %4.0f ms, %2d frames, longest gap %3.0f' % a[:4] if a else 'no change seen'),
              flush=True)

    def wheel(dy):
        def act():
            for _ in range(14):
                mouse(main_ws, 'mouseWheel', 640, 450, deltaX=0, deltaY=dy)
                time.sleep(0.05)
        return act

    def dash():
        subprocess.run(['runuser', '-u', 'steamos', '--', 'sh', '-c',
                        'printf "left connected 2\\nleft system 1 0.2\\n" > /tmp/quest1-ctrl-press'])

    def round_():
        tiles, tabs = home()
        if 'hover' in which:
            for k in (0, 2, 1):
                run('hover', lambda: mouse(main_ws, 'mouseMoved', *tiles[k]))
        if 'scroll' in which:
            run('scroll down', wheel(120))
            run('scroll up', wheel(-120))
        if 'tab' in which:
            run('tab', lambda: click(main_ws, *tabs[1][:2]))
            run('tab', lambda: click(main_ws, *tabs[0][:2]))
        if 'page' in which:
            tiles, tabs = home()  # the row moved with the focus
            run('page open', lambda: click(main_ws, *tiles[0]), 5)
            print('         ', js.ev('location.pathname').rsplit('/', 1)[0])
            b = find(main_ws, BACK)
            if b:
                run('page back', lambda: click(main_ws, b[0], b[1]), 5)
            else:
                sys.exit('no Back button')
        if 'quick' in which:
            run('quick open', lambda: click(bar, 796, 40))
            run('quick close', lambda: click(bar, 796, 40))
        if 'dash' in which:
            run('dash close', dash)
            run('dash open', dash)

    try:
        for r in range(rounds):
            for variant, cmd in variants[r % len(variants):] + variants[:r % len(variants)]:
                subprocess.run(['sh', '-c', cmd], check=True)
                time.sleep(1)
                n0 = os.path.getsize(vrlog) if os.path.exists(vrlog) else 0
                round_()
                if os.path.exists(vrlog):
                    with open(vrlog, errors='replace') as f:
                        f.seek(n0 if os.path.getsize(vrlog) >= n0 else 0)
                        fps[variant] += [float(l.split('display: ')[1].split()[0]) for l in f
                                         if 'display: ' in l and ' fps' in l]
    finally:
        subprocess.run(['sh', '-c', variants[0][1]])
        if os.path.exists(FLAG):
            os.unlink(FLAG)
    med = statistics.median
    print('\nmedians, ms\n%-12s %-8s %3s %6s %6s %6s %6s %5s' % ('', '', 'n', 'first', 'last', 'frames', 'gap', 'fps'))
    for (name, variant), v in sorted(res.items(), key=lambda kv: (list(dict.fromkeys(k[0] for k in res)).index(kv[0][0]),
                                                                  [x[0] for x in variants].index(kv[0][1]))):
        a = [x[0] for x in v]
        rate = [1000 * (x[4] - 1) / (x[1] - x[0]) for x in a if x[1] > x[0]]
        print('%-12s %-8s %3d %6.0f %6.0f %6.0f %6.0f %5.1f   %s' % (
            name, variant, len(v), med([x[0] for x in a]), med([x[1] for x in a]), med([x[2] for x in a]),
            med([x[3] for x in a]), med(rate) if rate else 0,
            ', '.join('%s %.0f%s' % (k, med([x[1][k][0] for x in v]),
                                     '+%.0f' % med([x[1][k][1] for x in v]) if v[0][1][k][1] else '') for k in v[0][1])))
    for variant, f in fps.items():
        if f:
            print('vrcompositor %s %.1f fps, at the least %.1f' % (variant, statistics.mean(f), min(f)))


if __name__ == '__main__':
    main()
