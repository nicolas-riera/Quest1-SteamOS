#!/usr/bin/python3
# vrsettings.py cpu [SECONDS]                     what SteamVR's web UI costs, from /proc (no restart, no debug port)
# vrsettings.py page [SECONDS] [--rounds N]       the same, and what its page does (frames painted, their time, the
#                                                 messages it gets, input to paint), over Chromium's debugging port
# vrsettings.py page [SECONDS] --filter           A/B: as it is, then with vrfilter.js on the page's sockets, N times
#                              --style CSS        A/B: with that style rule in the page
#                              --cmd OFF ON       A/B: two shell commands, run as root (the first again at the end)
#                              --camera           opens the camera test first, closes it at the end (the VR settings
#                                                 must be open)
# vrsettings.py tour [SECONDS] [--only A,B] [--also CMD]  the pages one after the other, each with an action of its own (rest,
#                                                 pages, scroll, hover, camera, controller): frames painted, the time from
#                                                 a click to its picture, CPU. CMD (a bench of the headset) runs beside each.
#                                                 With --cmd, each part for both commands, N times.
#
# Runs on the headset, as root, next to cdplib.py and vrfilter.js. Measures what is on screen: open the page to measure
# first (Test Controller, the camera test, a plain settings page; `tour` opens the settings itself) and do the same thing on it in both halves of an A/B
# (--press gives it a repeatable input through the driver's simulated presses).
# `page` needs vrwebhelper's debugging port: as user steamos `touch /tmp/q1-webdebug`, then a new dashboard
# (`quest1-frame restart`); afterwards remove the file and restart again. It changes nothing else, writes nothing to
# disk (the trace holds page URLs) and takes the filter or the style off again when it ends, or 10 s after its time limit.
# docs/performance.md, 2026-12-23.
import argparse, json, os, select, signal, subprocess, sys, threading, time, urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cdplib  # noqa: E402

PORT = 9333
PRESS = '/tmp/quest1-ctrl-press'
LEAST = 1  # --min
# The VR settings are a page of the dashboard's Steam window (its frame), beside Steam's own page: their menu entry switches that window to them,
# by the key both know. No overlay has that key, and `vrdash` has no word for it. Opened this way, or by a person, the page is kept in there
# from then on, which hid until 2026-12-25 that nothing here opened it: a bench ran on a page that was not shown, and nothing was drawn.
OPEN = """(async (on) => {
    const key = 'system.settings', wait = (ms) => new Promise((r) => setTimeout(r, ms));
    const frame = window.FrameStore?.frames_local?.find((f) => f.associatedSummonOverlayKeys.includes(key));
    if (!frame) return 'no window of the dashboard has the VR settings';
    if (!on) { if (window.q1page !== undefined) frame.SwitchToPage(window.q1page); delete window.q1page; return 'ok'; }
    if (frame.activePage?.summonOverlayKey !== key) { window.q1page ??= frame.activePageID; frame.SwitchToPage(undefined, key); }
    let why = '';
    for (let i = 0; i < 50; i++) {
        why = frame.activePage?.summonOverlayKey !== key ? 'the dashboard stays on another page' :
              !frame.isCurrentlyVisible ? 'the window with the VR settings is not shown (dashboard closed, or on another window)' :
              document.querySelectorAll('.SettingsSidebarButton').length < 3 ? 'the VR settings are empty' : '';
        if (!why) return 'ok';
        await wait(100);
    }
    return why;
})"""
# What really moved during a measurement: the places the page was scrolled to, and the camera test's pictures that differ.
WATCH = """(() => {
    window.q1seen?.stop();
    const tops = new Set(), pictures = new Set();
    const scrolled = (e) => tops.add(Math.round(e.target.scrollTop ?? 0));
    document.addEventListener('scroll', scrolled, true);
    const changed = () => { const s = document.querySelector('.CameraTest img')?.src; if (s?.length > 99) pictures.add(s.length + s.slice(-400)); };
    const o = new MutationObserver(changed);
    o.observe(document.body, {subtree: true, attributes: true, attributeFilter: ['src']});
    window.q1seen = {tops, pictures, stop: () => { document.removeEventListener('scroll', scrolled, true); o.disconnect(); }};
})()"""
PAINTS = ('OnPaint', 'OnAcceleratedPaint')  # drawn on the CPU, on the GPU (steamvr.forceCEFMode)


