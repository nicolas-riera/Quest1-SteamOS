#!/usr/bin/python3
"""q1-steamui-patch: undoes two side effects of IN_GAMESCOPE in Steam's web UI (docs/frame-features.md).

The Performance tab of the quick menu, in VR, needs the web UI's IN_GAMESCOPE (src/gamescopeid). IN_GAMESCOPE also
turns on the OverlayStore's "VR on SteamOS" path (sp.js, `get isVROnSteamOS(){return this.m_bVRMode&&IN_GAMESCOPE}`):
one OpenVR dashboard overlay browser per running app (`vroverlay_uid<appid>`), which on the Steam Frame gamescope
composites (steamwebhelper's --prefer-gamescope-composer-vr). Here its textures go to vrcompositor, and closing a
game destroyed them in ways Valve's code never meets on the Frame: steamwebhelper freed a texture holder twice
(guarded in src/memtrim since 2026-12-02), then vrcompositor crashed once in three on a freed resource state.

m_bVRMode is read by that getter only, and is set by OnVRModeChanged, a plain prototype method that a mobx reaction
calls through the instance. Shadowing it on the instance with one that always passes false keeps isVROnSteamOS false
(the overlay goes through SteamClient.Overlay.GetOverlayBrowserInfo, as without IN_GAMESCOPE), and IN_GAMESCOPE stays
true for the quick menu. Injected through Steam's CEF remote debugging (127.0.0.1:8080, enabled by the
.cef-enable-remote-debugging file this unit creates), into SharedJSContext, as Decky Loader does: checked every few
seconds, re-applied when the context reloads. Steam's files are not changed.

The Wi-Fi settings and first-run setup cannot connect to a protected network: for a new profile Steam's Frame UI
sends `band_filter` "no6" ("Limit Connection to Lower Bands": steamui's `ON_FRAME && hasNon6GHzChannel ? 'no6' :
undefined`), and the image's NetworkManager 1.54.2 only accepts the band "a" and "bg" (`802-11-wireless.band:
'no6' is not a valid band` in logs/client_networkmanager.txt), so the daemon rejects the connection and no profile
is saved (docs/rootfs-build.md, 2026-12-21). The Quest 1 has no 6 GHz radio and NM has no 6 GHz band: the patch
wraps `SteamClient.System.Network.Device.Connect` and `SetOptions` in the SharedJSContext and drops that one
protobuf field (the `wireless` submessage's `band_filter` when it is "no6"); the rest of the message is passed
through byte for byte. Steam's files are not changed.

IN_GAMESCOPE also broke the VR keyboard in Steam's own pages (issue #6, 2026-12-05: keys did nothing in the
library's search field; the desktop and SteamVR's other overlays were fine). Each key goes through sp.js's
`I(key)`: when the keyboard dispatches to SteamVR it sends `SteamClient.OpenVR.Keyboard.SendText`, unless
IN_GAMESCOPE is set and the keyboard is open for one of Steam's own windows; then it is `ControllerKeyboardSendText`,
which types with XTest into the X window that has the focus, as gamescope gives it to Steam's window on the Frame.
Here Steam's X display is an Xvfb with no window manager and Steam's VR pages are off-screen browsers: the focus is
None and the keys are dropped (seen with a test window that took the focus: it got them). The second patch wraps
`SteamClient.Input.ControllerKeyboardSendText`: while the VR keyboard is open and dispatches to SteamVR (its status
from `SteamClient.OpenVR.Keyboard.RegisterForStatus`, the same callback Steam's VR store gets), the key goes to
`OpenVR.Keyboard.SendText`, mapped as `I()` maps it without IN_GAMESCOPE; otherwise to the original."""
import base64, json, os, socket, struct, sys, time, urllib.request

