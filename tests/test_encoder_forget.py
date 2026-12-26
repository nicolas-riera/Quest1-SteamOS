"""src/v4l2shim/quest1_v4l2.c: an encoder that is closed while another thread looks for one."""
import subprocess
from pathlib import Path

C = r"""
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define MAXDEV 4
enum { OUT, CAP };
struct enc { int fd, ion; unsigned long long frames, keyframes; double bytes; bool freed; };
static struct enc *encs[MAXDEV];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int emptied;
static void logf_(const char *f, ...) { (void)f; }
static void free_bufs(struct enc *e, int q) { (void)e; (void)q; emptied++; }
static void gone(struct enc *e) { if (e) e->freed = true; } // (kept here, to be looked at)
#define free gone
#define close(fd) ((void)(fd))
@FORGET@
int main(void)
{
	static struct enc e[40];
	for (int i = 0; i < 40; i++) {
		e[i].ion = -1;
		encs[0] = &e[i];
		forget(&e[i]);
		if (encs[0] || emptied != 2 * (i + 1))
			return printf("%d: not forgotten, or its buffers stay\n", i), 1;
		if (e[i].freed)
			return printf("%d: freed under a thread that has just found it\n", i), 1;
		if (i >= 8 && !e[i - 8].freed)
			return printf("%d: never freed\n", i), 1;
	}
	return 0;
}
"""


def test_the_struct_outlives_who_found_it(root, build_native):
    s = (Path(root) / "src/v4l2shim/quest1_v4l2.c").read_text(encoding="utf-8")
    at = s.index("static void forget(struct enc *e)")
    size = [l for l in s.splitlines() if l.startswith("#define ENC_GRAVE")]
    code = "\n".join(size) + "\n" + s[at:s.index("\n}\n", at) + 3]
    r = subprocess.run([build_native(C.replace("@FORGET@", code), lang="c", flags=["-pthread"])], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout
