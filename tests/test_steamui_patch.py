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
import os
import re
import shutil
import socket
import struct
import subprocess
import threading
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
class XMLHttpRequest { open(method, url, ...more) { this.opened = [method, url, ...more]; return 'opened'; } }
// the bar of apps' own document, with Steam's two rules for its blue mark (2026-12-27)
const barRule = (selectorText, transform) => ({ selectorText, style: { transform } });
const bar = { made: [], createElement: () => ({}), head: { appendChild(e) { bar.made.push(e.textContent); } }, styleSheets: [
  { get cssRules() { throw new Error('another origin'); } },
  { cssRules: [barRule('.a::after', 'translateY(3px)'), barRule('.a:not(.b):not(:active)::after', 'translateY(6px)'), barRule('.c:not(.d)', 'translateY(6px)'), {}] }] };
// which applications run, as Steam's page keeps it (SteamUIStore.ScopeRunningApps and its window store, client 1798075442, 2026-12-27)
class WindowStore {
  constructor() { this.m_mapAppWindows = new Map(); }
  SetRunningAppWindowIDs(e, t) { this.m_mapAppWindows.set(e, { appid: e, focusedWindowID: 0, windowids: t }); }
  GetAppWindowIDs(e) { let t = this.m_mapAppWindows.get(e); return t ? t.windowids : []; }
  BHasAppWindow(e) { return this.GetAppWindowIDs(e).length != 0; }
  OnAppNoLongerRunning(e) { this.m_mapAppWindows.delete(e); }
}
const ui = {
  m_WindowStore: new WindowStore(), m_runningAppIDs: [], apps: [],
  ScopeRunningApps() {
    const runs = this.apps.filter((e) => e.status == 4 || e.status == 1 || this.m_WindowStore.BHasAppWindow(e.appid)).map((e) => e.appid);
    for (const e of this.m_runningAppIDs) if (!runs.includes(e)) this.m_WindowStore.OnAppNoLongerRunning(e);
    return this.m_runningAppIDs = runs;
  },
};
globalThis.window = {
  XMLHttpRequest, SteamUIStore: ui,
  g_PopupManager: { m_mapPopups: new Map([[1, { m_strName: 'valve.steam.gamepadui.barpopup.1_uid0', m_popup: {} }],
    [2, { m_strName: 'valve.steam.gamepadui.bar.64900000_uid0', m_popup: { document: bar } }]]) },
  UpdateStore: { m_updater: { m_updateState: { update_check_results: [] } } },
  VRPathProperties: [Tabs, HmdSettings],
  SystemNetworkStore: store,
  overlayStore: new OverlayStore(),
  SteamClient: {
    Input: { ControllerKeyboardSendText(k) { return k; } },
    OpenVR: { Keyboard: { RegisterForStatus(fn) { globalThis.keyboardStatus = fn; }, SendText(k) { calls.push(['vr', k]); } },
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
out.push([[...store.m_mapNetworkAccessPoints].filter(([k, e]) => !e.isLoopback).map(([k]) => k), store.m_bIsConnectedToANetwork]);
out.push(new HmdSettings({ display_brightness_user_value: 0.5, motion_smoothing_value: false }).toObject());
out.splice(-2, 0, bar.made);
console.log(JSON.stringify(out));
"""

# [name, type (1 wired, 2 Wi-Fi, 3 virtual), state (5 connected, 0 not present), addresses as the int32 Steam gives]
LO = ["lo", 3, 5, 0x7F000001]
USB = ["usb0", 1, 5, 0xC0A84D01 - (1 << 32)]


def run(tmp_path, messages, entries=(LO, USB)):
    node = shutil.which("node")
    if not node:
        pytest.skip("no node")
    script = HARNESS % (json.dumps(entries), json.dumps(patch_text()), json.dumps(messages))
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
    assert out[0] == "patched patched patched patched patched patched patched patched patched"
    assert out[1] == "ok ok ok ok ok ok ok ok ok"
    assert out[2][1] == "connect"
    assert base64.b64decode(out[2][2]) == varint(1, 7) + ld(2, varint(1, 42)) + string(4, "pw")
    assert base64.b64decode(out[3][2]) == connect_ok
    assert base64.b64decode(out[4][2]) == connect_other
    assert base64.b64decode(out[5][2]) == big + ld(7, big)
    assert out[6][1] == "setoptions" and out[6][3] == 3
    assert base64.b64decode(out[6][2]) == ld(2, varint(1, 42) + varint(2, 1))


def test_a_key_is_typed_whatever_the_page_was_told_of_the_keyboard(tmp_path):
    """A keyboard that was open before the patch ran typed nothing until it was opened again (2026-12-26)."""
    script = HARNESS % (json.dumps([LO, USB]), json.dumps(patch_text()), "[]")
    script = script.rsplit("console.log", 1)[0] + """
const input = window.SteamClient.Input, type = (k) => { calls.length = 0; const r = input.ControllerKeyboardSendText(k); return calls.length ? calls[0] : ['x11', r]; };
const got = [type('a'), type('\\x02')];                 // nothing was told
keyboardStatus(true, 13, '', 0, true); got.push(type('b'), type('\\x01'));
keyboardStatus(true, 13, '', 0, false); got.push(type('c'));   // it types elsewhere: as Steam does it
keyboardStatus(false, 13, '', 0, true); got.push(type('d'), type(''));
console.log(JSON.stringify(got));"""
    assert node(tmp_path, script) == [["vr", "a"], ["vr", "\b"], ["vr", "b"], ["vr", "\n"], ["x11", "c"], ["vr", "d"], ["x11", ""]]


def test_usb_link_is_not_a_network(tmp_path):
    """#137: usb0 was "Wired connection 1", connected, and the first-run setup took it for a network."""
    assert run(tmp_path, [])[-2] == [[], False]


def test_real_networks_stay(tmp_path):
    wifi = ["wifi", 2, 5, 0xC0A80105 - (1 << 32)]
    dongle = ["dongle", 1, 5, 0xC0A84D02 - (1 << 32)]  # another wired device, even on the link's subnet
    no_address = ["down", 1, 2]
    assert run(tmp_path, [], [LO, USB, wifi, dongle, no_address])[-2] == [["wifi", "dongle", "down"], True]


def test_waits_for_steam_to_list_the_devices(tmp_path):
    assert run(tmp_path, [], [])[0].split()[4] == "wait"


def test_motion_smoothing_switch_has_no_value(tmp_path):
    """#59: the switch does nothing here; the quick menu draws it only when the message has the value."""
    assert run(tmp_path, [])[-1] == {"display_brightness_user_value": 0.5}


def test_no_blue_line_under_an_app_that_is_not_selected(tmp_path):
    """Its mark goes 2 px lower, once; the selected app's rule and the page's others are left alone."""
    assert run(tmp_path, [])[-3] == [".a:not(.b):not(:active)::after { transform: translateY(8px) !important; }"]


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


def node(tmp_path, script):
    exe = shutil.which("node")
    if not exe:
        pytest.skip("no node")
    (tmp_path / "t.js").write_text(script, encoding="utf-8")
    r = subprocess.run([exe, str(tmp_path / "t.js")], capture_output=True, text=True, timeout=30)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


# --- one that fails takes no other with it, and the journal says what each did ---

def test_a_part_that_fails_is_alone(tmp_path):
    """After an update of Steam a hook may throw: the others are applied all the same."""
    broken = patch_text().replace("const input = window.SteamClient?.Input", "window.Gone.further(); const input = window.SteamClient?.Input")
    assert broken != patch_text()
    script = HARNESS % (json.dumps([LO, USB]), json.dumps(broken), json.dumps([]))
    assert node(tmp_path, script)[0] == "patched error" + " patched" * (len(service().PARTS) - 2)


def test_a_closed_game_is_not_a_running_one(tmp_path):
    """#225: Steam's page is told of a window 0 for a VR game, which is none, and kept the game for it after its end."""
    games = """
const vr = { appid: 7, status: 4 }, flat = { appid: 8, status: 11 };
ui.apps = [vr, flat];
ui.m_WindowStore.SetRunningAppWindowIDs(7, [0]);
ui.m_WindowStore.SetRunningAppWindowIDs(8, [0, 52]);  // (a window of its own, though its process has another number)
const said = [ui.ScopeRunningApps()];
vr.status = 11;
said.push(ui.ScopeRunningApps(), [...ui.m_WindowStore.m_mapAppWindows.keys()]);
console.log(JSON.stringify(said));
"""
    script = HARNESS % (json.dumps([LO, USB]), json.dumps(patch_text()), json.dumps([]))
    assert node(tmp_path, script.replace("console.log(JSON.stringify(out));", games)) == [[7, 8], [8], [8]]
    without = script.replace("const out = [eval(patch), eval(patch)];", "const out = ['', ''];")
    assert node(tmp_path, without.replace("console.log(JSON.stringify(out));", games)) == [[7, 8], [7, 8], [7, 8]]  # (Steam's own)


def test_a_line_for_each_patch_and_start(tmp_path, monkeypatch):
    m, lines = service(), []
    monkeypatch.setattr(m, "STEAM", str(tmp_path))
    (tmp_path / "package").mkdir()
    (tmp_path / "package" / "steam_client_x.manifest").write_text('"linuxarm64"\n{\n\t"version"\t\t"1797911173"\n')
    r = m.Report(lines.append)
    r.started("ws://a")
    r.parts("wait patched patched patched wait no-motion-smoothing patched wait wait")
    assert len(lines) == 5 and all(x.startswith("Steam 1797911173: ") for x in lines)
    assert sum(x.endswith(": applied") for x in lines) == 4 and ": not needed: " in lines[3]
    r.parts("ok ok ok ok wait no-motion-smoothing ok wait wait")
    r.parts("ok ok ok ok wait no-motion-smoothing ok wait wait")
    assert len(lines) == 6 and lines[5] == "Steam 1797911173: %s: applied" % m.PARTS[0]
    r.waits[m.PARTS[4]] -= m.WAIT_S + 1
    r.parts("ok ok ok ok wait no-motion-smoothing ok wait wait")
    r.parts("ok ok ok ok wait no-motion-smoothing ok wait wait")
    assert len(lines) == 7 and m.PARTS[4] + ": not found: " in lines[6]
    r.parts("ok ok no-device-properties ok patched no-motion-smoothing ok wait wait")
    assert m.PARTS[2] + ": not found: " in lines[7] and lines[8].endswith(m.PARTS[4] + ": applied")
    r.parts("wait wait wait wait wait wait wait wait wait")  # its page is loaded again, hours later: nothing to say yet
    assert len(lines) == 9
    # an update, and Steam starts again: its version, and every line again
    (tmp_path / "package" / "steam_client_x.manifest").write_text('"linuxarm64"\n{\n\t"version"\t\t"1799999999"\n')
    del lines[:]
    r.started("ws://b")
    r.parts("exception: SyntaxError")
    assert len(lines) == 9 and all(x.startswith("Steam 1799999999: ") and ": not found: " in x for x in lines)


def test_the_connection_stays_through_silence_pings_and_pieces():
    """A wait that ends in the middle of a frame must lose nothing."""
    m = service()
    srv = socket.create_server(("127.0.0.1", 0))
    go = threading.Event()
    seen = []

    def frame(data, kind=1, last=True):
        n = len(data)
        return bytes([(0x80 if last else 0) | kind]) + (bytes([n]) if n < 126 else bytes([126]) + struct.pack(">H", n)) + data

    def serve():
        c, _ = srv.accept()
        got = b""
        while b"\r\n\r\n" not in got:
            got += c.recv(4096)
        c.sendall(b"HTTP/1.1 101 Switching Protocols\r\n\r\n" + frame(b"beat", 9))
        big = frame(json.dumps({"method": "Page.frameNavigated", "params": {"x": "y" * 300}}).encode())
        c.sendall(big[:150])
        go.wait(5)
        c.sendall(big[150:])
        c.settimeout(5)
        got = b""
        while b"\x8a" not in got[:1] or len(got) < 10 + 6:  # the pong (masked, 4 bytes), then the call
            got += c.recv(4096)
        seen.append(got[0])
        c.sendall(frame(b'{"method":"A"}') + frame(b'{"id":1,', last=False) + frame(b'"result":{"ok":1}}', 0) + frame(b"", 8))
    t = threading.Thread(target=serve, daemon=True)
    t.start()
    p = m.Page("ws://127.0.0.1:%d/devtools/page/1" % srv.getsockname()[1], timeout=0.3)
    with pytest.raises(socket.timeout):
        p.message()
    go.set()
    p.s.settimeout(5)
    assert p.message()["params"]["x"] == "y" * 300
    assert p.call("Page.enable") == {"ok": 1}  # the event before the answer is passed over
    with pytest.raises(OSError):
        p.message()
    p.close()
    t.join(5)
    srv.close()
    assert seen == [0x8A]


# --- what an update brings: our releases' texts in the place of the Frame's (2026-12-26) ---

RELEASE = {"id": 401, "tag_name": "v0.1.0", "name": "0.1.0", "draft": False, "prerelease": False, "published_at": "2026-12-26T20:10:00Z",
           "updated_at": "2026-12-26T20:30:00Z",
           "body": '<p align="center">\n<a href="x">Download</a>\n</p>\r\n<!-- notes -->\n# First **release**\n\nIt runs `SteamVR`.\n\n- one\n  goes on\n'
                   '- [two](https://example.org/a)\n\n---\nEnd\n\n## Install\n\nPlug it in\n'}
TEST = dict(RELEASE, id=77, tag_name="test", name="Test version (03289b6)", prerelease=True, published_at="2026-12-15T00:00:00Z",
            updated_at="2026-12-26T18:00:00Z", body="- newer")
OLD = dict(RELEASE, id=300, tag_name="v0.0.9", published_at="2026-12-01T00:00:00Z", body="old")


def test_a_release_becomes_an_announcement():
    m = service()
    e = m.announcement(RELEASE)
    assert e["announcement_body"]["body"] == ('[h1]First [b]release[/b][/h1][p]It runs SteamVR.[/p][list][*][p]one goes on[/p][/*]'
                                              '[*][p][url="https://example.org/a"]two[/url][/p][/*][/list][p]End[/p]')
    assert (e["event_name"], e["rtime32_start_time"], e["q1_test"]) == ("SteamOS 0.1.0 for Quest 1", 1798315800, False)
    t = m.announcement(TEST)
    assert t["event_name"] == "SteamOS for Quest 1, test version 03289b6" and t["q1_test"]
    assert t["rtime32_start_time"] == 1798308000  # when its files changed, not when it was first made
    gids = [x for r in (RELEASE, TEST, OLD) for x in (m.announcement(r)["gid"], m.announcement(r)["announcement_body"]["gid"])]
    assert len(set(gids)) == 6 and all(re.fullmatch(r"\d{19}", g) for g in gids)


def asked(tmp_path, there, queries, gone="", base="https://store.steampowered.com/events/ajaxgetadjacentpartnerevents/?"):
    """The names of the events answered for each query, None for one that goes to Valve"""
    m = service()
    notes = sorted((m.announcement(r) for r in (RELEASE, TEST, OLD)), key=lambda e: -e["rtime32_start_time"])
    script = HARNESS % (json.dumps([LO, USB]), json.dumps(patch_text()), "[]")
    script = script.rsplit("console.log", 1)[0] + """
window.__q1Notes.list = %s;
window.__q1Notes.gone = %s;
window.UpdateStore.m_updater.m_updateState.update_check_results = %s;
console.log(JSON.stringify(%s.map((url) => {
  const x = new XMLHttpRequest();
  if (x.open('GET', url, true) !== 'opened' || x.opened[0] !== 'GET' || x.opened[2] !== true) throw new Error('not as it was called');
  if (x.opened[1] === url) return null;
  const [head, data] = [x.opened[1].slice(0, x.opened[1].indexOf(',')), x.opened[1].slice(x.opened[1].indexOf(',') + 1)];
  if (head !== 'data:application/json;charset=utf-8') throw new Error(head);
  const a = JSON.parse(decodeURIComponent(data));
  if (a.success !== 1) throw new Error('no success');
  return a.events.map((e) => e.event_name);
})));""" % (json.dumps(notes), json.dumps(gone), json.dumps([dict(zip(("type", "available", "version"), t)) for t in there]), json.dumps([base + q for q in queries]))
    return node(tmp_path, script)


SYSTEM = "appid=4165890&count_before=0&count_after=%s&require_tags=patchnotes,%s"
CLIENT = "appid=593110&count_before=0&count_after=1&event_type_filter=12,14"
OURS, OURS_TEST, OURS_OLD = "SteamOS 0.1.0 for Quest 1", "SteamOS for Quest 1, test version 03289b6", "SteamOS 0.0.9 for Quest 1"


def test_each_update_shows_its_own_note(tmp_path):
    stable, preview = SYSTEM % (1, "stablechannel"), SYSTEM % (1, "previewchannel")
    q = [stable, preview, CLIENT]
    assert asked(tmp_path, [(1, False), (2, True)], q) == [[OURS], [OURS_TEST], []]   # ours alone: never the client's newer note
    assert asked(tmp_path, [(1, True), (2, False)], q) == [[], [], None]              # Steam's alone: Valve's own answer
    assert asked(tmp_path, [(1, True), (2, True)], q) == [[OURS], [OURS_TEST], None]
    assert asked(tmp_path, [], q) == [[OURS], [OURS_TEST], None]


def test_an_update_never_shows_another_versions_note(tmp_path):
    # 2026-12-27: Steam had found acfe945, and the note under it was that of the test version before
    stable, preview = SYSTEM % (1, "stablechannel"), SYSTEM % (1, "previewchannel")
    assert asked(tmp_path, [(2, True, "03289b6")], [preview]) == [[OURS_TEST]]
    assert asked(tmp_path, [(2, True, "v0.1.0")], [stable]) == [[OURS]]
    assert asked(tmp_path, [(2, True, "acfe945")], [preview, SYSTEM % (10, "previewchannel")]) == [[], [OURS, OURS_TEST, OURS_OLD]]
    # found, and replaced by a newer test version since: the text there is of the one that the update installs
    assert asked(tmp_path, [(2, True, "acfe945")], [preview], gone="acfe945") == [[OURS_TEST]]
    assert asked(tmp_path, [(2, True, "acfe945")], [preview], gone="fe3ae0d") == [[]]


def test_the_note_of_an_update_that_was_found_is_asked_for_at_once(tmp_path, monkeypatch):
    m, status, asks = service(), tmp_path / "status.json", []
    n = m.Notes(str(tmp_path / "notes.json"), str(status))
    monkeypatch.setattr(m, "evaluate", lambda *a: None)
    monkeypatch.setattr(m.threading, "Thread", lambda target, daemon: type("T", (), {"start": lambda self: asks.append(1)})())
    n.list, now = [m.announcement(TEST), m.announcement(RELEASE)], m.time.monotonic()

    def push(last):
        n.next, n.last, n.busy = now + 3000, now + last, False
        asks.clear()
        n.push("ws://a", None)
        return len(asks)
    assert push(-600) == 0  # no check was made
    for found, behind in (("03289b6", 0), ("v0.1.0", 0), (None, 0), ("acfe945", 1), ("v0.1.1", 1)):
        status.write_text(json.dumps({"op": "check", "rc": 0, "version": found}))
        assert push(-600) == behind, found
        assert push(-5) == 0  # just asked: GitHub has a limit
    status.write_text("[")
    assert push(-600) == 0


def test_an_update_that_was_replaced_since_shows_the_newer_note(tmp_path, monkeypatch):
    # 2026-12-27: fe3ae0d found at 21:24, d196c96 its successor: no text for the first ever comes, and there was none under the update
    m, status, kept, asks, page = service(), tmp_path / "status.json", tmp_path / "notes.json", [], []
    n = m.Notes(str(kept), str(status))
    monkeypatch.setattr(m, "evaluate", lambda url, js: page.append(js) or "")
    monkeypatch.setattr(m.threading, "Thread", lambda target, daemon: type("T", (), {"start": lambda self: asks.append(1)})())
    n.list = [m.announcement(TEST)]
    status.write_text(json.dumps({"op": "check", "rc": 0, "version": "fe3ae0d"}))
    kept.write_text("[]")
    now, mono = 1798400000, m.time.monotonic()
    for age, gone in ((-1200, None), (5, None), (300, "fe3ae0d")):  # the texts' age against the find's
        os.utime(status, (now, now))
        os.utime(kept, (now + age, now + age))
        n.next, n.last, n.busy = mono + 3000, mono - 600, False
        asks.clear(), page.clear()
        n.push("ws://a", lambda *a: None)
        assert n.gone() == gone and len(asks) == (gone is None)
        assert any('n.gone = "%s"' % (gone or "") in js for js in page)
    status.write_text(json.dumps({"op": "check", "rc": 0, "version": "03289b6"}))
    assert n.gone() is None and n.behind() is None


def test_the_list_of_notes_and_one_of_them(tmp_path):
    gid = service().announcement(RELEASE)["gid"]
    q = [SYSTEM % (10, "stablechannel"), SYSTEM % (10, "previewchannel"), SYSTEM % (1, "stablechannel") + "&gidevent=" + gid,
         SYSTEM % (0, "stablechannel") + "&gidevent=1"]
    assert asked(tmp_path, [(1, True), (2, False)], q) == [[OURS, OURS_OLD], [OURS, OURS_TEST, OURS_OLD], [OURS, OURS_OLD], []]


def test_every_other_request_is_left_alone(tmp_path):
    there = [(2, True)]
    assert asked(tmp_path, there, ["appid=440&count_after=1", "appid=4165890&count_after=1", CLIENT.replace("after=1", "after=10")]) == [None] * 3
    assert asked(tmp_path, there, [SYSTEM % (1, "stablechannel")], base="https://store.steampowered.com/events/other/?") == [None]
    assert asked(tmp_path, there, [""], base="/not/a/whole/address") == [None]


def test_the_notes_are_kept_and_given_once(tmp_path, monkeypatch):
    m, page, said = service(), {"mark": ""}, []
    kept = tmp_path / "c" / "notes.json"
    n = m.Notes(str(kept))
    answer = [json.dumps([OLD, dict(RELEASE, draft=True), RELEASE])]

    class Reply:
        def __init__(self, *a, **k):
            if not answer[0]:
                raise OSError("no network")

        def __enter__(self):
            return self

        def __exit__(self, *a):
            pass

        def read(self, *a):
            return answer[0]
    monkeypatch.setattr(m.urllib.request, "urlopen", Reply)
    n.fetch()
    assert [e["event_name"] for e in n.list] == [OURS, OURS_OLD] and n.next > m.time.monotonic() + 3000
    # GitHub away, or with something else to say: the last ones stay, and it is asked again soon
    for a in ("", '{"message": "rate limit"}', "<html>"):
        answer[0] = a
        n.fetch()
        assert len(n.list) == 2 and not n.busy and n.next < m.time.monotonic() + 200
    assert len(m.Notes(str(kept)).list) == 2 and m.Notes(str(tmp_path / "none")).list == []

    def evaluate(url, js):
        if "n.mark =" in js:
            page["mark"] = json.loads(re.search(r"n\.mark = (\".*?\");", js)[1])
        return page["mark"]
    monkeypatch.setattr(m, "evaluate", evaluate)
    n.push("ws://a", lambda *a: said.append(a))
    n.push("ws://a", lambda *a: said.append(a))
    assert len(said) == 1
    page["mark"] = None  # the page has no patch yet
    n.push("ws://a", lambda *a: said.append(a))
    page["mark"] = ""  # loaded again
    n.push("ws://a", lambda *a: said.append(a))
    assert len(said) == 2


# --- Steam without its page in VR (issue #291) ---

def test_steam_without_its_page_in_vr_is_started_again_once(tmp_path, monkeypatch):
    m, now, said, up = service(), [0], [], {"vrdashboard"}
    monkeypatch.setattr(m, "running", lambda *names: bool(up & set(names)))
    flag = tmp_path / "no-vr-page"
    vr = m.VrPage(said.append, str(flag), lambda: now[0])
    desktop, right = ["SharedJSContext", "Steam", "Steam Root Menu"], ["SharedJSContext", "SteamVR", "SteamVR - Keyboard"]

    def after(seconds, titles):
        now[0] += seconds
        vr.look(titles)
        return flag.exists()
    # it comes late, it goes as SteamVR starts over, and Steam is not there yet
    assert not after(0, desktop) and not after(m.NO_PAGE_S - 1, desktop) and not after(5, right) and not after(m.NO_PAGE_S - 1, desktop)
    assert not after(5, []) and not after(600, []) and not after(5, desktop)
    up.clear()
    assert not after(600, desktop)  # SteamVR is not running: no page to miss
    up.add("vrdashboard")
    assert not after(5, desktop) and not after(m.NO_PAGE_S - 1, desktop)
    for played in ("encore-cli", "vrlink", "streaming_client"[:15], "wineserver"):
        up.add(played)
        assert not after(600, desktop)  # not under a game
        up.discard(played)
    assert after(5, desktop) and len(said) == 1
    flag.unlink()
    assert not after(600, desktop) and len(said) == 1  # once: the restart ends this program too


def test_steam_is_started_again_twice_an_hour_at_most(tmp_path):
    text = (Path(ROOT) / "device/holo-frame-perf.sh").read_text(encoding="utf-8")
    assert "RuntimeDirectory=q1-steamui-patch\n" in text and "PathExists=/run/q1-steamui-patch/no-vr-page\n" in text
    assert re.search(r"^systemctl enable .*quest1-steam-page\.path", text, re.M)
    if not shutil.which("sh") or not os.path.exists("/proc/uptime"):
        pytest.skip("needs Linux")
    script = text.split("cat > /usr/local/sbin/quest1-steam-page <<'EOF'\n")[1].split("\nEOF\n")[0]
    for real in ("/run/q1-steamui-patch/no-vr-page", "/etc/steamos-oobe-image", "/home/steamos/.local/share/Steam/config/loginusers.vdf", "/proc/uptime"):
        script = script.replace(real, str(tmp_path / real.rsplit("/", 1)[1]))
    (tmp_path / "s").write_text(script)
    (tmp_path / "systemctl").write_text("#!/bin/sh\necho RESTART $*\n")
    (tmp_path / "systemctl").chmod(0o755)

    def run(uptime):
        (tmp_path / "uptime").write_text("%d.25 9.00\n" % uptime)
        (tmp_path / "no-vr-page").write_text("")
        out = subprocess.run(["sh", str(tmp_path / "s")], capture_output=True, text=True, check=True, timeout=10,
                             env=dict(os.environ, PATH="%s:%s" % (tmp_path, os.environ["PATH"]), TIMES=str(tmp_path / "times"))).stdout
        assert not (tmp_path / "no-vr-page").exists()  # else the .path unit asks again at once
        return "RESTART restart steam.service" in out
    assert not run(100)  # nobody has signed in yet
    (tmp_path / "loginusers.vdf").write_text('"AccountName"\t"x"')
    assert run(200) and run(400) and not run(500) and not run(3700) and run(3900) and not run(3950) and run(8000)
    (tmp_path / "steamos-oobe-image").write_text("")
    assert not run(90000)


# --- a Windows game runs with our tool unless somebody chose another (2026-12-29) ---

COMPAT = """
const set = [], store = {};
globalThis.localStorage = { getItem: (k) => store[k] ?? null, setItem: (k, v) => { store[k] = v; } };
const tools = { 1: ['proton-stable', 85], 2: ['proton_11-arm64', 250], 3: ['', 0], 4: ['proton-experimental', 100], 5: ['proton-stable', 85], 6: ['SteamLinuxRuntime_sniper', 100],
  7: ['proton-stable', 85] };
const app = (appid, app_type, installed = true) => ({ appid, app_type, local_per_client_data: { installed } });
const load = () => { globalThis.window = {
  SteamClient: { Apps: {
    SpecifyCompatTool: (id, t) => { set.push([id, t]); tools[id] = t ? [t, 250] : ['proton-stable', 85]; },
    RegisterForAppDetails: (id, f) => { f({ strCompatToolName: tools[id][0], nCompatToolPriority: tools[id][1] }); return { unregister() {} }; } } },
  appStore: { allApps: [app(1, 1), app(2, 1), app(3, 1), app(4, 8), app(5, 1, false), app(6, 1), app(7, 4), app(2147483649, 1073741824)] } }; };
load();
const look = (ready) => (0, eval)(%s.replace('%%s', ready));
const out = [];
const step = (what) => { out.push([what, set.splice(0)]); };
%s
console.log(JSON.stringify(out));
"""


def compat(tmp_path, steps):
    return node(tmp_path, COMPAT % (json.dumps(service().COMPAT), steps))


def test_a_windows_game_gets_our_tool_once_and_a_choice_is_kept(tmp_path):
    out = compat(tmp_path, """
      step(look('true'));
      step(look('true'));
      tools[1] = ['proton-stable', 85];                                      // "Force the use of..." is unticked
      load(); step(look('true'));                                            // ... and Steam's page is loaded again
      window.appStore.allApps[4].local_per_client_data.installed = true;     // a game is installed
      step(look('true'));
    """)
    ours = "quest1-sarek"
    assert out == [["ok 1 4", [[1, ours], [4, ours]]], ["ok ", []], ["ok ", []], ["ok 5", [[5, ours]]]]


def test_without_proton_a_game_gets_steams_choice_back(tmp_path):
    """Steam then fetches Proton by itself, and the game is given our tool again."""
    out = compat(tmp_path, """
      step(look('true')); step(look('false')); step(look('false')); step(look('true'));
    """)
    assert [o[1] for o in out] == [[[1, "quest1-sarek"], [4, "quest1-sarek"]], [[1, ""], [4, ""]], [], [[1, "quest1-sarek"], [4, "quest1-sarek"]]]


def test_a_steam_without_the_call_is_left_alone(tmp_path):
    assert compat(tmp_path, "delete window.SteamClient.Apps.SpecifyCompatTool; step(look('true'));") == [["wait", []]]


def test_the_tool_is_filled_when_proton_is_new(tmp_path):
    import sys
    m, now = service(), [100.0]
    ran = tmp_path / "ran"
    make = (sys.executable, "-c", "open(%r, 'a').write('x')" % str(ran))
    c = m.Compat(str(tmp_path).replace("\\", "/"), make, lambda: now[0])
    tool, proton = tmp_path / "compatibilitytools.d/quest1-sarek", tmp_path / "steamapps/common/Proton 11.0 (ARM64)"
    inside = "files/lib/wine/dxvk/aarch64-windows"
    tool.mkdir(parents=True)
    c.fill()
    assert not ran.exists() and c.ready() is None
    now[0] += c.GONE_S
    assert c.ready() is False
    (proton / inside).mkdir(parents=True)
    (proton / "version").write_text("1")
    c.fill()
    c.fill()
    assert ran.read_text() == "x"  # (Steam still writes it: tried again, not at once)
    now[0] += c.AGAIN_S
    c.fill()
    assert ran.read_text() == "xx"
    (tool / inside).mkdir(parents=True)
    (tool / inside / "dxgi.dll").write_text("")
    (tool / "made-from").write_text("1")
    now[0] += c.AGAIN_S
    c.fill()
    assert ran.read_text() == "xx" and c.ready() is True


# --- Linux games made for PCs ---------------------------------------------------------------------------------------------

def test_linux_games_get_the_headsets_graphics_once(tmp_path):
    """Those in an x86 runtime of Steam's, and nothing that somebody has set."""
    out = node(tmp_path, """
    const set = [], store = {};
    globalThis.localStorage = { getItem: (k) => store[k] ?? null, setItem: (k, v) => { store[k] = v; } };
    const tools = { 1: ['steamlinuxruntime_sniper', ''], 2: ['steamlinuxruntime_4-arm64', ''], 3: ['quest1-sarek', ''], 4: ['SteamLinuxRuntime', 'Multiblock:0'], 5: ['', ''] };
    const load = () => { globalThis.window = {
      SteamClient: { Apps: {
        SpecifyCompatExperiment: (id, x) => { set.push([id, x]); tools[id][1] = x; },
        RegisterForAppDetails: (id, f) => { f({ strCompatToolName: tools[id][0], strCompatExperiment: tools[id][1] }); return { unregister() {} }; } } },
      appStore: { allApps: [1, 2, 3, 4, 5].map((appid) => ({ appid, app_type: 1, local_per_client_data: { installed: true } })) } }; };
    load();
    const out = [], look = () => { out.push([(0, eval)(%s), set.splice(0)]); };
    look(); tools[1][1] = ''; load(); look();
    delete window.SteamClient.Apps.SpecifyCompatExperiment; look();
    console.log(JSON.stringify(out));
    """ % json.dumps(service().THUNKS))
    assert out == [["ok 1", [[1, "ThunksDB_GL:1,ThunksDB_Vulkan:1"]]], ["ok ", []], ["wait", []]]


def test_the_download_for_linux_games_is_shown_once_for_each_state(tmp_path, monkeypatch):
    m, asked, said = service(), [], []
    monkeypatch.setattr(m, "evaluate", lambda url, expr, timeout=5.0: asked.append(expr) or ("ok " if "SpecifyCompatExperiment" in expr else "shown"))
    status = tmp_path / "status.json"
    g = m.LinuxGames(str(status))

    def push(**s):
        if s:
            status.write_text(json.dumps(s))
        del asked[:]
        g.push("url", lambda *a: said.append(a))
        return [a.rsplit("})(", 1)[1] for a in asked if "DisplayClientNotification" in a]
    assert push() == [] and asked == []  # switched off: no file
    assert push(state="ready", fetched=0) == [] and len(asked) == 1  # a start of the headset
    assert "90 MB" in push(state="fetching", total=90400000)[0]
    assert push(state="fetching", total=90400000, done=5) == [] and asked == []  # (no game is touched before all is there)
    assert "200 MB more" in push(state="no-room", message="Linux games need 200 MB more room")[0]
    assert "Ready" in push(state="ready", fetched=618)[0] and push() == []
