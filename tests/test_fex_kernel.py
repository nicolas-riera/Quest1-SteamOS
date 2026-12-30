"""What FEX's Linux side needs of the kernel (issue #69): ID register reads, MAP_FIXED_NOREPLACE and openat2, together or not at all
(tools/build-boot.sh, Q1_FEX). What they answer is tried in QEMU, against Linux's own tests: tools/vm/fexcheck.sh. The Kryo itself is the headset's."""
import os
import re
import subprocess
import sys

import pytest

from conftest import find_compiler

NAMES = ("cpuid-emul.patch", "mmap-fixed-noreplace.patch", "openat2.patch")


def _read(root, *path):
    with open(os.path.join(root, *path), encoding="utf-8") as f:
        return f.read()


def test_one_line_decides_for_all_three(root):
    build = _read(root, "tools", "build-boot.sh")
    block = re.search(r"\n\tif \[ -n \"\$FEX\" \]; then\n(.*?)\n\tfi\n", build, re.S)
    assert block, "build-boot.sh has no FEX block"
    for name in NAMES + ("cpuid_emul.c",):
        assert name in block.group(1), name
        assert name not in re.sub(r"(?m)^\s*#.*$", "", build.replace(block.group(0), "")), name
    # the word of whoever builds goes before the default, in both directions
    (default,) = re.findall(r"(?m)^\tFEX=\$\{Q1_FEX-(1?)\}", build)
    assert default in ("", "1")
    for folder in (".github", os.path.join("tools", "ci"), "installer"):
        for d, _, files in os.walk(os.path.join(root, folder)):
            for f in files:
                with open(os.path.join(d, f), encoding="utf-8", errors="replace") as h:
                    assert "Q1_FEX" not in h.read(), f


@pytest.mark.skipif(sys.platform == "win32", reason="needs bash")
def test_what_q1_fex_says_goes_before_the_default(root):
    (line,) = re.findall(r"(?m)^\tFEX=.*$", _read(root, "tools", "build-boot.sh"))
    default = "1" if "-1}" in line else ""
    for env, want in (({}, default), ({"Q1_FEX": "1"}, "1"), ({"Q1_FEX": ""}, "")):
        clean = {k: v for k, v in os.environ.items() if k != "Q1_FEX"}
        assert subprocess.run(["bash", "-c", line + '; echo "$FEX"'], env=dict(clean, **env), capture_output=True, text=True).stdout.strip() == want


