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
globalThis.window = {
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
console.log(JSON.stringify(out));
"""


def run(tmp_path, messages):
    node = shutil.which("node")
    if not node:
        pytest.skip("no node")
    script = HARNESS % (json.dumps(patch_text()), json.dumps(messages))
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
    assert out[0] == "patched patched patched"
    assert out[1] == "ok ok ok"
    assert out[2][1] == "connect"
    assert base64.b64decode(out[2][2]) == varint(1, 7) + ld(2, varint(1, 42)) + string(4, "pw")
    assert base64.b64decode(out[3][2]) == connect_ok
    assert base64.b64decode(out[4][2]) == connect_other
    assert base64.b64decode(out[5][2]) == big + ld(7, big)
    assert out[6][1] == "setoptions" and out[6][3] == 3
    assert base64.b64decode(out[6][2]) == ld(2, varint(1, 42) + varint(2, 1))
