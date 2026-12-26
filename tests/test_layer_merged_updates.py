"""src/vklayer-steamvr/quest1_rpmerge.c: the buffer updates held back between two render passes that are made one."""
import subprocess
from pathlib import Path

C = r"""
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint64_t VkBuffer, VkDeviceSize;
typedef int VkCommandBuffer;
struct rm_buf { VkBuffer b; VkDeviceSize size; uint8_t *shadow, *valid; };
#define RM_DIRTY 16
struct rm_cb { bool deferred; unsigned ndirty, ver; struct { VkBuffer b; VkDeviceSize lo, hi; } dirty[RM_DIRTY]; };
static pthread_mutex_t rm_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t shadow[256], valid[32], buffer[256];
static struct rm_buf buf = {7, 256, shadow, valid};
static struct rm_cb cb = {.deferred = true};
static bool rm_active(void) { return true; }
static struct rm_buf *rm_buf_find(VkBuffer b) { return b == buf.b ? &buf : NULL; }
static struct rm_cb *rm_get(VkCommandBuffer c) { (void)c; return &cb; }
@BITS@
// what rm_settle does with each range: copied whole from the shadow, or not at all
static void rm_close(struct rm_cb *c)
{
	for (unsigned i = 0; i < c->ndirty; i++)
		if (rm_buf_valid(&buf, c->dirty[i].lo, c->dirty[i].hi - c->dirty[i].lo))
			memcpy(buffer + c->dirty[i].lo, shadow + c->dirty[i].lo, c->dirty[i].hi - c->dirty[i].lo);
	c->ndirty = 0;
	c->deferred = false;
}
@UPDATE@
static void update(VkDeviceSize off, VkDeviceSize n, int v)
{
	uint8_t data[256];
	memset(data, v, sizeof(data));
	if (!rm_update(0, 7, off, n, data))
		memcpy(buffer + off, data, n); // the caller records it
}
#define NEED(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)
int main(void)
{
	// two parts of one buffer, and nothing was ever written between them
	update(0, 64, 1);
	update(128, 64, 2);
	rm_close(&cb);
	NEED(buffer[0] == 1 && buffer[63] == 1 && buffer[128] == 2 && buffer[191] == 2 && buffer[64] == 0);
	// side by side: both are still held back
	cb.deferred = true;
	update(0, 64, 3);
	update(64, 64, 4);
	NEED(cb.deferred && cb.ndirty == 1);
	// and now all between is known
	update(192, 64, 5);
	NEED(cb.deferred && cb.ndirty == 1);
	rm_close(&cb);
	NEED(buffer[0] == 3 && buffer[64] == 4 && buffer[128] == 2 && buffer[255] == 5);
	return 0;
}
"""


def test_two_updates_of_one_buffer_are_both_kept(root, build_native):
    s = (Path(root) / "src/vklayer-steamvr/quest1_rpmerge.c").read_text(encoding="utf-8")
    bits = s[s.index("static void rm_buf_mark("):]
    bits = bits[:bits.index("\n}\n", bits.index("static bool rm_buf_valid(")) + 3]
    code = s[s.index("static bool rm_update("):s.index("//! vkCmdBindDescriptorSets (graphics).")]
    exe = build_native(C.replace("@BITS@", bits).replace("@UPDATE@", code), lang="c", flags=["-pthread"])
    r = subprocess.run([exe], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout
