"""The Vulkan layer (src/vklayer-steamvr) and SteamVR's play area bounds, the walls that keep people from hitting real ones.

Twice the layer changed how they are drawn, for their GPU cost, and twice they no longer showed in the headset, which nobody had looked
at: a cheaper fragment shader (9e182ef, 2026-12-16), then a twin pipeline that drew each line as a narrow band (f642f34, 2026-12-16).
The user found the bounds gone, streamed or not (2026-12-18). docs/streaming.md, "The play area's bounds are SteamVR's again".

Since 2026-12-24 they go with an app's picture (quest1_walls.c). What this checks: SteamVR's own shaders and pipelines are left alone, so
that it can draw them itself in any frame, and the layer matches them in that one place. What they look like is compared with SteamVR's own
shaders by test_walls_gpu.c, given a SteamVR; when vrcompositor gets them back, by test_app_picture.py."""
import os
import re

LAYER = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src", "vklayer-steamvr")

# SteamVR 2.19.3's bounds shaders: their file names, and the FNV-1a hashes of their code
BOUNDS = re.compile(r"distort_geom_hard_bounds|0x2df3915781a4dde3|0x0aeaf7891671867f|0x248c51c45f8b1526|Q1W_\w+_FNV", re.IGNORECASE)
WHERE = {"quest1_walls.h", "walls.frag", "test_walls_gpu.c", "quest1_compat_pipelines.c"}


def source(name):
    with open(os.path.join(LAYER, name), encoding="utf-8", errors="replace") as f:
        return f.read()


def test_matched_in_one_place():
    names = [n for n in sorted(os.listdir(LAYER)) if n.endswith((".c", ".h", ".cpp", ".vert", ".frag", ".comp", ".sh"))]
    assert "quest1_compat.c" in names
    assert {n for n in names if BOUNDS.search(source(n))} == WHERE


def test_steamvrs_own_are_left_alone():
    """The module that SteamVR's code becomes is SteamVR's (quest1_compat_modules.c knows nothing of them), and so is the pipeline: the one
    function that recognises them only says so."""
    pipelines = source("quest1_compat_pipelines.c")
    kind = pipelines[pipelines.index("static uint8_t qd_walls_kind("):]
    kind = kind[:kind.index("\n}\n")]
    assert len(BOUNDS.findall(pipelines)) == len(BOUNDS.findall(kind))
    assert "const VkGraphicsPipelineCreateInfo *ci" in kind and "CreateGraphicsPipelines" not in kind


def test_left_out_only_when_taken():
    """The one thing that keeps a draw of theirs from vrcompositor's eye."""
    cmds = source("quest1_scanout_cmds.c")
    assert cmds.count("qw_draw(") == 1
    assert re.search(r"if \(qw_draw\(cb, n, ic, fi, vo, fin\)\)\s*return;", cmds)
