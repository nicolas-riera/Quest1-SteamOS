"""The Vulkan shim (src/vklayer-steamvr/quest1_vkshim.c) as the libvulkan.so.1 that a program is linked with.

SteamVR's helloxr ended with "undefined symbol: vkGetPhysicalDeviceQueueFamilyProperties" (2026-12-24): the shim had only what
Steam and Chromium look up. Skipped without a compiler, the Vulkan headers (Q1_SDK_DIR) or, to run it, xcb and Mesa's lavapipe."""
import ctypes.util
import glob
import importlib.util
import os
import re
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path

import pytest

from conftest import ROOT, find_compiler

D = os.path.join(ROOT, "src", "vklayer-steamvr")
SDK = os.environ.get("Q1_SDK_DIR")
HEADERS = os.path.join(SDK, "Vulkan-Headers") if SDK else ""
LOADERS = glob.glob("/usr/lib/*-linux-gnu/libvulkan.so.1") + glob.glob("/usr/lib64/libvulkan.so.1")
ICDS = sorted(glob.glob("/usr/share/vulkan/icd.d/lvp_icd*.json"))


def listed():
    with open(os.path.join(D, "quest1_exports.inc"), encoding="utf-8") as f:
        return re.findall(r"^Q1X\(\w, \w, \w+, (vk\w+), ", f.read(), re.M)


def generator():
    spec = importlib.util.spec_from_file_location("gen_exports", os.path.join(D, "gen_exports.py"))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def test_each_function_once():
    names = listed()
    assert len(names) > 200 and len(set(names)) == len(names)
    assert {"vkGetPhysicalDeviceQueueFamilyProperties", "vkCmdDraw", "vkQueuePresentKHR", "vkCreateXcbSurfaceKHR"} <= set(names)


@pytest.mark.skipif(not os.path.exists(os.path.join(HEADERS, "registry", "vk.xml")), reason="no registry (Q1_SDK_DIR)")
def test_the_list_is_the_registry_s():
    """Every function of the versions and extensions that the list knows, as the registry of the headers at hand has them."""
    text = generator().generate(os.path.join(HEADERS, "registry", "vk.xml"))
    with open(os.path.join(D, "quest1_exports.inc"), encoding="utf-8") as f:
        known = set(re.findall(r"#ifdef (\w+)", f.read()))
    want, macro = set(), None
    for line in text.splitlines():
        if line.startswith("#ifdef"):
            macro = line.split()[1]
        elif line.startswith("Q1X") and macro in known:
            want.add(re.match(r"Q1X\(\w, \w, \w+, (vk\w+), ", line).group(1))
    assert len(want) > 200 and want <= set(listed()), "run gen_exports.py again: " + ", ".join(sorted(want - set(listed())))


@pytest.fixture(scope="module")
def shim(tmp_path_factory):
    cc = find_compiler("c")
    if not sys.platform.startswith("linux") or not cc or not HEADERS or not ctypes.util.find_library("xcb-shm"):
        pytest.skip("needs Linux, a C compiler, Q1_SDK_DIR and xcb-shm")
    out = str(tmp_path_factory.mktemp("vkshim"))
    r = subprocess.run([cc, "-std=gnu11", "-O2", "-w", "-fPIC", "-shared", "-fvisibility=hidden", "-Wl,-soname,libvulkan.so.1",
                        "-Wl,-z,nodelete", "-I" + HEADERS + "/include", "-I" + D + "/../monado/src/xrt/compositor/main",
                        "-I" + D + "/../monado/src/xrt/compositor/main/msm", "-o", out + "/libvulkan.so.1", D + "/quest1_vkshim.c", D + "/quest1_vkshim_bc.c",
                        D + "/quest1_wsi_x11.c", "-ldl", "-lpthread", "-lxcb", "-lxcb-shm"], capture_output=True, text=True, timeout=300)
    if r.returncode and re.search(r"xcb/\w+\.h|cannot find -lxcb", r.stderr):
        pytest.skip("no xcb headers")
    assert r.returncode == 0, r.stderr[-3000:]
    os.symlink("libvulkan.so.1", out + "/libvulkan.so")
    return cc, out


def symbols(lib):
    r = subprocess.run(["nm", "-D", "--defined-only", lib], capture_output=True, text=True, timeout=60, check=True)
    return {x.split()[-1].split("@")[0] for x in r.stdout.splitlines() if x.split()[-1].startswith("vk")}


