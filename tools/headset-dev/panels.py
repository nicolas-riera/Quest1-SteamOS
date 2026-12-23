#!/usr/bin/python3
# panels.py keyboard [--text hello] [--rounds N]  Steam's VR keyboard: per key, from the press to the picture of it handed
#                                                 to SteamVR, and from the release to the letter in a text field
# panels.py dashboard [--rounds N]                the dashboard: what it costs at rest, then closed and opened N times
# both:  --cmd OFF ON                             A/B on one boot: two shell commands, run as root, their order turning from
#                                                 round to round (the first again at the end)
#        --style CSS                              A/B: with that style rule in the keyboard's page (keyboard), or in
#                                                 Steam's main VR page (dashboard)
#
# Runs on the headset, as root, next to cdplib.py and vrsettings.py; panels on (AGENTS.md section 6), nobody wearing it.
# Needs Steam's debugging port (127.0.0.1:8080, on in every installation) and nothing else: no probe, no restart. For
# the pointer and the wheel over Steam's pages: uibench.py; for SteamVR's settings: vrsettings.py.
#
# The keyboard is opened as Steam opens it for its own fields, for a field of ours, nearly invisible, in Steam's main VR
# page: both go at the end, or by themselves after the time limit. The keys are pressed with the page's mouse, as the
# laser does. The dashboard is closed and opened with the controller's menu button simulated through the driver, and left
# as it was found. Nothing is written to disk but that press: the trace holds page URLs. docs/performance.md, 2026-12-23.
import argparse, json, os, statistics, subprocess, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cdplib  # noqa: E402
from vrsettings import durations, hard_limit, percentile, print_cpu, pump, read_threads, turns, undo  # noqa: E402

PORT = 8080
HIDDEN = '/run/user/1000/quest1-dashboard-hidden'  # the driver's, while the dashboard is hidden (q1_webtrim.h)
VRLOG = '/tmp/quest1-compat-vrcompositor.log'
GPU = '/sys/class/kgsl/kgsl-3d0/gpu_clock_stats'  # gpu_busy_percentage reads 0 with the panels on (longrun.sh)
QUIET_S = 0.5  # the page has settled when nothing was painted for so long


# ---- the figures ------------------------------------------------------------------------------------------------

def shown(t, paints):
    """ms from t (s) to the end of the first paint (start s, ms) that starts after it, or None."""
    for start, ms in paints:
        if start >= t:
            return (start - t) * 1e3 + ms
    return None


def burst(t, paints, quiet=QUIET_S):
    """What was painted from t (s) until nothing was for `quiet` s: (first ms, last ms, paints), or None."""
    ends = [s + ms / 1e3 for s, ms in paints if s >= t]
    if not ends:
        return None
    last, n = ends[0], 1
    for e in ends[1:]:
        if e - last > quiet:
            break
        last, n = e, n + 1
    return (ends[0] - t) * 1e3, (last - t) * 1e3, n


def keys(events, letters, paints):
    """Per key pressed: {'handled': ms of script, 'drawn': press -> the page's next frame, 'shown': press -> that frame
    handed to SteamVR, 'letter': release -> the letter in the field}, from the pages' events [(name, s, value)]."""
    out, press = [], None
    letters = sorted(letters)
    for name, t, value in sorted(events, key=lambda e: e[1]):
        if name == 'press':
            press = {'t': t}
            out.append(press)
        elif press is None:
            continue
        elif name in ('handled', 'drawn'):
            press.setdefault(name, value if name == 'handled' else (t - press['t']) * 1e3)
            if name == 'drawn' and 'shown' not in press:
                ms = shown(t, paints)
                if ms is not None:
                    press['shown'] = (t - press['t']) * 1e3 + ms
        elif name == 'release' and 'letter' not in press:
            came = [l for l in letters if l >= t]
            if came and came[0] - t < 2:
                press['letter'] = (came[0] - t) * 1e3
    return out


def fps(text):
    """vrcompositor's frame rates in the layer's log lines."""
    return [float(l.split('display: ')[1].split()[0]) for l in text.splitlines() if 'display: ' in l and ' fps' in l]


