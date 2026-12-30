"""src/vklayer-steamvr/quest1_compat_cmdbuf.c: the buffers noted as holding 32-bit indices."""
import subprocess
import sys
from pathlib import Path

import pytest


def test_a_destroyed_buffer_is_forgotten(root, build_native):
    """The driver gives a destroyed buffer's handle to a new one: its 16-bit indices were then bound as 32-bit ones. And
    the table (256) filled up, one entry a mesh of the room setup, after which no new mesh was noted."""
    src = (Path(root) / "src/vklayer-steamvr/quest1_compat_cmdbuf.c").read_text(encoding="utf-8")
    table = src[src.index("#define U32_IBS"):src.index("//! Under u32_lock: memory m's slot")]
    code = src[src.index("static void u32_note("):src.index("// --- vkCmdUpdateBuffer through")]
    exe = build_native("""
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
typedef uint64_t VkBuffer;
%s
%s
int main(void)
{
	for (uint64_t b = 1; b <= 3 * U32_IBS; b++) { // more meshes than entries, one after the other, at two offsets
		u32_note(b, 0, true);
		u32_note(b, 64, true);
		if (u32_nibs != 2)
			return 1;
		u32_forget_buffer(b + 1); // another one: nothing goes
		if (u32_nibs != 2)
			return 2;
		u32_forget_buffer(b);
		if (u32_nibs)
			return 3;
	}
	return 0;
}
""" % (table, code), lang="c", flags=["-pthread"])
    assert subprocess.run([exe]).returncode == 0
    destroy = (Path(root) / "src/vklayer-steamvr/quest1_compat_descriptors.c").read_text(encoding="utf-8")
    body = destroy[destroy.index("DestroyBuffer(VkDevice"):]
    assert body.index("u32_forget_buffer(b);") < body.index("->DestroyBuffer(")


def test_a_buffer_that_lives_is_known_whatever_came_and_went(root, build_native):
    """The tables of buffers of a SteamVR that runs for days: the destroyed ones kept their places, then took those of the living."""
    src = lambda n: (Path(root) / "src/vklayer-steamvr" / n).read_text(encoding="utf-8")
    c, b = src("quest1_compat_cmdbuf.c"), src("quest1_backdrop.c")
    exe = build_native("""
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint64_t VkBuffer, VkDeviceMemory, VkDeviceSize;
typedef struct { VkDeviceSize size; unsigned usage; } VkBufferCreateInfo;
#define VK_BUFFER_USAGE_VERTEX_BUFFER_BIT 1
static int qs_scene_w = 1;
%s
%s
%s
%s
int main(void)
{
	const VkBufferCreateInfo ci = {.size = 80, .usage = 1};
	const uint64_t mine = 0x7f0010;
	u32_bind(mine, 5, 0);
	qbm_note_buffer(mine, &ci);
	// 200 alive at a time, 40000 in all
	for (uint64_t i = 0; i < 40000; i++) {
		uint64_t b = 0x100000 + i * 112, old = b - 200 * 112;
		u32_bind(b, 6, 0);
		qbm_note_buffer(b, &ci);
		if (u32_buf_slot(b, false) < 0 || !qbm_find(b))
			return 1;
		if (i >= 200) {
			u32_forget_buffer(old);
			qbm_forget(old);
			if (qbm_find(old))
				return 2;
		}
		for (uint64_t k = 1; k < 200 && k <= i; k += 13)
			if (!qbm_find(b - k * 112))
				return 3;
		if (u32_buf_slot(mine, false) < 0 || u32_bufs[u32_buf_slot(mine, false)].mem != 5 || !qbm_find(mine))
			return 4;
	}
	return 0;
}
""" % (c[c.index("#define U32_IBS"):c.index("//! Under u32_lock: memory m's slot")],
       c[c.index("static void u32_forget_buffer("):c.index("// --- vkCmdUpdateBuffer through")],
       c[c.index("static void u32_bind("):c.index("static VKAPI_ATTR VkResult VKAPI_CALL BindBufferMemory(")],
       b[b.index("#define QBM_BUFS"):b.index("//! Whether the texture coordinates of vertices")]), lang="c", flags=["-pthread", "-lm"])
    assert subprocess.run([exe]).returncode == 0
    body = src("quest1_compat_descriptors.c").split("DestroyBuffer(VkDevice", 1)[1]
    assert body.index("qbm_forget(") < body.index("->DestroyBuffer(")


