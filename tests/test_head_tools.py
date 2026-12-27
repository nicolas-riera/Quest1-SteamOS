"""tools/headset-dev/headrec.py, predfit.py and edgeblack.py: heads to replay to the PC of a stream, the check of their rates,
where the pictures' eyes were against the head's, and what a turn leaves black."""
import importlib.util
from pathlib import Path

import pytest


def load(root, name):
    spec = importlib.util.spec_from_file_location(name, Path(root) / "tools" / "headset-dev" / (name + ".py"))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


@pytest.fixture
def heads(root, tmp_path):
    h = load(root, "headrec")
    h.turns(str(tmp_path / "head.txt"), 6)
    return h, h.read(str(tmp_path / "head.txt"))


def test_the_made_up_head_has_its_own_rates(heads):
    h, rows = heads
    assert len(rows) == 3000
    late, size, right, up, back, left = h.check(rows)
    assert late == 0 and abs(size - 1) < 0.02 and max(abs(right), abs(up), abs(back)) < 0.003 and left < 0.5


def test_a_late_velocity_of_another_point_is_seen(heads):
    h, rows = heads
    point = (0.0, 0.03, 0.06)  # 3 cm above, 6 behind; 10 ms late
    bad = []
    for i, r in enumerate(rows):
        x = rows[max(0, i - 5)]
        a = h.rot(x[1], h.cross(x[2], point))
        bad.append((r[0], r[1], r[2], r[3], tuple(x[4][k] + a[k] for k in range(3))))
    late, size, right, up, back, _ = h.check(bad)
    assert late == 10 and abs(size - 1) < 0.03
    assert abs(right) < 0.01 and abs(up - 0.03) < 0.01 and abs(back - 0.06) < 0.01


def test_the_eyes_of_the_pictures_against_the_heads(root, heads, tmp_path):
    np = pytest.importorskip("numpy")
    h, rows = heads
    fit = load(root, "predfit")
    T = np.array([r[0] for r in rows])
    Q = np.array([(r[1][3], *r[1][:3]) for r in rows])
    P, V = np.array([r[3] for r in rows]), np.array([r[4] for r in rows])
    # pictures drawn for 65 ms after a pose, shown then, 25 ms after their submit, in a space turned and moved from the head's
    at = np.arange(100, 2700, 7)
    turn = np.array([[np.cos(0.4), 0, np.sin(0.4), 0]])
    shown = at + 32  # 64 ms on
    Qs = fit.qmul(np.repeat(turn, len(at), 0), Q[shown])

    def place(speed):
        return fit.turned(np.repeat(turn, len(at), 0), P[at] + speed * 0.064) + np.array([0.3, 1.6, -0.2])

    was = fit.places(T[shown] - 0.025, Qs, place(V[at]), T, Q, P)[1]
    right = fit.places(T[shown] - 0.025, Qs, place((P[shown] - P[at]) / 0.064), T, Q, P)[1]
    assert was[0] == right[0] == 25 and right[1] < 0.2 and abs(right[2]) < 0.5
    e = (P[at] + V[at] * 0.064 - P[shown]) * 1e3
    v = (P[shown + 1] - P[shown - 1]) / 0.004
    mov = np.linalg.norm(v, axis=1) > 0.05
    assert abs(was[1] - np.sqrt((e[mov] ** 2).sum(1).mean())) < 0.4 and was[1] > 2 and was[2] < -2


def test_the_black_a_turn_leaves(root):
    e = load(root, "edgeblack")

    def picture(gone):  # 320x160, the right eye first; the corners' black row in both; `gone` columns black at the left of each eye
        row = b"".join(b"\0\0\0" if x % 160 < gone else b"\x40\x50\x60" for x in range(320))
        return b"P6\n320 160\n255\n" + b"\0" * 960 * 16 + row * 144

    ref, cur = e.black(picture(0)), e.black(picture(16))
    assert e.new_black(ref, ref) == [0, 0]
    assert all(abs(x - 9.0) < 0.01 for x in e.new_black(ref, cur))  # a tenth of the columns, of nine tenths of the rows


def test_a_panel_s_picture_is_turned_upright(root):
    """vrcompositor's own picture hid a game that was shown all the time (2026-12-27): the panels' is read, which are scanned upside down."""
    import struct
    import zlib
    p = load(root, "panelsnap")
    w, h = 2880, 1600
    px = bytearray(w * h * 3)
    for x, y, colour in ((300, 300, b"\xff\0\0"), (1098, 1098, b"\0\xff\0"), (1100, 1098, b"\0\0\xff")):  # the last one is out of the middle
        px[(y * w + x) * 3:(y * w + x) * 3 + 3] = colour
    rows = p.middle(b"P6\n%d %d\n255\n" % (w, h) + bytes(px))
    assert len(rows) == 400 and {len(r) for r in rows} == {1200}
    assert rows[0][:3] == b"\0\xff\0" and rows[-1][-3:] == b"\xff\0\0" and sum(map(sum, rows)) == 510
    out = p.png(rows)
    assert struct.unpack(">II", out[16:24]) == (400, 400)
    body = out[out.index(b"IDAT") + 4:]
    assert zlib.decompressobj().decompress(body)[1:1201] == rows[0]


def test_a_game_without_the_place_of_its_controllers_is_not_good(root, tmp_path):
    """questgames/inputs.py: the flags that Pistol Whip (5) and Gorilla Tag (133) got while they drew no controllers, and those they get now."""
    inputs = load(root, "questgames/inputs")

    def record(api, key, value, hands=("left", "right"), n=20):
        lines = ['{"kind":"controller_pose","api":"%s","hand":"/user/hand/%s","%s":%d}' % (api, h, key, value if i else 0)
                 for i in range(n) for h in hands]
        return lines + ['{"kind":"audio_stats"}', '{"kind":"controller_state","api":"vrapi","hand":"/user/hand/right","buttons":536870912}', '{"kind":"contr']

    assert not inputs.good(inputs.read(record("openxr", "flags", 5))) and inputs.good(inputs.read(record("openxr", "flags", 15)))
    assert not inputs.good(inputs.read(record("vrapi", "tracking_status", 133))) and inputs.good(inputs.read(record("vrapi", "tracking_status", 143)))
    assert not inputs.good(inputs.read(record("openxr", "flags", 15, hands=("right",)))) and not inputs.good({})
    assert inputs.read(record("vrapi", "tracking_status", 143))["right"] == [20, 19, 0x20000000]


def test_the_touch_controllers_are_not_said_to_drift(root):
    """Prop_WillDriftInYaw_Bool takes the position away from every OpenXR game: true only without Meta's tracking."""
    import re

    for name in ("controllers.cpp", "wmr.cpp"):
        driver = (Path(root) / "src/steamvr-quest1" / name).read_text(encoding="utf-8")
        said = re.findall(r"Prop_WillDriftInYaw_Bool, (.*?)\);", driver)
        assert said and set(said) <= {"!MetaTracking()", "false"}, (name, said)