def hard_limit(seconds):
    """Ends this program after `seconds`, through its `finally`; those get 20 s more, then the kernel ends it."""
    def late(*_):
        signal.signal(signal.SIGALRM, signal.SIG_DFL)
        signal.alarm(20)
        sys.exit('time limit')

    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))  # so that `finally` runs under `timeout`
    signal.signal(signal.SIGALRM, late)
    signal.alarm(int(seconds))


def undo(*steps):
    """Runs each step, also when one before it failed (the page or its port may be gone)."""
    for step in steps:
        try:
            step()
        except (OSError, EOFError, ValueError, subprocess.SubprocessError) as e:
            print('undo: %s' % e, file=sys.stderr)


def turns(names, i):
    """The variants in the order of round i: it turns from round to round, so that a drift does not favour one."""
    return names if i % 2 == 0 else names[::-1]


# ---- /proc: CPU and the wait for a CPU, per role -------------------------------------------------------------------

def role(comm, threads):
    """What a vrwebhelper process is, by its threads' names (the zygote's children keep its command line). Steam's:
    "steam ..."; its browser process is known by its command line only (read_threads)."""
    if comm == 'steamwebhelper':
        return 'steam gpu' if 'VizCompositorTh' in threads else 'steam renderer' if 'Compositor' in threads else 'steam other'
    if comm != 'vrwebhelper':
        return comm
    if 'VRWebHelperFram' in threads:
        return 'browser'
    if 'VizCompositorTh' in threads:
        return 'compositor'
    if 'Compositor' in threads:
        return 'renderer'
    return 'other-web'


def read_threads():
    """{tid: (role, thread name, run ns, wait ns)} of the processes that draw and show the settings."""
    out = {}
    for p in os.listdir('/proc'):
        if not p.isdigit():
            continue
        try:
            comm = open('/proc/%s/comm' % p).read().strip()
            if comm not in ('vrwebhelper', 'steamwebhelper', 'vrserver', 'vrcompositor', 'monado-service', 'q1-ptprovider'):
                continue
            tids = os.listdir('/proc/%s/task' % p)
            names = {t: open('/proc/%s/task/%s/comm' % (p, t)).read().strip() for t in tids}
        except OSError:
            continue
        r = role(comm, set(names.values()))
        if r == 'steam other':
            try:
                if b'--type=' not in open('/proc/%s/cmdline' % p, 'rb').read():
                    r = 'steam browser'
            except OSError:
                continue
        for t in tids:
            try:
                run, wait = open('/proc/%s/task/%s/schedstat' % (p, t)).read().split()[:2]
            except (OSError, ValueError):
                continue
            out[t] = (r, p if t == p else names[t], int(run), int(wait))
    return out


def cpu_table(before, after, secs, least=1):
    """[(role, thread, % of a core, % of the time waiting for a CPU)], busiest first; threads of `least` % and up."""
    rows = {}
    for t, (r, name, run, wait) in after.items():
        if t not in before:
            continue
        name = 'main' if name.isdigit() else name
        a = rows.setdefault((r, name), [0, 0])
        a[0] += run - before[t][2]
        a[1] += wait - before[t][3]
    out = [(r, n, run / secs / 1e7, wait / secs / 1e7) for (r, n), (run, wait) in rows.items()]
    return sorted([x for x in out if max(x[2], x[3]) >= least], key=lambda x: -x[2])


# ---- the page --------------------------------------------------------------------------------------------------

def percentile(values, q):
    v = sorted(values)
    return v[min(len(v) - 1, int(q * len(v)))] if v else None


def component_stats(frames):
    """(messages, values, values equal to the one before) of the update_component_states frames [(t, text)]."""
    last, messages, values, same = {}, 0, 0, 0
    for _, text in frames:
        try:
            m = json.loads(text)
            device, components = m['device'], m['components']
            assert m['type'] == 'update_component_states'
        except (ValueError, KeyError, TypeError, AssertionError):
            continue
        messages += 1
        for k, v in components.items():
            values += 1
            same += last.get((device, k)) == v
            last[(device, k)] = v
    return messages, values, same


