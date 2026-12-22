#!/usr/bin/python3
# dashcycle.py SECONDS [LOG]: test only. Opens the headset's dashboard, interacts with it, closes it, again and again:
# vrdash show; the VR bar's quick settings and streaming popups opened, scrolled and closed over CDP;
# vrdash hide; a pause. Each step is logged with its time. Run on the headset as root.
import base64, json, os, socket, struct, subprocess, sys, time, urllib.request

def pages():
    return json.load(urllib.request.urlopen('http://127.0.0.1:8080/json'))

class WS:
    def __init__(self, url):
        path = url.split('8080', 1)[1]
        self.s = socket.create_connection(('127.0.0.1', 8080), timeout=10)
        k = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(f'GET {path} HTTP/1.1\r\nHost: 127.0.0.1:8080\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                       f'Sec-WebSocket-Key: {k}\r\nSec-WebSocket-Version: 13\r\n\r\n'.encode())
        self.buf = b''
        while b'\r\n\r\n' not in self.buf:
            self._more()
        self.buf = self.buf.split(b'\r\n\r\n', 1)[1]
        self.id = 0

    def _send(self, o):
        d = json.dumps(o).encode(); m = os.urandom(4); n = len(d); h = bytes([0x81])
        h += bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack('>H', n)
        self.s.sendall(h + m + bytes(b ^ m[i % 4] for i, b in enumerate(d)))

    def _more(self):
        b = self.s.recv(65536)
        if not b:
            raise EOFError('closed by CEF')
        self.buf += b

    def _n(self, n):
        while len(self.buf) < n:
            self._more()
        r, self.buf = self.buf[:n], self.buf[n:]
        return r

    def _recv(self):
        h = self._n(2); n = h[1] & 0x7f
        if n == 126: n = struct.unpack('>H', self._n(2))[0]
        elif n == 127: n = struct.unpack('>Q', self._n(8))[0]
        return json.loads(self._n(n))

    def call(self, method, params=None):
        self.id += 1; self._send({'id': self.id, 'method': method, 'params': params or {}})
        while True:
            r = self._recv()
            if r.get('id') == self.id:
                return r

def visible():
    env = dict(os.environ, XDG_RUNTIME_DIR='/run/user/1000', HOME='/home/steamos',
               LD_LIBRARY_PATH='/opt/steamvr/bin/linuxarm64')
    # vrdash hide only reads the state here: ShowDashboard(nullptr) does not close it, and ShowDashboard("") opened it
    # only once (2026-12-16)
    r = subprocess.run(['runuser', '-u', 'steamos', '--', 'timeout', '20', '/usr/local/bin/vrdash', 'hide'],
                       env=env, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    return 'visible: 1' in r.stdout.split('\n')[0]

def vrdash(cmd):
    """Opens (show) or closes (hide) the dashboard with the left controller's system (menu) button, simulated through
    the driver's /tmp/quest1-ctrl-press; returns the state after."""
    for _ in range(2):
        if visible() == (cmd == 'show'):
            break
        subprocess.run(['runuser', '-u', 'steamos', '--', 'sh', '-c',
                        'printf "left connected 2\\nleft system 1 0.2\\n" > /tmp/quest1-ctrl-press'])
        time.sleep(2.5)
    return 'visible' if visible() else 'not visible'

def main():
    end = time.time() + float(sys.argv[1])
    log = open(sys.argv[2] if len(sys.argv) > 2 else '/dev/stdout', 'a')
    def note(s):
        log.write(f'{time.strftime("%T")} {s}\n'); log.flush()
    n = 0
    while time.time() < end:
        n += 1
        note(f'cycle {n}: shown ({vrdash("show")})')
        time.sleep(3)
        try:
            ps = pages()
            bar = WS(next(p for p in ps if 'gamepadui.bar (' in p['title'])['webSocketDebuggerUrl'])
            pop = WS(next(p for p in ps if 'gamepadui.barpopup' in p['title'])['webSocketDebuggerUrl'])
            # the bar's two popup buttons, left of the clock: the first two that are not an app's (80 px wide). Found each
            # time: an icon of the bar that goes shifts them (2026-12-16: 18 min of a soak clicked beside them)
            rects = json.loads(bar.call('Runtime.evaluate', {'returnByValue': True, 'expression':
                "JSON.stringify([...document.querySelectorAll('button,[role=button],.Focusable,[class*=Button]')]"
                ".map(b=>b.getBoundingClientRect()).map(r=>[r.left,r.right]).filter(r=>r[1]-r[0]>20))"})['result']['result']['value'])
            found = sorted({round((a + b) / 2) for a, b in rects if abs(b - a - 80) > 1})[:2]
            for x in reversed(found):
                for t in ('mouseMoved', 'mousePressed', 'mouseReleased'):
                    bar.call('Input.dispatchMouseEvent', {'type': t, 'x': x, 'y': 40, 'button': 'left', 'clickCount': 1})
                time.sleep(1.5)
                for dy in (300, 300, -300, -300):  # scrolled inside the popup, with the pointer over it
                    pop.call('Input.dispatchMouseEvent', {'type': 'mouseWheel', 'x': 200, 'y': 200, 'deltaX': 0, 'deltaY': dy})
                    time.sleep(0.5)
                for t in ('mouseMoved', 'mousePressed', 'mouseReleased'):
                    bar.call('Input.dispatchMouseEvent', {'type': t, 'x': x, 'y': 40, 'button': 'left', 'clickCount': 1})
                time.sleep(1.5)
            note(f'cycle {n}: popups')
        except Exception as e:
            note(f'cycle {n}: CDP error {e!r}')
        note(f'cycle {n}: hidden ({vrdash("hide")})')
        time.sleep(6)

main()