# ---- cpuid_emul.c, on the PC: its values from made-up CPUs ----
STUB = r"""
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
typedef uint32_t u32; typedef unsigned long u64; typedef uint8_t u8; /* (printed as %lx: uint64_t is a long long on macOS) */
#define __init
#define __initconst
#define __read_mostly
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*(a)))
#define core_initcall(f) static int (*const at_boot)(void) = f
#define sys_reg(op0, op1, crn, crm, op2) ((((op0) & 3) << 19) | ((op1) << 16) | ((crn) << 12) | ((crm) << 8) | ((op2) << 5))
#define SYS_MIDR_EL1 sys_reg(3, 0, 0, 0, 0)
#define SYS_MPIDR_EL1 sys_reg(3, 0, 0, 0, 5)
#define SYS_REVIDR_EL1 sys_reg(3, 0, 0, 0, 6)
#define SYS_ID_AA64PFR0_EL1 sys_reg(3, 0, 0, 4, 0)
#define SYS_ID_AA64DFR0_EL1 sys_reg(3, 0, 0, 5, 0)
#define SYS_ID_AA64ISAR0_EL1 sys_reg(3, 0, 0, 6, 0)
#define SYS_ID_AA64MMFR0_EL1 sys_reg(3, 0, 0, 7, 0)
enum { ID_AA64ISAR0_AES_SHIFT = 4, ID_AA64ISAR0_SHA1_SHIFT = 8, ID_AA64ISAR0_SHA2_SHIFT = 12, ID_AA64ISAR0_CRC32_SHIFT = 16, ID_AA64ISAR0_ATOMICS_SHIFT = 20,
       ID_AA64PFR0_EL0_SHIFT = 0, ID_AA64PFR0_EL1_SHIFT = 4, ID_AA64PFR0_FP_SHIFT = 16, ID_AA64PFR0_ASIMD_SHIFT = 20, ID_AA64PFR0_FP_NI = 0xf,
       ID_AA64PFR0_ASIMD_NI = 0xf, ID_AA64PFR0_EL1_64BIT_ONLY = 1, ID_AA64PFR0_EL0_64BIT_ONLY = 1, ID_AA64DFR0_DEBUGVER_SHIFT = 0,
       ID_AA64MMFR0_TGRAN4_SHIFT = 28, ID_AA64MMFR0_TGRAN64_SHIFT = 24, ID_AA64MMFR0_TGRAN4_NI = 0xf, ID_AA64MMFR0_TGRAN64_NI = 0xf };
enum { HWCAP_FP = 1, HWCAP_ASIMD = 2, HWCAP_AES = 8, HWCAP_PMULL = 16, HWCAP_SHA1 = 32, HWCAP_SHA2 = 64, HWCAP_CRC32 = 128, HWCAP_ATOMICS = 256, HWCAP_CPUID = 2048 };
#define PSR_MODE_MASK 0x1f
#define PSR_MODE_EL0t 0
struct pt_regs { u64 regs[31]; u64 pc; };
struct undef_hook { u32 instr_mask, instr_val; u64 pstate_mask, pstate_val; int (*fn)(struct pt_regs *, u32); };
static struct undef_hook *hook;
static void register_undef_hook(struct undef_hook *h) { hook = h; }
static unsigned long elf_hwcap;
static u64 isar0;       /* what the kernel holds for all CPUs */
static u32 read_cpuid_id(void) { return 0x51af8014; }
/* the kernel stops at a register that it does not track: only the two are asked for */
static u64 read_system_reg(u32 id) { if (id == SYS_ID_AA64ISAR0_EL1) return isar0; if (id == SYS_ID_AA64PFR0_EL1) return 0x112222; __builtin_trap(); }
"""
MAIN = r"""
/* "mrs x3, <id>" as call_undef_hook gives it: 0 and its value, or 1 for a SIGILL */
static int mrs(u32 insn, u64 *v)
{
	struct pt_regs r = { .regs = { [3] = 0xdead }, .pc = 0x1000 };
	int undefined = (insn & hook->instr_mask) != hook->instr_val || hook->fn(&r, insn);

	if (r.pc != (undefined ? 0x1000 : 0x1004)) __builtin_trap();
	*v = r.regs[3];
	return undefined;
}
int main(int argc, char **argv)
{
	unsigned long before;
	u64 v;

	sscanf(argv[1], "%lx", &elf_hwcap); sscanf(argv[2], "%lx", &isar0);
	before = elf_hwcap;
	if (hook || at_boot() || !hook || elf_hwcap != (before | HWCAP_CPUID)) return 2;
	for (int crn = 0; crn < 2; crn++) for (int crm = 0; crm < 16; crm++) for (int op2 = 0; op2 < 8; op2++)
		if (!mrs(0xd5300000 | sys_reg(1, 0, crn, crm, op2) | 3, &v)) printf("%d.%d.%d=%lx ", crn, crm, op2, v);
	if (!mrs(0xd5180003, &v) || !mrs(0xd53b0023, &v)) return 3;	/* a write, a register of EL0 */
	return mrs(0xd538001f, &v) || v != 0xdead ? 4 : 0;		/* into xzr */
}
"""


def _id_registers(root, tmp_path, hwcap, isar0):
    cc = find_compiler("c")
    if not cc or sys.platform == "win32":
        pytest.skip("no C compiler for Linux here")
    source = _read(root, "kernel", "cpuid_emul.c")
    for h in re.findall(r"#include <(.*)>", source):
        (tmp_path / os.path.dirname(h)).mkdir(exist_ok=True)
        (tmp_path / h).write_text("")
    (tmp_path / "t.c").write_text(STUB + source + MAIN)
    subprocess.run([*([cc] if isinstance(cc, str) else cc), "-std=gnu11", "-Wall", "-Werror", "-I", str(tmp_path), "-o", str(tmp_path / "t"), str(tmp_path / "t.c")], check=True)
    r = subprocess.run([str(tmp_path / "t"), "%x" % hwcap, "%x" % isar0], capture_output=True, text=True)
    assert r.returncode == 0, (r.returncode, r.stdout)
    return {k: int(v, 16) for k, v in (w.split("=") for w in r.stdout.split())}


