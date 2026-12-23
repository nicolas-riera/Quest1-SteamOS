#!/usr/bin/python3
# vrsettings.py cpu [SECONDS]                     what SteamVR's web UI costs, from /proc (no restart, no debug port)
# vrsettings.py page [SECONDS] [--rounds N]       the same, and what its page does (frames painted, their time, the
#                                                 messages it gets, input to paint), over Chromium's debugging port
# vrsettings.py page [SECONDS] --filter           A/B: as it is, then with vrfilter.js on the page's sockets, N times
#
# Runs on the headset, as root, next to cdplib.py and vrfilter.js. Measures what is on screen: open the page to measure
# first (Test Controller, the camera test, a plain settings page) and do the same thing on it in both halves of an A/B
# (--press gives it a repeatable input through the driver's simulated presses).
# `page` needs vrwebhelper's debugging port: as user steamos `touch /tmp/q1-webdebug`, then a new dashboard
# (`quest1-frame restart`); afterwards remove the file and restart again. It changes nothing else, writes nothing to
# disk (the trace holds page URLs) and takes the filter off again when it ends, or 10 s after its time limit.
# docs/performance.md, 2026-12-23.
import argparse, json, os, select, signal, sys, threading, time, urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cdplib  # noqa: E402

PORT = 9333
PRESS = '/tmp/quest1-ctrl-press'


# ---- /proc: CPU and the wait for a CPU, per role -------------------------------------------------------------------

def role(comm, threads):
    """What a vrwebhelper process is, by its threads' names (the zygote's children keep its command line)."""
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
            if comm not in ('vrwebhelper', 'vrserver', 'vrcompositor', 'monado-service', 'q1-ptprovider'):
                continue
            tids = os.listdir('/proc/%s/task' % p)
            names = {t: open('/proc/%s/task/%s/comm' % (p, t)).read().strip() for t in tids}
        except OSError:
            continue
        r = role(comm, set(names.values()))
        for t in tids:
            try:
                run, wait = open('/proc/%s/task/%s/schedstat' % (p, t)).read().split()[:2]
            except (OSError, ValueError):
                continue
            out[t] = (r, p if t == p else names[t], int(run), int(wait))
    return out


def cpu_table(before, after, secs):
    """[(role, thread, % of a core, % of the time waiting for a CPU)], busiest first; threads of 1 % and up."""
    rows = {}
    for t, (r, name, run, wait) in after.items():
        if t not in before:
            continue
        name = 'main' if name.isdigit() else name
        a = rows.setdefault((r, name), [0, 0])
        a[0] += run - before[t][2]
        a[1] += wait - before[t][3]
    out = [(r, n, run / secs / 1e7, wait / secs / 1e7) for (r, n), (run, wait) in rows.items()]
    return sorted([x for x in out if x[2] >= 1 or x[3] >= 1], key=lambda x: -x[2])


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
        if not e.get('name', '').endswith(name):  # CefRenderWidgetHostViewOSR::OnPaint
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
        self.browser = cdplib.WS(version['webSocketDebuggerUrl'], PORT)
        pages = json.load(urllib.request.urlopen('http://127.0.0.1:%d/json' % PORT, timeout=5))
        found = [p for p in pages if p.get('type') == 'page' and match in p.get('url', '')]
        if not found:
            sys.exit('no page "%s": %s' % (match, ', '.join(sorted(p.get('title', '?') for p in pages))))
        self.page = cdplib.WS(found[0]['webSocketDebuggerUrl'], PORT)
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
            self.trace.extend(e for e in m['params']['value'] if e.get('name', '').endswith('OnPaint'))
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

    def measure(self, secs):
        self.frames, self.trace, self.traced = [], [], False
        before, m0 = read_threads(), self.metrics()
        self.browser.call('Tracing.start', {'traceConfig': {'includedCategories': ['cef'],
                                                           'recordMode': 'recordAsMuchAsPossible'}})
        t0 = time.monotonic()
        pump([self.page, self.browser], secs)
        took = time.monotonic() - t0
        after, m1 = read_threads(), self.metrics()
        self.browser.call('Tracing.end')
        end = time.monotonic() + 15
        while not self.traced and time.monotonic() < end:
            pump([self.page, self.browser], 0.2)
        paints = durations(self.trace, 'OnPaint')
        messages, values, same = component_stats(self.frames)
        print('  frames painted %.1f/s, OnPaint %s ms (median), %s (p90)' % (
            len(paints) / took, percentile([d for _, d in paints], 0.5), percentile([d for _, d in paints], 0.9)))
        print('  component messages %.0f/s, values %.0f/s, %.0f%% of them unchanged' % (
            messages / took, values / took, 100.0 * same / values if values else 0))
        lat = latencies([t for t, _ in self.frames], paints)
        if lat:
            print('  message to painted: median %.0f ms, p90 %.0f ms' % (percentile(lat, 0.5), percentile(lat, 0.9)))
        for k in ('TaskDuration', 'ScriptDuration', 'LayoutDuration', 'RecalcStyleDuration'):
            print('  renderer %s: %.0f ms/s' % (k, 1e3 * (m1.get(k, 0) - m0.get(k, 0)) / took))
        print('  layouts %.0f/s' % ((m1.get('LayoutCount', 0) - m0.get('LayoutCount', 0)) / took))
        print_cpu(before, after, took)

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


def print_cpu(before, after, secs):
    for r, name, cpu, wait in cpu_table(before, after, secs):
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
    ap = argparse.ArgumentParser()
    ap.add_argument('what', choices=['cpu', 'page'])
    ap.add_argument('seconds', nargs='?', type=float, default=15)
    ap.add_argument('--rounds', type=int, default=1)
    ap.add_argument('--filter', action='store_true')
    ap.add_argument('--press', action='store_true', help='simulated stick and trigger (no game running)')
    ap.add_argument('--match', default='systemui', help='part of the page\'s URL (default systemui)')
    a = ap.parse_args()
    secs, rounds = min(a.seconds, 60), max(1, min(a.rounds, 5))
    limit = rounds * (2 if a.filter else 1) * (secs + 20) + 20
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))  # so that `finally` runs under `timeout`
    signal.signal(signal.SIGALRM, lambda *_: sys.exit('time limit'))
    signal.alarm(int(limit))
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
        for i in range(rounds):
            # the order turns from round to round
            for filtered in ([False, True] if i % 2 == 0 else [True, False]) if a.filter else [False]:
                if filtered:
                    n = page.filter_on(secs + 10)
                    print('round %d, filtered (%d sockets):' % (i + 1, n))
                else:
                    print('round %d, as it is:' % (i + 1))
                pump([page.page, page.browser], 2)
                page.measure(secs)
                page.filter_off()
    finally:
        if page:
            page.filter_off()
        stop.set()
        if presser:
            presser.join(1)


if __name__ == '__main__':
    main()
