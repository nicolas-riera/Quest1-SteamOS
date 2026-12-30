"""q1clr.exe, which starts a .NET game on Wine-Mono's arm64 build (src/steamgames/dotnet): it compiles and links. What it does needs an arm64 Wine."""
import glob
import os
import shutil
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
D = os.path.join(ROOT, "src", "steamgames", "dotnet")
sys.path.insert(0, os.path.join(ROOT, "tools", "headset-dev"))
import dotnet_scan  # noqa: E402

HEADERS = [h for h in ("/usr/share/mingw-w64/include", "/usr/x86_64-w64-mingw32/include") if os.path.exists(h + "/windows.h")]
TOOLS = shutil.which("clang") and shutil.which("ld.lld") and (shutil.which("llvm-dlltool") or glob.glob("/usr/bin/llvm-dlltool-*"))


@pytest.mark.skipif(not (HEADERS and TOOLS), reason="needs clang, lld, llvm-dlltool and mingw-w64's headers")
def test_it_is_an_arm64_program_that_also_gives_its_stand_in(tmp_path):
    subprocess.run(["bash", os.path.join(D, "build.sh"), str(tmp_path)], check=True, timeout=120)
    image = dotnet_scan.Image((tmp_path / "q1clr.exe").read_bytes())
    assert dotnet_scan.MACHINES[image.machine] == "arm64" and not image.dotnet
    # what a game's SetWindowLong is sent to (stand_ins() in q1clr.c), looked for by this name in the exe itself
    table = image.at(image.u32(image.directories))
    names = image.at(image.u32(table + 32))
    given = [image.at(image.u32(names + 4 * i)) for i in range(image.u32(table + 24))]
    assert [image.d[o:image.d.index(b"\0", o)] for o in given] == [b"q1_SetWindowLong"]
    with open(os.path.join(D, "q1clr.c"), encoding="utf-8") as f:
        assert f.read().count('"SetWindowLong", utf8(self), "q1_SetWindowLong"') == 2  # user32 and user32.dll