def test_the_id_registers_say_what_hwcap_says_and_no_more(root, tmp_path):
    kryo = _id_registers(root, tmp_path, 0xff, 0x00011120)
    assert kryo["0.6.0"] == 0x00011120 and kryo["0.0.0"] == 0x51af8014 and kryo["0.0.5"] == 0x80000000 and kryo["0.0.6"] == 0
    # Linux's own words for what it hides
    assert (kryo["0.4.0"], kryo["0.5.0"], kryo["0.7.0"]) == (0x11, 0x6, 0xff000000)
    # MIDR, MPIDR, REVIDR and all of CRm 4 to 7, those without a name yet as 0; AArch32's and the rest stay SIGILL
    assert set(kryo) == {"0.0.0", "0.0.5", "0.0.6"} | {"0.%d.%d" % (c, o) for c in range(4, 8) for o in range(8)}
    assert {v for k, v in kryo.items() if k[2] in "4567" and k not in ("0.4.0", "0.5.0", "0.6.0", "0.7.0")} == {0}


def test_a_field_without_its_hwcap_bit_is_hidden(root, tmp_path):
    # RDM, DP, FHM..., SHA512 (2 in SHA2), half precision (1 in FP) are there and have no bit in this kernel; AES is there, and HWCAP does
    # not say so. QEMU's Cortex-A76 has half precision: its PFR0 said so in the first version of 2026-12-30
    seen = _id_registers(root, tmp_path, 0xff & ~0x18, 0x1011111010212120)
    assert seen["0.6.0"] == 0x00011100 and seen["0.4.0"] == 0x11
    # the hardware's atomics, where HWCAP has them; no FP or SIMD is 0xf, not 0
    seen = _id_registers(root, tmp_path, 0x100, 0x00211120)
    assert seen["0.6.0"] == 0x00200000 and seen["0.4.0"] == 0xff0011


def test_hwcap_cpuid_comes_with_the_reads(root):
    text, patch = _read(root, "kernel", "cpuid_emul.c"), _read(root, "kernel", "cpuid-emul.patch")
    # below Armv8.4 such a read is an undefined instruction. Taken as a trapped system register it stayed a SIGILL, and glibc
    # makes one in each program once HWCAP_CPUID is there: not even init started (QEMU, 2026-12-26)
    assert text.index("register_undef_hook(&mrs_hook)") < text.index("elf_hwcap |= HWCAP_CPUID")
    added = [l for l in patch.splitlines() if l.startswith("+")]
    assert any("cpuid_emul.o" in l for l in added) and not any("elf_hwcap" in l for l in added)
    # a value of the CPU that the program is on now is another one after it has moved
    assert "read_cpuid(" not in text


def _function(patch, name):
    """The lines that a patch has of a function after it, by the hunks' heads or its own first line"""
    body = patch.split(name, 1)[1]
    return body[:body.index("\n+}\n")]


def test_openat2_is_the_whole_call(root):
    """2026-12-30: the first one was file_open_root() with another name: it followed /proc/self/root out of the folder, and refused the four
    other RESOLVE_ bits with EINVAL, where programs that look for the call wait for ENOSYS."""
    patch = _read(root, "kernel", "openat2.patch")
    added = "\n".join(l[1:] for l in patch.splitlines() if l.startswith("+"))
    assert "file_open_root" not in added and "__NR_openat2 437" in added
    for bit in ("NO_XDEV", "NO_MAGICLINKS", "NO_SYMLINKS", "BENEATH", "IN_ROOT"):
        assert "if (tmp.resolve & RESOLVE_%s)\n\t\tlookup |= LOOKUP_%s;" % (bit, bit) in added
        assert "LOOKUP_%s" % bit in patch.split("diff --git a/fs/namei.c", 1)[1].split("diff --git", 1)[0] or bit == "IN_ROOT"
    jump = _function(patch, "+int nd_jump_link(struct path *path)")
    assert "LOOKUP_IS_SCOPED" in jump and "-EXDEV" in jump and "-ELOOP" in jump
    # both kinds of magic link hand the refusal on
    assert "error = nd_jump_link(&path);" in added and "error = ERR_PTR(nd_jump_link(&ns_path));" in added
    assert "nd->r_seq" in added and added.count("return -EAGAIN;") == 2 and "path_is_under(&nd->path, &nd->root)" in added