def durations(events, name):
    """[(start s, duration ms)] of the trace events of that name, complete ('X') or begin/end pairs."""
    out, open_ = [], {}
    for e in sorted(events, key=lambda e: e.get('ts', 0)):
        if not e.get('name', '').endswith(name):  # CefRenderWidgetHostViewOSR::OnPaint, ...::OnAcceleratedPaint
            continue
        key = (e.get('pid'), e.get('tid'))
        if e.get('ph') == 'X':
            out.append((e['ts'] / 1e6, e.get('dur', 0) / 1e3))
        elif e.get('ph') == 'B':
            open_[key] = e['ts']
        elif e.get('ph') == 'E' and key in open_:
            start = open_.pop(key)
            out.append((start / 1e6, (e['ts'] - start) / 1e3))
    return sorted(out)


def latencies(inputs, paints, limit=2.0):
    """ms from each input (s) to the end of the first paint (start s, ms) that starts after it."""
    out, i = [], 0
    for t in sorted(inputs):
        while i < len(paints) and paints[i][0] < t:
            i += 1
        if i == len(paints):
            break
        ms = (paints[i][0] - t) * 1e3 + paints[i][1]
        if ms <= limit * 1e3:
            out.append(ms)
    return out


def answers(clicks, paints, quiet=0.25):
    """[(ms to the end of the first paint, ms to the end of the last)] of each click (s): the paints that follow it until
    the next click or until none came for `quiet` seconds; a click without a paint is left out."""
    out = []
    for i, t in enumerate(clicks):
        until = clicks[i + 1] if i + 1 < len(clicks) else float('inf')
        first = last = None
        for start, ms in paints:
            if start < t:
                continue
            if start >= until or (last is not None and start - last > quiet):
                break
            last = start + ms / 1e3
            first = first if first is not None else last
        if first is not None:
            out.append(((first - t) * 1e3, (last - t) * 1e3))
    return out


def nothing_shown(part, painted, places, pictures):
    """Why a measurement of `part` says nothing, '' when it does: pictures drawn a second, places scrolled to, camera pictures a second."""
    if part == 'scroll' and (painted <= 20 or places < 10):
        return 'the page did not scroll: %.1f pictures drawn a second, %d places' % (painted, places)
    if part == 'camera' and (pictures < 5 or painted < 5):
        return 'the camera test did not run: %.1f different pictures a second, %.1f drawn' % (pictures, painted)
    return ''


def pump(sockets, secs):
    end = time.monotonic() + secs
    while time.monotonic() < end:
        ready = [w for w in sockets if w.buf]
        if not ready:
            r = select.select([w.s for w in sockets], [], [], max(0, min(0.2, end - time.monotonic())))[0]
            ready = [w for w in sockets if w.s in r]
        for w in ready:
            m = w._recv()
            if w.on_event and 'method' in m:
                w.on_event(m)


class Page:
    def __init__(self, match):
        version = json.load(urllib.request.urlopen('http://127.0.0.1:%d/json/version' % PORT, timeout=5))
        self.browser = cdplib.WS(version['webSocketDebuggerUrl'], PORT, 15)
        pages = json.load(urllib.request.urlopen('http://127.0.0.1:%d/json' % PORT, timeout=5))
        found = [p for p in pages if p.get('type') == 'page' and match in p.get('url', '')]
        if not found:
            sys.exit('no page "%s": %s' % (match, ', '.join(sorted(p.get('title', '?') for p in pages))))
        self.page = cdplib.WS(found[0]['webSocketDebuggerUrl'], PORT, 15)
        self.frames, self.trace, self.traced = [], [], False
        self.page.on_event = self.on_page
        self.browser.on_event = self.on_browser

    def on_page(self, m):
        if m['method'] == 'Network.webSocketFrameReceived':
            text = m['params']['response'].get('payloadData', '')
            if 'update_component_states' in text:
                self.frames.append((m['params']['timestamp'], text))

    def on_browser(self, m):
        if m['method'] == 'Tracing.dataCollected':
            self.trace.extend(e for e in m['params']['value'] if e.get('name', '').endswith(PAINTS))
        elif m['method'] == 'Tracing.tracingComplete':
            self.traced = True

    def about(self):
        info = self.browser.call('SystemInfo.getInfo')
        status = info.get('gpu', {}).get('featureStatus', {})
        print('GPU:', ', '.join('%s=%s' % (k, status.get(k)) for k in ('gpu_compositing', 'rasterization', '2d_canvas')))
        print('page:', self.page.ev('JSON.stringify({w: innerWidth, h: innerHeight, scale: devicePixelRatio, '
                                    'steamFrame: !!(window.VRHTML && VRHTML.IsSteamFrame && VRHTML.IsSteamFrame()), '
                                    'elements: document.getElementsByTagName("*").length})'))
        self.page.call('Network.enable')
        self.page.call('Performance.enable')

    def metrics(self):
        return {m['name']: m['value'] for m in self.page.call('Performance.getMetrics').get('metrics', [])}

    def measure(self, secs, action=None):
        self.frames, self.trace, self.traced = [], [], False
        before, m0 = read_threads(), self.metrics()
        self.page.ev(WATCH)
        self.browser.call('Tracing.start', {'traceConfig': {'includedCategories': ['cef'],
                                                           'recordMode': 'recordAsMuchAsPossible'}})
        t0 = time.monotonic()
        clicks = self.act(action, secs) if action else pump([self.page, self.browser], secs)
        took = time.monotonic() - t0
        after, m1 = read_threads(), self.metrics()
        places, pictures = self.page.ev('(() => { const s = window.q1seen; s.stop(); delete window.q1seen; return [s.tops.size, s.pictures.size]; })()')
        self.browser.call('Tracing.end')
        end = time.monotonic() + 15
        while not self.traced and time.monotonic() < end:
            pump([self.page, self.browser], 0.2)
        paints = durations(self.trace, PAINTS)
        messages, values, same = component_stats(self.frames)
        print('  frames painted %.1f/s, OnPaint %s ms (median), %s (p90)' % (
            len(paints) / took, percentile([d for _, d in paints], 0.5), percentile([d for _, d in paints], 0.9)))
        print('  component messages %.0f/s, values %.0f/s, %.0f%% of them unchanged' % (
            messages / took, values / took, 100.0 * same / values if values else 0))
        lat = latencies([t for t, _ in self.frames], paints)
        if lat:
            print('  message to painted: median %.0f ms, p90 %.0f ms' % (percentile(lat, 0.5), percentile(lat, 0.9)))
        got = answers(clicks or [], paints)
        if got:
            print('  click to its first picture: median %.0f ms, to the last %.0f, worst %.0f (%d clicks)' % (
                percentile([a for a, _ in got], 0.5), percentile([b for _, b in got], 0.5), max(b for _, b in got), len(got)))
        for k in ('TaskDuration', 'ScriptDuration', 'LayoutDuration', 'RecalcStyleDuration'):
            print('  renderer %s: %.0f ms/s' % (k, 1e3 * (m1.get(k, 0) - m0.get(k, 0)) / took))
        print('  layouts %.0f/s' % ((m1.get('LayoutCount', 0) - m0.get('LayoutCount', 0)) / took))
        print('  scrolled to %d places, %.1f different camera pictures a second' % (places, pictures / took))
        print_cpu(before, after, took)
        return len(paints) / took, places, pictures / took

    def settings(self, on):
        """Shows the VR settings, or the page there was before. Why not, or ''."""
        r = self.page.ev(OPEN + '(%s)' % json.dumps(on))
        return '' if r == 'ok' else r or 'no answer from the page'

    def style(self, css, limit):
        """That rule in the page, for `limit` seconds at most ('' takes it off)."""
        self.page.ev('(()=>{document.getElementById("q1bench")?.remove();const css=%s;if(!css)return;'
                     'const e=document.createElement("style");e.id="q1bench";e.textContent=css;document.head.append(e);'
                     'setTimeout(()=>e.remove(),%d)})()' % (json.dumps(css), limit * 1000))

    def camera(self, on):
        """Opens the camera test from the VR settings, or closes it and goes back to the page there was."""
        if not on:
            self.page.ev('(()=>{document.querySelector(".CameraTest .Subsection.Bottom .ButtonControl")?.click();'
                         'setTimeout(()=>window.q1back?.click(),500)})()')
            return
        r = self.page.ev('''(async () => {
            const wait = (ms) => new Promise((r) => setTimeout(r, ms));
            const start = () => document.querySelector('.CameraTestSettingsItem .ButtonControl');
            if (!document.querySelector('.SettingsMain')) return 'the VR settings are not open';
            window.q1back = document.querySelector('.SettingsSidebarButton.Active');
            for (const b of start() ? [] : document.querySelectorAll('.SettingsSidebarButton')) {
                b.click();
                await wait(400);
                if (start()) break;
            }
            if (!start()) { window.q1back?.click(); return 'no camera test in the VR settings'; }
            start().click();
            for (let i = 0; i < 50; i++) {
                await wait(100);
                if (document.querySelector('.CameraTest img')?.naturalWidth) return 'ok';
            }
            return 'no picture in the camera test';
        })()''')
        if r != 'ok':
            self.camera(False)
            sys.exit(r)

    def mouse(self, kind, x, y, **more):
        """An event of the mouse, its answer not waited for."""
        self.page.id += 1
        self.page._send({'id': self.page.id, 'method': 'Input.dispatchMouseEvent', 'params': dict(type=kind, x=x, y=y, **more)})

    def section(self, label):
        """Opens the settings' page with something `label` (a selector) on it; the first page for None. False: none has it."""
        return self.page.ev('''(async (sel) => {
            for (const b of document.querySelectorAll('.SettingsSidebarButton')) {
                if (sel && document.querySelector(sel)) return true;
                b.click();
                await new Promise((r) => setTimeout(r, 500));
                if (!sel) return true;
            }
            return !!document.querySelector(sel);
        })(%s)''' % json.dumps(label))

    def controller(self, on):
        """Opens Test Controller from the page that has its button, or closes it. The button has no class of its own: it is the
        one that puts a .ControllerVisualizerWrapper on the page (the others there open bindings, so only its text's key helps:
        #AppSelect_ControllerTester, as the page's own localisation gives it)."""
        if not on:
            self.page.ev('document.querySelector(".ControllerVisualizerWrapper .ButtonControl:last-of-type")?.click()')
            return True
        return self.page.ev('''(async () => {
            const wait = (ms) => new Promise((r) => setTimeout(r, ms));
            for (const s of document.querySelectorAll('.SettingsSidebarButton')) {
                s.click();
                await wait(500);
                for (const b of document.querySelectorAll('.SettingsItem.Button > .ButtonControl')) {
                    const f = Object.keys(b).find((k) => k.startsWith('__reactFiber'));
                    if (!/setRoutePageSection/.test(String(b[f]?.return?.memoizedProps?.onClick))) continue;
                    b.click();
                    await wait(500);
                    if (document.querySelector('.ControllerVisualizerWrapper')) return true;
                    document.querySelector('.Modal .ButtonControl')?.click();
                    await wait(300);
                }
            }
            return false;
        })()''')

    def act(self, name, secs):
        """Does `name`'s action for `secs`; the times (s) of its clicks."""
        end, i, clicks = time.monotonic() + secs, 0, []
        w, h = self.page.ev('[innerWidth, innerHeight]')
        n = self.page.ev('document.querySelectorAll(".SettingsSidebarButton").length')
        while time.monotonic() < end:
            if name == 'pages':
                clicks.append(time.monotonic())
                self.page.call('Runtime.evaluate', {'expression': 'document.querySelectorAll(".SettingsSidebarButton")[%d]?.click()'
                                                                  % (i % max(1, n))})
                step = 1.5
            elif name == 'scroll':  # a second down, a second up
                self.mouse('mouseWheel', w * 0.6, h * 0.5, deltaX=0, deltaY=60 if i // 20 % 2 == 0 else -60)
                step = 0.05
            elif name == 'hover':
                self.mouse('mouseMoved', w * 0.6, h * (0.25 + 0.5 * abs(i % 120 - 60) / 60.0))
                step = 1 / 60
            else:
                step = 0.2
            i += 1
            pump([self.page, self.browser], min(step, max(0, end - time.monotonic())))
        return clicks

    # The filter on every socket of the page: its own "message" listener replaced by the filter around it, and put
    # back by off(), or by the page itself after `limit` seconds (a bench that was killed).
    def filter_on(self, limit):
        source = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'vrfilter.js'), encoding='utf-8').read()
        self.page.ev(source)
        proto = self.page.call('Runtime.evaluate', {'expression': 'WebSocket.prototype'})['result']['objectId']
        # in an object group: without one, getEventListeners gives no handler
        array = self.page.call('Runtime.queryObjects', {'prototypeObjectId': proto, 'objectGroup': 'q1'})['objects']['objectId']
        props = self.page.call('Runtime.getProperties', {'objectId': array, 'ownProperties': True})['result']
        n = 0
        for prop in props:
            sock = prop.get('value', {}).get('objectId')
            if not prop['name'].isdigit() or not sock:
                continue
            listeners = self.page.call('DOMDebugger.getEventListeners', {'objectId': sock}).get('listeners', [])
            mine = [x for x in listeners if x['type'] == 'message' and x.get('handler', {}).get('objectId')]
            if len(mine) != 1:  # closed, or not the shape the mailbox gives it: left alone
                continue
            r = self.page.call('Runtime.callFunctionOn', {
                'objectId': sock, 'returnByValue': True,
                'arguments': [{'objectId': mine[0]['handler']['objectId']}, {'value': limit}],
                'functionDeclaration': '''function (handler, limit) {
                    if (this.q1off || this.readyState !== 1) return 0;
                    const frame = fn => { let done = false; const once = () => { if (!done) { done = true; fn(); } };
                        requestAnimationFrame(once); setTimeout(once, 100); };
                    const f = window.q1vrfilter.makeFilter(e => handler.call(this, e), frame, () => performance.now());
                    this.removeEventListener('message', handler);
                    this.addEventListener('message', f.onMessage);
                    const timer = setTimeout(() => this.q1off(), limit * 1000);
                    this.q1off = () => { clearTimeout(timer); f.flush(); this.removeEventListener('message', f.onMessage);
                        this.addEventListener('message', handler); delete this.q1off; };
                    return 1; }'''})
            n += r.get('result', {}).get('value') or 0
        self.array = array
        return n

    def filter_off(self):
        if getattr(self, 'array', None):
            self.page.call('Runtime.callFunctionOn', {
                'objectId': self.array, 'functionDeclaration': 'function () { for (const s of this) if (s.q1off) s.q1off(); }'})
            self.array = None


