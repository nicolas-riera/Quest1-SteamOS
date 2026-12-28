"""SteamVR's full-screen picture that the layer takes the place of (src/vklayer-steamvr/quest1_scanout.c, qs_plain_image): the images share one memory,
and the kernel is asked not to give that any pages (docs/performance.md, 2026-12-27)."""
import os
import subprocess
import sys
from pathlib import Path

import pytest

C = r"""
#undef NDEBUG
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include <vulkan/vulkan.h>
struct device { PFN_vkGetDeviceProcAddr gdpa; };
struct qd_swapchain { struct device *d; VkDevice device; VkDeviceMemory memory[3]; };
static VkDeviceSize asked[8], backed;
static int nasked, allocated, bound, patched = 3; // the driver's file
static VkDeviceSize lazy;
static int lazy_next(VkDeviceSize size) { if (patched < 0) return -1; asked[nasked++] = lazy = size; return patched; }
static VkResult create(VkDevice d, const VkImageCreateInfo *c, const VkAllocationCallbacks *a, VkImage *i) { *i = (VkImage)7; return VK_SUCCESS; }
static void reqs_(VkDevice d, VkImage i, VkMemoryRequirements *r) { *r = (VkMemoryRequirements){18432000, 4096, 6}; }
static VkResult alloc(VkDevice d, const VkMemoryAllocateInfo *m, const VkAllocationCallbacks *a, VkDeviceMemory *o)
{
	assert(m->memoryTypeIndex == 1);
	backed += lazy == m->allocationSize ? 0 : m->allocationSize;
	*o = (VkDeviceMemory)(uintptr_t)(100 + ++allocated);
	return VK_SUCCESS;
}
static VkResult bind_(VkDevice d, VkImage i, VkDeviceMemory m, VkDeviceSize o) { assert(m == (VkDeviceMemory)(uintptr_t)101); bound++; return VK_SUCCESS; }
static PFN_vkVoidFunction gdpa(VkDevice d, const char *n)
{
	return !strcmp(n, "vkCreateImage") ? (PFN_vkVoidFunction)create : !strcmp(n, "vkGetImageMemoryRequirements") ? (PFN_vkVoidFunction)reqs_ :
	       !strcmp(n, "vkAllocateMemory") ? (PFN_vkVoidFunction)alloc : (PFN_vkVoidFunction)bind_;
}
@FUNCTION@
int main(void)
{
	struct device d = {gdpa};
	for (int kernel = 0; kernel < 2; kernel++) {
		struct qd_swapchain sc = {&d};
		VkImage image[3];
		VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
		nasked = allocated = bound = 0;
		backed = 0;
		patched = kernel ? 3 : -1;
		for (int i = 0; i < 3; i++)
			assert(qs_plain_image(&sc, &ici, &image[i], &sc.memory[i]) == VK_SUCCESS);
		assert(allocated == 1 && bound == 3 && sc.memory[0] && !sc.memory[1] && !sc.memory[2]);
		// with the kernel's patch no pages, and what is allocated next has its own; without it as before
		assert(kernel ? backed == 0 && nasked == 2 && asked[0] == 18432000 && lazy == 0 : backed == 18432000);
	}
	return 0;
}
"""


def test_it_takes_no_memory(root, build_native):
    sdk = Path(os.environ.get("Q1_SDK_DIR", "")) / "Vulkan-Headers" / "include"
    if not sys.platform.startswith("linux") or not (sdk / "vulkan/vulkan.h").exists():
        pytest.skip("needs Linux and Q1_SDK_DIR with the public Vulkan headers")
    source = (Path(root) / "src/vklayer-steamvr/quest1_scanout.c").read_text(encoding="utf-8")
    start = source.index("static VkResult qs_plain_image(")
    exe = build_native(C.replace("@FUNCTION@", source[start:source.index("\n}\n", start) + 3]), lang="c", flags=["-I" + str(sdk)])
    r = subprocess.run([exe], capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stderr