def row(name, values, unit='ms'):
    v = [x for x in values if x is not None]
    if v:
        print('  %-34s median %5.0f %s, p90 %5.0f, %d of %d' % (name, statistics.median(v), unit, percentile(v, 0.9), len(v), len(values)))
    else:
        print('  %-34s none of %d' % (name, len(values)))


# ---- the pages --------------------------------------------------------------------------------------------------

def find_page(pages, *names):
    """The page of that title, else the first whose title or address holds one of the names ("SteamVR" is the main
    page's whole title, and a part of others')."""
    for match in (lambda p, n: n == p.get('title'), lambda p, n: n in p.get('title', '') + ' ' + p.get('url', '')):
        for n in names:
            for p in pages:
                if match(p, n):
                    return p
    sys.exit('no page of Steam\'s named %s' % ' or '.join(names))


def gpu_us():
    try:
        return sum(int(x) for x in open(GPU).read().split())
    except (OSError, ValueError):
        return None


class Steam:
    """Steam's pages, and what its CEF paints while `trace()` is on."""

    def __init__(self):
        import urllib.request
        version = json.load(urllib.request.urlopen('http://127.0.0.1:%d/json/version' % PORT, timeout=10))
        self.browser = cdplib.WS(version['webSocketDebuggerUrl'], PORT, 15)
        self.browser.on_event = self.on_browser
        self.pages = cdplib.pages(PORT)
        self.events, self.ended = [], False

    def page(self, *names):
        return cdplib.WS(find_page(self.pages, *names)['webSocketDebuggerUrl'], PORT, 15)

    def on_browser(self, m):
        if m['method'] == 'Tracing.dataCollected':
            self.events.extend(e for e in m['params']['value'] if e.get('name', '').endswith('OnPaint'))
        elif m['method'] == 'Tracing.tracingComplete':
            self.ended = True

    def trace(self):
        self.events, self.ended = [], False
        self.browser.call('Tracing.start', {'traceConfig': {'includedCategories': ['cef'], 'recordMode': 'recordAsMuchAsPossible'}})

    def paints(self):
        """Ends the trace: [(start s on the monotonic clock, ms)]"""
        self.browser.call('Tracing.end')
        end = time.monotonic() + 15
        while not self.ended and time.monotonic() < end:
            pump([self.browser], 0.2)
        return durations(self.events, 'OnPaint')


def style(ws, css, limit):
    ws.ev('(()=>{document.getElementById("q1bench")?.remove();const css=%s;if(!css)return;const e=document.createElement("style");'
          'e.id="q1bench";e.textContent=css;document.head.append(e);setTimeout(()=>e.remove(),%d)})()' % (json.dumps(css), limit * 1000))


def clock(ws):
    """What to add to a page's performance.now() (ms) to have the monotonic clock (s): the quickest of ten answers."""
    best = None
    for _ in range(10):
        a = time.monotonic()
        v = ws.ev('performance.now()')
        b = time.monotonic()
        if best is None or b - a < best[0]:
            best = b - a, (a + b) / 2 - v / 1e3
    return best[1]


class Load:
    """CPU per thread, the GPU's busy share and vrcompositor's frame rate, between here and `end()`"""

    def __init__(self):
        self.size = os.path.getsize(VRLOG) if os.path.exists(VRLOG) else 0
        self.threads, self.gpu, self.t = read_threads(), gpu_us(), time.monotonic()

    def end(self):
        secs, gpu, threads = time.monotonic() - self.t, gpu_us(), read_threads()
        rates = []
        if os.path.exists(VRLOG):
            with open(VRLOG, errors='replace') as f:
                f.seek(self.size if os.path.getsize(VRLOG) >= self.size else 0)
                rates = fps(f.read())
        print('  vrcompositor %s fps, GPU busy %s' % (
            '%.1f (at the least %.1f)' % (statistics.mean(rates), min(rates)) if rates else '?',
            '?' if gpu is None or self.gpu is None else '%.0f %%' % ((gpu - self.gpu) / secs / 1e4)))
        print_cpu(self.threads, threads, secs)