@pytest.mark.skipif(sys.platform == "win32", reason="needs sys/mman.h")
def test_a_copy_is_read_only_where_the_program_has_it_mapped(root, build_native):
    """Terraria with Vulkan, 2026-12-30: the shim had moved the mapping (a 32-bit program under Wine), the layer read its old place, and the
    fault left the lock held. The page after a mapping, and one that moved, cannot be read here either."""
    src = lambda n: (Path(root) / "src/vklayer-steamvr" / n).read_text(encoding="utf-8")
    c = src("quest1_compat_cmdbuf.c")
    exe = build_native("""
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
// (what of vulkan.h it takes: GitHub's runners do not have that)
#define VKAPI_ATTR
#define VKAPI_CALL
#define VK_WHOLE_SIZE (~0ull)
typedef uint32_t VkFlags, VkMemoryMapFlags;
typedef uint64_t VkDeviceSize;
typedef enum { VK_SUCCESS = 0, VK_ERROR_MEMORY_MAP_FAILED = -5 } VkResult;
enum { VK_MEMORY_MAP_PLACED_BIT_EXT = 1 };
typedef struct VkDevice_T *VkDevice;
typedef struct VkDeviceMemory_T *VkDeviceMemory;
typedef struct VkBuffer_T *VkBuffer;
typedef VkResult (*PFN_vkMapMemory)(VkDevice, VkDeviceMemory, VkDeviceSize, VkDeviceSize, VkMemoryMapFlags, void **);
static VkMemoryMapFlags seen;
static char *page;
static VKAPI_ATTR VkResult VKAPI_CALL driver_map(VkDevice d, VkDeviceMemory m, VkDeviceSize o, VkDeviceSize n, VkMemoryMapFlags f, void **p)
{
	seen = f;
	*p = page + o;
	return VK_SUCCESS;
}
static struct device { PFN_vkMapMemory MapMemory; } dev = {driver_map};
static struct device *device_of(const void *p) { return &dev; }
static void qrw_map(VkDeviceMemory m, void *p) {}
%s
%s
%s
int main(void)
{
	const VkBuffer b = (VkBuffer)0x7f0010;
	const VkDeviceMemory m = (VkDeviceMemory)0x5000;
	void *p;
	page = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	mprotect(page + 4096, 4096, PROT_NONE);
	u32_bind(b, m, 256);
	if (u32_source(b, 0, 64))
		return 1; // not mapped yet
	if (MapMemory(NULL, m, 0, 4096, 0, &p) || u32_source(b, 0, 64) != page + 256 || u32_source(b, 4096 - 256 - 64, 64) != page + 4096 - 64)
		return 2;
	if (u32_source(b, 4096 - 256 - 60, 64) || u32_source(b, 1 << 20, 64) || u32_source(b, 0, ~0ull - 100))
		return 3; // past its end
	u32_map(m, NULL, 0, 0);
	if (MapMemory(NULL, m, 1024, VK_WHOLE_SIZE, 0, &p) || u32_source(b, 0, 64) || u32_source(b, 768, 64) != page + 1024)
		return 4; // before its start
	// one that the shim moves: known to nobody here, also where the one before was
	if (MapMemory(NULL, m, 0, 4096, VK_MEMORY_MAP_PLACED_BIT_EXT, &p) || seen || u32_source(b, 0, 64))
		return 5;
	return 0;
}
""" % (c[c.index("static pthread_mutex_t u32_lock"):c.index("//! The memory buffer b is bound to and where in it")],
       c[c.index("static void u32_bind("):c.index("static VKAPI_ATTR VkResult VKAPI_CALL BindBufferMemory(")],
       c[c.index("static void u32_map("):c.index("static VKAPI_ATTR void VKAPI_CALL UnmapMemory(")]), lang="c", flags=["-pthread"])
    assert subprocess.run([exe]).returncode == 0
    assert "layer_gdpa ? VK_MEMORY_MAP_PLACED_BIT_EXT : 0" in src("quest1_vkshim.c")


def test_no_wait_of_the_display_goes_by_the_wall_clock(root):
    """The network sets it back after a start: a picture whose signal was lost then waited for as long as that."""
    for f in (Path(root) / "src/vklayer-steamvr").glob("quest1_*.c"):
        if f.name != "quest1_compat_pcache.c":  # (a wait of minutes, for the disk)
            assert "CLOCK_REALTIME" not in f.read_text(encoding="utf-8"), f.name
