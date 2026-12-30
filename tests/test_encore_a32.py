"""32-bit games of Encore (docs/quest-games.md, "32-bit games"): what the engine reads in registers and instructions, and that the
engine, the kernel and the test in the virtual machine agree on what crosses between them."""
import re
import shutil
import subprocess
from pathlib import Path

import pytest

from conftest import ROOT

CPU = Path(ROOT) / "src/questgames/files/src/runtime/cpu"
KERNEL = Path(ROOT) / "kernel"


def read(p):
    return Path(p).read_text(encoding="utf-8")


def test_registers_and_instructions(build_native):
    exe = build_native(r"""
    #include <cassert>
    #include <initializer_list>
    #include "cpu/native_a32_rules.h"
    using namespace venture::a32;
    int main() {
        // AArch32's one register is AArch64's two, and back: flags, rounding, flush to zero, the sticky ones
        for (unsigned v : {0u, 0x60000010u, 0x03c00000u, 0xf800009fu, 0x07f79f00u, 0x9f7f9f9fu & (kControl | kStatus)})
            assert(fpscr_of(fpcr_of(v), fpsr_of(v)) == v && !(fpcr_of(v) & fpsr_of(v)));
        assert(fault_writes(0x92000047) && !fault_writes(0x92000007) && !fault_executes(0x92000047));
        assert(fault_executes(0x8200000f) && !fault_writes(0x8200004f));
        const unsigned arm = 0x10, thumb = 0x30;
        // mcr p15,0,r0,c7,c10,5 (any register), and not mcr p15,0,r0,c7,c5,0, which is another thing
        assert(barrier(0xee070fba, arm) && barrier(0xee073f9a, thumb) && barrier(0xee070f95, arm) && !barrier(0xee070f15, arm));
        assert(!barrier(0xfe070fba, arm) && !barrier(0xf57ff05b, arm) && !barrier(0, arm));
        assert(breakpoint(0xe1200070, arm) && breakpoint(0xbe00, thumb) && !breakpoint(0xe7f000f0, arm) && !breakpoint(0xde00, thumb));
    }""", flags=["-std=c++20", "-I" + str(CPU.parent)])
    subprocess.run([exe], check=True, timeout=20)


def fields(text, name):
    """The members of a struct, in order, without their types' spelling."""
    body = re.sub(r"/\*.*?\*/|//[^\n]*", "", re.search(r"struct %s \{(.*?)\n?\}" % name, text, re.S)[1], flags=re.S)
    out = []
    for kind, names in re.findall(r"([\w:]+) ([^;]+);", body):
        out += [("64" if "64" in kind else "32", n.strip()) for n in names.split(",")]
    return out


def test_the_kernel_and_the_engine_agree():
    kernel, engine, vm = read(KERNEL / "a32_run.h"), read(CPU / "native_a32.cpp"), read(Path(ROOT) / "tools/vm/a32run.c")
    want = fields(kernel, "a32_state")
    assert want[0] == ("32", "r[16]") and want == fields(engine, "State") == fields(vm, "state")
    call = re.search(r"PR_A32_RUN\s+(0x\w+)", kernel)[1]
    assert "kRun = %s;" % call in engine and "PR_A32_RUN %s" % call in vm
    order = [n.lower() for n in re.search(r"enum \{ A32_SVC = 1, (.*?) \};", kernel)[1].replace("A32_", "").split(", ")]
    assert order == ["signal", "fault", "undefined"]
    assert "{ kSvc = 1, kSignal, kFault, kUndefined }" in engine and "{ SVC = 1, SIGNAL, FAULT, UNDEFINED }" in vm


def test_the_kernel_has_it_and_the_virtual_machine_tries_it():
    build = read(Path(ROOT) / "tools/build-boot.sh")
    assert build.index('cp "$P/kernel/a32_run.c"') < build.index('apply "$P/kernel/a32-run.patch"')
    assert '"$HERE/a32run.sh"' in read(Path(ROOT) / "tools/vm/scenarios.sh")
    patch = read(KERNEL / "a32-run.patch")
    # each way out of the 32-bit side: a call, a signal, a fault, an instruction; and the thread pointers of each side
    for f in ("entry.S", "signal.c", "traps.c", "process.c"):
        assert "+++ b/arch/arm64/kernel/%s" % f in patch
    assert "+++ b/arch/arm64/mm/fault.c" in patch
    # a fork must not have the parent's 64-bit registers, nor free them
    assert "+	dst->thread.a32 = NULL;" in patch and "+	a32_free(dead_task);" in patch


