"""kernel/vidc-output-buffers.patch: when the decoder's n-th output buffer cannot be had, the n-1 before it stay whole.

The driver's own way out freed `binfo`, which is then still the buffer before, in its list: the list was walked right after, and the kernel's
free memory was corrupted (panic of 2026-12-24 as a stream started). This plays the function's end as the patch leaves it, with the buffers
of a stream, one failing at each place."""
import re
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PATCH = (REPO / "kernel/vidc-output-buffers.patch").read_text(encoding="utf-8")


def way_out(new):
    """The function's last lines, as (labels, statements) after (new) or before the patch."""
    hunk = PATCH.split("static int set_output_buffers", 1)[1].split("@@", 1)[0]
    lines = [l[1:] for l in hunk.splitlines() if l[:1] in (" ", "+" if new else "-")]
    return [l.strip() for l in lines[next(i for i, l in enumerate(lines) if l.startswith("fail_set_buffers")):]]


def run(end, fails_at, how):
    """What is freed, and what the list holds, when buffer `fails_at` fails at `how`."""
    listed, freed, binfo, handle = [], [], None, None
    for i in range(6):
        if i == fails_at and how == "err_no_mem":
            handle = None
            break
        handle = "h%d" % i
        binfo = None if i == fails_at and how == "fail_kzalloc" else "b%d" % i
        if i == fails_at:
            break
        listed.append((binfo, handle))
    for l in end[end.index(how + ":"):]:
        if l == "kfree(binfo);" and binfo:
            freed.append(binfo)
        elif l == "msm_comm_smem_free(inst, handle);":
            freed.append(handle)
        elif l == "return rc;":
            break
    return listed, freed


def faults(end):
    bad = []
    for at in range(6):
        for how in ("err_no_mem", "fail_kzalloc", "fail_set_buffers"):
            listed, freed = run(end, at, how)
            bad += ["%s at %d: freed in the list" % (how, at) for x in listed if set(x) & set(freed)]
            if how != "err_no_mem" and "h%d" % at not in freed:
                bad.append("%s at %d: its memory is lost" % (how, at))
    return bad


def test_a_buffer_in_the_list_is_never_freed():
    assert not faults(way_out(True))
    assert any("in the list" in b for b in faults(way_out(False)))  # the driver as it was


def test_the_kernel_is_built_with_it():
    build = (REPO / "tools/build-boot.sh").read_text(encoding="utf-8")
    assert 'git -C kernel apply "$P/kernel/vidc-output-buffers.patch"' in build
    assert re.search(r"for \(i = 0; !m && i < \d+; i\+\+\)", PATCH)  # a moment without memory is waited for
