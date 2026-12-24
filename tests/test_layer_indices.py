"""src/vklayer-steamvr/quest1_compat_cmdbuf.c: the buffers noted as holding 32-bit indices."""
import subprocess
from pathlib import Path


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


def test_no_wait_of_the_display_goes_by_the_wall_clock(root):
    """The network sets it back after a start: a picture whose signal was lost then waited for as long as that."""
    for f in (Path(root) / "src/vklayer-steamvr").glob("quest1_*.c"):
        if f.name != "quest1_compat_pcache.c":  # (a wait of minutes, for the disk)
            assert "CLOCK_REALTIME" not in f.read_text(encoding="utf-8"), f.name
