"""The vulkan13 layer (src/vk13) on a PC's software driver (Mesa's lavapipe), cut down to what the Adreno 540's has.

vk13test draws, copies and computes, and looks at the result. Between it and Mesa: the layer, and hide11, which stops the
program when the layer lets anything through that the headset's driver would not understand. So each test here fails without
the layer's code for it. Skipped without a compiler, the Vulkan headers (Q1_SDK_DIR) or lavapipe. synchronization2 is Khronos'
layer, built by src/vk13/build.sh: its test is skipped when Q1_VK13_SYNC2 does not name the library."""
import glob
import os
import shutil
import subprocess
import sys

import pytest

from conftest import ROOT, find_compiler

VK13 = os.path.join(ROOT, "src", "vk13")
OURS = ["rendering_clear_draw", "rendering_depth", "rendering_resolve", "rendering_suspend", "rendering_secondary",
        "rendering_views_go", "timeline_order", "timeline_wait_before_signal", "timeline_early_value", "timeline_wait_mixed",
        "timeline_host_threads", "queries_plain", "query_reset", "query_reuse", "copy2", "imageless", "maintenance4", "format_flags2", "shader_later",
        "shader_terminate"]


def lavapipe():
    for d in ("/usr/share/vulkan/icd.d", "/etc/vulkan/icd.d"):
        found = sorted(glob.glob(os.path.join(d, "lvp_icd*.json")))
        if found:
            return found[0]
    return None


@pytest.fixture(scope="module")
def built(tmp_path_factory):
    cc, sdk, icd = find_compiler("c"), os.environ.get("Q1_SDK_DIR"), lavapipe()
    if not sys.platform.startswith("linux") or not cc or not sdk or not icd:
        pytest.skip("needs Linux, a C compiler, Q1_SDK_DIR and Mesa's lavapipe (mesa-vulkan-drivers)")
    if not shutil.which("ldconfig") and not os.path.exists("/usr/lib/x86_64-linux-gnu/libvulkan.so.1"):
        pytest.skip("no Vulkan loader")
    out = str(tmp_path_factory.mktemp("vk13"))
    flags = [cc, "-std=gnu11", "-O1", "-g", "-w", "-I" + os.path.join(sdk, "Vulkan-Headers", "include")]
    lib = ["-fPIC", "-shared", "-fvisibility=hidden"]
    for args in (lib + ["-o", out + "/libVkLayer_quest1_vulkan13.so", VK13 + "/vk13.c", "-ldl", "-lpthread"],
                 lib + ["-o", out + "/libVkLayer_quest1_hide11.so", VK13 + "/test/hide11.c"],
                 ["-o", out + "/vk13test", VK13 + "/test/vk13test.c", "-ldl", "-lpthread"]):
        r = subprocess.run(flags + args, capture_output=True, text=True, timeout=300)
        assert r.returncode == 0, r.stderr[-3000:]
    shutil.copy(VK13 + "/VkLayer_quest1_vulkan13.json", out)
    shutil.copy(VK13 + "/test/VkLayer_quest1_hide11.json", out)
    sync2 = os.environ.get("Q1_VK13_SYNC2")
    if sync2:
        shutil.copy(sync2, out + "/libVkLayer_khronos_synchronization2.so")
    return out, icd, bool(sync2)


def run(built, layers, mode="ext", tests=(), shown=False):
    out, icd, sync2 = built
    env = dict(os.environ, VK_DRIVER_FILES=icd, VK_ICD_FILENAMES=icd, VK_LAYER_PATH=out, QUEST1_VK13=mode, LP_NUM_THREADS="2",
               VK_INSTANCE_LAYERS=":".join("VK_LAYER_QUEST1_" + x for x in layers))
    env["HIDE11_SHOWN"] = "1" if shown else "0"
    if not sync2:
        env["QUEST1_VK13_BELOW"] = ""
    r = subprocess.run([out + "/vk13test", *tests], env=env, capture_output=True, text=True, timeout=300)
    lines = [x.split() for x in r.stdout.splitlines()]
    return r, {x[1]: x[0] for x in lines if len(x) == 2 and x[0] in ("ok", "FAIL", "skip")}


def test_without_the_layer_nothing_is_there(built):
    r, res = run(built, ["hide11"])
    assert r.returncode == 0 and "Vulkan 1.1.128" in r.stdout, r.stdout + r.stderr
    # (queries_plain is Vulkan 1.0: what the driver does by itself)
    assert res.pop("queries_plain") == "ok" and set(res.values()) == {"skip"}, res


@pytest.mark.parametrize("mode", ["ext", "1.3"])
def test_with_the_layer(built, mode):
    r, res = run(built, ["vulkan13", "hide11"], mode)
    assert "LEAK" not in r.stderr, r.stderr
    assert {t: res.get(t) for t in OURS} == dict.fromkeys(OURS, "ok"), r.stdout + r.stderr
    assert res.get("sync2") == ("ok" if built[2] else "skip")
    assert r.returncode == 0
    if mode == "ext":
        assert "Vulkan 1.1.128" in r.stdout and "NOT there" not in r.stderr
    else:
        # the version changes and what it lacks is said
        assert "Vulkan 1.3." in r.stdout
        assert "NOT there" in r.stderr and "bufferDeviceAddress" in r.stderr and "vulkanMemoryModel" in r.stderr


def test_what_is_missing_is_not_claimed(built):
    r, res = run(built, ["vulkan13", "hide11"], "1.3", ["probe"])
    assert res and set(res.values()) == {"skip"}, r.stdout  # the hidden extensions of Qualcomm's driver: never ours to list


@pytest.mark.parametrize("mode", ["ext", "1.3"])
def test_what_the_driver_hides_and_is_shown(built, mode):
    """The headset as vk13test found it on 2026-12-24: the extensions that work are passed on, the dead ones are not believed
    (host query reset and imageless framebuffers are the layer's own then, extended dynamic state is missing)."""
    r, res = run(built, ["vulkan13", "hide11"], mode, shown=True)
    assert "LEAK" not in r.stderr and r.returncode == 0, r.stdout + r.stderr
    assert {t: res.get(t) for t in OURS} == dict.fromkeys(OURS, "ok"), r.stdout + r.stderr
    works = ["probe_nonuniform", "probe_buffer_address", "probe_scalar_layout", "probe_float16_int8", "probe_demote"]
    assert {t: res.get(t) for t in works} == dict.fromkeys(works, "ok"), r.stdout
    assert res["probe_dynamic_state"] == res["probe_update_after_bind"] == "skip"
    if mode == "1.3":
        missing = r.stderr.split("NOT there:")[1].splitlines()[0]
        assert "vkCmdSetCullMode" in missing and "bufferDeviceAddress" not in missing and "Demote" not in missing
