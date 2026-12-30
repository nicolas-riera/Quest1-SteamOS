"""kernel/lse_emul.c: what a PC can check of it (src/lsetest runs on the headset)."""
import re
import shutil
import subprocess
from pathlib import Path

import pytest


def test_every_emulated_access_checks_its_address(root):
    """The address is the program's, the access the kernel's: until 2026-12-22 nothing checked it, and any process could
    read and write the kernel's memory with an atomic instruction."""
    text = (Path(root) / "kernel/lse_emul.c").read_text(encoding="utf-8")
    assert re.search(r"user_range\(.*?\)\s*\{\s*return access_ok\(VERIFY_WRITE, .*untagged_addr\(addr\), bytes\);", text, re.S)
    bodies = re.findall(r"\nstatic int (emulate_\w+)\([^)]*\)\n\{(.*?)\n\}", text, re.S)
    assert [n for n, _ in bodies] == ["emulate_atomic", "emulate_cas", "emulate_casp"]
    for name, body in bodies:
        assert "if (!user_range(addr, " in body, name
        assert body.index("if (!user_range(addr, ") < min(m.start() for m in re.finditer(r"\buser_(load|cmpxchg)", body)), name


def test_a_pair_that_does_not_match_is_of_one_moment(root, tmp_path):
    """This CPU's ldaxp reads two halves, each by itself: they belong together only once an exclusive store succeeded after it (issue
    #297). qemu never tears them apart, so that is looked up in the code, and what the function does is run."""
    text = (Path(root) / "kernel/lse_emul.c").read_text(encoding="utf-8")
    function = re.search(r"static int user_cmpxchg128\(.*?\n\}\n", text, re.S)[0]
    lines = [m.split() for m in re.findall(r'"\s*(.*?)\\n"', function)]
    mismatch = next(l[1] for l in lines if l[0] == "b.ne").rstrip("f") + ":"
    at = next(i for i, l in enumerate(lines) if l[0] == mismatch)
    assert lines[at] == [mismatch, "stlxp", "%w[tmp],", "%[lo],", "%[hi],", "[%[addr]]"] and lines[at + 1] == ["cbnz", "%w[tmp],", "1b"]
    stores = [l[0][:-1] for l in lines if l[1:2] in (["ldaxp"], ["stlxp"])]
    assert len(stores) == 3 and all("_ASM_EXTABLE(%sb, 4b)" % n in function for n in stores)  # each access may fault
    gcc, qemu = shutil.which("aarch64-linux-gnu-gcc"), shutil.which("qemu-aarch64") or shutil.which("qemu-aarch64-static")
    if not (gcc and qemu):
        pytest.skip("needs aarch64-linux-gnu-gcc and qemu-aarch64")
    (tmp_path / "t.c").write_text("""#include <errno.h>
typedef unsigned long long u64;
#define _ASM_EXTABLE(a, b)
""" + function + """
int main(void)
{
	_Alignas(16) u64 p[2] = {11, 22};
	u64 lo, hi;
	const unsigned long at = (unsigned long)p;
	if (user_cmpxchg128(at, 11, 22, 33, 44, &lo, &hi) || lo != 11 || hi != 22 || p[0] != 33 || p[1] != 44)
		return 1;
	if (user_cmpxchg128(at, 33, 45, 1, 2, &lo, &hi) || lo != 33 || hi != 44 || p[0] != 33 || p[1] != 44)
		return 2;
	if (user_cmpxchg128(at, 34, 44, 1, 2, &lo, &hi) || lo != 33 || hi != 44 || p[0] != 33 || p[1] != 44)
		return 3;
	return 0;
}
""", encoding="utf-8")
    subprocess.run([gcc, "-O2", "-static", "-o", tmp_path / "t", tmp_path / "t.c"], check=True, timeout=60)
    assert subprocess.run([qemu, tmp_path / "t"], timeout=60).returncode == 0
