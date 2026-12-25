"""q1-steamui-patch drops the Frame Wi-Fi UI's band_filter "no6" from Steam's Network.Device messages.

Steam's Frame Wi-Fi UI defaults a new profile's band_filter to "no6" ("Limit Connection to Lower Bands":
steamui's `ON_FRAME && hasNon6GHzChannel ? 'no6' : undefined`). The image's NetworkManager 1.54.2 only accepts
the band "a" and "bg" and refuses the connection ('no6' is not a valid band), so no profile was saved
(docs/rootfs-build.md, 2026-12-21). device/q1-steamui-patch.py wraps SteamClient.System.Network.Device.Connect
and SetOptions in Steam's SharedJSContext and drops that one protobuf field. This runs the hook in node against
messages in the two protobuf shapes; the headset's NetworkManager accepting the profile is checked on the device.
"""
import base64
import importlib.util
import json
import re
import shutil
import subprocess
from pathlib import Path

import pytest

from conftest import ROOT

PATCHER = Path(ROOT) / "device" / "q1-steamui-patch.py"


def vi(n):
    out = bytearray()
    while n > 0x7F:
        out.append((n & 0x7F) | 0x80)
        n >>= 7
    out.append(n)
    return bytes(out)


def varint(field, n):
    return vi(field << 3) + vi(n)


def ld(field, payload):
    return vi(field << 3 | 2) + vi(len(payload)) + payload


def string(field, text):
    return ld(field, text.encode())


def patch_text():
    m = re.search(r"PATCH = r'''(.*?)'''", PATCHER.read_text(encoding="utf-8"), re.S)
    assert m
    return m.group(1)


HARNESS = """
const calls = [];
class OverlayStore { OnVRModeChanged() {} }
const device = {
  Connect(s) { calls.push(['Connect', s]); return 'connect'; },
  SetOptions(id, s) { calls.push(['SetOptions', s, id]); return 'setoptions'; },
};
// Steam's network store and its entries, as steamui has them (SystemNetworkStore, 2026-12-22)
class Entry {
  constructor(type, state, ...ips) { this.m_DeviceInfo = { etype: type, estate: state, ip4: { addresses: ips.map((ip) => ({ ip })) } }; }
  get IPv4Addresses() { return this.m_DeviceInfo?.ip4.addresses ?? []; }
  get isLoopback() { for (let e of this.IPv4Addresses) if ((e.ip & 4278190080) == 2130706432) return !0; return !1; }
  get isConnected() { return this.m_DeviceInfo.estate == 5; }
}
const store = {
  m_mapNetworkAccessPoints: new Map(),
  get accessPoints() { return Array.from(this.m_mapNetworkAccessPoints.values()).filter((e) => !e.isLoopback); },
  IsAnyDeviceConnected() { return this.accessPoints.some((e) => e.isConnected); },
};
const entries = %s;
for (const [k, ...e] of entries) store.m_mapNetworkAccessPoints.set(k, new Entry(...e));
store.m_bIsConnectedToANetwork = store.IsAnyDeviceConnected();
// a message class as steamui generates them: the instance's toObject() goes through the class's
class HmdSettings {
  constructor(o) { this.o = o; }
  static M() { return { fields: { display_brightness_user_value: {}, motion_smoothing_value: {} } }; }
  static toObject(t, msg) { return { ...msg.o }; }
  toObject(t = !1) { return HmdSettings.toObject(t, this); }
}
class Tabs { static M() { return { fields: { tabs: {} } }; } static toObject(t, msg) { return { tabs: 1 }; } }
const opened = [];
globalThis.window = {
  open(url, name, features) { opened.push([url, name, features]); return 'popup'; },
  VRPathProperties: [Tabs, HmdSettings],
  SystemNetworkStore: store,
  overlayStore: new OverlayStore(),
  SteamClient: {
    Input: { ControllerKeyboardSendText(k) { return k; } },
    OpenVR: { Keyboard: { RegisterForStatus() {}, SendText() {} },
      DeviceProperties: { RegisterForDevicePropertyChange() { return { unregister() {} }; } } },
    System: { Network: { Device: device } },
  },
};
globalThis.SteamClient = globalThis.window.SteamClient;
if (!globalThis.atob) {
  globalThis.atob = (s) => Buffer.from(s, 'base64').toString('binary');
  globalThis.btoa = (s) => Buffer.from(s, 'binary').toString('base64');
}
const patch = %s;
const out = [eval(patch), eval(patch)];
const msgs = %s;
// as steamui calls them: Connect(message), SetOptions(deviceId, message)
for (const [name, fn, s] of msgs)
  out.push([name, fn === 'Connect' ? device.Connect(s) : device.SetOptions(3, s), ...calls[calls.length - 1].slice(1)]);
const url = (flags, key) => 'about:blank?createflags=' + flags + '&browserType=2&vrOverlayKey=' + key;
const main = 'valve.steam.gamepadui.main';
for (const u of [url(0, main), url(2, main) + '&useragent=x', url(0, main + 'menu'), url(0, 'valve.steam.gamepadui.bar'), 'about:blank'])
  window.open(u, 'n', 'f');
out.push(opened);
out.push([[...store.m_mapNetworkAccessPoints].filter(([k, e]) => !e.isLoopback).map(([k]) => k), store.m_bIsConnectedToANetwork]);
out.push(new HmdSettings({ display_brightness_user_value: 0.5, motion_smoothing_value: false }).toObject());
console.log(JSON.stringify(out));
"""

# [name, type (1 wired, 2 Wi-Fi, 3 virtual), state (5 connected, 0 not present), addresses as the int32 Steam gives]
LO = ["lo", 3, 5, 0x7F000001]
USB = ["usb0", 1, 5, 0xC0A84D01 - (1 << 32)]


def run(tmp_path, messages, entries=(LO, USB), text=None):
    node = shutil.which("node")
    if not node:
        pytest.skip("no node")
    script = HARNESS % (json.dumps(entries), json.dumps(text or patch_text()), json.dumps(messages))
    (tmp_path / "harness.js").write_text(script, encoding="utf-8")
    r = subprocess.run([node, str(tmp_path / "harness.js")], capture_output=True, text=True, timeout=30)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


def test_strips_no6_from_connect_and_setoptions(tmp_path):
    connect = varint(1, 7) + ld(2, varint(1, 42)) + string(4, "pw") + ld(7, string(1, "no6"))
    connect_ok = varint(1, 7) + ld(2, varint(1, 42)) + string(4, "pw") + ld(7, string(1, "a"))
    connect_other = varint(1, 7) + ld(2, varint(1, 42)) + ld(7, varint(1, 5))
    # an int32 of -1 is a 10-byte varint, more than a JS number holds: the fields that stay keep their own bytes
    big = b"\x10" + b"\xff" * 9 + b"\x01"
    connect_big = big + ld(7, string(1, "no6") + big)
    setopts = ld(2, varint(1, 42) + varint(2, 1) + string(3, "no6"))
    msgs = [
        ["connect", "Connect", base64.b64encode(connect).decode()],
        ["connect_ok", "Connect", base64.b64encode(connect_ok).decode()],
        ["connect_other", "Connect", base64.b64encode(connect_other).decode()],
        ["connect_big", "Connect", base64.b64encode(connect_big).decode()],
        ["setopts", "SetOptions", base64.b64encode(setopts).decode()],
    ]
    out = run(tmp_path, msgs)
    assert out[0] == "patched patched patched patched patched patched patched"
    assert out[1] == "ok ok ok ok ok ok ok"
    assert out[2][1] == "connect"
    assert base64.b64decode(out[2][2]) == varint(1, 7) + ld(2, varint(1, 42)) + string(4, "pw")
    assert base64.b64decode(out[3][2]) == connect_ok
    assert base64.b64decode(out[4][2]) == connect_other
    assert base64.b64decode(out[5][2]) == big + ld(7, big)
    assert out[6][1] == "setoptions" and out[6][3] == 3
    assert base64.b64decode(out[6][2]) == ld(2, varint(1, 42) + varint(2, 1))


def test_usb_link_is_not_a_network(tmp_path):
    """#137: usb0 was "Wired connection 1", connected, and the first-run setup took it for a network."""
    assert run(tmp_path, [])[-2] == [[], False]


def test_real_networks_stay(tmp_path):
    wifi = ["wifi", 2, 5, 0xC0A80105 - (1 << 32)]
    dongle = ["dongle", 1, 5, 0xC0A84D02 - (1 << 32)]  # another wired device, even on the link's subnet
    no_address = ["down", 1, 2]
    assert run(tmp_path, [], [LO, USB, wifi, dongle, no_address])[-2] == [["wifi", "dongle", "down"], True]


def test_waits_for_steam_to_list_the_devices(tmp_path):
    assert run(tmp_path, [], [])[0].split()[-3] == "wait"


def test_motion_smoothing_switch_has_no_value(tmp_path):
    """#59: the switch does nothing here; the quick menu draws it only when the message has the value."""
    assert run(tmp_path, [])[-1] == {"display_brightness_user_value": 0.5}


def test_address_is_the_one_holo_wifi_gives():
    script = (Path(ROOT) / "device" / "holo-wifi.sh").read_text(encoding="utf-8")
    a, b, c, d = map(int, re.search(r"^Address=([\d.]+)/24$", script, re.M).group(1).split("."))
    assert "0x%x" % (a << 24 | b << 16 | c << 8 | d) in patch_text()


