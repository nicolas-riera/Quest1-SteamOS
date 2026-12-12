#!/usr/bin/python3
# ytbench.py: YouTube in the Flatpak Chromium, measured through its DevTools port (test tool, run as root on the headset).
#   ytbench.py launch URL       Chromium on :1 as steamos, a test profile, DevTools on 127.0.0.1:9222 (systemd unit q1-ytbench)
#   ytbench.py setup            consent refused if asked, 1080p60 picked, playing, muted
#   ytbench.py measure SECS [idle|hover|scroll|both]
#                               dropped/total frames over SECS while the page is left alone, the pointer moves over the
#                               player at 60 Hz (the laser does that), the page scrolls a little down and back, or both
#   ytbench.py consent          every tab: cookie dialog refused, "Still watching?" answered, a paused video played
#   ytbench.py stop             ends the test Chromium (all its processes) and removes its profile
# The test profile lives in the app's data directory (q1bench) and is removed by `stop`.
import base64, json, os, socket, struct, subprocess, sys, time, urllib.request

PORT = 9222
APP = 'org.chromium.Chromium'
PROFILE = '/home/steamos/.var/app/%s/q1bench' % APP


def pages():
    return [p for p in json.load(urllib.request.urlopen('http://127.0.0.1:%d/json' % PORT)) if p.get('type') == 'page']


