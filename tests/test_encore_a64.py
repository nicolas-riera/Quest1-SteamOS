"""What a 64-bit Quest game asks of Android's C library most, as its own code (docs/quest-games.md, "What a game asks of the C library"):
each routine against a plain one, and what it leaves to the engine."""
import re
import shutil
import subprocess
from pathlib import Path

import pytest

from conftest import ROOT

ENCORE = Path(ROOT) / "src/questgames"
LIBC = ENCORE / "files/src/runtime/hle/libc"


def read(p):
    return Path(p).read_text(encoding="utf-8")


def test_the_routines(tmp_path):
    clang, qemu = shutil.which("clang"), shutil.which("qemu-aarch64") or shutil.which("qemu-aarch64-static")
    if not (clang and qemu and shutil.which("ld.lld")):
        pytest.skip("needs clang, lld and qemu-aarch64")
    # where the engine's own function would be, at the end of a routine: a count
    s, n = re.subn(r"\tldr\tx17, 8f\n\tbr\tx17\n8:\t\.quad\t0\n", "\tadrp\tx17, engine_asked\n\tadd\tx17, x17, :lo12:engine_asked\n"
                   "\tldr\tx16, [x17]\n\tadd\tx16, x16, #1\n\tstr\tx16, [x17]\n\tret\n", read(LIBC / "guest_a64.S"))
    assert n == 1
    s = re.sub(r"(\.size \\name, \. - \\name\n)", r"\1\t.globl\t\\name\n", s)
    (tmp_path / "t.S").write_text(s + "\n\t.text\n\t.globl _start\n_start:\tb test\n", encoding="utf-8")
    subprocess.run([clang, "--target=aarch64-linux-gnu", "-O1", "-fno-builtin", "-ffreestanding", "-fno-math-errno", "-ffixed-x18", "-nostdlib", "-static", "-fuse-ld=lld",
                    "-o", tmp_path / "t", tmp_path / "t.S", LIBC / "guest_a64_math.c", ENCORE / "test/guest_a64_test.c"], check=True, timeout=60)
    run = subprocess.run([qemu, tmp_path / "t"], capture_output=True, text=True, timeout=100)
    assert run.returncode == 0, "guest_a64_test.c: " + run.stdout


def test_what_the_routines_read_is_what_the_engine_writes():
    s, cpp = read(LIBC / "guest_a64.S"), read(LIBC / "guest_a64.cpp")
    assert re.search(r"\.equ\tTID, (0x\w+)", s)[1] == re.search(r"kTidOffset = (0x\w+);", cpp)[1]
    # the tables of both kinds have the same names: each in a namespace of its own, or the linker keeps one (2026-12-29)
    assert cpp.index("namespace venture::hle::libc::guest64 {") < cpp.index('#include "guest_a64.inc"')
    # each routine is given, and those that may go on to the engine are told where
    for a, b in ((r"is\class", ""), (r"isw\class", "w")):
        block = re.search(r"\.irp\tclass, ([^\n]*)\n(.*?)\t\.endr\n", s, re.S)
        body = re.search(r"\troutine %s\n(.*?)\tdone" % re.escape(a), block[2], re.S)[1]
        for c in block[1].split(", "):
            s += "\troutine is%s%s\n%s\tdone is%s%s\n" % (b, c, body, b, c)
    s = s.replace(block[0], "")
    bodies = dict(re.findall(r"\troutine (\w+)\n(.*?)\tdone \1\n", s, re.S))
    given = {a: bool(b) for a, b in re.findall(r'give\(lib, "(\w+)", \{[^}]*\}(, true)?\);', cpp)}
    assert set(given) == set(bodies) and len(given) > 25
    for name, body in bodies.items():
        assert given[name] == body.endswith("\tonward\n"), name


def test_a_linked_piece_begins_where_it_says(tmp_path):
    """guest_a64_math.c goes to the game as one piece of words: its constants are in it, nothing of it is elsewhere."""
    clang = shutil.which("clang")
    if not (clang and shutil.which("ld.lld")):
        pytest.skip("needs clang and lld")
    cmake = read(ENCORE / "files/CMakeLists.txt")
    flags = re.search(r'--target=aarch64-none-linux-gnu -O2 (.*?)"-Wl,-T', cmake, re.S)[1].split()
    subprocess.run([clang, "--target=aarch64-none-linux-gnu", "-O2", *flags, "-Wl,-T,%s" % (LIBC / "guest_a64.ld"), "-Wl,--build-id=none", "-Wl,-e,0",
                    LIBC / "guest_a64_math.c", "-o", tmp_path / "m.elf"], check=True, timeout=60)
    subprocess.run([clang, "--target=aarch64-none-linux-gnu", "-c", LIBC / "guest_a64.S", "-o", tmp_path / "s.o"], check=True, timeout=60)
    subprocess.run(["python3", ENCORE / "files/tools/codegen/a32_routines.py", tmp_path / "o.inc", tmp_path / "s.o", "--whole=%s" % (tmp_path / "m.elf")], check=True, timeout=60)
    out = read(tmp_path / "o.inc")
    words = [int(w, 16) for w in re.search(r"kWhole\[\] = \{([^}]*)\}", out)[1].split(", ")]
    starts = dict(re.findall(r'\{"(\w+)", (\d+)\}', out.split("kWholeStarts")[1]))
    assert set(starts) == {"sinf", "cosf", "sincosf"} and 100 < len(words) <= 1024
    assert 0xdb629599 in words and all(int(a) < words.index(0xa2) for a in starts.values())
    # nothing that wants a page of its own
    code = words[:min(i for i, w in enumerate(words) if w == 0xa2)]
    assert not [w for w in code if w & 0x9f000000 == 0x90000000]
