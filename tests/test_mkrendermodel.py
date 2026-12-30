"""src/steamvr-quest1/mkrendermodel.py: the controllers' colour textures made smaller (GPU memory that no swap takes)."""
import importlib.util
from pathlib import Path

import pytest

SRC = Path(__file__).resolve().parent.parent / "src" / "steamvr-quest1" / "mkrendermodel.py"


@pytest.fixture
def m(monkeypatch):
    spec = importlib.util.spec_from_file_location("mkrendermodel", SRC)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    monkeypatch.setattr(mod, "TEXTURE_MAX", 4)
    return mod


def material(folder, *names):
    for i, n in enumerate(names):
        (folder / ("m%d.mtl" % i)).write_bytes(b"newmtl a\r\nmap_Kd %s\r\nmap_Ks spec.png\r\n" % n.encode())


def test_every_level_of_a_colour_comes_back(m):
    rows = [bytearray(v for x in range(512) for v in (x // 2,) * 3) for _ in range(2)]
    assert [bytes(r) for r in m.halve(512, 2, 3, rows)[3]] == [bytes(v for x in range(256) for v in (x,) * 3)]


def test_the_mean_is_of_light_and_alpha_is_none(m):
    rows = [bytearray([0, 0, 0, 0, 255, 255, 255, 255]), bytearray([255, 255, 255, 255, 0, 0, 0, 0])]
    w, h, bpp, out = m.halve(2, 2, 4, rows)
    assert (w, h, bpp) == (1, 1, 4) and list(out[0]) == [188, 188, 188, 128]


def test_only_a_large_colour_texture(m, tmp_path):
    def pic(name, n):
        m.png_write(str(tmp_path / name), n, n, 3, [bytearray([y * 8, 40, 200] * n) for y in range(n)])
        return (tmp_path / name).read_bytes()
    material(tmp_path, "large.png", "small.png")
    before = {n: pic(n, s) for n, s in (("large.png", 16), ("small.png", 4), ("spec.png", 16))}
    m.texture_small(str(tmp_path))
    w, h, bpp, rows = m.png_read(str(tmp_path / "large.png"))
    assert (w, h, bpp) == (4, 4, 3)
    assert all(row[1] == 40 and row[2] == 200 for row in rows) and rows[0][0] < rows[1][0] < rows[2][0] < rows[3][0]
    for n in ("small.png", "spec.png"):
        assert (tmp_path / n).read_bytes() == before[n]


def test_a_texture_that_cant_be_read_stays(m, tmp_path, capsys):
    material(tmp_path, "gone.png", "cut.png")
    m.png_write(str(tmp_path / "cut.png"), 16, 16, 3, [bytearray(i * j * 7 & 255 for i in range(48)) for j in range(16)])
    cut = (tmp_path / "cut.png").read_bytes()[:90]
    (tmp_path / "cut.png").write_bytes(cut)
    m.texture_small(str(tmp_path))
    assert (tmp_path / "cut.png").read_bytes() == cut and capsys.readouterr().err.count("kept as it is") == 2
