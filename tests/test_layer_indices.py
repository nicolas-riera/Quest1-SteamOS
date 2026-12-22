"""src/vklayer-steamvr/quest1_compat_cmdbuf.c: the buffers noted as holding 32-bit indices."""
import subprocess
from pathlib import Path


def test_a_destroyed_buffer_is_forgotten(root, build_native):
    """The driver gives a destroyed buffer's handle to a new one: its 16-bit indices were then bound as 32-bit ones. And
    the table (256) filled up, one entry a mesh of the room setup, after which no new mesh was noted."""
    src = (Path(root) / "src/vklayer-steamvr/quest1_compat_cmdbuf.c").read_text(encoding="utf-8")
    table = src[src.index("#define U32_IBS"):src.index("// where buffers are bound")]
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