def test_the_virtual_machine_holds_all_three_against_linux(root):
    assert '"$HERE/fexcheck.sh"' in _read(root, "tools", "vm", "scenarios.sh")
    script = _read(root, "tools", "vm", "fexcheck.sh")
    assert len(re.findall(r"(?m)^[0-9a-f]{64} \S+\.[ch]$", script)) == 7 and "sha256sum -c" in script


def test_hostcflags_stay_off_unless_the_caller_sets_them(root):
    build = open(os.path.join(root, "tools", "build-boot.sh"), encoding="utf-8").read()
    assert "HOSTCFLAGS_Q1=" not in build
    assert '${HOSTCFLAGS:+HOSTCFLAGS="$HOSTCFLAGS"}' in build
    assert "OPENSSL_ENGINE_STUBS" in build


def test_map_fixed_noreplace_fails_when_the_range_is_taken(root):
    patch = open(os.path.join(root, "kernel", "mmap-fixed-noreplace.patch"), encoding="utf-8").read()
    added = [l for l in patch.splitlines() if l.startswith("+")]
    assert any("MAP_FIXED_NOREPLACE" in l and "0x100000" in l for l in added)
    assert any("find_vma_intersection" in l for l in added)
    assert any("-EEXIST" in l for l in added)


def _hunk_counts_match(patch):
    """A hunk header whose counts are wrong is a corrupt patch: git apply then refuses the file."""
    lines = patch.splitlines()
    i = 0
    hunks = 0
    while i < len(lines):
        m = re.match(r"@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@", lines[i])
        if not m:
            i += 1
            continue
        old_want = int(m.group(2) or "1")
        new_want = int(m.group(4) or "1")
        i += 1
        old = new = 0
        while i < len(lines) and not lines[i].startswith("@@") and not lines[i].startswith("diff "):
            line = lines[i]
            if line.startswith("\\"):
                pass
            elif line.startswith("+"):
                new += 1
            elif line.startswith("-"):
                old += 1
            else:
                old += 1
                new += 1
            i += 1
        assert (old, new) == (old_want, new_want), (m.group(0), old, new)
        hunks += 1
    assert hunks


def test_the_kernel_patches_are_well_formed(root):
    for name in NAMES:
        _hunk_counts_match(open(os.path.join(root, "kernel", name), encoding="utf-8").read())


def _sides(patch):
    """{file: ([the lines before, a list a hunk], [the lines after])}"""
    out, name = {}, None
    for line in patch.split("\n"):
        if line.startswith("+++ b/"):
            name = line[6:]
            out[name] = ([], [])
        elif line.startswith("diff --git"):
            name = None
        elif line.startswith("@@") and name:
            out[name][0].append([])
            out[name][1].append([])
        elif name and out[name][0] and line[:1] in (" ", "-", "+") and not line.startswith("--- "):
            if line[0] != "+":
                out[name][0][-1].append(line[1:])
            if line[0] != "-":
                out[name][1][-1].append(line[1:])
    return out


def _stale(first, then):
    """The places where `then` takes two lines for neighbours that `first`, applied before it, has put a line between."""
    bad = []
    a, b = _sides(first), _sides(then)
    for name in a.keys() & b.keys():
        for old, new in zip(*a[name]):
            were = set(zip(old, old[1:])) - set(zip(new, new[1:]))
            were = {p for p in were if all(line in new and line.strip() for line in p)}
            bad += [(name, p) for hunk in b[name][0] for p in zip(hunk, hunk[1:]) if p in were]
    return bad


def test_a_kernel_patch_knows_what_those_before_it_put_between_its_lines(root):
    # 2026-12-28: a32-run.patch added a line to a Makefile just where cpuid-emul.patch, applied after it, had its context. Every release's build
    # was right, and the test kernel for PC games (Q1_FEX=1), which nobody builds on GitHub, no longer applied
    script = open(os.path.join(root, "tools", "build-boot.sh"), encoding="utf-8").read()
    names = re.findall(r'git -C kernel apply "\$P/kernel/([\w-]+\.patch)"', script)
    assert "a32-run.patch" in names and names.index("cpuid-emul.patch") > names.index("a32-run.patch")
    text = {n: open(os.path.join(root, "kernel", n), encoding="utf-8").read() for n in names}
    for i, first in enumerate(names):
        for then in names[i + 1:]:
            assert not _stale(text[first], text[then]), (first, then)
