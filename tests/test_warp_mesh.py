"""The warp's pictures drawn on the PC with Monado's own grid: test_page_join.c and test_edge_fill.c, built with warp_build_mesh and the lens model
as they stand in comp_window_mdp_warp.c and comp_window_mdp_direct.c (tests/test_native.py builds them with a grid much like it)."""
import os
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

MAIN = "src/monado/src/xrt/compositor/main"
STUB = """
#include "quest1_lens_decenter.h"
#include "quest1_warp_edge.h"
#define WARP_GRID 40
#define WARP_NV 1681
#define WARP_VTX_FLOATS 8
struct mdp_direct { bool lens; uint32_t in_w, in_h; float tan_l[2], tan_r[2], tan_u[2], tan_d[2]; };
static void quat_normalize(float *q)
{
	const float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	for (int i = 0; i < 4; i++) q[i] /= n;
}
"""
MESH = """
static void mesh(int h, float yaw, float pitch, float roll, float *out)
{
	static uint16_t mask[WARP_NV];
	const struct mdp_direct D = {true, EW, EH, {eye_l[0], eye_l[1]}, {eye_r[0], eye_r[1]}, {eye_u, eye_u}, {eye_d, eye_d}};
	const float k = 3.14159265f / 360, a = sinf(yaw * k), b = cosf(yaw * k), c = sinf(pitch * k), d = cosf(pitch * k);
	const float e = sinf(roll * k), f = cosf(roll * k);
	const float q[4] = {b * c * f + a * d * e, a * d * f - b * c * e, b * d * e - a * c * f, b * d * f + a * c * e};
	warp_build_mesh(&D, h, q, q, out, mask);
}
"""


def cut(text, first, after):
    start = text.index(first)
    return text[start:text.index(after, start)]


@pytest.fixture
def header(root, tmp_path):
    main = Path(root) / MAIN
    warp = (main / "comp_window_mdp_warp.c").read_text(encoding="utf-8")
    direct = (main / "comp_window_mdp_direct.c").read_text(encoding="utf-8")
    lens = cut(direct, "#define Q1_PANEL_W_M", "\n}\n") + "\n}\n"
    text = (STUB + lens + cut(warp, "static void\nquat_nlerp(", "//! Test and tuning knobs") +
            cut(warp, "#define LENS_INV_N", "static uint32_t\nwarp_memory_type(") + MESH)
    path = tmp_path / "real_mesh.h"
    path.write_text(text, encoding="utf-8", newline="\n")
    return path


@pytest.mark.parametrize("name", ["test_page_join", "test_edge_fill"])
def test_with_the_warps_own_grid(root, header, tmp_path, name):
    cc = shutil.which("gcc")
    if not sys.platform.startswith("linux") or not cc:
        pytest.skip("needs Linux, gcc and a Vulkan device")
    main, exe = Path(root) / MAIN, tmp_path / name
    built = subprocess.run([cc, "-std=gnu11", "-O2", '-DQ1_REAL_MESH="%s"' % header, "-I", str(main), str(main / (name + ".c")),
                            "-o", str(exe), "-lm", "-ldl"], capture_output=True, text=True)
    assert built.returncode == 0, built.stderr
    env = dict(os.environ)
    lvp = "/usr/share/vulkan/icd.d/lvp_icd.json"
    if not env.get("VK_ICD_FILENAMES") and not env.get("VK_DRIVER_FILES") and os.path.exists(lvp):
        env["VK_ICD_FILENAMES"] = lvp
    ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=300, env=env)
    assert ran.returncode == 0, ran.stdout + ran.stderr