PORT = 8080
TARGET = 'SharedJSContext'
PATCH = r'''(() => {
  const state = [];
  const o = window.overlayStore;
  if (!o || typeof o.OnVRModeChanged !== 'function') {
    state.push('wait');
  } else if (o.__q1NoVROverlays) {
    state.push('ok');
  } else {
    const orig = Object.getPrototypeOf(o).OnVRModeChanged;
    o.OnVRModeChanged = function () { return orig.call(this, false); };
    o.__q1NoVROverlays = true;
    o.OnVRModeChanged(false);
    state.push('patched');
  }
  const input = window.SteamClient?.Input, kb = window.SteamClient?.OpenVR?.Keyboard;
  if (!input || typeof input.ControllerKeyboardSendText !== 'function' || typeof kb?.RegisterForStatus !== 'function') {
    state.push('wait');
  } else if (input.__q1VRKeyboard) {
    state.push('ok');
  } else {
    const st = { open: false, dispatch: false };
    kb.RegisterForStatus((bIsOpen, flags, text, appid, bDispatchEventsToSteamVR) => {
      st.open = !!bIsOpen;
      st.dispatch = !!bDispatchEventsToSteamVR;
    });
    // sp.js: what ControllerKeyboardSendText gets for Enter, Backspace and the arrows, and what SendText gets
    const vr = { '\x01': '\n', '\x02': '\b', '\x03': '\x1B[D', '\x04': '\x1B[C', '\x05': '\x1B[A', '\x06': '\x1B[B' };
    const orig = input.ControllerKeyboardSendText;
    input.ControllerKeyboardSendText = function (key) {
      if (st.open && st.dispatch && typeof key === 'string' && key !== '')
        return kb.SendText(vr[key] ?? key);
      return orig.apply(this, arguments);
    };
    input.__q1VRKeyboard = st;
    state.push('patched');
  }
  // The Frame's Wi-Fi UI sends band_filter "no6" in the protobufs of Network.Device.Connect and SetOptions;
  // NetworkManager 1.54.2 refuses that band ('no6' is not a valid band) and the connect fails with no profile
  // saved (docs/rootfs-build.md, 2026-12-21). Drop that one field when it is "no6"; everything else is kept.
  const nd = window.SteamClient?.System?.Network?.Device;
  if (!nd || typeof nd.Connect !== 'function') {
    state.push('wait');
  } else if (nd.__q1NoBandFilter) {
    state.push('ok');
  } else {
    try {
      const u8 = (s) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0));
      const b64 = (u) => btoa(Array.from(u, (c) => String.fromCharCode(c)).join(''));
      const vi = (u, i) => {
        let v = 0, m = 1, b;
        do { b = u[i++]; v += (b & 0x7f) * m; m *= 128; } while (b & 0x80);
        return [v, i];
      };
      const put = (o, v) => {
        while (v > 0x7f) { o.push((v & 0x7f) | 0x80); v = Math.floor(v / 128); }
        o.push(v);
      };
      const read = (u) => {
        const fs = [];
        let i = 0;
        while (i < u.length) {
          const [t, j] = vi(u, i);
          if (!t) throw 0;
          if ((t & 7) === 0) { const [v, k] = vi(u, j); fs.push([t, [v]]); i = k; }
          else if ((t & 7) === 2) { const [n, k] = vi(u, j); if (k + n > u.length) throw 0; fs.push([t, u.subarray(k, k + n)]); i = k + n; }
          else throw 0;
        }
        return fs;
      };
      const write = (fs) => {
        const o = [];
        for (const [t, v] of fs) {
          put(o, t);
          if ((t & 7) === 0) put(o, v[0]); else { put(o, v.length); for (const b of v) o.push(b); }
        }
        return Uint8Array.from(o);
      };
      const isNo6 = (v) => v.length === 3 && v[0] === 0x6e && v[1] === 0x6f && v[2] === 0x36;
      const scrub = (u, outer, inner) => {
        let hit = false;
        const fs = [];
        for (const [t, v] of read(u)) {
          if ((t >> 3) !== outer || (t & 7) !== 2) { fs.push([t, v]); continue; }
          const all = read(v);
          const sub = all.filter(([st, sv]) => !((st >> 3) === inner && (st & 7) === 2 && isNo6(sv)));
          if (sub.length === all.length) { fs.push([t, v]); continue; }
          hit = true;
          if (sub.length) fs.push([t, write(sub)]);
        }
        return hit ? write(fs) : null;
      };
      const wrap = (name, outer, inner) => {
        if (typeof nd[name] !== 'function') return;
        const orig = nd[name];
        nd[name] = function (s) {
          try {
            if (typeof s === 'string' && s) {
              const r = scrub(u8(s), outer, inner);
              if (r) s = b64(r);
            }
          } catch (e) {}
          const a = Array.prototype.slice.call(arguments);
          a[0] = s;
          return orig.apply(this, a);
        };
      };
      wrap('Connect', 7, 1);    // CMsgNetworkDeviceConnect.wireless(7).band_filter(1)
      wrap('SetOptions', 2, 3); // CMsgNetworkDeviceSetOptions.wireless(2).band_filter(3)
      nd.__q1NoBandFilter = true;
      state.push('patched');
    } catch (e) {
      state.push('net-error');
    }
  }
  return state.join(' ');
})()'''


