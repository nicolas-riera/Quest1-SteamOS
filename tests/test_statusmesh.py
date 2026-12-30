"""src/steamvr-quest1/statusmesh.py: the part of a controller's model that SteamVR draws its battery on (issues #203, #204).

A made-up handle, curved across, stands for the models: its middle is at x = +4 mm on the right one and -4 mm on the left.
The real JSONs are made on the headset from SteamVR's and the immersive-web files; mkrendermodel.py and mkwmrmodel.py
both add the part through this module (test_mkwmrmodel.py runs the second one)."""
import importlib.util
import struct
from pathlib import Path

import pytest

SRC = Path(__file__).resolve().parent.parent / "src" / "steamvr-quest1"


def load():
    spec = importlib.util.spec_from_file_location("statusmesh", SRC / "statusmesh.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def surface(x, cx):
    return 0.016 - 30 * (x - cx) ** 2


def handle(path, cx):
    xs = [cx + 0.002 * (k - 8) for k in range(17)]
    lines = ["v %.6f %.6f %.6f" % (x, surface(x, cx), z) for z in (0.0, 0.15) for x in xs]
    for i in range(1, 17):
        lines += ["f %d %d %d %d" % (i, i + 17, i + 18, i + 1)]
    path.write_text("\n".join(lines) + "\n")


def make(m, folder, cx):
    folder.mkdir()
    handle(folder / "body.obj", cx)
    model = {"components": {"body": {"filename": "body.obj"}}}
    m.add(str(folder), model, 0.11)
    part = model["components"]["status"]
    assert part["visibility"] == {"default": False}
    lines = (folder / part["filename"]).read_text().splitlines()
    kind = lambda k: [tuple(map(float, l.split()[1:])) for l in lines if l.startswith(k + " ")]
    faces = [[int(c.split("/")[0]) - 1 for c in l.split()[1:]] for l in lines if l.startswith("f ")]
    return part, kind("v"), kind("vt"), faces


def test_a_square_on_the_handle_mirrored(tmp_path):
    m = load()
    right, left = make(m, tmp_path / "r", 0.004), make(m, tmp_path / "l", -0.004)
    for (part, v, vt, faces), cx in ((right, 0.004), (left, -0.004)):
        assert part["component_local"]["origin"] == pytest.approx([cx, surface(cx, cx) + m.LIFT, 0.11], abs=0.0006)
        for x, y, z in v:  # on the body, a little above (the body's flat pieces lie just under its curve)
            assert 0 < y - surface(x, cx) < 0.001 and abs(z - 0.11) <= m.SIZE / 2 + 1e-6
        # the whole picture, upright: its left at -x, its top towards the front (-z)
        assert min(vt) == (0, 0) and max(vt) == (1, 1)
        assert v[vt.index((0, 1))][0] < v[vt.index((1, 1))][0] and v[vt.index((0, 1))][2] < v[vt.index((0, 0))][2]
        for f in faces:  # seen from above
            a, b, c = (v[i] for i in f)
            assert (b[2] - a[2]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[2] - a[2]) > 0
    for p in right[1]:
        assert min(abs(-p[0] - q[0]) + abs(p[1] - q[1]) + abs(p[2] - q[2]) for q in left[1]) < 0.0025  # (the middle is found by 1 mm steps)


def test_its_own_material_and_a_picture_of_the_panels_size(tmp_path):
    make(load(), tmp_path / "r", 0.0)
    assert "map_Kd status.png" in (tmp_path / "r" / "status.mtl").read_text()
    assert struct.unpack(">II", (tmp_path / "r" / "status.png").read_bytes()[16:24]) == (256, 256)


def test_no_body_there(tmp_path):
    m = load()
    (tmp_path / "r").mkdir()
    handle(tmp_path / "r" / "body.obj", 0.0)
    with pytest.raises(ValueError):
        m.add(str(tmp_path / "r"), {"components": {"body": {"filename": "body.obj"}}}, 0.3)
