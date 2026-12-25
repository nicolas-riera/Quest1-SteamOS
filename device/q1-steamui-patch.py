#!/usr/bin/python3
"""q1-steamui-patch: small fixes in Steam's web UI, two of them for side effects of IN_GAMESCOPE (docs/frame-features.md).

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

The USB link to the PC (usb0, 192.168.77.1, no Internet) was in Steam's network list as "Wired connection 1",
connected, so the first-run setup went past its network step without a network (issue #137, 2026-12-22). It is not
NetworkManager's doing: usb0 is unmanaged there and has no profile, and Steam lists it all the same. Steam's store
leaves out of its list, and of "connected to a network", every device whose `isLoopback` is true (an address in
127.0.0.0/8): the patch makes that getter true for our link's own address too. Any other wired device stays listed.

The quick menu's Performance tab has a "Motion Smoothing" switch that does nothing here: SteamVR's motion smoothing is
not ported to this headset (issue #59). The tab shows it when SteamVR's `hmd_settings` message has the field
`motion_smoothing_value`, and SteamVR always fills it, whatever `steamvr/motionSmoothing` says. The patch takes the
field out as Steam reads the message (its class is in `window.VRPathProperties`), so the switch is not drawn.

IN_GAMESCOPE also broke the VR keyboard in Steam's own pages (issue #6, 2026-12-05: keys did nothing in the
library's search field; the desktop and SteamVR's other overlays were fine). Each key goes through sp.js's
`I(key)`: when the keyboard dispatches to SteamVR it sends `SteamClient.OpenVR.Keyboard.SendText`, unless
IN_GAMESCOPE is set and the keyboard is open for one of Steam's own windows; then it is `ControllerKeyboardSendText`,
which types with XTest into the X window that has the focus, as gamescope gives it to Steam's window on the Frame.
Here Steam's X display is an Xvfb with no window manager and Steam's VR pages are off-screen browsers: the focus is
None and the keys are dropped (seen with a test window that took the focus: it got them). The second patch wraps
`SteamClient.Input.ControllerKeyboardSendText`: while the VR keyboard is open and dispatches to SteamVR (its status
from `SteamClient.OpenVR.Keyboard.RegisterForStatus`, the same callback Steam's VR store gets), the key goes to
`OpenVR.Keyboard.SendText`, mapped as `I()` maps it without IN_GAMESCOPE; otherwise to the original.

Not a side effect, but speed (issue #47): Steam's hook for a VR device's property (battery, charging, name...; one of them
for each icon of the VR bar) takes a new callback at every render, so every render of the bar gave back all its native
listeners and asked for them again through the Steam client: 23 ms of a click for the giving back alone, on the renderer's
main thread (docs/performance.md, 2026-12-21). The patch wraps `SteamClient.OpenVR.DeviceProperties.
RegisterForDevicePropertyChange`: one native listener for a device's property serves every callback, and stays while the
callbacks come and go. 2 s after the last of these, one at a time, a listener nobody has any more is given back and the
others are asked for anew, as each render did: what a SteamVR restart does to an old listener is not known. The values
themselves are read as before."""
import base64, functools, glob, json, os, socket, struct, sys, time, urllib.request

