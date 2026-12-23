"""What runs inside Meta's Android processes is compiled with glibc's headers and linked against stubs made of whatever symbols
it asks for (tools/build-native.sh): a symbol that only glibc has builds, and the process then does not start on the headset
("cannot locate symbol"). trackingservice loads q1engines.so: no tracking at all."""
import os
import platform
import re
import shutil
import subprocess

import pytest

from conftest import ROOT

SOURCES = ["src/q1track/q1trackd.c", "src/q1track/q1handsd.c", "src/q1track/q1engines.c", "src/q1track/q1hexagon.c",
           "src/q1track/q1wmrhal.c", "src/q1track/q1jedi.c", "src/camtap/camtap.c"]
# gcc's helpers for atomics (-moutline-atomics, its default); errno (bionic: __errno), scanf/strtol as glibc's headers rename them, fortified functions of glibc only
GLIBC_ONLY = re.compile(r"^(__aarch64_\w+|__errno_location|__isoc\d+_\w+|__xstat\w*|__fxstat\w*|__printf_chk|__fprintf_chk|"
                        r"__snprintf_chk|__sprintf_chk|fcntl64|open64|mmap64|fstat64|stat64)$")


def compiler():
    if platform.machine() == "aarch64" and shutil.which("gcc"):
        return "gcc", "nm"
    if shutil.which("aarch64-linux-gnu-gcc"):
        return "aarch64-linux-gnu-gcc", "aarch64-linux-gnu-nm"
    return None


def flags(source):
    """What tools/build-native.sh compiles it with: not flags of this test's own, which once were right while the build's were not
    (2026-12-23: q1handsd did not start on an updated headset)."""
    with open(os.path.join(ROOT, "tools", "build-native.sh"), encoding="utf-8") as f:
        text = f.read().replace("\\\n", " ")
    folder, name = source.split("/")[-2:]
    names = {"%s/%s" % (folder, name)} | ({folder + "/$o.c"} if re.search(r"for o in [^;]*\b%s\b" % name[:-2], text) else set())
    lines = [l.split() for l in text.splitlines() if l.split()[:1] == ["gcc"] and names & set(l.split())]
    assert len(lines) == 1, (source, lines)
    return [w for w in lines[0][1:] if w.startswith("-") and w not in ("-c", "-o")]


def test_the_builds_flags_are_the_ones_found():
    for source in SOURCES:
        assert "-mno-outline-atomics" in flags(source), source


@pytest.mark.parametrize("source", SOURCES)
def test_no_symbol_of_glibc_only(source, tmp_path):
    cc = compiler()
    if not cc:
        pytest.skip("no compiler for arm64")
    out = str(tmp_path / "o.o")
    r = subprocess.run([cc[0], *flags(source), "-w", "-c", "-o", out, os.path.join(ROOT, *source.split("/"))],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    names = subprocess.run([cc[1], "-u", out], capture_output=True, text=True, check=True).stdout.split()
    assert "clock_gettime" in names or len(names) > 5  # nm did list them
    assert [n for n in names if GLIBC_ONLY.match(n)] == []
