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
themselves are read as before.

The dashboard's page is drawn at 1280x720 (issue #47, 2026-12-25; docs/steam-gpu.md). Steam makes it 1920x1080, 1280x720 CSS pixels at a scale
of 1.5: two texels for each pixel of the panels, and each frame of the page costs the GPU and the CPUs by its texels, which they lack most
while a stream or a game runs. Steam's scripts open that window with window.open, its overlay's key and its creation flags in the address;
the patch adds DisableDPIScale, a flag they use themselves for the friends' remote video. So that it holds from one Steam to the next:
- the flag's value is read from Steam's own scripts, each time Steam starts or loads its page again (100 MB, 0.1 to 0.4 s);
- the window is known by its overlay's key, which SteamVR has to know too, whatever the parameter with it is called;
- the wrapper is there before the page's first script, also when the page is loaded again (Page.addScriptToEvaluateOnNewDocument, which
  lasts as long as its connection: that one stays open), so before any window is opened;
- whatever is missing or doubtful, the window opens as Steam asked, at 1920x1080.

After an update of Steam: each patch looks for what it hooks in the Steam that runs, at each of its starts, keeps nothing of the last one,
and stands alone (one that fails takes no other with it). The journal has a line for each, with Steam's version: applied, not needed, or not
found and why; then Steam is as Valve ships it. `journalctl -u q1-steamui-patch | grep "not found"` says what an update broke."""
import base64, glob, http.client, json, mmap, os, re, socket, struct, threading, time, urllib.request

PORT = 8080
TARGET = 'SharedJSContext'
STEAM = os.path.expanduser('~/.local/share/Steam')
MAIN_TITLE = 'SteamVR'  # the dashboard's page
PAGE_SIZE = "the dashboard's page at 1280x720"
# PATCH's parts, in their order, and what each of their answers means
PARTS = ('no VR overlay browser for each game', "the VR keyboard in Steam's pages", 'one listener for a device property',
         'no Wi-Fi band that NetworkManager refuses', 'the USB link is not a network', 'no motion smoothing switch')
ANSWERS = {'patched': 'applied', 'ok': 'applied',
           'no-motion-smoothing': "not needed: SteamVR's settings message has no such field",
           'no-device-properties': 'not found: SteamClient.OpenVR.DeviceProperties is another one',
           'net-error': 'not found: SteamClient.System.Network.Device is another one',
           'usb-error': "not found: the network store's entries are others",
           'error': 'not found: it failed in this Steam'}
# What each part is hung on, as Steam's scripts write it. Only for tools/ci/steamui_check.py, which looks at Valve's newest client every day,
# before the headsets have it; here each part looks at the objects themselves.
SCRIPTS_SAY = dict(zip(PARTS, (('OnVRModeChanged', 'overlayStore'), ('ControllerKeyboardSendText', 'RegisterForStatus'),
                               ('RegisterForDevicePropertyChange',), ('band_filter', 'SetOptions'),
                               ('SystemNetworkStore', 'm_mapNetworkAccessPoints', 'isLoopback', 'm_DeviceInfo'),
                               ('VRPathProperties', 'motion_smoothing_value'))))
SCRIPTS_SAY[PAGE_SIZE] = ('createflags=', 'valve.steam.gamepadui.main', 'DisableDPIScale')
WAIT_S = 180  # what a patch hooks comes as Steam starts: not there after this long, it is said
PATCH = r'''(() => {
  const state = [];
  // each part gives one answer, and one that fails takes no other with it
  const part = (f) => {
    const n = state.length;
    try { f(); } catch (e) { state.length = n; }
    if (state.length !== n + 1) { state.length = n; state.push('error'); }
  };
  part(() => {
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
  });
  part(() => {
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
  });
  part(() => {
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
  });
  part(() => {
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
  });
  part(() => {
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
  });
  part(() => {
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
  });
  return state.join(' ');
})()'''


# The wrapper around window.open: FLAG is DisableDPIScale's value. It returns what it knows, and is there once
PAGE_SCALE = r"""(() => {
  const FLAG = 0 /* DisableDPIScale */, KEY = 'valve.steam.gamepadui.main';  // (vrdash waits for the same overlay)
  if (typeof window.open !== 'function') return null;
  const old = window.open.__q1PageScale;
  if (old) { old.flag = FLAG; return JSON.stringify(old); }
  const st = { flag: FLAG, opened: 0, why: '', since: Date.now(), at: 0 }, orig = window.open;
  const value = (p) => { const v = p.slice(p.indexOf('=') + 1); try { return decodeURIComponent(v); } catch (e) { return v; } };
  const wrapped = function (url, ...more) {
    try {
      const q = typeof url === 'string' ? url.indexOf('?') : -1, parts = q < 0 ? [] : url.slice(q + 1).split('&');
      if (parts.some((p) => p.includes('=') && value(p) === KEY)) {
        const k = parts.findIndex((p) => /^createflags=\d+$/i.test(p));
        st.opened++;
        st.at = Date.now();
        st.why = k < 0 ? 'its window is opened without createflags' : '';
        if (k >= 0) {
          const e = parts[k].indexOf('=') + 1;
          parts[k] = parts[k].slice(0, e) + ((Number(parts[k].slice(e)) | st.flag) >>> 0);
          url = url.slice(0, q + 1) + parts.join('&');
        }
      }
    } catch (e) { st.why = String(e); }
    return orig.call(this, url, ...more);
  };
  wrapped.__q1PageScale = st;
  window.open = wrapped;
  return JSON.stringify(st);
})()"""

NUMBER = rb'(0[xX][0-9a-fA-F]+|[0-9]+\s*<<\s*[0-9]+|[0-9]+(?:\.[0-9]+)?(?:[eE]\+?[0-9]+)?)(?![\w.$])'
# as TypeScript's enums come out, whatever the variable: e[e.DisableDPIScale=8388608]=...; or an object's own: {DisableDPIScale:8388608}.
# A use of it, Ko.DisableDPIScale, has no number behind it, or one that is not its own (a?Ko.DisableDPIScale:0).
FLAG_SAYS = (re.compile(rb'(?:\.\s*|\[\s*["\'`])DisableDPIScale(?:["\'`]\s*\])?\s*=\s*' + NUMBER),
             re.compile(rb'[{,]\s*["\'`]?DisableDPIScale["\'`]?\s*:\s*' + NUMBER))


def number(text):
    """A number as a minifier writes it: 8388608, 0x800000, 1<<23, 8.388608e6"""
    if b'<<' in text:
        a, b = text.split(b'<<')
        return int(a) << min(int(b), 64)
    if text[:2] in (b'0x', b'0X'):
        return int(text, 16)
    v = float(text)
    return int(v) if v == int(v) else -1


def flag_value(steam=None):
    """(DisableDPIScale's value in the scripts of the Steam that is installed now, None), or (0, why it cannot be used)"""
    values, seen = set(), False
    for f in glob.glob((steam or STEAM) + '/steamui/**/*.js', recursive=True):
        try:
            with open(f, 'rb') as h, mmap.mmap(h.fileno(), 0, access=mmap.ACCESS_READ) as m:
                i = m.find(b'DisableDPIScale')
                while i >= 0:
                    seen = True
                    near = m[max(0, i - 8):i + 80]
                    for says in FLAG_SAYS:
                        values.update(number(x[1]) for x in says.finditer(near))
                    i = m.find(b'DisableDPIScale', i + 1)
        except (OSError, ValueError):  # (an empty file, or one that goes as Steam updates)
            continue
    if not values:
        return 0, "Steam's scripts %s" % ('do not say the value of DisableDPIScale' if seen else 'have no flag DisableDPIScale')
    if len(values) > 1:
        return 0, "Steam's scripts give DisableDPIScale two values, %s" % ' and '.join(map(str, sorted(values)))
    v = values.pop()
    if v <= 0 or v & (v - 1) or v >= 1 << 31:
        return 0, 'DisableDPIScale is no single flag, %d' % v
    return v, None


def steam_version(steam=None):
    """The installed client's, from its newest manifest"""
    try:
        newest = max(glob.glob((steam or STEAM) + '/package/*.manifest'), key=os.path.getmtime)
        with open(newest, errors='replace') as f:
            return re.search(r'"version"\s+"(\d+)"', f.read(4096))[1]
    except (OSError, ValueError, TypeError):
        return '?'


class Report:
    """The journal: a line for each patch at each start of Steam, and another one when its answer changes"""

    def __init__(self, say=lambda text: print('q1-steamui-patch: ' + text, flush=True)):
        self.say, self.lock = say, threading.Lock()
        self.browser, self.version, self.told, self.waits = None, '?', {}, {}

    def started(self, browser):
        """`browser`: what tells one start of Steam from another"""
        with self.lock:
            if browser != self.browser:
                self.browser, self.version, self.told, self.waits = browser, steam_version(), {}, {}

    def tell(self, name, what):
        with self.lock:
            if self.told.get(name) != what:
                self.told[name] = what
                self.say('Steam %s: %s: %s' % (self.version, name, what))

    def parts(self, state):
        """PATCH's answer"""
        answers = str(state).split()
        if len(answers) != len(PARTS) or not set(answers) <= {'wait', *ANSWERS}:
            answers = ['error'] * len(PARTS)  # (an exception's text)
        for name, a in zip(PARTS, answers):
            if a != 'wait':
                self.waits.pop(name, None)
                self.tell(name, ANSWERS[a])
            elif time.monotonic() - self.waits.setdefault(name, time.monotonic()) > WAIT_S:  # (from when it began: its page may be loaded again)
                self.tell(name, 'not found: what it hooks has not come in %d s' % WAIT_S)


class Page:
    """A page's debugging connection (CDP). Raises OSError when it is gone, socket.timeout when nothing comes in time."""

    def __init__(self, ws_url, timeout=5.0):
        hostport, path = ws_url.split('//', 1)[1].split('/', 1)
        host, port = hostport.split(':')
        self.buf, self.id, self.events = b'', 0, []
        self.s = socket.create_connection((host, int(port)), timeout=timeout)
        try:
            key = base64.b64encode(os.urandom(16)).decode()
            self.s.sendall(('GET /%s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                            'Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n' % (path, hostport, key)).encode())
            while b'\r\n\r\n' not in self.buf:
                self.more()
            head, self.buf = self.buf.split(b'\r\n\r\n', 1)
            if b' 101 ' not in head.split(b'\r\n', 1)[0]:
                raise OSError('handshake refused')
        except BaseException:
            self.close()
            raise

    def close(self):
        self.s.close()

    def more(self):
        d = self.s.recv(65536)
        if not d:
            raise OSError('closed')
        self.buf += d

    def send(self, data, kind=1):
        mask, n = os.urandom(4), len(data)
        size = bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack('>H', n) if n < 65536 else \
            bytes([0x80 | 127]) + struct.pack('>Q', n)
        self.s.sendall(bytes([0x80 | kind]) + size + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))

    def frame(self):
        """The next whole frame: (the last of its message, kind, payload). What came of one that is not whole stays for the next call"""
        while True:
            if len(self.buf) >= 2:
                n, o = self.buf[1] & 0x7f, 2
                more = {126: 2, 127: 8}.get(n, 0)
                if len(self.buf) >= o + more:
                    if more:
                        n, o = int.from_bytes(self.buf[2:2 + more], 'big'), 2 + more
                    if len(self.buf) >= o + n:
                        f, self.buf = (self.buf[0] & 0x80, self.buf[0] & 0xf, self.buf[o:o + n]), self.buf[o + n:]
                        return f
            self.more()

    def message(self):
        whole = b''
        while True:
            last, kind, data = self.frame()
            if kind == 8:
                raise OSError('closed')
            if kind == 9:
                self.send(data, 10)
            elif kind < 3:
                whole += data
                if last:
                    return json.loads(whole)

    def call(self, method, **params):
        self.id += 1
        self.send(json.dumps({'id': self.id, 'method': method, 'params': params}).encode())
        while True:
            m = self.message()
            if m.get('id') == self.id:
                return m.get('result', {})
            if 'method' in m:
                self.events.append(m)

    def evaluate(self, expr):
        r = self.call('Runtime.evaluate', expression=expr, returnByValue=True)
        if 'exceptionDetails' in r:
            return 'exception: %s' % r['exceptionDetails'].get('text', '?')
        return r.get('result', {}).get('value')


def evaluate(ws_url, expr, timeout=5.0):
    p = Page(ws_url, timeout)
    try:
        return p.evaluate(expr)
    finally:
        p.close()


def ask(what):
    return json.load(urllib.request.urlopen('http://127.0.0.1:%d/json%s' % (PORT, what), timeout=3))


def page(title):
    return next((t['webSocketDebuggerUrl'] for t in ask('') if t.get('title') == title and t.get('webSocketDebuggerUrl')), None)


def known(state):
    """The wrapper's state from its JSON, None when it is not there"""
    return json.loads(state) if isinstance(state, str) and state.startswith('{') else None


def drawn_large(now):
    """Is a page [width, height, scale] drawn at Steam's 1920x1080? One that took the flag is 1280 pixels wide, also when Steam's own
    interface scale is on it: 1347 wide at 0.95 (2026-12-26)"""
    return now[0] * now[2] > 1300


class PageScale:
    """Keeps the wrapper around window.open in the page that opens Steam's windows, and says what came of it"""

    def __init__(self, report):
        self.report, self.opened, self.script = report, 0, None

    def not_found(self, why):
        self.report.tell(PAGE_SIZE, 'not found, it stays at 1920x1080: ' + why)

    def main_page(self):
        """[width, height, scale] of the dashboard's page as it is, None: not open"""
        try:
            url = page(MAIN_TITLE)
            return json.loads(evaluate(url, 'JSON.stringify([innerWidth, innerHeight, devicePixelRatio])')) if url else None
        except (OSError, ValueError, TypeError, http.client.HTTPException):
            return None

    def install(self, p, first):
        """In the page that is there, and in each one that takes its place. The flag is read anew"""
        flag, why = flag_value()
        if self.script:
            p.call('Page.removeScriptToEvaluateOnNewDocument', identifier=self.script)
            self.script = None
        if not flag:
            p.evaluate('if (window.open.__q1PageScale) window.open.__q1PageScale.flag = 0')
            return self.not_found(why)
        code = PAGE_SCALE.replace('0 /* DisableDPIScale */', str(flag))
        self.script = p.call('Page.addScriptToEvaluateOnNewDocument', source=code).get('identifier')
        st = known(p.evaluate(code))
        if st is None:
            return self.not_found("no window.open in the page of Steam's scripts")
        if first and not st['opened']:
            now = self.main_page()
            if now and drawn_large(now):  # (this service came after it: nothing is closed under the hands of who uses it)
                self.report.tell(PAGE_SIZE, 'ready, but the page was open already: from its next opening')

    def look(self, p, settle=3.0):
        """Now and then: was the window opened, and how did it come out?"""
        st = known(p.evaluate('window.open.__q1PageScale ? JSON.stringify(window.open.__q1PageScale) : ""'))
        if not st or st['opened'] <= self.opened:
            self.opened = st['opened'] if st else 0
            return
        self.opened = st['opened']
        if not st['flag']:
            return
        if st['why']:
            return self.not_found(st['why'])
        time.sleep(settle)
        now = self.main_page()
        if now and drawn_large(now):
            self.not_found('its scale is %s with the flag %d too' % (now[2], st['flag']))
        elif now:
            self.report.tell(PAGE_SIZE, 'applied, %dx%d with the flag %d' % (round(now[0] * now[2]), round(now[1] * now[2]), st['flag']))

    def follow(self, url, wait=5.0):
        """As long as the page's connection lasts"""
        p = Page(url)
        try:
            self.script, self.opened = None, 0
            p.call('Page.enable')
            self.install(p, True)
            while True:
                try:
                    p.s.settimeout(wait)
                    p.events.append(p.message())
                except socket.timeout:
                    pass
                p.s.settimeout(5.0)
                # loaded again, maybe with other files: the wrapper is there already, with the flag of before
                again = [e for e in p.events if e.get('method') == 'Page.frameNavigated' and not e['params']['frame'].get('parentId')]
                p.events.clear()
                if again:
                    self.opened = 0
                    self.install(p, False)
                self.look(p)
        finally:
            p.close()

    def run(self):
        while True:
            try:
                self.report.started(ask('/version')['webSocketDebuggerUrl'])
                url = page(TARGET)
                if url:
                    self.follow(url)
            except (OSError, ValueError, KeyError, TypeError, http.client.HTTPException):
                pass  # (Steam is not up, or went)
            time.sleep(0.5)


def main():
    report = Report()
    threading.Thread(target=PageScale(report).run, daemon=True).start()
    while True:
        state = 'no Steam UI'
        try:
            report.started(ask('/version')['webSocketDebuggerUrl'])
            url = page(TARGET)
            if url:
                state = evaluate(url, PATCH)
                report.parts(state)
        except (OSError, ValueError, KeyError, http.client.HTTPException):
            pass  # (Steam is not up, or went)
        time.sleep(1 if state == 'no Steam UI' or 'wait' in str(state) else 5)


if __name__ == '__main__':
    main()
