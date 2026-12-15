#!/usr/bin/python3
# popuplat.py X [ROUNDS] [CLOSE_X]: clicks the button at CSS x=X of Steam's VR bar (its centre row) over CDP, then
# reports, per click, when each Steam VR window's DOM first and last changed (ms after the click; settled: no change
# anywhere for 1.5 s; popup drawn: two animation frames after the popup's last change), and the CPU run / run-queue
# wait of Steam's UI renderer main thread and its compositor thread (schedstat). With the overlay upload probe
# (upload-probe-memtrim.patch, /tmp/q1-upl), also when the popup's frames reached its overlay texture.
# The bar's popups (quick settings, streaming...) are windows of SharedJSContext, so this is the time to open one.
# A second click on the same button (or at CLOSE_X) closes it; ROUNDS open/close pairs (default 4).
# Needs Steam's CEF remote debugging (127.0.0.1:8080). Run on the headset as root.
import base64, json, os, socket, struct, sys, time, urllib.request

def pages():
    return json.load(urllib.request.urlopen('http://127.0.0.1:8080/json'))

class WS:
    def __init__(self, url):
        path = url.split('8080', 1)[1]
        self.s = socket.create_connection(('127.0.0.1', 8080))
        k = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(f'GET {path} HTTP/1.1\r\nHost: 127.0.0.1:8080\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                       f'Sec-WebSocket-Key: {k}\r\nSec-WebSocket-Version: 13\r\n\r\n'.encode())
        self.buf = b''
        while b'\r\n\r\n' not in self.buf:
            self.buf += self.s.recv(4096)
        self.buf = self.buf.split(b'\r\n\r\n', 1)[1]
        self.id = 0

    def _send(self, o):
        d = json.dumps(o).encode(); m = os.urandom(4); n = len(d); h = bytes([0x81])
        h += bytes([0x80 | n]) if n < 126 else (bytes([0x80 | 126]) + struct.pack('>H', n) if n < 65536 else
                                                 bytes([0x80 | 127]) + struct.pack('>Q', n))
        self.s.sendall(h + m + bytes(b ^ m[i % 4] for i, b in enumerate(d)))

    def _n(self, n):
        while len(self.buf) < n:
            c = self.s.recv(1 << 20)
            if not c:
                raise EOFError
            self.buf += c
        r, self.buf = self.buf[:n], self.buf[n:]
        return r

    def _recv(self):
        data = b''
        while True:
            b0, b1 = self._n(2); n = b1 & 0x7f
            if n == 126: n = struct.unpack('>H', self._n(2))[0]
            elif n == 127: n = struct.unpack('>Q', self._n(8))[0]
            data += self._n(n)
            if b0 & 0x80:
                return json.loads(data)

    def call(self, method, params=None):
        self.id += 1
        self._send({'id': self.id, 'method': method, 'params': params or {}})
        while True:
            r = self._recv()
            if r.get('id') == self.id:
                return r.get('result', {})

    def ev(self, expr):
        r = self.call('Runtime.evaluate', {'expression': expr, 'returnByValue': True, 'awaitPromise': True})
        return r.get('result', {}).get('value')

OBS = r'''(() => { const now = () => performance.timeOrigin + performance.now();
  if (!window.__q1lat2) { window.__q1lat2 = {t: [], p: []};
    // each change, and the frame after it: two animation frames later the change has been drawn by the renderer
    new MutationObserver(m => { window.__q1lat2.t.push(now());
      requestAnimationFrame(() => requestAnimationFrame(() => window.__q1lat2.p.push(now()))); })
      .observe(document, {subtree: true, childList: true, attributes: true, characterData: true}); }
  window.__q1lat2.t = []; window.__q1lat2.p = []; return now(); })()'''
GET = 'JSON.stringify(window.__q1lat2 ? window.__q1lat2.t : [])'
GETP = 'JSON.stringify(window.__q1lat2 ? window.__q1lat2.p : [])'

def renderer_pid():
    # Steam's UI renderer: the steamwebhelper renderer (it has a Compositor thread) with the most resident memory
    # (it hosts every VR window)
    best = (0, None)
    for p in os.listdir('/proc'):
        if not p.isdigit():
            continue
        try:
            cmd = open(f'/proc/{p}/cmdline', 'rb').read().split(b'\0')
            if not cmd[0].endswith(b'steamwebhelper') or b'--type=gpu-process' in cmd:
                continue
            # renderers are forked by the zygote (their command line is the zygote's): they have a Compositor thread
            if not any(open(f'/proc/{p}/task/{t}/comm').read().strip() == 'Compositor'
                       for t in os.listdir(f'/proc/{p}/task')):
                continue
            rss = int(open(f'/proc/{p}/statm').read().split()[1])
            best = max(best, (rss, int(p)))
        except OSError:
            pass
    return best[1]

def sched(pid, tid=None):
    a = open(f'/proc/{pid}/task/{tid or pid}/schedstat').read().split()
    return int(a[0]) / 1e6, int(a[1]) / 1e6

def thread(pid, name):
    for t in os.listdir(f'/proc/{pid}/task'):
        if open(f'/proc/{pid}/task/{t}/comm').read().strip() == name:
            return t

def main():
    x = float(sys.argv[1]); rounds = int(sys.argv[2]) if len(sys.argv) > 2 else 4
    cx = float(sys.argv[3]) if len(sys.argv) > 3 else x
    ps = [p for p in pages() if p['title'].startswith('SteamVR') and 'tooltip' not in p['title']]
    bar = next(p for p in ps if 'gamepadui.bar (' in p['title'])
    conns = {p['title'].replace('SteamVR - valve.steam.gamepadui.', '').split(' (')[0]: WS(p['webSocketDebuggerUrl'])
             for p in ps}
    wb = WS(bar['webSocketDebuggerUrl'])
    rp = renderer_pid()
    conns_px = {}
    for name, c in conns.items():
        if name.startswith('barpopup'):
            conns_px['w'] = round(c.ev('innerWidth * devicePixelRatio'))
    ct = thread(rp, 'Compositor')

    def click(cx_):
        for t in ('mouseMoved', 'mousePressed', 'mouseReleased'):
            wb.call('Input.dispatchMouseEvent', {'type': t, 'x': cx_, 'y': 40, 'button': 'left', 'clickCount': 1})

    def one(cx_, label):
        for c in conns.values():
            c.ev(OBS)
        r0, w0 = sched(rp); c0, cw0 = sched(rp, ct)
        t0 = time.time() * 1000
        click(cx_)
        # settled: no DOM change anywhere for 1.5 s (max 8 s)
        last = t0
        while time.time() * 1000 - last < 1500 and time.time() * 1000 - t0 < 8000:
            time.sleep(0.25)
            for c in conns.values():
                ts = json.loads(c.ev(GET) or '[]')
                if ts:
                    last = max(last, max(ts))
        r1, w1 = sched(rp); c1, cw1 = sched(rp, ct)
        out = []; pop = ''
        # with the overlay upload probe (upload-probe-memtrim.patch): the popup's uploads into its overlay texture
        try:
            ups = [l.split() for l in open('/tmp/q1upl.log')]
            pw = conns_px.get('w')
            ups = [float(u[0]) - t0 for u in ups if float(u[0]) > t0 and pw and int(u[3]) == pw]
            if ups:
                pop += f'overlay {min(ups):.0f}-{max(ups):.0f} ms ({len(ups)}), '
        except (OSError, ValueError, IndexError):
            pass
        for name, c in conns.items():
            ts = json.loads(c.ev(GET) or '[]')
            if ts:
                out.append(f'{name}:{min(ts) - t0:.0f}-{max(ts) - t0:.0f}({len(ts)})')
            if name.startswith('barpopup'):
                pt = json.loads(c.ev(GETP) or '[]')
                if pt:
                    pop = f'popup drawn {max(pt) - t0:.0f} ms, ' + pop
        print(f'{label}: {pop}settled {last - t0:.0f} ms, main thread run {r1 - r0:.0f} wait {w1 - w0:.0f} ms, '
              f'compositor run {c1 - c0:.0f} wait {cw1 - cw0:.0f} ms | '
              + ' '.join(out), flush=True)

    for i in range(rounds):
        one(x, f'open {i}')
        time.sleep(1)
        one(cx, f'close {i}')
        time.sleep(1)

main()
