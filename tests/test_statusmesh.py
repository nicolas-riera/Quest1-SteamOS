"""src/steamvr-quest1/statusmesh.py: the part of a controller's model that SteamVR draws its battery on (issue #203)."""
import importlib.util
from pathlib import Path

SRC = Path(__file__).resolve().parent.parent / "src" / "steamvr-quest1" / "statusmesh.py"


def test_a_part_too_small_to_see(tmp_path):
    spec = importlib.util.spec_from_file_location("statusmesh", SRC)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    model = {"components": {"body": {"filename": "body.obj"}}}
    m.add(str(tmp_path), model, "body.mtl", "mat")
    part = model["components"]["status"]
    assert part["visibility"] == {"default": False} and "body" in model["components"]
    lines = (tmp_path / part["filename"]).read_text().splitlines()
    v = [tuple(map(float, l.split()[1:])) for l in lines if l.startswith("v ")]
    assert "mtllib body.mtl" in lines and "usemtl mat" in lines and len(v) == 4 and len(set(v)) == 4
    for k in range(3):
        assert max(p[k] for p in v) - min(p[k] for p in v) < 0.0001
    assert all(1 <= int(i) <= 4 for l in lines if l.startswith("f ") for c in l.split()[1:] for i in c.split("/"))
