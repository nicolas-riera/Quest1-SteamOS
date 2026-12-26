"""src/v4l2shim/quest1_streamovr.c: a gamepad's vibration reaches both controllers, through either interface (#197).

The shim is built as it is on the headset, with a stand-in for Valve's libopenvr_api.so beside the client: a C function table (SDL's
gamepad code) and a C++-like object, which print what they are asked to vibrate."""
import subprocess
import sys
from pathlib import Path

import pytest

from conftest import find_compiler

STAND_IN = r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static uint64_t handle_of(const char *name)
{
	return strstr(name, "haptic_left") ? 11 : strstr(name, "haptic_right") ? 22 : 33;
}
static int table_handle(const char *name, uint64_t *h) { *h = handle_of(name); return 0; }
static int table_vibrate(uint64_t a, float start, float duration, float frequency, float amplitude, uint64_t device)
{
	printf("table %d %.2f\n", (int)a, amplitude);
	return 0;
}
static int object_handle(void *self, const char *name, uint64_t *h) { *h = handle_of(name); return 0; }
static int object_vibrate(void *self, uint64_t a, float start, float duration, float frequency, float amplitude, uint64_t device)
{
	printf("object %d %.2f\n", (int)a, amplitude);
	return 0;
}
static void *table[32] = {[2] = (void *)table_handle, [21] = (void *)table_vibrate};
static void *vtable[2 + 32] = {[2 + 2] = (void *)object_handle, [2 + 21] = (void *)object_vibrate};
static void **object = vtable + 2;
void *VR_GetGenericInterface(const char *version, int *err)
{
	if (!strcmp(version, "FnTable:IVRInput_010"))
		return table;
	return strcmp(version, "IVRInput_010") ? NULL : (void *)&object;
}
"""

CLIENT = r"""
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
typedef int (*c_handle_t)(const char *, uint64_t *);
typedef int (*c_vibrate_t)(uint64_t, float, float, float, float, uint64_t);
typedef int (*handle_t)(void *, const char *, uint64_t *);
typedef int (*vibrate_t)(void *, uint64_t, float, float, float, float, uint64_t);
#define LEFT "/actions/virtualgamepad/out/haptic_left"
#define RIGHT "/actions/virtualgamepad/out/haptic_right"
int main(int argc, char **argv)
{
	void *shim = dlopen(argv[1], RTLD_NOW);
	if (!shim)
		return puts(dlerror()), 1;
	void *(*get)(const char *, int *) = dlsym(shim, "VR_GetGenericInterface");
	int err = 0;
	void **table = get("FnTable:IVRInput_010", &err);
	void ***object = get("IVRInput_010", &err);
	if (!table || !object)
		return puts("no interface"), 1;
	uint64_t left = 0, right = 0;
	((c_handle_t)table[2])(LEFT, &left);
	((c_handle_t)table[2])(RIGHT, &right);
	((c_vibrate_t)table[21])(left, 0, 0.5f, 160, 0.75f, 0);
	((handle_t)(*object)[2])(object, LEFT, &left);
	((handle_t)(*object)[2])(object, RIGHT, &right);
	((vibrate_t)(*object)[21])(object, left, 0, 0.5f, 160, 0.9f, 0);
	return 0;
}
"""


def test_both_controllers_vibrate(root, tmp_path):
    if not sys.platform.startswith("linux"):
        pytest.skip("the shim needs Linux (/proc/self/exe, glibc)")
    cc = find_compiler("c")
    if not cc:
        pytest.skip("no c compiler")
    (tmp_path / "standin.c").write_text(STAND_IN)
    (tmp_path / "client.c").write_text(CLIENT)
    shim = tmp_path / "shim" / "libquest1_streamovr.so"
    shim.parent.mkdir()
    shared = ["-fPIC", "-shared"]
    for args in ([*shared, "-o", tmp_path / "libopenvr_api.so", tmp_path / "standin.c"],
                 [*shared, "-fvisibility=hidden", "-o", shim, Path(root) / "src/v4l2shim/quest1_streamovr.c", "-ldl", "-lpthread"],
                 ["-o", tmp_path / "client", tmp_path / "client.c", "-ldl"]):
        subprocess.run([cc, *map(str, args)], check=True, timeout=120)
    r = subprocess.run([str(tmp_path / "client"), str(shim)], capture_output=True, text=True, timeout=30)
    assert r.returncode == 0, r.stdout + r.stderr
    said = sorted(r.stdout.splitlines())
    assert said == ["object 11 0.90", "object 22 0.90", "table 11 0.75", "table 22 0.75"], r.stdout