TOUR = ('rest', 'pages', 'scroll', 'hover', 'camera', 'controller')


def tour(page, secs, parts, also, variants=(('', None),), rounds=1):
    """Each part, measured with each of the variants [(name, shell command)] in turn, their order turning."""
    for part in parts:
        why = page.settings(True)
        if why:
            sys.exit('REFUSED: %s: %s' % (part, why))
        page.section(None)
        if part == 'camera':
            page.camera(True)
        elif part == 'controller' and not page.controller(True):
            print('controller: no Test Controller here')
            continue
        elif part == 'scroll':  # the longest page
            page.page.ev('''(async () => { let best = 0, at = null;
                for (const b of document.querySelectorAll('.SettingsSidebarButton')) { b.click(); await new Promise((r) => setTimeout(r, 400));
                    const h = Math.max(0, ...[...document.querySelectorAll('.SettingsPageContainer, .SettingsPageContainer *')]
                        .map((e) => e.scrollHeight - e.clientHeight)); if (h > best) { best = h; at = b; } }
                at?.click(); return best; })()''')
        stop = threading.Event()
        presser = threading.Thread(target=presses, args=(stop,), daemon=True) if part == 'controller' else None
        try:
            if presser:
                presser.start()
            for i in range(rounds):
                for name, command in turns(list(variants), i):
                    if command:
                        subprocess.run(['sh', '-c', command], check=True, timeout=30)
                    label = (part + ' ' + name).strip()
                    why = page.settings(True)  # (the command may have changed what the dashboard shows)
                    if why:
                        sys.exit('REFUSED: %s: %s' % (label, why))
                    pump([page.page, page.browser], 1)
                    print('%s:' % label, flush=True)
                    beside = subprocess.Popen(also.replace('NAME', '"%s"' % label), shell=True) if also else None
                    got = page.measure(secs, part)
                    if beside:
                        beside.wait(20)
                    why = nothing_shown(part, *got)
                    if why:
                        sys.exit('REFUSED: %s: %s' % (label, why))
        finally:
            stop.set()
            undo(*[lambda: page.camera(False)] * (part == 'camera'), *[lambda: page.controller(False)] * (part == 'controller'))
        pump([page.page, page.browser], 1)


def role_totals(before, after, secs):
    """{role: % of a core} over all its threads, those below the table's 1 % too."""
    out = {}
    for t, (r, _, run, _) in after.items():
        if t in before:
            out[r] = out.get(r, 0) + (run - before[t][2]) / secs / 1e7
    return out


def print_cpu(before, after, secs):
    totals = role_totals(before, after, secs)
    web = sum(totals.get(r, 0) for r in ('browser', 'compositor', 'renderer', 'other-web'))
    print("  SteamVR's web UI: %.0f%% of a core (%s)" % (web, ', '.join('%s %.0f' % x for x in sorted(totals.items(), key=lambda x: -x[1]))))
    for r, name, cpu, wait in cpu_table(before, after, secs, LEAST):
        print('    %-14s %-16s %5.1f%% of a core, waited %4.1f%% of the time' % (r, name[:16], cpu, wait))


def presses(stop):
    """A repeatable input through the driver's simulated presses (docs/controllers-native.md), 20 changes a second:
    the right stick sideways and the trigger up to 0.3, so that nothing in the dashboard is clicked or scrolled."""
    import math, pwd
    user = pwd.getpwnam('steamos')
    i = 0
    while not stop.is_set():
        a = i * math.pi / 10
        lines = ['right stick-x %.2f 0.1' % math.sin(a), 'right trigger %.2f 0.1' % (0.3 * (i % 20) / 20.0)]
        # written whole and renamed, as steamos (/tmp has protected_regular)
        with open(PRESS + '.new', 'w') as f:
            f.write('\n'.join(lines) + '\n')
        os.chown(PRESS + '.new', user.pw_uid, user.pw_gid)
        os.replace(PRESS + '.new', PRESS)
        i += 1
        stop.wait(0.05)
    try:
        os.remove(PRESS)
    except OSError:
        pass


