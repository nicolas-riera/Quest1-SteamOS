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
globalThis.window = {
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
out.push([[...store.m_mapNetworkAccessPoints].filter(([k, e]) => !e.isLoopback).map(([k]) => k), store.m_bIsConnectedToANetwork]);
out.push(new HmdSettings({ display_brightness_user_value: 0.5, motion_smoothing_value: false }).toObject());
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
    assert out[0] == "patched patched patched patched patched patched"
    assert out[1] == "ok ok ok ok ok ok"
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
    assert run(tmp_path, [], [])[0].split()[-2] == "wait"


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
    assert node(tmp_path, script)[0] == "patched error patched patched patched patched"


def test_a_line_for_each_patch_and_start(tmp_path, monkeypatch):
    m, lines = service(), []
    monkeypatch.setattr(m, "STEAM", str(tmp_path))
    (tmp_path / "package").mkdir()
    (tmp_path / "package" / "steam_client_x.manifest").write_text('"linuxarm64"\n{\n\t"version"\t\t"1797911173"\n')
    r = m.Report(lines.append)
    r.started("ws://a")
    r.parts("wait patched patched patched wait no-motion-smoothing")
    assert len(lines) == 4 and all(x.startswith("Steam 1797911173: ") for x in lines)
    assert sum(x.endswith(": applied") for x in lines) == 3 and ": not needed: " in lines[3]
    r.parts("ok ok ok ok wait no-motion-smoothing")
    r.parts("ok ok ok ok wait no-motion-smoothing")
    assert len(lines) == 5 and lines[4] == "Steam 1797911173: %s: applied" % m.PARTS[0]
    r.waits[m.PARTS[4]] -= m.WAIT_S + 1
    r.parts("ok ok ok ok wait no-motion-smoothing")
    r.parts("ok ok ok ok wait no-motion-smoothing")
    assert len(lines) == 6 and m.PARTS[4] + ": not found: " in lines[5]
    r.parts("ok ok no-device-properties ok patched no-motion-smoothing")
    assert m.PARTS[2] + ": not found: " in lines[6] and lines[7].endswith(m.PARTS[4] + ": applied")
    r.parts("wait wait wait wait wait wait")  # its page is loaded again, hours later: nothing to say yet
    assert len(lines) == 8
    # an update, and Steam starts again: its version, and every line again
    (tmp_path / "package" / "steam_client_x.manifest").write_text('"linuxarm64"\n{\n\t"version"\t\t"1799999999"\n')
    del lines[:]
    r.started("ws://b")
    r.parts("exception: SyntaxError")
    assert len(lines) == 6 and all(x.startswith("Steam 1799999999: ") and ": not found: " in x for x in lines)


# --- the dashboard's page at 1280x720 ---

ENUM = b"e[e.TransparentParentWindow=4194304]=`TransparentParentWindow`,e[e.DisableDPIScale=%s]=`DisableDPIScale`,e[e.ForceBrowserVisible=16777216]=`x`"
USES = b"browserType:no.EBrowserType_OpenVROverlay,eCreationFlags:Ko.DisableDPIScale,strVROverlayKey:`a`+(b?Ko.DisableDPIScale:0)"


@pytest.mark.parametrize("text, value", [
    (ENUM % b"8388608", 8388608),                                               # Steam 1797911173
    (ENUM.replace(b"e[e.", b"$t[$t.") % b"8388608", 8388608),                    # another variable
    (ENUM % b"16777216", 16777216),                                             # another value
    (ENUM % b"0x800000", 8388608), (ENUM % b"1<<23", 8388608), (ENUM % b"8.388608e6", 8388608), (ENUM % b"1e3", 0),
    (b'e[ e["DisableDPIScale"] = 8388608 ] = "DisableDPIScale"', 8388608),       # not minified
    (b"const f={Hidden:16,DisableDPIScale:8388608,x:1}", 8388608),               # an object
    (ENUM % b"8388608" + b";" + ENUM % b"8388608", 8388608),                    # twice the same
    (ENUM % b"8388608" + b";" + ENUM % b"4096", 0),                             # two values
    (ENUM % b"8388609", 0), (ENUM % b"0", 0), (ENUM % b"2147483648", 0), (ENUM % b"1<<99999", 0),
    (ENUM.replace(b"DisableDPIScale", b"NoDPIScale") % b"8388608", 0),           # gone
    (b"", 0),                                                                    # only used, its value elsewhere
])
def test_the_flags_value_comes_from_steams_scripts(tmp_path, text, value):
    m = service()
    (tmp_path / "steamui" / "sub").mkdir(parents=True)
    (tmp_path / "steamui" / "empty.js").write_bytes(b"")
    (tmp_path / "steamui" / "chunk~1.js").write_bytes(USES)
    (tmp_path / "steamui" / "sub" / "chunk~2.js").write_bytes(b"var a=1;" + text + b";var b=2;")
    got, why = m.flag_value(str(tmp_path))
    assert got == value and (why is None) == bool(value)


def test_the_flag_is_not_remembered_across_an_update(tmp_path):
    m = service()
    (tmp_path / "steamui").mkdir()
    f = tmp_path / "steamui" / "chunk~1.js"
    f.write_bytes(ENUM % b"8388608")
    assert m.flag_value(str(tmp_path))[0] == 8388608
    f.write_bytes(ENUM % b"4096")
    assert m.flag_value(str(tmp_path))[0] == 4096
    assert m.flag_value(str(tmp_path / "nothing")) == (0, "Steam's scripts have no flag DisableDPIScale")


OPENS = r"""
const opened = [];
globalThis.window = { open(url, ...more) { opened.push([url, ...more]); return this === window ? 'popup' : 'other'; } };
const states = [];
for (const code of %s) states.push(eval(code));
const back = %s.map((u) => window.open(u, 'n', 'f'));
console.log(JSON.stringify([states, opened, back, window.open.__q1PageScale]));
"""
MAIN = "valve.steam.gamepadui.main"
FLAG = 8388608


def opens(tmp_path, urls, flags=(FLAG,)):
    text = service().PAGE_SCALE
    return node(tmp_path, OPENS % (json.dumps([text.replace("0 /* DisableDPIScale */", str(f)) for f in flags]), json.dumps(urls)))


def test_only_the_dashboards_page_is_opened_with_the_flag(tmp_path):
    a = "about:blank?createflags=%d&pid=1&browserType=2&vrOverlayKey=%s&useragent=x"
    others = [a % (0, MAIN + "menu"), a % (0, "valve.steam.gamepadui.bar"), "about:blank", "about:blank?createflags=0", None]
    urls = [a % (0, MAIN), a % (2, MAIN), a % (FLAG, MAIN), (a % (0, MAIN)).replace("vrOverlayKey", "overlay"), *others]
    states, opened, back, st = opens(tmp_path, urls, flags=(FLAG, FLAG))
    assert [o[0] for o in opened] == [a % (FLAG, MAIN), a % (FLAG + 2, MAIN), a % (FLAG, MAIN),
                                      (a % (FLAG, MAIN)).replace("vrOverlayKey", "overlay"), *others]
    assert all(o[1:] == ["n", "f"] for o in opened) and set(back) == {"popup"}
    assert st["opened"] == 4 and st["why"] == ""


def test_a_window_without_its_flags_opens_as_steam_asked(tmp_path):
    url = "about:blank?browserType=2&vrOverlayKey=" + MAIN
    _, opened, back, st = opens(tmp_path, [url])
    assert opened == [[url, "n", "f"]] and back == ["popup"] and "createflags" in st["why"]


class FakePage:
    """The page of Steam's scripts as PageScale uses it: one that is loaded again runs what was registered for that"""

    def __init__(self, m):
        self.m, self.scripts, self.n, self.flag, self.opened, self.why, self.calls = m, {}, 0, None, 0, "", []

    def call(self, method, **params):
        self.calls.append(method)
        if method == "Page.addScriptToEvaluateOnNewDocument":
            self.n += 1
            self.scripts[str(self.n)] = params["source"]
            return {"identifier": str(self.n)}
        if method == "Page.removeScriptToEvaluateOnNewDocument":
            del self.scripts[params["identifier"]]
        return {}

    def run(self, code):
        self.flag = int(re.search(r"FLAG = (\d+)", code)[1])

    def load_again(self):
        self.flag, self.opened = None, 0
        for code in self.scripts.values():
            self.run(code)

    def evaluate(self, code):
        if "FLAG = " in code:
            self.run(code)
        elif code.endswith("flag = 0"):
            self.flag = 0 if self.flag is not None else None
            return None
        return "" if self.flag is None else json.dumps({"flag": self.flag, "opened": self.opened, "why": self.why})


@pytest.fixture
def scale(monkeypatch):
    m, lines = service(), []
    monkeypatch.setattr(m, "steam_version", lambda: "1")
    monkeypatch.setattr(m.time, "sleep", lambda s: None)
    r = m.Report(lines.append)
    r.started("a")
    s = m.PageScale(r)
    s.now, s.flags, s.reads = None, (FLAG, None), 0
    s.main_page = lambda: s.now

    def value():
        s.reads += 1
        return s.flags
    monkeypatch.setattr(m, "flag_value", value)
    return s, FakePage(m), lines


def test_the_patch_is_there_before_any_window_also_when_the_page_is_loaded_again(scale):
    s, p, lines = scale
    s.install(p, True)
    assert p.flag == FLAG and not lines
    p.opened, s.now = 1, [1280, 720, 1]
    s.look(p)
    s.look(p)
    assert len(lines) == 1 and lines[0].endswith(": applied, 1280x720 with the flag %d" % FLAG)
    p.opened, s.now = 2, [1280, 720, 1]  # SteamVR started again: the same page of scripts opens it anew
    s.look(p)
    assert len(lines) == 1
    p.load_again()
    assert p.flag == FLAG  # (before the service has looked)
    s.flags, s.opened = (4096, None), 0  # Steam's files changed under it
    s.install(p, False)
    assert p.flag == 4096 and len(p.scripts) == 1
    p.load_again()
    assert p.flag == 4096


def test_what_cannot_be_applied_is_said_once_and_left(scale):
    s, p, lines = scale
    s.flags = (0, "Steam's scripts have no flag DisableDPIScale")
    s.install(p, True)
    for _ in range(50):
        s.look(p)
    assert len(lines) == 1 and "not found, it stays at 1920x1080: Steam's scripts have no flag" in lines[0]
    assert not p.scripts and s.reads == 1


def test_a_flag_that_goes_with_an_update_is_not_used_any_more(scale):
    s, p, lines = scale
    s.install(p, True)
    p.load_again()
    s.flags = (0, "Steam's scripts have no flag DisableDPIScale")
    s.install(p, False)
    assert p.flag == 0 and not p.scripts and len(lines) == 1


def test_a_page_that_was_open_already_is_left_open(scale):
    s, p, lines = scale
    s.now = [1280, 720, 1.5]
    s.install(p, True)
    s.look(p)
    assert len(lines) == 1 and lines[0].endswith("from its next opening") and p.flag == FLAG
    p.opened, s.now = 1, [1280, 720, 1]
    s.look(p)
    assert len(lines) == 2 and ": applied, 1280x720" in lines[1]


@pytest.mark.parametrize("why, now, says", [("its window is opened without createflags", [1280, 720, 1.5], "without createflags"),
                                            ("", [1280, 720, 1.5], "its scale is 1.5 with the flag")])
def test_a_window_that_took_no_notice(scale, why, now, says):
    s, p, lines = scale
    s.install(p, True)
    p.opened, p.why, s.now = 1, why, now
    s.look(p)
    s.look(p)
    assert len(lines) == 1 and says in lines[0] and "1920x1080" in lines[0]


def test_steams_own_interface_scale_is_not_taken_for_a_failure(scale):
    s, p, lines = scale
    s.install(p, True)
    p.opened, s.now = 1, [1347, 758, 0.949999988079071]  # as on the headset, 2026-12-26
    s.look(p)
    assert len(lines) == 1 and lines[0].endswith(": applied, 1280x720 with the flag %d" % FLAG)


def test_the_connection_stays_through_silence_pings_and_pieces():
    """The page's connection lasts for hours: a wait that ends in the middle of a frame must lose nothing."""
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
    assert p.call("Page.enable") == {"ok": 1} and p.events == [{"method": "A"}]
    with pytest.raises(OSError):
        p.message()
    p.close()
    t.join(5)
    srv.close()
    assert seen == [0x8A]
