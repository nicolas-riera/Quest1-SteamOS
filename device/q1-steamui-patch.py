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

What an update brings: under an update that is there, and in the list of the patch notes, Steam shows its newest announcement, of two sources: its
client's, and SteamOS's for the Steam Frame. The second is not what this headset gets: our system is Quest1-SteamOS, with its releases on GitHub. The
patch answers that one request (`events/ajaxgetadjacentpartnerevents` for the Frame's own app number) with our releases' texts, and lets
all others through, the client's notes among them. Under an update of one of the two alone, the other's newest note is left out, or the later of both
would show (2026-12-26). This program fetches the texts (class Notes); without any there is no note, rather than the Frame's.
Asked of GitHub each hour only, they were behind the update: Steam found the test version acfe945 and showed the note of the one before under it,
"test version 3574971" (2026-12-27). So a version that a check found and that has no text here is asked for at once, and until it is there no
note is shown under that update, rather than another version's.

The bar of apps under the dashboard marks the selected one with a blue bar of 6 px at the bottom of its button. The others have it too, 6 px lower, out
of the button. The page is drawn at 0.95 of its size, where the button ends inside a pixel: a blue line of one pixel stayed under each app that was not
selected (2026-12-27). The patch puts it 2 px lower; the rule is found by what it says, as its classes have other names in each version of Steam.

A closed game stayed in the dashboard, with "Resume" and "Exit game" (issue #225, 2026-12-27). Steam's page keeps an application among the running ones
while it is running, or has a window that can get the focus. For a game in VR it is told of one window, number 0, which is none; nothing takes it back as
the game ends (its state is "ready to play" by then), so the game stayed until the next start of Steam. For the patch only a window with a number is one.

A Windows game runs with "Proton with DXVK-Sarek" unless somebody chose another (2026-12-29). Steam's own choice is Valve's Proton, whose Direct3D
wants a Vulkan that this chip's driver does not have, and which is started without what a game needs here (src/steamgames/q1-proton). Nobody
finds the setting, and the tool was not even in its list until the next start of Steam. Steam gets Valve's Proton by itself with the first Windows
game; class Compat then has our tool filled from it, and tells Steam to use it for each installed game that Steam itself would run
with a Proton, once for each game: whoever unticks it, or chooses another one, keeps that. Without Proton's files Steam is given its own
choice back, which has it fetch them.

A Linux game made for PCs needs a part of the Steam Frame's system that is fetched once such a game is there (docs/linux-x86.md, off until
`quest1-linux-x86 on`; without it there is no status file and nothing of this happens). Class LinuxGames shows a notice as the download starts, fails
or ends, since a game started before that ends at once. And as that part has no graphics driver for x86, the game's OpenGL and Vulkan have to go to
the headset's own: "ThunksDB_GL" and "ThunksDB_Vulkan" in the game's properties, both off in Steam. They are turned on once for each such
game through Steam's own call; whoever has set something there keeps it.

The dashboard's page is at 1280x720 because Steam is started with its own option -disablehighdpi (docs/performance.md, 2026-12-26).

After an update of Steam: each patch looks for what it hooks in the Steam that runs, at each of its starts, keeps nothing of the last one,
and stands alone (one that fails takes no other with it). The journal has a line for each, with Steam's version: applied, not needed, or not
found and why; then Steam is as Valve ships it. `journalctl -u q1-steamui-patch | grep "not found"` says what an update broke."""
import base64, calendar, glob, http.client, json, math, os, re, socket, struct, subprocess, threading, time, urllib.request

PORT = 8080
TARGET = 'SharedJSContext'
STEAM = os.path.expanduser('~/.local/share/Steam')
# PATCH's parts, in their order, and what each of their answers means
PARTS = ('no VR overlay browser for each game', "the VR keyboard in Steam's pages", 'one listener for a device property',
         'no Wi-Fi band that NetworkManager refuses', 'the USB link is not a network', 'no motion smoothing switch', "our updates' own notes",
         'no blue line under an app that is not selected', 'a closed game is not a running one')
ANSWERS = {'patched': 'applied', 'ok': 'applied',
           'no-motion-smoothing': "not needed: SteamVR's settings message has no such field",
           'no-device-properties': 'not found: SteamClient.OpenVR.DeviceProperties is another one',
           'no-bar-rule': 'not needed: no such rule in the bar',
           'net-error': 'not found: SteamClient.System.Network.Device is another one',
           'usb-error': "not found: the network store's entries are others",
           'error': 'not found: it failed in this Steam'}
# What each part is hung on, as Steam's scripts write it. Only for tools/ci/steamui_check.py, which looks at Valve's newest client every day,
# before the headsets have it; here each part looks at the objects themselves.
SCRIPTS_SAY = dict(zip(PARTS, (('OnVRModeChanged', 'overlayStore'), ('ControllerKeyboardSendText', 'RegisterForStatus'),
                               ('RegisterForDevicePropertyChange',), ('band_filter', 'SetOptions'),
                               ('SystemNetworkStore', 'm_mapNetworkAccessPoints', 'isLoopback', 'm_DeviceInfo'),
                               ('VRPathProperties', 'motion_smoothing_value'),
                               ('UpdateStore', 'update_check_results', 'events/ajaxgetadjacentpartnerevents/', 'require_tags', '4165890'),
                               ('g_PopupManager', 'm_mapPopups', 'valve.steam.gamepadui.bar'),
                               ('SteamUIStore', 'm_WindowStore', 'BHasAppWindow', 'GetAppWindowIDs'))))
SCRIPTS_SAY['the tool that Windows games run with'] = ('SpecifyCompatTool', 'RegisterForAppDetails', 'strCompatToolName', 'nCompatToolPriority',
                                                      'local_per_client_data')
SCRIPTS_SAY['what Linux games need'] = ('SpecifyCompatExperiment', 'strCompatExperiment', 'ThunksDB_GL', 'ThunksDB_Vulkan', 'DisplayClientNotification')
# The tool that Windows games run with, on Steam's side of it (class Compat): `ready`, whether the tool has Proton's files
COMPAT = r'''((ready) => {
  const TOOL = 'quest1-sarek', KEY = 'quest1-compat', A = window.SteamClient?.Apps;
  if (typeof A?.SpecifyCompatTool !== 'function' || typeof A.RegisterForAppDetails !== 'function' || !window.appStore?.allApps) return 'wait';
  let c = window.__q1Compat;
  if (!c) {
    let given = [];
    try { given = JSON.parse(localStorage.getItem(KEY) ?? '[]'); } catch (e) {}
    c = window.__q1Compat = { given: new Set(given), looked: new Map(), changed: [] };
  }
  if (c.ready !== ready) c.looked.clear();
  c.ready = ready;
  const keep = () => localStorage.setItem(KEY, JSON.stringify([...c.given]));
  const now = Date.now();
  for (const app of window.appStore.allApps) {
    // games, programs and demos of Steam's that are here (a game installed on the PC is in the list too)
    if (![1, 2, 8].includes(app.app_type) || !app.local_per_client_data?.installed) { c.looked.delete(app.appid); continue; }
    if (ready && c.given.has(app.appid) || now - (c.looked.get(app.appid) ?? -Infinity) < 600000) continue;
    c.looked.set(app.appid, now);
    const reg = A.RegisterForAppDetails(app.appid, (d) => {
      if (!d || !('strCompatToolName' in d)) return;
      setTimeout(() => reg?.unregister?.(), 0);
      const name = d.strCompatToolName ?? '', chosen = d.nCompatToolPriority >= 250;
      if (c.ready && !c.given.has(app.appid) && !chosen && /^proton/i.test(name)) {
        A.SpecifyCompatTool(app.appid, TOOL);
        c.given.add(app.appid);
      } else if (!c.ready && name === TOOL) {
        A.SpecifyCompatTool(app.appid, '');
        c.given.delete(app.appid);
      } else return;
      keep();
      c.changed.push(app.appid);
    });
  }
  return 'ok ' + c.changed.splice(0).join(' ');
})(%s)'''
# Linux games made for PCs (class LinuxGames): those that Steam runs in one of its x86 runtimes
THUNKS = r'''(() => {
  const KEY = 'quest1-linux-games', A = window.SteamClient?.Apps;
  if (typeof A?.SpecifyCompatExperiment !== 'function' || typeof A.RegisterForAppDetails !== 'function' || !window.appStore?.allApps) return 'wait';
  let c = window.__q1LinuxGames;
  if (!c) {
    let given = [];
    try { given = JSON.parse(localStorage.getItem(KEY) ?? '[]'); } catch (e) {}
    c = window.__q1LinuxGames = { given: new Set(given), looked: new Map(), changed: [] };
  }
  const now = Date.now();
  for (const app of window.appStore.allApps) {
    if (![1, 2, 8].includes(app.app_type) || !app.local_per_client_data?.installed) { c.looked.delete(app.appid); continue; }
    if (c.given.has(app.appid) || now - (c.looked.get(app.appid) ?? -Infinity) < 600000) continue;
    c.looked.set(app.appid, now);
    const reg = A.RegisterForAppDetails(app.appid, (d) => {
      if (!d || !('strCompatToolName' in d) || !('strCompatExperiment' in d)) return;
      setTimeout(() => reg?.unregister?.(), 0);
      const name = d.strCompatToolName ?? '';
      if (c.given.has(app.appid) || !/^steamlinuxruntime/i.test(name) || /-arm64$/i.test(name)) return;
      c.given.add(app.appid);
      localStorage.setItem(KEY, JSON.stringify([...c.given]));
      if (d.strCompatExperiment) return;
      A.SpecifyCompatExperiment(app.appid, 'ThunksDB_GL:1,ThunksDB_Vulkan:1');
      c.changed.push(app.appid);
    });
  }
  return 'ok ' + c.changed.splice(0).join(' ');
})()'''
# a notice in Steam's own way (3: as for a friend who comes online, the one kind with a title and a text of one's choice)
NOTICE = r'''((title, body) => {
  const N = window.SteamClient?.ClientNotifications;
  if (typeof N?.DisplayClientNotification !== 'function') return 'none';
  N.DisplayClientNotification(3, JSON.stringify({ title, body, state: 'online', steamid: '0' }), () => {});
  return 'shown';
})(%s, %s)'''
NO_PAGE_S = 60  # Steam's page in VR not there after this long, with SteamVR running: it does not come any more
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
      // A key comes from a keyboard that is open. One that this page was not told of (it was open before this ran) counts too: its keys
      // went nowhere until it was closed and opened again, in the middle of a Wi-Fi password (2026-12-26)
      if ((st.dispatch || !st.open) && typeof key === 'string' && key !== '')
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
  part(() => {
  // Our releases' notes in the place of the Frame's (see above). __q1Notes.list is filled by Notes.push below, the newest first
  const XHR = window.XMLHttpRequest;
  if (typeof XHR?.prototype?.open !== 'function' || !window.UpdateStore) {
    state.push('wait');
  } else if (window.__q1Notes) {
    state.push('ok');
  } else {
    const n = window.__q1Notes = { list: [], asked: 0 };
    const FRAME = '4165890', CLIENT = '593110';  // the app numbers of the Frame's SteamOS notes and of the client's
    // what there is now: type 1 is the client, 2 the system
    n.there = (type) => !!window.UpdateStore.m_updater?.m_updateState?.update_check_results?.some((r) => r.type === type && r.available);
    n.answer = (url) => {
      const u = new URL(url), q = u.searchParams;
      if (!u.pathname.endsWith('/events/ajaxgetadjacentpartnerevents/')) return null;
      const at = q.get('gidevent') || q.get('gidannouncement'), before = +q.get('count_before') || 0, after = +q.get('count_after') || 0;
      const newest = !at && !before && after === 1;  // the one under an update
      const none = { success: 1, events: [] };
      if (q.get('appid') === FRAME && (q.get('require_tags') || '').split(',').includes('patchnotes')) {
        n.asked++;
        if (newest && n.there(1) && !n.there(2)) return none;
        const found = window.UpdateStore.m_updater?.m_updateState?.update_check_results?.find((r) => r.type === 2 && r.available)?.version;
        if (newest && found && found !== n.gone && !n.list.some((e) => e.q1_version === found)) return none;  // (its text is on its way)
        const test = q.get('require_tags').includes('previewchannel');
        const list = n.list.filter((e) => test || !e.q1_test).map((e) => ({ ...e }));
        if (test && newest) list.sort((a, b) => b.q1_test - a.q1_test);  // (what that channel is offered)
        const i = at ? list.findIndex((e) => e.gid === at || e.announcement_body.gid === at) : 0;
        return { success: 1, events: i < 0 ? [] : list.slice(Math.max(0, i - before), i + after + (at ? 1 : 0)) };
      }
      return newest && n.there(2) && !n.there(1) && (q.get('appid') === CLIENT || q.get('clan_accountid')) &&
        q.get('event_type_filter') === '12,14' ? none : null;
    };
    const open = XHR.prototype.open;
    XHR.prototype.open = function (method, url, ...more) {
      try {
        const a = n.answer(String(url));
        if (a) url = 'data:application/json;charset=utf-8,' + encodeURIComponent(JSON.stringify(a));
      } catch (e) {}
      return open.call(this, method, url, ...more);
    };
    state.push('patched');
  }
  });
  part(() => {
  // The blue mark of the apps that are not selected, out of sight for good (see above). The bar has its own document, a new one at times
  const pops = window.g_PopupManager?.m_mapPopups;
  const doc = pops && [...pops.values()].find((p) => p.m_strName?.startsWith('valve.steam.gamepadui.bar.'))?.m_popup?.document;
  if (!doc?.head || !doc.styleSheets.length) {
    state.push('wait');
  } else if (doc.__q1Bar) {
    state.push(doc.__q1Bar);
  } else {
    const rules = [...doc.styleSheets].flatMap((s) => { try { return [...s.cssRules]; } catch (e) { return []; } });
    const low = rules.filter((r) => /:not\(.*::after$/.test(r.selectorText ?? '') && r.style?.transform === 'translateY(6px)');
    if (!rules.length) { state.push('wait'); return; }  // (its style sheets are still on their way)
    if (low.length) {
      const st = doc.createElement('style');
      st.textContent = low.map((r) => r.selectorText + ' { transform: translateY(8px) !important; }').join('\n');
      doc.head.appendChild(st);
    }
    doc.__q1Bar = low.length ? 'ok' : 'no-bar-rule';
    state.push(low.length ? 'patched' : 'no-bar-rule');
  }
  });
  part(() => {
  // Window 0 is none (see above): a VR game leaves the running ones as it ends
  const w = window.SteamUIStore?.m_WindowStore;
  if (typeof w?.BHasAppWindow !== 'function' || typeof w.GetAppWindowIDs !== 'function') {
    state.push('wait');
  } else if (w.__q1RealWindows) {
    state.push('ok');
  } else {
    Object.getPrototypeOf(w).BHasAppWindow = function (appid) { return Array.from(this.GetAppWindowIDs(appid) ?? []).some((id) => !!id); };
    w.__q1RealWindows = true;
    state.push('patched');
  }
  });
  return state.join(' ');
})()'''
RELEASES = 'https://api.github.com/repos/nicolas-riera/Quest1-SteamOS/releases?per_page=20'


def bbcode(text):
    """A release's text, Markdown as tools/ci/releases.py and its maintainer write it, in what Steam's announcements are written in. What helps on
    GitHub alone goes: the buttons, the comments, the part about installing and all after it."""
    text = re.sub(r'<!--.*?-->|<p\b.*?</p>', '', text.replace('\r\n', '\n'), flags=re.S)
    text = re.split(r'(?m)^## Install\b', text)[0]

    def inline(s):
        s = re.sub(r'<br\s*/?>', ' ', s)
        s = re.sub(r'!\[[^\]]*\]\([^)]*\)', '', s)
        s = re.sub(r'\[([^\]]+)\]\((https?://[^)\s]+)\)', r'[url="\2"]\1[/url]', s)
        s = re.sub(r'\*\*(.+?)\*\*', r'[b]\1[/b]', s)
        return s.replace('`', '')
    out, items = [], []

    def done():
        if items:
            out.append('[list]%s[/list]' % ''.join('[*][p]%s[/p][/*]' % i for i in items))
            items.clear()
    for l in text.split('\n'):
        bullet, title = re.match(r'\s*[-*] +(.+)', l), re.match(r'(#+) +(.+)', l)
        if bullet:
            items.append(inline(bullet[1].strip()))
        elif title:
            done()
            out.append('[h%d]%s[/h%d]' % (min(len(title[1]), 3), inline(title[2].strip()), min(len(title[1]), 3)))
        elif items and l.startswith('  ') and l.strip():
            items[-1] += ' ' + inline(l.strip())
        elif l.strip() and not re.fullmatch(r'\s*(-{3,}|\|.*)\s*', l):
            done()
            out.append('[p]%s[/p]' % inline(l.strip()))
    done()
    return ''.join(out)


def announcement(rel):
    """A release as GitHub's API gives it, in the shape of Steam's announcements (events/ajaxgetadjacentpartnerevents, read on 2026-12-26)"""
    test = bool(rel.get('prerelease'))
    # (the test version is one release whose files change)
    when = calendar.timegm(time.strptime((test and rel.get('updated_at')) or rel['published_at'], '%Y-%m-%dT%H:%M:%SZ'))
    tag = rel['tag_name']
    commit = re.search(r'\(([0-9a-f]{7,})\)', rel.get('name') or '')
    name = 'SteamOS for Quest 1, test version%s' % (' ' + commit[1] if commit else '') if test else 'SteamOS %s for Quest 1' % tag.lstrip('v')
    gid = '9%018d' % (rel['id'] * 10)
    body = {'gid': gid[:-1] + '1', 'clanid': '46021498', 'posterid': '0', 'headline': name, 'posttime': when, 'updatetime': when,
            'body': bbcode(rel.get('body') or ''), 'commentcount': 0, 'tags': ['patchnotes'], 'language': 0, 'hidden': 0, 'forum_topic_id': '0',
            'event_gid': gid, 'voteupcount': 0, 'votedowncount': 0, 'ban_check_result': 0, 'banned': 0}
    return {'gid': gid, 'clan_steamid': '103582791475542906', 'event_name': name, 'event_type': 12, 'appid': 4165890, 'server_address': None,
            'server_password': None, 'rtime32_start_time': when, 'rtime32_end_time': when, 'comment_count': 0, 'creator_steamid': '0',
            'last_update_steamid': '0', 'event_notes': 'see announcement body', 'jsondata': '{}', 'announcement_body': body, 'published': 1,
            'hidden': 0, 'rtime32_visibility_start': 0, 'rtime32_visibility_end': 0, 'broadcaster_accountid': 0, 'follower_count': 0,
            'ignore_count': 0, 'forum_topic_id': '0', 'rtime32_last_modified': when, 'news_post_gid': '0', 'rtime_mod_reviewed': when,
            'featured_app_tagid': 0, 'referenced_appids': [], 'build_id': 0, 'build_branch': '', 'q1_test': test,
            'q1_version': (commit[1][:7] if commit else '') if test else tag}  # as quest1-update names it to Steam (update.py serve_request)


class Notes:
    """Our releases' texts, for the patch: asked of GitHub at the start, each hour and when an update is found that has none here; kept for a
    start without a network"""
    EVERY_S, AGAIN_S = 3600, 120

    def __init__(self, kept=os.path.expanduser('~/.cache/q1-notes.json'), status='/run/quest1-update/status.json'):
        self.kept, self.status, self.next, self.given, self.busy, self.last = kept, status, 0.0, None, False, -self.AGAIN_S
        try:
            with open(kept) as f:
                self.list = json.load(f)
        except (OSError, ValueError):
            self.list = []

    def behind(self):
        """The version of an update that was found (update.py serve_request) and whose text is not here, or None"""
        try:
            with open(self.status) as f:
                found = json.load(f).get('version')
        except (OSError, ValueError, AttributeError):
            return None
        return found if found and all(e.get('q1_version') != found for e in self.list) else None

    def gone(self):
        """That version when no text will come for it: the texts are from well after it was found, so another test version took its
        place, and that one is what an update installs (2026-12-27: found at 21:24, replaced twice, no note under the update)"""
        found = self.behind()
        try:
            return found if found and os.path.getmtime(self.kept) > os.path.getmtime(self.status) + self.AGAIN_S else None
        except OSError:
            return None

    def fetch(self):
        self.last = time.monotonic()
        try:
            with urllib.request.urlopen(urllib.request.Request(RELEASES, headers={'User-Agent': 'quest1-steamos'}), timeout=20) as r:
                found = [announcement(x) for x in json.load(r) if not x.get('draft')]
            self.list = sorted(found, key=lambda e: -e['rtime32_start_time'])
            os.makedirs(os.path.dirname(self.kept), exist_ok=True)
            with open(self.kept + '.new', 'w') as f:
                json.dump(self.list, f)
            os.replace(self.kept + '.new', self.kept)
            self.next = time.monotonic() + self.EVERY_S
        except (OSError, ValueError, KeyError, TypeError, AttributeError, http.client.HTTPException):
            self.next = time.monotonic() + self.AGAIN_S
        finally:
            self.busy = False

    def push(self, url, say):
        """The texts into Steam's page, when it does not have these yet"""
        now = time.monotonic()
        # (not more often than AGAIN_S: GitHub answers 60 requests an hour)
        if not self.busy and (now >= self.next or now >= self.last + self.AGAIN_S and self.behind() and not self.gone()):
            self.busy = True
            threading.Thread(target=self.fetch, daemon=True).start()
        gone = self.gone() or ''
        mark = '%s %d %s' % (self.list[0]['gid'] + str(self.list[0]['rtime32_last_modified']), len(self.list), gone) if self.list else ''
        if mark and evaluate(url, 'window.__q1Notes ? window.__q1Notes.mark ?? "" : null') not in (None, mark):
            evaluate(url, '(() => { const n = window.__q1Notes; if (n) { n.list = %s; n.gone = %s; n.mark = %s; } })()' %
                     (json.dumps(self.list), json.dumps(gone), json.dumps(mark)))
            say("our releases' notes", '%d of them' % len(self.list))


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
        self.say = say
        self.browser, self.version, self.told, self.waits = None, '?', {}, {}

    def started(self, browser):
        """`browser`: what tells one start of Steam from another"""
        if browser != self.browser:
            self.browser, self.version, self.told, self.waits = browser, steam_version(), {}, {}

    def tell(self, name, what):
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


class Compat:
    """Windows games run with our tool (above). quest1-sarek-tool (device/holo-steam-session.sh) makes it; it is filled here, as Steam gets Proton or
    a new version of it, for a Steam that goes on running."""
    AGAIN_S, GONE_S = 15, 60

    def __init__(self, steam=STEAM, make=('/usr/bin/timeout', '-k', '5', '60', '/usr/local/bin/quest1-sarek-tool', '--if-new'), clock=time.monotonic):
        self.steam, self.make, self.clock = steam, make, clock
        self.tried, self.gone = -math.inf, None

    def ready(self):
        """Whether the tool has Proton's files. None: not known yet, as for a moment while Steam puts a new version in place"""
        made = glob.glob(self.steam + '/compatibilitytools.d/quest1-sarek/files/lib/wine/dxvk/aarch64-windows/dxgi.dll')
        protons = glob.glob(self.steam + '/steamapps/common/Proton*/files/lib/wine/dxvk/aarch64-windows')
        if made and protons:
            self.gone = None
            return True
        self.gone = self.clock() if self.gone is None else self.gone
        return False if self.clock() - self.gone >= self.GONE_S else None

    def fill(self):
        try:
            with open(self.steam + '/compatibilitytools.d/quest1-sarek/made-from', 'rb') as f:
                made = f.read()
        except OSError:
            made = None
        new = False
        for p in glob.glob(self.steam + '/steamapps/common/Proton*/files/lib/wine/dxvk/aarch64-windows'):
            try:
                with open(p + '/../../../../../version', 'rb') as f:
                    new = f.read() != made
            except OSError:
                pass
        if new and self.clock() - self.tried >= self.AGAIN_S and os.path.isdir(self.steam + '/compatibilitytools.d/quest1-sarek'):
            self.tried = self.clock()
            subprocess.run(self.make, stdin=subprocess.DEVNULL, check=False)

    def push(self, url, tell):
        self.fill()
        ready = self.ready()
        if ready is None:
            return
        answer = str(evaluate(url, COMPAT % json.dumps(ready))).split()
        if answer[:1] == ['ok'] and answer[1:]:
            tell('"Proton with DXVK-Sarek"', '%s for %s' % ('used' if ready else "given back to Steam's choice", ' '.join(answer[1:])))


class LinuxGames:
    """What installer/linux_x86.py says of its download, shown in Steam, and FEX's thunks for the games that need them (above)."""
    WORDS = {'fetching': 'Getting what they need, %d MB. They start once it is here.', 'ready': 'Ready to start.',
             'waiting': 'The download stopped. It goes on by itself.'}

    def __init__(self, status='/run/quest1-linux-x86/status.json'):
        self.status, self.shown = status, None

    def push(self, url, tell):
        try:
            with open(self.status, encoding='utf-8') as f:
                s = json.load(f)
            state = s['state']
        except (OSError, ValueError, KeyError):
            return
        # (ready with nothing downloaded: each start of the headset)
        if state != self.shown and not (state == 'ready' and not s.get('fetched')):
            words = s.get('message', '') if state == 'no-room' else self.WORDS.get(state, '')
            words = words % (s.get('total', 0) / 1e6) if '%d' in words else words
            if words:
                tell('a notice for Linux games', '%s, %s' % (state, evaluate(url, NOTICE % (json.dumps('Linux games'), json.dumps(words)))))
        self.shown = state
        if state == 'ready':
            answer = str(evaluate(url, THUNKS)).split()
            if answer[:1] == ['ok'] and answer[1:]:
                tell("Linux games on the headset's graphics", 'set for ' + ' '.join(answer[1:]))


def running(*names):
    """Whether a program of one of these names runs"""
    for p in glob.glob('/proc/[0-9]*/comm'):
        try:
            with open(p) as f:
                if f.read().strip() in names:
                    return True
        except OSError:
            pass  # (it went)
    return False


# what a restart of Steam would end: a Quest game, a stream (a name has 15 letters at most), a Windows game
PLAYED = 'encore-cli', 'vrlink', 'streaming_clien', 'wineserver', 'wineserver64'


class VrPage:
    """Steam started over by itself can come back as on a desktop, without its page in VR (issue #291): SteamVR's dashboard then stays over
    every game and nothing closes it. Said once for each start of Steam, to quest1-steam-page.path, which restarts it."""

    def __init__(self, say, flag=os.path.join(os.environ.get('RUNTIME_DIRECTORY', '/run/q1-steamui-patch'), 'no-vr-page'), clock=time.monotonic):
        self.say, self.flag, self.clock = say, flag, clock
        self.since, self.asked = None, False

    def look(self, titles):
        # (the page goes too as SteamVR ends, and is back 12 s after its start)
        if TARGET not in titles or 'SteamVR' in titles or not running('vrdashboard'):
            self.since = None
            return
        self.since = self.clock() if self.since is None else self.since
        if self.asked or self.clock() - self.since < NO_PAGE_S or running(*PLAYED):
            return
        self.asked = True
        self.say('no page in VR for %d s: Steam is started again' % NO_PAGE_S)
        with open(self.flag, 'w'):
            pass


class Page:
    """A page's debugging connection (CDP). Raises OSError when it is gone, socket.timeout when nothing comes in time."""

    def __init__(self, ws_url, timeout=5.0):
        hostport, path = ws_url.split('//', 1)[1].split('/', 1)
        host, port = hostport.split(':')
        self.buf, self.id = b'', 0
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


def page(title, pages=None):
    return next((t['webSocketDebuggerUrl'] for t in pages or ask('') if t.get('title') == title and t.get('webSocketDebuggerUrl')), None)


def main():
    report, notes, compat, linux = Report(), Notes(), Compat(), LinuxGames()
    vr = VrPage(report.say)
    while True:
        state = 'no Steam UI'
        try:
            report.started(ask('/version')['webSocketDebuggerUrl'])
            pages = ask('')
            vr.look([t.get('title') for t in pages])
            url = page(TARGET, pages)
            if url:
                state = evaluate(url, PATCH)
                report.parts(state)
                notes.push(url, report.tell)
                compat.push(url, report.tell)
                linux.push(url, report.tell)
        except (OSError, ValueError, KeyError, http.client.HTTPException):
            pass  # (Steam is not up, or went)
        time.sleep(1 if state == 'no Steam UI' or 'wait' in str(state) else 5)


if __name__ == '__main__':
    main()