PORT = 8080
TARGET = 'SharedJSContext'
# Steam draws the dashboard's page at 1920x1080, 1280x720 CSS pixels at a scale of 1.5. On the dashboard that is 2 texels for each pixel of the
# panels, and the page costs the GPU by its texels. With this file the page's window is opened as Steam opens its remote video's, without the
# scale (EBrowserCreationFlags.DisableDPIScale): 1280x720 texels, 1.4 a pixel, the same layout. Off without the file, until somebody who
# wears the headset has judged the text (issue #47, docs/performance.md, 2026-12-25). It counts when SteamVR starts, as the window opens.
ONE_TO_ONE = os.path.expanduser('~/.config/quest1/steam-page-one-to-one')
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
  // One native listener for a device's property, whatever the callbacks that come and go at each render (issue #47)
  const dp = window.SteamClient?.OpenVR?.DeviceProperties, REG = 'RegisterForDevicePropertyChange';
  if (!window.SteamClient?.OpenVR) {
    state.push('wait');
  } else if (typeof dp?.[REG] !== 'function') {
    state.push('no-device-properties');
  } else if (dp.__q1Listeners) {
    state.push('ok');
  } else {
    const orig = dp[REG], all = new Map(), touched = new Set();
    let timer = 0;
    const native = (l) => orig.call(dp, l.device, l.prop, function () {
      for (const c of [...l.callbacks]) {
        try { if (l.callbacks.has(c)) c.fn.apply(this, arguments); } catch (e) { console.error(e); }
      }
    });
    const upkeep = () => {
      const [key] = touched, l = all.get(key);
      touched.delete(key);
      timer = touched.size ? setTimeout(upkeep, 0) : 0;  // one a task: a click in between goes first
      const old = l.handle;
      if (l.callbacks.size) l.handle = native(l);
      else all.delete(key);
      old.unregister();
    };
    const touch = (key) => {
      touched.add(key);
      clearTimeout(timer);
      timer = setTimeout(upkeep, 2000);
    };
    const wrapped = function (device, prop, fn, ...more) {
      if (Object(device) === device || Object(prop) === prop || typeof fn !== 'function' || more.length)
        return orig.apply(this, arguments);
      const key = prop + ' ' + device, c = { fn };
      let l = all.get(key);
      if (!l) {
        l = { device, prop, callbacks: new Set(), handle: null };
        l.handle = native(l);
        if (typeof l.handle?.unregister !== 'function') return l.handle;  // not what Steam's hook expects either
        all.set(key, l);
      }
      l.callbacks.add(c);
      touch(key);
      return { unregister() { if (l.callbacks.delete(c)) touch(key); } };
    };
    wrapped.orig = orig;  // to compare both on one boot: docs/performance.md, 2026-12-23
    dp[REG] = wrapped;
    if (dp[REG] === wrapped) {
      dp.__q1Listeners = all;
      state.push('patched');
    } else {
      state.push('no-device-properties');
    }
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
      const vo = (v) => {
        const o = [];
        while (v > 0x7f) { o.push((v & 0x7f) | 0x80); v = Math.floor(v / 128); }
        return [...o, v];
      };
      // [tag, payload of a length-delimited field, the field's own bytes]: what is kept is copied, never encoded again
      const read = (u) => {
        const fs = [];
        let i = 0;
        while (i < u.length) {
          const [t, j] = vi(u, i);
          let k = j, p = null;
          if ((t & 7) === 0) k = vi(u, j)[1];
          else if ((t & 7) === 2) { const [n, q] = vi(u, j); k = q + n; p = u.subarray(q, k); }
          else throw 0;
          if (!t || k > u.length) throw 0;
          fs.push([t, p, u.subarray(i, k)]);
          i = k;
        }
        return fs;
      };
      const join = (fs) => Uint8Array.from(fs.flatMap((f) => Array.from(f[2])));
      const isNo6 = (v) => v.length === 3 && v[0] === 0x6e && v[1] === 0x6f && v[2] === 0x36;
      const scrub = (u, outer, inner) => {
        let hit = false;
        const fs = [];
        for (const f of read(u)) {
          if (f[0] !== (outer << 3 | 2)) { fs.push(f); continue; }
          const all = read(f[1]);
          const sub = all.filter((g) => !(g[0] === (inner << 3 | 2) && isNo6(g[1])));
          if (sub.length === all.length) { fs.push(f); continue; }
          hit = true;
          const p = join(sub);
          if (p.length) fs.push([f[0], p, Uint8Array.from([...vo(f[0]), ...vo(p.length), ...p])]);
        }
        return hit ? join(fs) : null;
      };
      const wrap = (name, arg, outer, inner) => {
        const orig = nd[name];
        if (typeof orig !== 'function') return;
        nd[name] = function (...a) {
          try {
            const r = typeof a[arg] === 'string' && scrub(u8(a[arg]), outer, inner);
            if (r) a[arg] = b64(r);
          } catch (e) {}
          return orig.apply(this, a);
        };
      };
      // Connect(message): CMsgNetworkDeviceConnect.wireless(7).band_filter(1)
      // SetOptions(device id, message): CMsgNetworkDeviceSetOptions.wireless(2).band_filter(3)
      wrap('Connect', 0, 7, 1);
      wrap('SetOptions', 1, 2, 3);
      nd.__q1NoBandFilter = true;
      state.push('patched');
    } catch (e) {
      state.push('net-error');
    }
  }
  // The USB link to the PC is not a network (issue #137): for Steam's list and its "connected" it is a loopback, as lo.
  // The entries' class is not exported: it is reached through an entry (lo is always one).
  const net = window.SystemNetworkStore, aps = net?.m_mapNetworkAccessPoints;
  const entry = aps && Array.from(aps.values())[0];
  if (!entry) {
    state.push('wait');
  } else {
    const proto = Object.getPrototypeOf(entry);
    const get = Object.getOwnPropertyDescriptor(proto, 'isLoopback')?.get;
    if (proto.__q1UsbLink) {
      state.push('ok');
    } else if (!get || !('IPv4Addresses' in proto)) {
      state.push('usb-error');
    } else {
      const usb = (a) => a.IPv4Addresses.some((e) => e.ip >>> 0 === 0xc0a84d01);  // 192.168.77.1, holo-wifi.sh
      Object.defineProperty(proto, 'isLoopback', {
        configurable: true,
        get() { return get.call(this) || usb(this); },
      });
      proto.__q1UsbLink = true;
      // what Steam worked out before the patch: the pages that show the list, and "connected"
      for (const a of aps.values()) if (usb(a)) a.m_DeviceInfo = { ...a.m_DeviceInfo };
      if (typeof net.IsAnyDeviceConnected === 'function') net.m_bIsConnectedToANetwork = net.IsAnyDeviceConnected();
      state.push('patched');
    }
  }
  // The dashboard's page without its scale of 1.5 (ONE_TO_ONE): its window is opened with the flag that says so
  const flags = {on: false /* ONE_TO_ONE */};
  if (typeof window.open !== 'function') {
    state.push('no-open');
  } else if (window.open.__q1VRScale) {
    window.open.__q1VRScale.on = flags.on;
    state.push('ok');
  } else {
    const orig = window.open, NO_SCALE = 8388608;  // EBrowserCreationFlags' DisableDPIScale
    const wrapped = function (url, ...more) {
      try {
        if (flags.on && typeof url === 'string' && /[?&]vrOverlayKey=valve\.steam\.gamepadui\.main(&|$)/.test(url))
          url = url.replace(/([?&]createflags=)(\d+)/, (m, name, v) => name + (v | NO_SCALE));
      } catch (e) {}
      return orig.call(this, url, ...more);
    };
    wrapped.__q1VRScale = flags;
    window.open = wrapped;
    state.push('patched');
  }
  // Motion smoothing is not ported: without its value the quick menu does not draw the switch (issue #59)
  const props = window.VRPathProperties;
  const hmd = props?.find((p) => typeof p.toObject === 'function' && p.M?.()?.fields?.motion_smoothing_value);
  if (!props?.length) {
    state.push('wait');
  } else if (!hmd) {
    state.push('no-motion-smoothing');
  } else if (hmd.__q1NoMotionSmoothing) {
    state.push('ok');
  } else {
    const orig = hmd.toObject;
    hmd.toObject = function () {
      const o = orig.apply(this, arguments);
      if (o) delete o.motion_smoothing_value;
      return o;
    };
    hmd.__q1NoMotionSmoothing = true;
    state.push('patched');
  }
  return state.join(' ');
})()'''


@functools.lru_cache(1)  # (this service starts with Steam, and Steam's files change before that)
def flag_known(steamui=os.path.expanduser('~/.local/share/Steam/steamui')):
    """Steam's scripts still give the flag the value that the patch sets: after an update that moved it, the window opens as Steam wants."""
    for f in glob.glob(steamui + '/*.js'):
        try:
            with open(f, 'rb') as h:
                if b'[e.DisableDPIScale=8388608]' in h.read():
                    return True
        except OSError:
            pass
    return False


def patch(one_to_one):
    return PATCH.replace('false /* ONE_TO_ONE */', 'true') if one_to_one else PATCH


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
                state = evaluate(t['webSocketDebuggerUrl'], patch(os.path.exists(ONE_TO_ONE) and flag_known()))
        except (OSError, ValueError) as e:
            state = 'no Steam UI' if isinstance(e, (ConnectionError, urllib.error.URLError)) else 'error: %s' % e
        if state != last and set(str(state).split()) != {'ok'}:
            print('q1-steamui-patch: %s' % state, flush=True)
        last = state
        time.sleep(1 if state == 'no Steam UI' or 'wait' in str(state) else 5)


if __name__ == '__main__':
    main()