def evaluate(ws_url, expr, timeout=5.0):
    hostport, path = ws_url.split('//', 1)[1].split('/', 1)
    host, port = hostport.split(':')
    s = socket.create_connection((host, int(port)), timeout=timeout)
    try:
        key = base64.b64encode(os.urandom(16)).decode()
        s.sendall(('GET /%s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                   'Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n' % (path, hostport, key)).encode())
        buf = b''
        while b'\r\n\r\n' not in buf:
            d = s.recv(4096)
            if not d:
                raise OSError('closed during handshake')
            buf += d
        if b' 101 ' not in buf.split(b'\r\n', 1)[0]:
            raise OSError('handshake refused')
        buf = buf.split(b'\r\n\r\n', 1)[1]
        data = json.dumps({'id': 1, 'method': 'Runtime.evaluate',
                           'params': {'expression': expr, 'returnByValue': True}}).encode()
        mask = os.urandom(4)
        n = len(data)
        hdr = bytes([0x81]) + (bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack('>H', n))
        s.sendall(hdr + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))

        def need(k):
            nonlocal buf
            while len(buf) < k:
                d = s.recv(65536)
                if not d:
                    raise OSError('closed')
                buf += d
        while True:
            need(2)
            n, o = buf[1] & 0x7f, 2
            if n == 126:
                need(4)
                n, o = struct.unpack('>H', buf[2:4])[0], 4
            elif n == 127:
                need(10)
                n, o = struct.unpack('>Q', buf[2:10])[0], 10
            need(o + n)
            frame, buf = buf[o:o + n], buf[o + n:]
            msg = json.loads(frame)
            if msg.get('id') == 1:
                r = msg.get('result', {})
                if 'exceptionDetails' in r:
                    return 'exception: %s' % r['exceptionDetails'].get('text', '?')
                return r.get('result', {}).get('value')
    finally:
        s.close()


def main():
    last = None
    while True:
        state = 'no Steam UI'
        try:
            targets = json.load(urllib.request.urlopen('http://127.0.0.1:%d/json' % PORT, timeout=3))
            t = next((t for t in targets if t.get('title') == TARGET and t.get('webSocketDebuggerUrl')), None)
            if t:
                state = evaluate(t['webSocketDebuggerUrl'], PATCH)
        except (OSError, ValueError) as e:
            state = 'no Steam UI' if isinstance(e, (ConnectionError, urllib.error.URLError)) else 'error: %s' % e
        if state != last and state != 'ok ok ok':
            print('q1-steamui-patch: %s' % state, flush=True)
        last = state
        time.sleep(1 if state == 'no Steam UI' or 'wait' in str(state) else 5)


if __name__ == '__main__':
    main()