# ---- the keyboard -----------------------------------------------------------------------------------------------

# In the keyboard's page: each press and release, the time its handlers took (Event Timing), and when
# the page began the frame that shows it.
RECORD = '''(() => {
    const log = window.q1rec = [], add = (n, t, v) => log.push([n, t, v ?? 0]);
    const on = (e) => {
        add(e.type === 'mousedown' ? 'press' : 'release', e.timeStamp);
        if (e.type === 'mousedown') requestAnimationFrame(() => add('drawn', performance.now()));
    };
    const watch = new PerformanceObserver((l) => { for (const e of l.getEntries())
        if (e.name === 'mousedown') add('handled', e.startTime + 0.001, e.processingEnd - e.processingStart); });
    watch.observe({ type: 'event', durationThreshold: 16 });
    for (const n of ['mousedown', 'mouseup']) window.addEventListener(n, on, true);
    window.q1stop = () => { watch.disconnect(); for (const n of ['mousedown', 'mouseup']) window.removeEventListener(n, on, true);
        delete window.q1rec; delete window.q1stop; };
    setTimeout(() => window.q1stop?.(), %d);
})()'''

# In Steam's main VR page: the field the keyboard types into.
FIELD = '''(() => {
    const f = document.createElement('input'), was = document.activeElement;
    f.id = 'q1field';
    f.style = 'position:fixed;left:0;top:0;width:200px;height:20px;opacity:0.01;z-index:-1';
    window.q1letters = [];
    f.addEventListener('input', () => window.q1letters.push(performance.now()));
    document.body.append(f);
    f.focus();
    window.q1close = () => { SteamClient.OpenVR.Keyboard.Hide(); f.remove(); was?.focus?.(); delete window.q1letters; delete window.q1close; };
    setTimeout(() => window.q1close?.(), %d);
    SteamClient.OpenVR.Keyboard.Show();
    return document.activeElement === f;
})()'''

WHERE = '''JSON.stringify((() => { const e = document.querySelector('[data-key="%s"]'), r = e?.getBoundingClientRect();
    return r && r.width ? [r.x + r.width / 2, r.y + r.height / 2] : null; })())'''


def type_text(ws, text):
    """Each key of the text with the page's mouse: over it, 0.3 s, pressed 80 ms, 0.6 s."""
    for c in text:
        at = json.loads(ws.ev(WHERE % c) or 'null')
        if not at:
            sys.exit('no key "%s" on the keyboard' % c)
        for kind, wait in (('mouseMoved', 0.3), ('mousePressed', 0.08), ('mouseReleased', 0.6)):
            ws.call('Input.dispatchMouseEvent', dict({'type': kind, 'x': at[0], 'y': at[1]},
                                                     **({} if kind == 'mouseMoved' else {'button': 'left', 'clickCount': 1})))
            time.sleep(wait)


def keyboard(a, names, limit):
    steam = Steam()
    main, kb = steam.page('SteamVR'), steam.page('gamepadui.keyboard', 'SteamVR - Keyboard')
    if kb.ev('!!document.querySelector("[data-key]")'):
        sys.exit('the keyboard is open already: close it first')
    shift = clock(kb), clock(main)
    try:
        t = time.monotonic()
        if not main.ev(FIELD % (limit * 1000)):
            sys.exit('our field did not get the focus')
        while not kb.ev('!!document.querySelector("[data-key=q]")'):
            if time.monotonic() - t > 5:
                sys.exit('the keyboard did not open in 5 s')
            time.sleep(0.02)
        print('opened in %.0f ms (its keys are in the page)' % ((time.monotonic() - t) * 1e3))
        time.sleep(2)
        kb.ev(RECORD % (limit * 1000))
        for i in range(a.rounds):
            for name in turns(names, i):
                variant(a, name, lambda css: style(kb, css, limit))
                time.sleep(1)
                kb.ev('q1rec.length=0')
                main.ev('q1letters.length=0')
                steam.trace()
                load = Load()
                type_text(kb, a.text)
                print('round %d, %s:' % (i + 1, name))
                load.end()
                paints = steam.paints()
                events = [(n, ms / 1e3 + shift[0], v) for n, ms, v in kb.ev('q1rec')]
                got = keys(events, [ms / 1e3 + shift[1] for ms in main.ev('q1letters')], paints)
                row('script of a press', [k.get('handled') for k in got])
                row('press to the page\'s frame', [k.get('drawn') for k in got])
                row('press to the frame at SteamVR', [k.get('shown') for k in got])
                row('release to the letter in the field', [k.get('letter') for k in got])
                print('  %.1f paints a key (all of Steam\'s pages)' % (len(paints) / max(1, len(got))))
    finally:
        undo(lambda: variant(a, names[0], lambda css: style(kb, css, limit)), lambda: kb.ev('window.q1stop?.()'),
             lambda: main.ev('window.q1close?.()'))


# ---- the dashboard ----------------------------------------------------------------------------------------------

def hidden():
    return os.path.exists(HIDDEN)


def press_menu(want_hidden):
    """The controller's menu button; (when it was pressed, ms until the driver saw the dashboard shown or hidden)."""
    t = time.monotonic()
    subprocess.run(['runuser', '-u', 'steamos', '--', 'sh', '-c',
                    'printf "left connected 2\\nleft system 1 0.2\\n" > /tmp/quest1-ctrl-press'], check=True, timeout=5)
    while hidden() != want_hidden:
        if time.monotonic() - t > 6:
            sys.exit('the dashboard did not %s in 6 s' % ('close' if want_hidden else 'open'))
        time.sleep(0.01)
    return t, (time.monotonic() - t) * 1e3


def dashboard(a, names, limit):
    steam = Steam()
    main = steam.page('SteamVR')
    was_hidden = hidden()
    try:
        if was_hidden:
            press_menu(False)
            time.sleep(4)
        for i in range(a.rounds):
            for name in turns(names, i):
                variant(a, name, lambda css: style(main, css, limit))
                time.sleep(1)
                print('round %d, %s, at rest:' % (i + 1, name))
                steam.trace()
                load = Load()
                time.sleep(5)
                load.end()
                print('  %.1f paints/s in Steam\'s pages' % (len(steam.paints()) / 5))
                press_menu(True)
                time.sleep(3)
                print('round %d, %s, opened:' % (i + 1, name))
                steam.trace()
                load = Load()
                t, ms = press_menu(False)
                time.sleep(max(0, 4 - (time.monotonic() - t)))
                load.end()
                b = burst(t, steam.paints())
                print('  shown after %.0f ms; Steam\'s pages painted %s' % (
                    ms, 'nothing' if b is None else 'from %.0f to %.0f ms, %d times' % b))
    finally:
        undo(lambda: variant(a, names[0], lambda css: style(main, css, limit)),
             lambda: press_menu(was_hidden) if hidden() != was_hidden else None)


def variant(a, name, set_style):
    if a.cmd:
        subprocess.run(['sh', '-c', a.cmd[name == 'command']], check=True, timeout=15)
    elif a.style:
        set_style(a.style if name == 'styled' else '')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('what', choices=['keyboard', 'dashboard'])
    ap.add_argument('--rounds', type=int, default=2)
    ap.add_argument('--text', default='hello')
    ab = ap.add_mutually_exclusive_group()
    ab.add_argument('--cmd', nargs=2, metavar=('OFF', 'ON'))
    ab.add_argument('--style', metavar='CSS')
    a = ap.parse_args()
    a.rounds = max(1, min(a.rounds, 5))
    if not a.text.isalpha() or not a.text.islower() or len(a.text) > 20:
        sys.exit('--text: up to 20 small letters')
    names = ['as it is', 'command' if a.cmd else 'styled'] if a.cmd or a.style else ['as it is']
    one = 1.3 * len(a.text) + 20 if a.what == 'keyboard' else 45
    limit = int(a.rounds * len(names) * one + 30)
    hard_limit(limit)
    (keyboard if a.what == 'keyboard' else dashboard)(a, names, limit)


if __name__ == '__main__':
    main()