class Cdp:
    def __init__(self, title='YouTube', page=None):
        if page is None:
            pg = pages()
            page = ([p for p in pg if title in p.get('title', '')] or pg)[0]
        path = page['webSocketDebuggerUrl'].split(str(PORT), 1)[1]
        self.s = socket.create_connection(('127.0.0.1', PORT), timeout=30)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(('GET %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                        'Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n' % (path, PORT, key)).encode())
        self.buf = b''
        while b'\r\n\r\n' not in self.buf:
            self.buf += self._read()
        self.buf = self.buf.split(b'\r\n\r\n', 1)[1]
        self.id = 0

    def _read(self):
        c = self.s.recv(1 << 20)
        if not c:
            raise EOFError('DevTools closed the connection')
        return c

    def _n(self, n):
        while len(self.buf) < n:
            self.buf += self._read()
        r, self.buf = self.buf[:n], self.buf[n:]
        return r

    def _msg(self):
        data = b''
        while True:
            b0, b1 = self._n(2)
            n = b1 & 0x7f
            if n == 126:
                n = struct.unpack('>H', self._n(2))[0]
            elif n == 127:
                n = struct.unpack('>Q', self._n(8))[0]
            data += self._n(n)
            if b0 & 0x80:
                return json.loads(data)

    def call(self, method, **params):
        self.id += 1
        d = json.dumps({'id': self.id, 'method': method, 'params': params}).encode()
        m = os.urandom(4)
        h = bytes([0x81])
        h += bytes([0x80 | len(d)]) if len(d) < 126 else bytes([0x80 | 126]) + struct.pack('>H', len(d))
        self.s.sendall(h + m + bytes(b ^ m[i % 4] for i, b in enumerate(d)))
        while True:
            r = self._msg()
            if r.get('id') == self.id:
                return r.get('result', r.get('error'))

    def js(self, expr):
        r = self.call('Runtime.evaluate', expression=expr, returnByValue=True, awaitPromise=True)
        return r.get('result', {}).get('value', r)


def stop():
    # Flatpak moves the app into a scope of its own: stopping the unit leaves Chromium running (2026-12-05: four
    # instances piled up over a few launches and the headset swapped itself to a standstill). The browser process
    # is the one with our profile on its command line; its children end with it.
    subprocess.run(['systemctl', 'stop', 'q1-ytbench'], stderr=subprocess.DEVNULL)
    for sig in (15, 15, 15, 15, 15, 9):
        pids = []
        for d in os.listdir('/proc'):
            try:
                if d.isdigit() and open('/proc/%s/comm' % d).read().strip() == 'chrome' and                         ('--user-data-dir=' + PROFILE) in open('/proc/%s/cmdline' % d, 'rb').read().decode('utf-8', 'replace'):
                    pids.append(int(d))
            except OSError:
                pass
        if not pids:
            break
        for p in pids:
            try:
                os.kill(p, sig)
            except OSError:
                pass
        time.sleep(2)
    subprocess.run(['rm', '-rf', PROFILE])


def launch(url):
    stop()
    try:
        urllib.request.urlopen('http://127.0.0.1:%d/json' % PORT, timeout=1)
        sys.exit('ytbench: another Chromium holds the DevTools port %d' % PORT)
    except OSError:
        pass
    env = ['HOME=/home/steamos', 'XDG_RUNTIME_DIR=/run/user/1000', 'DISPLAY=:1',
           'DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus']
    cmd = ['systemd-run', '--unit=q1-ytbench', '--uid=steamos', '--gid=steamos', '--collect']
    for e in env:
        cmd += ['-E', e]
    # YTB_FLATPAK: extra `flatpak run` options for an A/B, e.g. --env=QUEST1_VKSHIM_MAX_INFLIGHT=12
    # YTB_ARGS: extra Chromium flags (they come after the flags file's)
    cmd += ['flatpak', 'run'] + os.environ.get('YTB_FLATPAK', '').split() + [APP, '--remote-debugging-port=%d' % PORT, '--user-data-dir=' + PROFILE,
            '--no-first-run', '--autoplay-policy=no-user-gesture-required'] + os.environ.get('YTB_ARGS', '').split() + [url]
    subprocess.run(cmd, check=True)
    for _ in range(60):
        try:
            urllib.request.urlopen('http://127.0.0.1:%d/json' % PORT, timeout=1)
            return
        except OSError:
            time.sleep(1)
    sys.exit('ytbench: no DevTools port after 60 s')


SETUP = r'''(async () => {
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  for (let i = 0; i < 20; i++) {           // the EU consent page or dialog: "Reject all"
    const b = [...document.querySelectorAll('button')].find((b) => /reject all|tout refuser/i.test(b.textContent));
    if (b) { b.click(); await sleep(4000); break; }
    if (document.querySelector('#movie_player')) break;
    await sleep(500);
  }
  let p;
  for (let i = 0; i < 40 && !(p = document.querySelector('#movie_player')); i++) await sleep(500);
  if (!p) return 'no player';
  p.mute && p.mute();
  p.setPlaybackQualityRange && p.setPlaybackQualityRange('hd1080', 'hd1080');
  p.playVideo && p.playVideo();
  await sleep(6000);
  const v = document.querySelector('video');
  return JSON.stringify({w: v.videoWidth, h: v.videoHeight, paused: v.paused, q: p.getPlaybackQuality && p.getPlaybackQuality()});
})()'''

# YouTube's cookie dialog can also open inside the watch page, later: while it is open the player is paused every
# 100 ms (2026-12-05, a whole A/B measured a paused video). Refused before each measure, and the video played again.
CONSENT = r'''(async () => {
  const b = [...document.querySelectorAll('button')].filter((b) => /reject all|tout refuser/i.test(b.textContent));
  b.forEach((x) => x.click());
  if (b.length) await new Promise((r) => setTimeout(r, 2000));
  const p = document.querySelector('#movie_player');
  if (document.querySelector('video').paused && p.playVideo) { p.playVideo(); await new Promise((r) => setTimeout(r, 2000)); }
  return b.length;
})()'''

# Every tab, for tests that open several (2026-12-12: the dialogs paused the videos of the tabs opened after the
# first, and the person in the room had to click them): the cookie dialog, YouTube's "Still watching?" pause dialog,
# then play a watch page's video that is paused.
CONSENT_ALL = r'''(async () => {
  const b = [...document.querySelectorAll('button, tp-yt-paper-button, yt-button-renderer')].filter((b) =>
    /^\s*(reject all|tout refuser|yes|oui)\s*$/i.test(b.textContent) && b.offsetParent);
  b.forEach((x) => x.click());
  if (b.length) await new Promise((r) => setTimeout(r, 1500));
  const p = document.querySelector('#movie_player'), v = document.querySelector('video');
  let played = 0;
  if (location.pathname === '/watch' && v && v.paused && p && p.playVideo) { p.mute && p.mute(); p.playVideo(); played = 1; }
  return b.length + played;
})()'''


def consent_all():
    n = 0
    for pg in pages():
        try:
            c = Cdp(page=pg)
            r = c.js(CONSENT_ALL)
            c.s.close()
            n += r if isinstance(r, int) else 0
        except (OSError, EOFError, ValueError):
            pass
    print(n)


QUALITY = r'''(() => { const v = document.querySelector('video'); const q = v.getVideoPlaybackQuality();
  return JSON.stringify({d: q.droppedVideoFrames, t: q.totalVideoFrames, h: v.videoHeight, paused: v.paused,
    y: window.scrollY}); })()'''


def measure(secs, mode):
    c = Cdp()
    c.js(CONSENT)
    q0 = json.loads(c.js(QUALITY))
    rect = json.loads(c.js("JSON.stringify(document.querySelector('#movie_player').getBoundingClientRect())"))
    cx, cy = rect['x'] + rect['width'] / 2, rect['y'] + rect['height'] / 2
    t0 = time.time()
    n = 0
    while time.time() - t0 < secs:
        t = time.time() - t0
        if mode in ('hover', 'both'):  # the pointer sweeps the player, as the laser does
            x = cx + rect['width'] * 0.35 * ((t * 0.5) % 2 - 1)
            c.call('Input.dispatchMouseEvent', type='mouseMoved', x=x, y=cy)
        if mode in ('scroll', 'both') and n % 20 == 0:  # a little down, then back
            dy = 120 if (n // 20) % 2 == 0 else -120
            c.call('Input.dispatchMouseEvent', type='mouseWheel', x=cx, y=cy + rect['height'] * 0.6, deltaX=0, deltaY=dy)
        n += 1
        time.sleep(max(0.0, t0 + n / 60 - time.time()))
    q1 = json.loads(c.js(QUALITY))
    d, tot = q1['d'] - q0['d'], q1['t'] - q0['t']
    print(json.dumps({'mode': mode, 'secs': secs, 'dropped': d, 'total': tot,
                      'pct': round(100 * d / max(1, tot), 1), 'height': q1['h'], 'paused': q1['paused']}))


def main():
    a = sys.argv[1:]
    if not a:
        sys.exit(__doc__ or 'usage: see the header')
    if a[0] == 'launch':
        launch(a[1])
    elif a[0] == 'setup':
        print(Cdp().js(SETUP))
    elif a[0] == 'measure':
        measure(float(a[1]), a[2] if len(a) > 2 else 'idle')
    elif a[0] == 'consent':
        consent_all()
    elif a[0] == 'stop':
        stop()
    else:
        sys.exit('ytbench: unknown command ' + a[0])


main()