def test_the_games_own_copies_of_androids_functions(tmp_path):
    """guest_a32.S: copies of every size and place, strings, locks of every kind, the keys of threads; and what they leave to the engine."""
    clang, qemu = shutil.which("clang"), shutil.which("qemu-arm") or shutil.which("qemu-arm-static")
    if not (clang and qemu and shutil.which("ld.lld")):
        pytest.skip("needs clang, lld and qemu-arm")
    s = read(CPU.parent / "hle/libc/guest_a32.S")
    # where the engine's own call would be, at the end of each routine: a count
    s, n = re.subn(r"\tdone (\w+)\n", lambda m: "\t.size {0}, . - {0}\n\tldr\tip, 9f\n\tldr\tr3, [ip]\n\tadd\tr3, r3, #1\n\tstr\tr3, [ip]\n\tbx\tlr\n"
                                                "9:\t.word\tengine_asked\n\t.globl\t{0}\n".format(m[1]), s)
    s, k = re.subn(r"\.equ\tKEYS, 0x\w+", ".comm\ttest_keys, 1024, 4", s.replace(".word\tKEYS", ".word\ttest_keys"))
    assert n > 10 and k == 1
    (tmp_path / "t.S").write_text(s + "\n\t.globl _start\n_start:\tb test\n", encoding="utf-8")
    subprocess.run([clang, "--target=armv7a-linux-gnueabi", "-mfloat-abi=soft", "-mcpu=cortex-a15", "-O1", "-fno-builtin", "-ffreestanding",
                    "-nostdlib", "-static", "-fuse-ld=lld", "-o", tmp_path / "t", tmp_path / "t.S",
                    CPU.parent / "hle/libc/guest_a32_sort.c", Path(ROOT) / "src/questgames/test/guest_a32_test.c"], check=True, timeout=60)
    run = subprocess.run([qemu, "-cpu", "max", tmp_path / "t"], capture_output=True, text=True, timeout=60)
    assert run.returncode == 0, "guest_a32_test.c: " + run.stdout


def test_what_the_routines_read_is_what_the_engine_writes():
    s, cpp = read(CPU.parent / "hle/libc/guest_a32.S"), read(CPU.parent / "hle/libc/guest_a32.cpp")
    assert int(re.search(r"KEYS, (0x\w+)", s)[1], 16) == int(re.search(r"kKeysHere = (0x\w+);", cpp)[1], 16)
    owner, tid = (int(re.search(r"\.equ\t%s, (0x\w+)" % n, s)[1], 16) for n in ("OWNER", "TID"))
    assert owner == int(re.search(r"kWordsOffset = (0x\w+);", cpp)[1], 16) and tid == owner + 4
    # each routine is given, and those that may go on to the engine are followed by its call
    routines = set(re.findall(r"\troutine (\w+)", s))
    sorts = {"qsort", "bsearch"}  # guest_a32_sort.c: nothing in it goes on to the engine
    assert all(re.search(r"^\w[\w *]*\b%s\(" % n, read(CPU.parent / "hle/libc/guest_a32_sort.c"), re.M) for n in sorts)
    given = {a: bool(b) for a, b in re.findall(r'give\(lib, "(\w+)", \{[^}]*\}(, true)?\)', cpp)}
    for names, on in re.findall(r"for \(const std::string_view same : \{([^}]*)\}\) give\(lib, same, \{same\}(, true)?\)", cpp):
        given.update({n: bool(on) for n in re.findall(r'"(\w+)"', names)})
    assert set(given) == routines | sorts and not any(given[n] for n in sorts)
    for name in routines:
        body = re.search(r"\troutine %s\b(.*?)\tdone %s\n" % (name, name), s, re.S)[1]
        assert given[name] == bool(re.search(r"^slow_\w+:\n\Z", body, re.M)), name


def test_every_page_of_the_games_code_may_run():
    """Dance Central asks Android's helpers at 0xffff0fa0 as it starts: that page was mapped before the engine knew that the CPU runs it."""
    patch = read(Path(ROOT) / "src/questgames/patches/50-a32-on-the-cpu.patch")
    added = patch.index("+    if (a32_runs_natively()) platform::set_guest_code_executable(true);")
    assert added < patch.index("     low32::initialize();", added) and patch.count("set_guest_code_executable(true)") == 1


def test_the_newer_calls_of_vrapi_are_there():
    """51-newer-vrapi-calls.patch: Venture leaves these out for 32-bit games, and the first one asked for ends them."""
    patch = read(Path(ROOT) / "src/questgames/patches/51-newer-vrapi-calls.patch")
    left_out = set(re.findall(r'^-\{"libvrapi\.so", "(vrapi_\w+)"', patch, re.M))
    assert left_out >= {"vrapi_WaitFrame", "vrapi_PollEvent", "vrapi_SetClientColorDesc", "vrapi_GetHandPose"}
    assert left_out == set(re.findall(r"^\+  FORWARD\((vrapi_\w+)\);", patch, re.M)) == set(re.findall(r'^\+  \{"libvrapi\.so", "(vrapi_\w+)"', patch, re.M))
