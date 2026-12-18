"""The Vulkan layer (src/vklayer-steamvr) leaves SteamVR's play area bounds as SteamVR draws them.

Twice the layer changed how they are drawn, for their GPU cost, and twice they no longer showed in the headset: a
cheaper fragment shader (9e182ef, 2026-12-16), then a twin pipeline that drew each line as a narrow band (f642f34,
2026-12-16). The user found the bounds gone, streamed or not (2026-12-18); SteamVR's own drawing showed them again on
the same boot. The bounds are a safety feature: a new attempt needs a check worn (the bounds seen at an edge of the
play area), and then this test changes with it. docs/streaming.md, "The play area's bounds are SteamVR's again".
"""
import os
import re

LAYER = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src", "vklayer-steamvr")

# SteamVR 2.19.3's bounds shaders: their file names, and the FNV-1a hashes of their code the layer matched them by
BOUNDS = re.compile(r"distort_geom_hard_bounds|0x2df3915781a4dde3|0x0aeaf7891671867f", re.IGNORECASE)


def layer_sources():
    for name in sorted(os.listdir(LAYER)):
        if name.endswith((".c", ".h", ".cpp", ".vert", ".frag", ".comp", ".sh")):
            yield name, os.path.join(LAYER, name)


def test_layer_sources_found():
    assert any(name == "quest1_compat.c" for name, _ in layer_sources())


def test_bounds_shaders_not_matched_by_the_layer():
    hits = []
    for name, path in layer_sources():
        with open(path, encoding="utf-8", errors="replace") as f:
            for n, line in enumerate(f, 1):
                if BOUNDS.search(line):
                    hits.append(f"{name}:{n}: {line.strip()}")
    assert not hits, "the layer changes SteamVR's play area bounds again:\n" + "\n".join(hits)
