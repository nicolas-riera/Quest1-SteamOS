"""q1view (tools/q1view): the passthrough's rays, points, mesh and map on the PC, and the headset side's messages."""

import io
import math
import os
import struct
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "q1view"))

import fake  # noqa: E402
import geometry  # noqa: E402
import headset_side  # noqa: E402
import q1view  # noqa: E402

CAL = fake.calibration()["cams"]


@pytest.fixture(scope="module")
def heads():
    return fake.FakeHeadset()


def test_ray_projects_back_to_its_pixel():
    c = CAL[0]
    for px, py in ((319.5, 239.5), (10, 10), (600, 400), (100, 450), (639, 0)):
        r = geometry.fisheye_ray(c, px, py)
        if r is None:  # the model folds back at some corners, as on the headset
            continue
        x, y = geometry.project62(c, r)
        assert abs(x - px) < 1e-3 and abs(y - py) < 1e-3
        assert abs(math.sqrt(sum(v * v for v in r)) - 1) < 1e-9


def test_rays_are_the_providers_half_pixel_and_camera_turn():
    """vertex (i % 81) * 8 - 0.5 is the pixel (ptprovider.cpp PixelRay), turned into the head frame by DeviceFromCamera"""
    c = CAL[2]
    pos, rays = geometry.camera_rays(c)
    i = 30 * geometry.COLS + 40  # raw pixel (320, 240)
    raw = geometry.fisheye_ray(c, 319.5, 239.5)
    m = c["m"]
    want = [m[r * 4] * raw[0] + m[r * 4 + 1] * raw[1] + m[r * 4 + 2] * raw[2] for r in range(3)]
    assert rays[i] == pytest.approx(want)
    assert pos == (m[3], m[7], m[11])
    assert len(rays) == geometry.VERTS == 81 * 61


def test_points_land_on_the_scene(heads):
    """the fake headset's depth views, turned back into points, lie on what its rays met (within the uint16 rounding)"""
    t = 1.3
    pose, depth, pictures, w, h = heads.frame(t)
    pts, dist = geometry.frame_points(heads.rays, depth, pose, True)
    checked = 0
    for c, (pos, rays) in enumerate(heads.rays):
        o = geometry.frame_points([(pos, [(0.0, 0.0, 0.0)])], [1], pose, False)[0][:3]  # the camera in the world
        for i in range(0, geometry.VERTS, 37):
            if rays[i] is None:
                continue
            k = (c * geometry.VERTS + i) * 3
            p = pts[k:k + 3]
            d = [p[j] - o[j] for j in range(3)]
            n = math.sqrt(sum(v * v for v in d))
            r, _ = fake.cast(o, [v / n for v in d], t)
            assert abs(r - n) < 0.002 * r * r + 1e-4, (c, i, r, n)
            checked += 1
    assert checked > 300


def test_no_depth_puts_the_pictures_at_a_fixed_distance(heads):
    pose = (1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0)
    pts, dist = geometry.frame_points(heads.rays, [0] * (4 * geometry.VERTS), pose, False)
    assert {round(d, 6) for d in dist if d} == {geometry.FIXED_M}


def test_triangles_cut_at_depth_edges():
    dist = [2.0] * (4 * geometry.VERTS)
    whole = geometry.triangles(dist)
    assert len(whole) == 4 * (geometry.COLS - 1) * (geometry.ROWS - 1) * 6
    dist[10 * geometry.COLS + 10] = 0.5  # a near point: its four cells go
    dist[20 * geometry.COLS + 20] = 0.0  # no depth: its four cells go
    assert len(geometry.triangles(dist)) == len(whole) - 8 * 6


def test_frame_message_round_trip():
    depth = bytes(range(256)) * (4 * geometry.VERTS * 2 // 256) + bytes(4 * geometry.VERTS * 2 % 256)
    pics = [bytes([k]) * 12 for k in range(4)]
    pics[1] = b""
    msg = headset_side.pack_frame(123456789, 7, 4, 3, 0b1101, tuple(float(i) for i in range(12)), depth, pics)
    (tag, payload), = list(q1view.read_messages(io.BytesIO(msg)))
    assert tag == b"FRM "
    f = q1view.parse_frame(payload)
    assert (f["capture_ns"], f["flags"], f["w"], f["h"], f["present"]) == (123456789, 7, 4, 3, 0b1101)
    assert f["pose"] == tuple(float(i) for i in range(12))
    assert f["depth"] == struct.unpack("<%dH" % (4 * geometry.VERTS), depth)
    assert f["pictures"] == [pics[0], b"", pics[2], pics[3]]


def test_views_read_is_refused_while_written():
    m = bytearray(headset_side.VIEWS_SIZE)
    struct.pack_into("<IIIIq", m, 0, headset_side.VIEWS_MAGIC, 4, 1, 0, 99)
    assert headset_side.read_views(m)[:2] == (1, 99)
    struct.pack_into("<I", m, 4, 5)  # odd: the driver is writing
    assert headset_side.read_views(m) is None


def test_map_keeps_a_cell_seen_twice_only():
    vm = geometry.VoxelMap(size=0.1, keep=2)
    pts, dist, grays = [0.05, 1.05, -2.05, 3.0, 0.0, 0.0], [1.0, 1.0], bytes([100, 50])
    vm.add(pts, dist, grays)
    assert vm.points() == ([], b"")
    vm.add(pts[:3], dist[:1], bytes([200]))
    xyz, g = vm.points()
    assert xyz == pytest.approx([0.05, 1.05, -2.05]) and g == bytes([150])
    far = geometry.VoxelMap(max_range=4.0)
    far.add([0.0, 0.0, 9.0], [9.0], bytes([1]))
    assert not far.cells


def test_corner_rays_skip_where_the_model_folds_back():
    rays = [None] * geometry.VERTS
    rays[2 * geometry.COLS + 2] = (0.0, 0.0, -1.0)
    out = geometry.corner_rays(rays)
    assert out[0] == [0.0, 0.0, -1.0] and len(out) == 4
