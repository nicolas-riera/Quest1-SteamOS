# cdplib.py: the pages of Steam's web UI and a small client of Chromium's debugging protocol (127.0.0.1:8080, on the
# headset), for the benches next to it (uibench.py, vrsettings.py, panels.py).
import base64, json, os, socket, struct, sys, time, urllib.request

def pages(port=8080):
    return json.load(urllib.request.urlopen('http://127.0.0.1:%d/json' % port, timeout=10))

class WS:
    on_event = None  # called with each event met while a call waits for its answer

    def __init__(self, url, port=8080, timeout=None):  # 8080: Steam's pages; 9333: SteamVR's (vrsettings.py)
        path = url.split(str(port), 1)[1]
        self.s = socket.create_connection(('127.0.0.1', port), timeout=timeout)
        k = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(f'GET {path} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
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
            if self.on_event and 'method' in r:
                self.on_event(r)

    def ev(self, expr):
        r = self.call('Runtime.evaluate', {'expression': expr, 'returnByValue': True, 'awaitPromise': True})
        return r.get('result', {}).get('value')
