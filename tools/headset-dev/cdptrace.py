#!/usr/bin/python3
# cdptrace.py SECONDS OUT [CATEGORIES]: Chromium trace of all of Steam's CEF processes (browser, GPU process,
# renderers) through CDP's browser target, written to OUT as JSON events. Keep OUT on the headset: it holds page URLs.
# cdptrace.py sum OUT [T0ms T1ms]: per thread, how busy it was and its heaviest events; async/instant event rates;
# with T0/T1, the top-level events of the busiest threads in that window (ms from the trace's start).
# Needs Steam's remote debugging port (touch /tmp/q1-webdebug as steamos before Steam starts). docs/performance.md,
# 2026-12-03 morning, for what it showed.
import base64, json, os, socket, struct, sys, time, urllib.request

CATS = 'toplevel,viz,gpu,cc,benchmark,cef,gpu.capture,disabled-by-default-video_and_image_capture,media,ipc'


class WS:  # minimal WebSocket client for CEF's remote debugging port
    def __init__(self, url):
        self.s = socket.create_connection(('127.0.0.1', 8080))
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(('GET %s HTTP/1.1\r\nHost: 127.0.0.1:8080\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                        'Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n' % (url.split('8080', 1)[1], key)).encode())
        self.buf = b''
        while b'\r\n\r\n' not in self.buf:
            self.buf += self.s.recv(4096)
        self.buf = self.buf.split(b'\r\n\r\n', 1)[1]
        self.mid = 0

    def send(self, o):
        d = json.dumps(o).encode(); m = os.urandom(4); n = len(d); h = bytes([0x81])
        if n < 126: h += bytes([0x80 | n])
        elif n < 65536: h += bytes([0x80 | 126]) + struct.pack('>H', n)
        else: h += bytes([0x80 | 127]) + struct.pack('>Q', n)
        self.s.sendall(h + m + bytes(b ^ m[i % 4] for i, b in enumerate(d)))

    def recvn(self, n):
        while len(self.buf) < n:
            c = self.s.recv(1 << 20)
            if not c: raise EOFError
            self.buf += c
        r, self.buf = self.buf[:n], self.buf[n:]
        return r

    def recv(self):
        data = b''
        while True:
            b0, b1 = self.recvn(2); n = b1 & 0x7f
            if n == 126: n = struct.unpack('>H', self.recvn(2))[0]
            elif n == 127: n = struct.unpack('>Q', self.recvn(8))[0]
            data += self.recvn(n)
            if b0 & 0x80: return json.loads(data)


def record(secs, out, cats):
    v = json.load(urllib.request.urlopen('http://127.0.0.1:8080/json/version'))
    ws = WS(v['webSocketDebuggerUrl'])
    ws.mid += 1
    ws.send({'id': ws.mid, 'method': 'Tracing.start', 'params': {'traceConfig': {
        'includedCategories': cats.split(','), 'recordMode': 'recordAsMuchAsPossible'}}})
    while ws.recv().get('id') != ws.mid:
        pass
    time.sleep(secs)
    ws.mid += 1
    ws.send({'id': ws.mid, 'method': 'Tracing.end'})
    ev = []
    t0 = time.time()
    while time.time() - t0 < 60:
        r = ws.recv()
        m = r.get('method')
        if m == 'Tracing.dataCollected':
            ev += r['params']['value']
        elif m == 'Tracing.tracingComplete':
            break
    json.dump(ev, open(out, 'w'))
    print('%d events' % len(ev))


def summary(path, a=None, b=None):
    ev = json.load(open(path))
    pn, tn = {}, {}
    for e in ev:
        if e.get('ph') == 'M':
            if e['name'] == 'process_name':
                pn[e['pid']] = e['args'].get('name', '')
            elif e['name'] == 'thread_name':
                tn[(e['pid'], e['tid'])] = e['args'].get('name', '')
    xs = [e for e in ev if e.get('ph') == 'X' and 'dur' in e]
    if not xs:
        print('no X events'); return
    tmin = min(e['ts'] for e in xs)
    tmax = max(e['ts'] + e['dur'] for e in xs)
    span = (tmax - tmin) / 1e6
    print('span %.2f s, %d complete events' % (span, len(xs)))
    by = {}
    for e in xs:
        by.setdefault((e['pid'], e['tid']), []).append(e)
    rows = []
    for k, l in by.items():
        l.sort(key=lambda e: (e['ts'], -e['dur']))
        top, end = [], -1
        for e in l:  # top-level events of the thread
            if e['ts'] >= end:
                top.append(e); end = e['ts'] + e['dur']
        busy = sum(e['dur'] for e in top)
        names = {}
        for e in l:
            n = names.setdefault(e['name'], [0, 0]); n[0] += e['dur']; n[1] += 1
        rows.append((busy, k, names))
    rows.sort(key=lambda r: -r[0])
    for busy, k, names in rows[:14]:
        print('\n%-22s %-22s busy %.0f %% (%d ms/s)' % (str(pn.get(k[0], k[0]))[:22], str(tn.get(k, k[1]))[:22],
              100 * busy / 1e6 / span, busy / 1e3 / span))
        for n, (d, c) in sorted(names.items(), key=lambda x: -x[1][0])[:10]:
            print('   %8.1f ms/s %6.1f/s %7.2f ms avg  %s' % (d / 1e3 / span, c / span, d / 1e3 / c, n[:90]))
    # async / instant events worth counting
    cnt = {}
    for e in ev:
        if e.get('ph') in ('b', 'e', 'S', 'F', 'n', 'i', 'I'):
            cnt[(e.get('ph'), e['name'])] = cnt.get((e.get('ph'), e['name']), 0) + 1
    print('\nasync/instant events per second:')
    for (ph, n), c in sorted(cnt.items(), key=lambda x: -x[1])[:30]:
        print('   %6.1f/s %s %s' % (c / span, ph, n[:90]))
    if a is not None:  # timeline window in ms from the start, top-level events of the busiest threads
        print('\ntimeline %s-%s ms' % (a, b))
        keep = [r[1] for r in rows[:8]]
        for e in sorted(xs, key=lambda e: e['ts']):
            t = (e['ts'] - tmin) / 1e3
            if a <= t <= b and (e['pid'], e['tid']) in keep and e['dur'] >= 300:
                print('%8.1f +%6.1f  %-12s %-16s %s' % (t, e['dur'] / 1e3, pn.get(e['pid'], '')[:12],
                      tn.get((e['pid'], e['tid']), '')[:16], e['name'][:80]))


if __name__ == '__main__':
    if sys.argv[1] == 'sum':
        summary(sys.argv[2], *(float(x) for x in sys.argv[3:5])) if len(sys.argv) > 4 else summary(sys.argv[2])
    else:
        record(float(sys.argv[1]), sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else CATS)
