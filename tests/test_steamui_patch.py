"""q1-steamui-patch drops the Frame Wi-Fi UI's band_filter "no6" from Steam's Network.Device messages.

Steam's Frame Wi-Fi UI defaults a new profile's band_filter to "no6" ("Limit Connection to Lower Bands":
steamui's `ON_FRAME && hasNon6GHzChannel ? 'no6' : undefined`). The image's NetworkManager 1.54.2 only accepts
the band "a" and "bg" and refuses the connection ('no6' is not a valid band), so no profile was saved
(docs/rootfs-build.md, 2026-12-21). device/q1-steamui-patch.py wraps SteamClient.System.Network.Device.Connect
and SetOptions in Steam's SharedJSContext and drops that one protobuf field. This runs the hook in node against
messages in the two protobuf shapes; the headset's NetworkManager accepting the profile is checked on the device.
"""
import base64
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
globalThis.window = {
  VRPathProperties: [Tabs, HmdSettings],
  SystemNetworkStore: store,
  overlayStore: new OverlayStore(),
  SteamClient: {
    Input: { ControllerKeyboardSendText(k) { return k; } },
    OpenVR: { Keyboard: { RegisterForStatus() {}, SendText() {} } },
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
    assert out[0] == "patched patched patched patched patched"
    assert out[1] == "ok ok ok ok ok"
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
