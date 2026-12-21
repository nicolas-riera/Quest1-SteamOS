"""quest1_vdec.c: a closed venus decoder leaves at most one packet queue for the next reset; the stream size's file
is closed once when /dev/shm is full."""
import subprocess
import sys
from pathlib import Path

import pytest


def test_packet_queue_reuse(root, build_native):
    if not sys.platform.startswith("linux"):
        pytest.skip("the decoder uses Linux V4L2 and ION")
    shim = Path(root) / "src/v4l2shim"
    exe = build_native(PROBE, lang="c", flags=["-I" + str(shim), "-pthread", "-ffunction-sections",
                                             "-fdata-sections", "-Wl,--gc-sections"])
    subprocess.run([exe], check=True, timeout=10)


def test_stream_size_file_closed_once_when_full(root, build_native):
    if not sys.platform.startswith("linux"):
        pytest.skip("the decoder uses Linux V4L2 and ION")
    exe = build_native(FULL, lang="c", flags=["-I" + str(Path(root) / "src/v4l2shim"), "-pthread", "-ffunction-sections",
                                              "-fdata-sections", "-Wl,--gc-sections"])
    subprocess.run([exe], check=True, timeout=10)


# (a write to a full file system fails at fclose, when the buffer goes out: the FILE is freed by then)
FULL = r"""
#define _GNU_SOURCE
#include <stdio.h>
static int closed;
static FILE *open_full(const char *path, const char *mode) { (void)path, (void)mode; return fopen("/dev/full", "w"); }
static int count_close(FILE *f) { return closed++ ? 0 : fclose(f); }
#define fopen open_full
#define fclose count_close
#include "quest1_vdec.c"
#include <assert.h>

int main(void)
{
    program_invocation_short_name = "vrlink";
    known_w = 1024, known_h = 4096, known_pix = 1;
    known_save();
    assert(closed == 1);
    return 0;
}
"""

PROBE = r"""
#include "quest1_vdec.c"
#include <assert.h>

static int packet(struct ionbuf *b, size_t size)
{
    b->fd = memfd_create("packet", MFD_CLOEXEC);
    assert(b->fd >= 0 && !ftruncate(b->fd, size));
    b->map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, b->fd, 0);
    assert(b->map != MAP_FAILED);
    b->size = size;
    return b->fd;
}

int main(void)
{
    struct q1dec first = {0}, next = {0};
    int stale = packet(&first.b[OUT][0], PAGE);
    int fresh = packet(&next.b[OUT][0], 2 * PAGE);
    int eos = packet(&next.b[OUT][1], 2 * PAGE);
    out_keep(&first);
    free_bufs(&first, OUT);
    assert(fcntl(stale, F_GETFD) >= 0);
    out_keep(&next);
    free_bufs(&next, OUT);
    assert(fcntl(stale, F_GETFD) == -1 && errno == EBADF);
    out_keep(&next); // close after REQBUFS(0) must not evict the cached queue
    assert(out_cache[0].fd == fresh && out_cache[1].fd == eos);
    next.in_size = 2 * PAGE;
    out_take(&next, 2);
    assert(next.b[OUT][0].fd == fresh && next.b[OUT][1].fd == eos);
    assert(!out_cache[0].size && !out_cache[1].size);
    out_keep(&next);
    first.in_size = 2 * PAGE;
    out_take(&first, 1);
    assert(first.b[OUT][0].fd == fresh && !first.b[OUT][1].size);
    assert(fcntl(eos, F_GETFD) == -1 && errno == EBADF);
    out_keep(&first);
    next.in_size = PAGE;
    out_take(&next, 2);
    assert(!next.b[OUT][0].size && !next.b[OUT][1].size);
    assert(fcntl(fresh, F_GETFD) == -1 && errno == EBADF);
    return 0;
}
"""