def main():
    global LEAST
    ap = argparse.ArgumentParser()
    ap.add_argument('what', choices=['cpu', 'page', 'tour'])
    ap.add_argument('seconds', nargs='?', type=float, default=15)
    ap.add_argument('--rounds', type=int, default=1)
    ab = ap.add_mutually_exclusive_group()
    ab.add_argument('--filter', action='store_true')
    ab.add_argument('--style', metavar='CSS')
    ab.add_argument('--cmd', nargs=2, metavar=('OFF', 'ON'))
    ap.add_argument('--camera', action='store_true')
    ap.add_argument('--press', action='store_true', help='simulated stick and trigger (no game running)')
    ap.add_argument('--min', type=float, default=1, help='threads below this %% of a core are left out')
    ap.add_argument('--only', help='tour: %s' % ','.join(TOUR))
    ap.add_argument('--also', metavar='CMD', help='tour: a command beside each part, NAME in it is the part')
    ap.add_argument('--match', default='systemui', help='part of the page\'s URL (default systemui)')
    a = ap.parse_args()
    LEAST = a.min
    secs, rounds = min(a.seconds, 60), max(1, min(a.rounds, 5))
    names = ['as it is', 'filtered' if a.filter else 'styled' if a.style else 'command'] if a.filter or a.style or a.cmd else ['as it is']
    parts = a.only.split(',') if a.only else TOUR
    hard_limit((len(parts) if a.what == 'tour' else 1) * rounds * len(names) * (secs + 20) + 30)
    stop = threading.Event()
    presser = threading.Thread(target=presses, args=(stop,), daemon=True) if a.press else None
    page = None
    try:
        if presser:
            presser.start()
        if a.what == 'cpu':
            before = read_threads()
            time.sleep(secs)
            print_cpu(before, read_threads(), secs)
            return
        page = Page(a.match)
        page.about()
        if a.what == 'tour':
            try:
                tour(page, secs, parts, a.also, [('as it is', a.cmd[0]), ('command', a.cmd[1])] if a.cmd else (('', None),), rounds)
            finally:
                undo(lambda: page.settings(False))
            return
        if a.camera:
            page.camera(True)
        for i in range(rounds):
            for name in turns(names, i):
                note = ''
                if a.cmd:
                    subprocess.run(['sh', '-c', a.cmd[name == 'command']], check=True, timeout=15)
                elif name == 'filtered':
                    note = ' (%d sockets)' % page.filter_on(secs + 10)
                elif name == 'styled':
                    page.style(a.style, secs + 10)
                print('round %d, %s%s:' % (i + 1, name, note))
                pump([page.page, page.browser], 2)
                page.measure(secs)
                page.filter_off()
                if a.style:
                    page.style('', 0)
    finally:
        stop.set()
        steps = [lambda: subprocess.run(['sh', '-c', a.cmd[0]], timeout=15)] if a.cmd else []
        if page:
            steps += [page.filter_off] + ([lambda: page.style('', 0)] if a.style else [])
            steps += [lambda: page.camera(False)] if a.camera else []
        undo(*steps)
        if presser:
            presser.join(1)


if __name__ == '__main__':
    main()
