#!/usr/bin/python3
# e2elat.py [N]: end-to-end latency of Steam's VR main page, from a change of the page over CDP to the browser
# process's upload of a frame that shows it (Steam's glTexSubImage2D of the page into its overlay texture). Needs the
# test probe of tools/headset-dev/e2elat-probe.patch in libquest1_memtrim.so, and Steam restarted after it is
# installed: with /tmp/q1-lat present it logs the colour of the frame's pixel (960, 540) each time it changes to
# /tmp/q1-lat.log ("CLOCK_MONOTONIC-ns rrggbb WxH"). A band across the middle of the page alternates magenta and cyan;
# for each change, the time until the probe saw that colour. Run as root with Steam's debugging port open
# (touch /tmp/q1-webdebug as steamos before Steam starts). The first minute after Steam starts misses samples.
import base64, json, os, socket, struct, subprocess, sys, time, urllib.request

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


N = int(sys.argv[1]) if len(sys.argv) > 1 else 30
ws = WS([p for p in pages() if p.get('title') == 'SteamVR'][0]['webSocketDebuggerUrl'])
subprocess.run(['runuser', '-u', 'steamos', '--', 'touch', '/tmp/q1-lat'])
# 300 CSS pixels high from y 300: row 540 of the frame at device scale 1 and 1.5 alike
ws.ev("""(()=>{let d=document.getElementById('q1lat'); if(!d){d=document.createElement('div'); d.id='q1lat';
 d.style.cssText='position:fixed;left:0;top:300px;width:100%;height:300px;z-index:999999;background:#00ffff';
 document.body.appendChild(d)} return 1})()""")
time.sleep(1.5)
res, sizes = [], set()
cols = [('#ff00ff', 'ff00ff'), ('#00ffff', '00ffff')]
for i in range(N):
    css, want = cols[i % 2]
    try:
        pos = os.path.getsize('/tmp/q1-lat.log')
    except OSError:
        pos = 0
    t0 = time.monotonic_ns()
    ws.ev("document.getElementById('q1lat').style.background='%s'; 1" % css)
    got = None
    while time.monotonic_ns() - t0 < 2e9 and got is None:
        time.sleep(0.003)
        try:
            with open('/tmp/q1-lat.log') as f:
                f.seek(pos)
                for l in f:
                    p = l.split()
                    if len(p) == 3 and int(p[0]) > t0 and p[1] == want:
                        got = int(p[0]); sizes.add(p[2]); break
        except OSError:
            pass
    res.append((got - t0) / 1e6 if got else None)
    time.sleep(0.25 + (i % 3) * 0.05)
ws.ev("(()=>{const d=document.getElementById('q1lat'); if(d) d.remove(); return 1})()")
os.unlink('/tmp/q1-lat')
ok = sorted(r for r in res if r is not None)
if ok:
    print('e2e latency (CDP change -> Steam upload): n=%d missed=%d median %.0f ms, p90 %.0f, min %.0f, max %.0f; frames %s'
          % (len(ok), len(res) - len(ok), ok[len(ok) // 2], ok[int(len(ok) * 0.9)], ok[0], ok[-1], ','.join(sorted(sizes))))
else:
    print('no sample seen (missed %d): is the probe installed and Steam restarted since?' % len(res))
