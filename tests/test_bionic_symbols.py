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
           "src/q1track/q1wmrhal.c", "src/camtap/camtap.c"]
# errno (bionic: __errno), scanf/strtol as glibc's headers rename them, fortified functions of glibc only
GLIBC_ONLY = re.compile(r"^(__errno_location|__isoc\d+_\w+|__xstat\w*|__fxstat\w*|__printf_chk|__fprintf_chk|"
                        r"__snprintf_chk|__sprintf_chk|fcntl64|open64|mmap64|fstat64|stat64)$")


def compiler():
    if platform.machine() == "aarch64" and shutil.which("gcc"):
        return "gcc", "nm"
    if shutil.which("aarch64-linux-gnu-gcc"):
        return "aarch64-linux-gnu-gcc", "aarch64-linux-gnu-nm"
    return None


@pytest.mark.parametrize("source", SOURCES)
def test_no_symbol_of_glibc_only(source, tmp_path):
    cc = compiler()
    if not cc:
        pytest.skip("no compiler for arm64")
    out = str(tmp_path / "o.o")
    r = subprocess.run([cc[0], "-std=gnu11", "-O2", "-w", "-fPIC", "-mno-outline-atomics", "-fno-stack-protector",
                        "-U_FORTIFY_SOURCE", "-c", "-o", out, os.path.join(ROOT, *source.split("/"))],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    names = subprocess.run([cc[1], "-u", out], capture_output=True, text=True, check=True).stdout.split()
    assert "clock_gettime" in names or len(names) > 5  # nm did list them
    assert [n for n in names if GLIBC_ONLY.match(n)] == []
