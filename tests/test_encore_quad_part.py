"""The panels that a Quest game's drawn layers are shown on: as large as what is drawn, at its place in the view (src/encore/quad_part.h)."""
import subprocess
from pathlib import Path

from conftest import ROOT

ENCORE = Path(ROOT) / "src/questgames"


def test_a_panel_covers_what_is_drawn_and_no_more(build_native):
    exe = build_native(r"""
    #include "encore/quad_part.h"
    #include <cassert>
    #include <cmath>
    using encore::Part;
    bool is(float a, float b) { return std::abs(a - b) < 1e-4f; }
    int main() {
        // the whole view is the plane that the view's own frustum cuts, as it was before
        const int w = 1500, h = 1664; const float l = -1.3f, r = 0.9f, u = 1.1f, d = -1.2f;
        Part all; all.add(0, 0, w, h); const auto a = all.within(w, h); assert(a.x0 == 0 && a.y0 == 0 && a.x1 == w && a.y1 == h);
        auto p = encore::plane_of(a, w, h, l, r, u, d);
        assert(is(p.x, (l + r) / 2) && is(p.y, (u + d) / 2) && is(p.width, r - l) && is(p.height, u - d));
        // two lines of text: one panel around both; what covers nothing does not count
        Part t; t.add(600, 700, 300, 40); t.add(0, 0, 0, 0); t.add(650, 760, 100, 40); const auto b = t.within(w, h);
        assert(b.x0 == 598 && b.y0 == 698 && b.x1 == 902 && b.y1 == 802);
        // a pixel stays on its ray: the panel's edges are at the tangents of its pixels
        p = encore::plane_of(b, w, h, l, r, u, d);
        assert(is(p.x - p.width / 2, l + (r - l) * 598 / w) && is(p.x + p.width / 2, l + (r - l) * 902 / w));
        assert(is(p.y + p.height / 2, u - (u - d) * 698 / h) && is(p.y - p.height / 2, u - (u - d) * 802 / h));
        // nothing, and what reaches out of the picture, are still a panel inside it
        for (auto [x, y, dx, dy] : {std::array{0, 0, 0, 0}, {-50, -50, 60, 60}, {w - 1, h - 1, 90, 90}, {w + 9, h + 9, 5, 5}, {-9, -9, 3, 3}}) {
            Part o; o.add(x, y, dx, dy); const auto q = o.within(w, h);
            assert(q.x0 >= 0 && q.y0 >= 0 && q.x0 < q.x1 && q.y0 < q.y1 && q.x1 <= w && q.y1 <= h);
        }
    }""", flags=["-std=c++20", "-include", "array", "-I" + str(ENCORE / "files/src")])
    subprocess.run([exe], check=True, timeout=30)


def test_each_eye_has_a_chain_of_its_own():
    """SteamVR shows a quad the first layer of its chain: no quad of ours may name another."""
    patch = (ENCORE / "patches/62-one-picture-an-eye.patch").read_text(encoding="utf-8")
    added = "\n".join(line[1:] for line in patch.splitlines() if line.startswith("+"))
    assert "p.chains[2 * index + eye].handle, {{part.x0, part.y0}, {part.x1 - part.x0, part.y1 - part.y0}}, 0}" in added
    assert "chain.info.arraySize = slices;" in added
    assert "imageArrayIndex != 0" in added