# Steam's hook for a device's property as steamui has it (chunk~5ad53110ba.js, 2026-12-22), without React: at each render
# the effect of the render before is undone (unregister), then done again with a new callback. The clock is made by hand.
LISTENERS = """
let now = 0, timers = [], nextId = 1;
const setTimeout = (fn, ms) => { timers.push({ id: nextId, at: now + ms, fn }); return nextId++; };
const clearTimeout = (id) => { timers = timers.filter((t) => t.id !== id); };
const advance = (ms) => {
  for (const end = now + ms; ;) {
    timers.sort((a, b) => a.at - b.at || a.id - b.id);
    if (!timers.length || timers[0].at > end) { now = end; return; }
    const t = timers.shift();
    now = t.at;
    t.fn();
  }
};
const log = { register: 0, unregister: 0 };
const live = new Map();
const props = { RegisterForDevicePropertyChange(device, prop, fn) {
  if (this !== props) throw new Error('called on something else');
  if (typeof fn !== 'function') throw new Error('no callback');
  const h = {};
  log.register++;
  live.set(h, [device, prop, fn]);
  return { unregister() { if (!live.delete(h)) throw new Error('twice'); log.unregister++; } };
} };
const change = (device, prop, v) => { for (const [d, p, fn] of [...live.values()]) if (d === device && p === prop) fn(v); };
const window = { SteamClient: { OpenVR: { DeviceProperties: props } } }, SteamClient = window.SteamClient;
const state = PATCHED ? eval(PATCH) : '';
const got = [];
const hooks = [];
for (const d of ['/user/head', '/user/hand/left', '/user/hand/right'])
  for (const p of [1, 2, 3, 4, 5, 6]) hooks.push({ d, p, off: null });
let n = 0;
const render = () => { n++; for (const h of hooks) {
  const mine = n;
  if (h.off) h.off.unregister();
  h.off = SteamClient.OpenVR.DeviceProperties.RegisterForDevicePropertyChange(h.d, h.p, (v) => got.push([mine, h.d, h.p, v]));
} };
const step = (fn) => { const a = { ...log }; got.length = 0; fn(); return [log.register - a.register, log.unregister - a.unregister]; };
const out = { state };
out.first = step(render);
out.click = step(() => { for (let i = 0; i < 5; i++) { render(); advance(100); } });
change('/user/hand/left', 2, 55);
out.heard = [...got];
out.quiet = step(() => advance(5000));
out.later = step(() => advance(60000));
got.length = 0;
change('/user/head', 6, 'x');
out.heardLater = [...got];
out.closed = step(() => { for (const h of hooks) h.off.unregister(); advance(5000); });
out.live = live.size;
got.length = 0;
change('/user/head', 6, 'y');
out.heardClosed = [...got];
console.log(JSON.stringify(out));
"""


def listeners(tmp_path, patched=True, patch=None):
    node = shutil.which("node")
    if not node:
        pytest.skip("no node")
    head = "const PATCHED = %s, PATCH = %s;\n" % (json.dumps(patched), json.dumps(patch or patch_text()))
    (tmp_path / "listeners.js").write_text(head + LISTENERS, encoding="utf-8")
    r = subprocess.run([node, str(tmp_path / "listeners.js")], capture_output=True, text=True, timeout=30)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


def test_device_property_listeners_stay_across_renders(tmp_path):
    """#47: each render of Steam's VR bar gave back every listener and asked for it again through the Steam client."""
    before = listeners(tmp_path, patched=False)
    assert before["click"] == [90, 90]  # 5 renders of 18 hooks: what Steam does by itself
    out = listeners(tmp_path)
    assert "patched" in out["state"].split()
    assert out["first"] == [18, 0]
    assert out["click"] == [0, 0]                       # nothing native while the page answers
    assert out["heard"] == before["heard"] == [[6, "/user/hand/left", 2, 55]]  # once, by the last render's callback
    assert out["quiet"] == [18, 18]                     # then each one asked for anew, once
    assert out["later"] == [0, 0]
    assert out["heardLater"] == before["heardLater"] == [[6, "/user/head", 6, "x"]]
    assert out["closed"] == [0, 18] and out["live"] == 0  # none is left behind
    assert out["heardClosed"] == []


def test_device_property_listeners_left_alone_when_they_look_different(tmp_path):
    text = patch_text().replace("'RegisterForDevicePropertyChange'", "'RegisterForSomethingElse'")
    out = listeners(tmp_path, patch=text)
    assert "no-device-properties" in out["state"].split()
    assert out["click"] == [90, 90]


def service():
    spec = importlib.util.spec_from_file_location("steamui_patch", PATCHER)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def test_the_dashboards_page_without_its_scale(tmp_path):
    """#47: with the switch, the page's window and no other is opened with DisableDPIScale; without it Steam's own calls go through."""
    m = service()
    asked = [u for u, *_ in run(tmp_path, [], text=m.patch(False))[-3]]
    out = run(tmp_path, [], text=m.patch(True))[-3]
    assert all(o[1:] == ["n", "f"] for o in out)
    assert asked[0].startswith("about:blank?createflags=0&") and asked[1].startswith("about:blank?createflags=2&")
    assert out[0][0] == asked[0].replace("createflags=0", "createflags=8388608")
    assert out[1][0] == asked[1].replace("createflags=2", "createflags=8388610")
    assert [o[0] for o in out[2:]] == asked[2:]


def test_a_flag_that_moved_is_left_alone(tmp_path):
    m = service()
    (tmp_path / "a.js").write_text("e[e.DisableDPIScale=16777216]=`DisableDPIScale`")
    assert not m.flag_known(str(tmp_path))
    (tmp_path / "b.js").write_text("e[e.DisableDPIScale=8388608]=`DisableDPIScale`")
    m.flag_known.cache_clear()
    assert m.flag_known(str(tmp_path))