def test_the_symbols_are_there(shim):
    have = symbols(shim[1] + "/libvulkan.so.1")
    assert set(listed()) <= have
    for loader in LOADERS[:1]:  # what programs are linked with elsewhere
        assert symbols(loader) <= have, sorted(symbols(loader) - have)


def test_a_linked_program(shim, tmp_path):
    if not ICDS or not LOADERS:
        pytest.skip("no lavapipe (mesa-vulkan-drivers)")
    cc, out = shim
    exe = str(tmp_path / "linked")
    r = subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-I" + HEADERS + "/include", "-o", exe, D + "/test_exports.c", "-L" + out,
                        "-Wl,-z,now", "-lvulkan"], capture_output=True, text=True, timeout=300)
    assert r.returncode == 0, r.stderr[-3000:]
    env = dict(os.environ, LD_LIBRARY_PATH=out, QUEST1_VKSHIM_NEXT=LOADERS[0], QUEST1_VKSHIM_LAYER="none", LP_NUM_THREADS="2",
               VK_DRIVER_FILES=ICDS[0], VK_ICD_FILENAMES=ICDS[0], NODEVICE_SELECT="1")
    r = subprocess.run([exe], env=env, capture_output=True, text=True, timeout=120)
    assert r.returncode == 0 and r.stdout.splitlines()[-1] == "ok", r.stdout + r.stderr
    assert "vkCreateXlibSurfaceKHR was called" in r.stderr, r.stderr
    browser = str(tmp_path / "steamwebhelper")  # the same program by the name of one that gets one queue (quest1_onequeue.h)
    os.rename(exe, browser)
    r = subprocess.run([browser], env=env, capture_output=True, text=True, timeout=120)
    assert r.returncode == 0 and r.stdout.splitlines()[-1] == "ok", r.stdout + r.stderr


def test_one_queue_for_the_browsers(tmp_path):
    cc = find_compiler("c")
    if not cc or not HEADERS:
        pytest.skip("needs a C compiler and Q1_SDK_DIR")
    exe = str(tmp_path / "onequeue")
    r = subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-Werror", "-I" + HEADERS + "/include", "-o", exe, D + "/test_onequeue.c"],
                       capture_output=True, text=True, timeout=120)
    assert r.returncode == 0, r.stderr[-3000:]
    assert subprocess.run([exe], capture_output=True, text=True, timeout=60).stdout == "ok\n"


@pytest.mark.parametrize("name", ["test_wsi_x11", "steamwebhelper"])
def test_windows_that_show_nothing(shim, tmp_path, name):
    """The shim's own window pictures on a virtual screen: an unused one gives its memory back once its window is gone, and Steam's windows share
    their first until they show something (quest1_wsi_x11_swapchains.c). The program looks at the pixels too."""
    cc, out = shim
    if not ICDS or not LOADERS or not shutil.which("Xvfb"):
        pytest.skip("no lavapipe (mesa-vulkan-drivers) or no Xvfb")
    exe = str(tmp_path / name)
    r = subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-I" + HEADERS + "/include", "-o", exe, D + "/test_wsi_x11.c", "-lxcb", "-ldl"],
                       capture_output=True, text=True, timeout=120)
    assert r.returncode == 0, r.stderr[-3000:]
    # a display of this run's own, waited for by its abstract socket: -displayfd never answers where /tmp/.X11-unix cannot be written, as in WSL
    display = str(1000 + os.getpid() % 5000 + (name == "steamwebhelper"))
    screen = subprocess.Popen(["Xvfb", ":" + display, "-screen", "0", "1400x900x24", "-nolisten", "tcp"], stderr=subprocess.DEVNULL)
    try:
        for _ in range(200):
            with socket.socket(socket.AF_UNIX) as c:
                if c.connect_ex("\0/tmp/.X11-unix/X" + display) == 0:
                    break
            time.sleep(0.1)
        else:
            pytest.fail("Xvfb did not start")
        env = dict(os.environ, DISPLAY=":" + display, LD_LIBRARY_PATH=out, QUEST1_VKSHIM_WSI="1", QUEST1_VKSHIM_LAYER="none",
                   QUEST1_VKSHIM_NEXT=LOADERS[0], VK_DRIVER_FILES=ICDS[0], VK_ICD_FILENAMES=ICDS[0], NODEVICE_SELECT="1")
        r = subprocess.run([exe, "20", "unused"], env=env, capture_output=True, text=True, timeout=120)
    finally:
        screen.terminate()
        screen.wait(20)
    assert r.returncode == 0 and "FAIL" not in r.stdout, r.stdout + r.stderr
    assert r.stdout.count(", ok") == (7 if name == "steamwebhelper" else 5), r.stdout


def test_bc_calls(tmp_path):
    """The BC textures' part against a driver that only notes what reaches it (test_bc_calls.c)."""
    cc = find_compiler("c")
    if not sys.platform.startswith("linux") or not cc or not HEADERS:
        pytest.skip("needs Linux, a C compiler and Q1_SDK_DIR")
    exe = str(tmp_path / "bc_calls")
    r = subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-I" + HEADERS + "/include", "-o", exe, D + "/test_bc_calls.c", "-pthread"],
                       capture_output=True, text=True, timeout=300)
    assert r.returncode == 0, r.stderr[-3000:]
    r = subprocess.run([exe], capture_output=True, text=True, timeout=120)
    assert r.returncode == 0 and r.stdout.splitlines()[-1] == "ok", r.stdout + r.stderr


def test_device_from_its_own_instance(shim, tmp_path):
    """vkCreateDevice goes to the instance of the physical device, not to the latest one, destroyed or not."""
    cc, out = shim
    fake, exe = str(tmp_path / "fake.so"), str(tmp_path / "instances")
    for args in (["-DFAKE_DRIVER", "-fPIC", "-shared", "-o", fake], ["-o", exe]):
        r = subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-I" + HEADERS + "/include", *args, D + "/test_instances.c",
                            "-ldl"], capture_output=True, text=True, timeout=300)
        assert r.returncode == 0, r.stderr[-3000:]
    env = dict(os.environ, QUEST1_VKSHIM_NEXT=fake, QUEST1_VKSHIM_LAYER="none")
    env.pop("QUEST1_VKSHIM_WSI", None)
    r = subprocess.run([exe, out + "/libvulkan.so.1"], env=env, capture_output=True, text=True, timeout=120)
    assert r.returncode == 0 and r.stdout.splitlines()[-1] == "ok", r.stdout + r.stderr


def test_bc_texture_mapped_with_map_memory2(shim, tmp_path):
    """Wine maps with vkMapMemory2: the BC part must see that mapping, or the texture goes to the GPU as it is."""
    cc, out = shim
    fake, exe = str(tmp_path / "fake.so"), str(tmp_path / "bc_map")
    for args in (["-DFAKE_DRIVER", "-fPIC", "-shared", "-o", fake], ["-o", exe]):
        r = subprocess.run([cc, "-std=gnu11", "-O2", "-Wall", "-I" + HEADERS + "/include", *args, D + "/test_bc_map.c", "-ldl"],
                           capture_output=True, text=True, timeout=300)
        assert r.returncode == 0, r.stderr[-3000:]
    env = dict(os.environ, QUEST1_VKSHIM_NEXT=fake, QUEST1_VKSHIM_LAYER="none", QUEST1_VKSHIM_BC="1", QUEST1_VKSHIM_PLACED="1")
    env.pop("QUEST1_VKSHIM_WSI", None)
    r = subprocess.run([exe, out + "/libvulkan.so.1"], env=env, capture_output=True, text=True, timeout=120)
    assert r.returncode == 0 and r.stdout.splitlines()[-1] == "ok", r.stdout + r.stderr


def test_both_builds_take_the_same_sources():
    """tools/build-native.sh makes the shim for a version, device/holo-steam-session.sh (VKSRC=) on the headset: the second left out
    quest1_vkshim_bc.c until 2026-12-30, and its library had an undefined symbol."""
    root = Path(ROOT)
    made = []
    for script in ("tools/build-native.sh", "device/holo-steam-session.sh"):
        text = (root / script).read_text(encoding="utf-8").replace("\\\n", " ")
        line = next(x for x in text.splitlines() if "libvulkan.so.1" in x and "quest1_vkshim.c" in x)
        made.append(set(re.findall(r"(quest1_\w+\.c)\b", line)))
    assert made[0] == made[1] and "quest1_vkshim_bc.c" in made[0]
