"""The warp's own work for each vsync, taken out of Monado's files and run on the PC: test_page_join.c and test_edge_fill.c draw their pictures with
warp_build_mesh and the lens model as they stand in comp_window_mdp_warp.c and comp_window_mdp_direct.c (tests/test_native.py builds them with a grid
much like it), and test_warp_half.c looks at what warp_half makes of a panel's vertices and cells."""
import os
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

MAIN = "src/monado/src/xrt/compositor/main"
# what warp_half and warp_build_mesh read of Monado's structures, and no more
STUB = """
#define _GNU_SOURCE
#include "quest1_ctrls.h"
#include "quest1_lens_decenter.h"
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#define U_LOG_W(...) fprintf(stderr, __VA_ARGS__), exit(1)
#define WARP_GRID 40
#define WARP_VTX_FLOATS 8
#define MDP_HALF 1440
struct direct_buf { int x; uint32_t w, h; };
struct direct_page { uint32_t w, h; };
struct direct_ctrls { float q[4]; uint64_t cells[2][Q1D_CELL_ROWS]; };
struct mdp_direct
{
	bool lens;
	uint32_t in_w, in_h, height;
	float tan_l[2], tan_r[2], tan_u[2], tan_d[2];
	struct { float q[4]; struct q1d_stream stream; struct q1d_page page; } latest_frame;
};
static void quat_normalize(float *q)
{
	const float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	for (int i = 0; i < 4; i++) q[i] /= n;
}
"""
VULKAN = """
#define VK_NULL_HANDLE NULL
typedef void *VkPipeline;
struct warp_pipes { VkPipeline comp[4][4], comp_inner[4][2], comp_core[4][2]; };
struct direct_vk
{
	float *vptr;
	uint16_t *iptr;
	uint32_t nidx, nlist[2], ncull[2], ninner[2], nfree[2], ncore[2], ncfree[2], page_edge[2], page_in[2], page_free[2], nctrls[2];
	float page_density[2];
};
"""
# (the directions of the whole grid, for test_edge_fill.c)
DIRS = """
#define q1_split_make(s, dir, tan, half) (memcpy(grid_dirs[h], dir, sizeof(grid_dirs[h])), q1_split_make(s, dir, tan, half))
"""
MESH = """
static const struct q1_split *mesh(int h, float yaw, float pitch, float roll, float *out)
{
	static struct q1_soa at;
	const struct mdp_direct D = {.lens = true, .in_w = EW, .in_h = EH, .tan_l = {eye_l[0], eye_l[1]}, .tan_r = {eye_r[0], eye_r[1]},
	                             .tan_u = {eye_u, eye_u}, .tan_d = {eye_d, eye_d}};
	float q[2][4]; // (the last row is lit after the first: the head a little further)
	for (int i = 0; i < 2; i++) {
		const float k = 3.14159265f / 360 * (i ? 1.2f : 1), a = sinf(yaw * k), b = cosf(yaw * k), c = sinf(pitch * k), d = cosf(pitch * k);
		const float e = sinf(roll * k), f = cosf(roll * k);
		q[i][0] = b * c * f + a * d * e, q[i][1] = a * d * f - b * c * e, q[i][2] = b * d * e - a * c * f, q[i][3] = b * d * f + a * c * e;
	}
	warp_build_mesh(&D, h, q[0], q[1], &at);
	q1_soa_store(&warp_split[h], &at, out, 0, warp_split[h].n);
	return &warp_split[h];
}
"""


def cut(text, first, after):
    start = text.index(first)
    return text[start:text.index(after, start)]


def headers(root):
    """The lens and warp_build_mesh, for a program that has its own mesh(); and the same with warp_half."""
    main = Path(root) / MAIN
    warp = (main / "comp_window_mdp_warp.c").read_text(encoding="utf-8")
    direct = (main / "comp_window_mdp_direct.c").read_text(encoding="utf-8")
    render = (main / "comp_window_mdp_warp_render.c").read_text(encoding="utf-8")
    build = (cut(direct, "#define Q1_PANEL_W_M", "\n}\n") + "\n}\n" + cut(warp, "static void\nquat_nlerp(", "//! Test and tuning knobs") +
             cut(warp, "#define LENS_INV_N", "static uint32_t\nwarp_memory_type("))
    lists = cut(warp, "#define WARP_ALL ", "static uint32_t\nwarp_split_core(") + cut(warp, "static uint32_t\nwarp_split_core(", "\n}\n") + "\n}\n"
    half = (lists + cut(render, "//! What the two halves' lists and meshes", "//! The left half is made by a thread"))
    return STUB + DIRS + build + MESH, STUB + VULKAN + build + half


def run(root, tmp_path, name, macro, header):
    cc = shutil.which("gcc")
    if not sys.platform.startswith("linux") or not cc:
        pytest.skip("needs Linux and gcc")
    path = tmp_path / "from_monado.h"
    path.write_text(header, encoding="utf-8")
    main, exe = Path(root) / MAIN, tmp_path / name
    built = subprocess.run([cc, "-std=gnu11", "-O2", '-D%s="%s"' % (macro, path), "-I", str(main), str(main / (name + ".c")),
                            "-o", str(exe), "-lm", "-ldl"], capture_output=True, text=True)
    assert built.returncode == 0, built.stderr
    env = dict(os.environ)
    lvp = "/usr/share/vulkan/icd.d/lvp_icd.json"
    if not env.get("VK_ICD_FILENAMES") and not env.get("VK_DRIVER_FILES") and os.path.exists(lvp):
        env["VK_ICD_FILENAMES"] = lvp
    ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=300, env=env)
    assert ran.returncode == 0, ran.stdout + ran.stderr


@pytest.mark.parametrize("name", ["test_page_join", "test_edge_fill"])
def test_with_the_warps_own_grid(root, tmp_path, name):
    run(root, tmp_path, name, "Q1_REAL_MESH", headers(root)[0])


def test_a_panels_vertices_and_cells(root, tmp_path):
    run(root, tmp_path, "test_warp_half", "Q1_REAL_HALF", headers(root)[1])
