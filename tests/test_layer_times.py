"""src/vklayer-steamvr: what the thread of a stream's pictures (quest1_live.c) shares with vrcompositor's own threads."""
import re
import subprocess
from pathlib import Path


def body(text, start):
    return text[text.index(start):text.index("\n}\n", text.index(start)) + 3]


def test_a_time_stored_meanwhile_is_not_long_ago(root, build_native):
    """`now_ns() - atomic_load(t)` read the clock, another thread stored a newer time, and the difference was 2^64 less a little: "no frame shows the
    stream for a second" (review, 2026-12-24). ns_since reads the stored time first, and never goes below 0."""
    layer = Path(root) / "src/vklayer-steamvr"
    exe = build_native("""
#include <stdatomic.h>
#include <stdint.h>
static _Atomic uint64_t t = 1000;
static uint64_t clock_at = 5000;
static uint64_t now_ns(void) { atomic_store(&t, clock_at + 7); return clock_at; } // the other thread, between the two reads
%s
int main(void)
{
	if (ns_since(&t) != 4000)
		return 1;
	return ns_since(&t) != 0 ? 2 : 0; // (t is later than the clock now)
}
""" % body((layer / "quest1_compat_core.h").read_text(encoding="utf-8"), "static inline uint64_t ns_since("), "c")
    assert subprocess.run([str(exe)]).returncode == 0
    for f in [*layer.glob("quest1_*.c"), *layer.glob("quest1_*.h")]:
        for n, line in enumerate(f.read_text(encoding="utf-8").splitlines(), 1):
            assert not re.search(r"\bnow(_ns\(\))? - (__)?atomic_load", line.split("//")[0]), f"{f.name}:{n}: ns_since()"


def test_a_mesh_being_drawn_is_waited_for(root, build_native):
    """vrcompositor frees a mesh of the play area's walls: the thread may still draw it from the list before the newest one."""
    live = (Path(root) / "src/vklayer-steamvr/quest1_live.c").read_text(encoding="utf-8")
    exe = build_native("""
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
typedef uint64_t VkBuffer;
struct q1w_list { uint64_t ns, mesh; };
struct ql_walls { struct q1w_list l; };
static struct { pthread_mutex_t lock; bool started; struct ql_walls walls, drawn; } ql = {PTHREAD_MUTEX_INITIALIZER, true, {{1, 20}}, {{1, 10}}};
static bool q1w_reads(const struct q1w_list *l, uint64_t b) { return l->mesh == b; }
static int waited;
static void ql_image_gone(void) { waited++; }
%s
int main(void)
{
	ql_buffer_gone(5);
	if (waited != 0)
		return 1;
	ql_buffer_gone(10); // the thread's own list only
	if (waited != 1 || !ql.walls.l.ns)
		return 2;
	ql_buffer_gone(20);
	if (waited != 2 || ql.walls.l.ns)
		return 3;
	ql.drawn.l.ns = 0; // its picture is done
	ql_buffer_gone(10);
	return waited != 2 ? 4 : 0;
}
""" % body(live, "static void ql_buffer_gone("), "c", ["-pthread"])
    assert subprocess.run([str(exe)]).returncode == 0
