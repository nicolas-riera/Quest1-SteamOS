"""SteamVR's shared semaphores between vrcompositor's build of the layer and an Android application's (issue #94):
src/vklayer-steamvr/test_share.c, two processes and a small driver with the habits of Meta's.

The Android build (quest1_android.c) is compiled with the PC's C library, and with Android's where the NDK is (ANDROID_NDK, or
the name GitHub's runners give it): a static program, which a Linux PC runs as it is. The loader's own code, an application's
sandbox and Meta's driver are not here: docs/lepton-prep.md, "The layer in an Android application"."""
import glob
import os
import re
import subprocess
import sys

import pytest

from conftest import find_compiler

LAYER = os.path.join("src", "vklayer-steamvr")


def headers():
    d = os.path.join(os.environ.get("Q1_SDK_DIR", ""), "Vulkan-Headers", "include")
    if not sys.platform.startswith("linux") or not os.path.exists(os.path.join(d, "vulkan", "vulkan.h")):
        pytest.skip("needs Linux and Q1_SDK_DIR with the public Vulkan headers")
    return d


def ndk_clang():
    for name in ("ANDROID_NDK", "ANDROID_NDK_HOME", "ANDROID_NDK_LATEST_HOME"):
        found = glob.glob(os.path.join(os.environ.get(name) or "/nowhere", "toolchains/llvm/prebuilt/linux-x86_64/bin/clang"))
        if found and os.uname().machine == "x86_64":
            return found[0]
    pytest.skip("no Android NDK (ANDROID_NDK)")


def build(cc, root, out, sources, *flags):
    mdp = os.path.join(root, "src/monado/src/xrt/compositor/main")
    r = subprocess.run([cc, "-std=gnu11", "-O2", "-w", "-o", str(out), *[os.path.join(root, LAYER, s) for s in sources], "-I" + headers(),
                        "-I" + mdp, "-I" + mdp + "/msm", *flags], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return str(out)


SO = ["-fPIC", "-shared", "-fvisibility=hidden", "-pthread", "-ldl", "-lm"]


@pytest.fixture(scope="module")
def compositor(tmp_path_factory):
    """The program and vrcompositor's layer, as SteamVR runs it."""
    from conftest import ROOT
    headers()
    cc = find_compiler("c") or pytest.skip("no C compiler")
    d = tmp_path_factory.mktemp("share")
    return build(cc, ROOT, d / "share", ["test_share.c"], "-pthread", "-ldl"), build(cc, ROOT, d / "linux.so", ["quest1_compat.c"], *SO)


def share(tmp_path, compositor, app):
    sock = str(tmp_path / "s")
    c = subprocess.Popen([*compositor, sock, "compositor"], stderr=subprocess.PIPE, text=True)
    try:
        a = subprocess.run([*app, sock, "app"], stderr=subprocess.PIPE, text=True, timeout=60)
        said = c.communicate(timeout=60)[1]
    finally:
        c.kill()
    assert a.returncode == 0, a.stderr
    assert c.returncode == 0, said
    return a.stderr


def test_the_android_build_shares_semaphores_with_vrcompositors(root, tmp_path, compositor):
    layer = build(find_compiler("c"), root, tmp_path / "android.so", ["quest1_android.c"], *SO)
    share(tmp_path, compositor, [compositor[0], layer])


def test_with_androids_c_library(root, tmp_path, compositor):
    clang = ndk_clang()
    app = build(clang, root, tmp_path / "app", ["test_share.c", "quest1_android.c"], "--target=x86_64-linux-android30", "-static",
                "-DSTATIC_LAYER", "-ldl")
    share(tmp_path, compositor, [app, "-"])


def test_androids_loader_gets_what_it_looks_for(root):
    """The functions of layers_extensions.cpp, the layer's name in Lepton's settings, a file name the loader takes."""
    src = open(os.path.join(root, LAYER, "quest1_android.c"), encoding="utf-8").read()
    out = set(re.findall(r"^EXPORT VKAPI_ATTR \w+ VKAPI_CALL (vk\w+)", src, re.M))
    assert out == {"vkEnumerateInstanceLayerProperties", "vkEnumerateDeviceLayerProperties", "vkEnumerateInstanceExtensionProperties",
                   "vkEnumerateDeviceExtensionProperties", "vkGetInstanceProcAddr", "vkGetDeviceProcAddr"}
    name = re.search(r'#define LAYER_NAME "(\w+)"', src).group(1)
    wrapper = open(os.path.join(root, "tools/headset-dev/lepton/liblepton-q1.sh"), encoding="utf-8").read()
    assert "ENABLED_VULKAN_LAYER_IDS+=(%s)" % name in wrapper
    assert '"$OUT/libVkLayer_quest1_android.so"' in open(os.path.join(root, LAYER, "build_android.sh"), encoding="utf-8").read()


def test_an_application_gets_no_more_than_the_semaphores(root):
    """Nothing of vrcompositor's or Steam's in the application's build."""
    src = open(os.path.join(root, LAYER, "quest1_android.c"), encoding="utf-8").read()
    assert set(re.findall(r'^#include "(quest1_\w+\.c)"', src, re.M)) == {
        "quest1_compat_timeline.c", "quest1_compat_submit.c", "quest1_compat_physdev.c", "quest1_compat_sync.c", "quest1_compat_ring.c",
        "quest1_compat_device.c", "quest1_compat_instance.c", "quest1_apporder.c"}


DRIVER = r"""
// what Meta's driver does in its first call, by its code: no look at the module's version, the function at 128 bytes of the device,
// asked for 0x1000, and that one kept for later
#include <assert.h>
#include <stdint.h>
#include <string.h>
int hw_get_module(const char *id, void **out);
int main(void)
{
    char *module, *device;
    assert(hw_get_module("gralloc", (void **)&module) == 0 && module);
    int (*open)(void *, const char *, void **);
    memcpy(&open, *(char **)(module + 32), 8);
    assert(open(module, "gralloc", (void **)&device) == 0 && device);
    void *(*get_function)(void *, int);
    memcpy(&get_function, device + 128, 8);
    int (*perform)(void *, int, ...) = (int (*)(void *, int, ...))get_function(device, 0x1000);
    int out = 7;
    assert(perform && perform(device, 6, "a buffer", &out) != 0 && out == 7);
    assert(!get_function(device, 1));
    void *other;
    assert(hw_get_module("camera", &other) != 0);
    return 0;
}
"""


def test_metas_driver_gets_a_module_it_can_use(root, build_native):
    if os.name == "nt" or sys.maxsize < 2**32:
        pytest.skip("needs a 64-bit Unix")
    exe = build_native(DRIVER, lang="c", flags=[os.path.join(root, LAYER, "quest1_android_hal.c"), "-ldl"])
    assert subprocess.run([exe]).returncode == 0
