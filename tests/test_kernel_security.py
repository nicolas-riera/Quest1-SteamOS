"""kernel/sec-*.patch (issue #179, docs/kernel-security.md): the kernel is built with each, each says where it comes from, and what can be
played off the headset is: the GPU driver's test of an address range, before and after."""
import re
import subprocess
from pathlib import Path

from conftest import ROOT

KERNEL = Path(ROOT) / "kernel"
PATCHES = sorted(KERNEL.glob("sec-*.patch"))
BUILD = (Path(ROOT) / "tools/build-boot.sh").read_text(encoding="utf-8")


def header(patch):
    return patch.read_text(encoding="utf-8").split("\ndiff --git", 1)[0]


def test_the_kernel_is_built_with_each_of_them():
    names = re.search(r"\n\tfor s in ([a-z0-9 -]+); do\n\t\tgit -C kernel apply \"\$P/kernel/sec-\$s\.patch\"\n\tdone\n", BUILD)[1].split()
    assert sorted("sec-%s.patch" % n for n in names) == [p.name for p in PATCHES]
    assert len(names) == len(set(names))


def test_each_says_from_where_it_can_be_reached_and_where_it_comes_from():
    for p in PATCHES:
        h = header(p)
        assert "\nReach: " in h, p.name
        assert "\nSeen in " in h or p.name == "sec-bpf-unprivileged.patch", p.name
        assert re.search(r"\b[0-9a-f]{9,12}\b", h), p.name
        assert "@" not in h, p.name  # authors by name: the commits have the rest


def test_two_patches_do_not_touch_the_same_file():
    """So that one can be left out alone."""
    seen = {}
    for p in PATCHES:
        for f in re.findall(r"^\+\+\+ b/(\S+)", p.read_text(encoding="utf-8"), re.M):
            assert f not in seen, "%s: %s and %s" % (f, seen.get(f), p.name)
            seen[f] = p.name


def test_the_unused_doors_are_closed():
    config = (KERNEL / "steamos.config").read_text(encoding="utf-8").splitlines()
    for off in ("BT_HS", "L2TP", "NET_KEY", "PPPOLAC", "PPPOPNS"):
        assert "# CONFIG_%s is not set" % off in config
        assert "CONFIG_%s=y" % off not in config
    assert "CONFIG_BPF_UNPRIV_DEFAULT_OFF=y" in config


def test_a_range_that_wraps_around_is_no_range(build_native):
    """iommu_addr_in_svm_ranges() of the patch itself: CVE-2023-33107."""
    text = (KERNEL / "sec-kgsl.patch").read_text(encoding="utf-8")
    hunk = text.split("+++ b/drivers/gpu/msm/kgsl_iommu.c\n", 1)[1].split("static bool iommu_addr_in_svm_ranges(", 1)[1]
    hunk = hunk.split("\ndiff --git", 1)[0]

    def function(name, drop):
        lines = [ln[1:] for ln in hunk.splitlines()[1:] if ln[:1] in (" ", "+", "-") and ln[:1] != drop]
        body = "\n".join(lines)
        body = body[:body.rindex("return true;") + len("return true;")]  # the hunk ends there or just after
        return "static bool %s(struct kgsl_iommu_pt *pt,\n%s\n\treturn false;\n}\n" % (name, body)
    source = """#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
typedef uint64_t u64;
struct kgsl_iommu_pt { u64 compat_va_start, compat_va_end, svm_start, svm_end; };
%s%s
int main(void) {
	struct kgsl_iommu_pt pt = { 0x40000000, 0xfc000000, 0x700000000, 0x800000000 };
	u64 at = 0x700001000, wrap = 0 - at + 0x700000800; /* ends below its start, inside the range */
	printf("%%d%%d ", before(&pt, at, 0x1000), after(&pt, at, 0x1000));
	printf("%%d%%d ", before(&pt, at, wrap), after(&pt, at, wrap));
	printf("%%d%%d ", before(&pt, 0x50000000, 0x1000), after(&pt, 0x50000000, 0x1000));
	printf("%%d%%d", before(&pt, at, 0x200000000), after(&pt, at, 0x200000000));
	return 0;
}
""" % (function("before", "+"), function("after", "-"))
    out = subprocess.run([build_native(source, "c")], capture_output=True, text=True, check=True).stdout
    assert out == "11 10 11 00"
