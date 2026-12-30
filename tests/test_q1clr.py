"""q1clr.exe, which starts a .NET game on Wine-Mono's arm64 build, and the libraries it gives it (src/steamgames/dotnet): they compile and link. What they do
needs an arm64 Wine."""
import glob
import os
import re
import shutil
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
D = os.path.join(ROOT, "src", "steamgames", "dotnet")
sys.path.insert(0, os.path.join(ROOT, "src", "steamgames", "dotnet"))
import dotnet_scan  # noqa: E402
import test_steam_table  # noqa: E402

HEADERS = [h for h in ("/usr/share/mingw-w64/include", "/usr/x86_64-w64-mingw32/include") if os.path.exists(h + "/windows.h")]
TOOLS = shutil.which("clang") and shutil.which("ld.lld") and (shutil.which("llvm-dlltool") or glob.glob("/usr/bin/llvm-dlltool-*"))


def exported(path):
    with open(path, "rb") as f:
        image = dotnet_scan.Image(f.read())
    assert dotnet_scan.MACHINES[image.machine] == "arm64" and not image.dotnet
    table = image.at(image.u32(image.directories))
    names = image.at(image.u32(table + 32))
    given = [image.at(image.u32(names + 4 * i)) for i in range(image.u32(table + 24))]
    return {image.d[o:image.d.index(b"\0", o)].decode() for o in given}


@pytest.mark.skipif(not (HEADERS and TOOLS), reason="needs clang, lld, llvm-dlltool and mingw-w64's headers")
def test_arm64_programs_that_give_what_a_game_calls(tmp_path):
    (tmp_path / "proton").mkdir()
    subprocess.run(["bash", os.path.join(D, "build.sh"), test_steam_table.proton(tmp_path / "proton"), str(tmp_path / "out")], check=True, timeout=300)
    # what a game's SetWindowLong and SHFileOperation are sent to (stand_ins() in q1clr.c), looked for by these names in the exe itself
    assert exported(tmp_path / "out" / "q1clr.exe") == {"q1_SetWindowLong", "q1_SHFileOperation"}
    libraries = {n: exported(tmp_path / "out" / "arm64" / n) for n in os.listdir(tmp_path / "out" / "arm64")}
    assert {"SteamAPI_ISteamThing_GetNumberFloat", "SteamInternal_SteamAPI_Init", "SteamAPI_RestartAppIfNecessary", "SteamAPI_RunCallbacks",
            "SteamAPI_ManualDispatch_GetNextCallback"} <= libraries.pop("steam_api.dll")
    assert set(libraries) == {"nfd.dll", "CUESDK_2015.dll", "LogitechLedEnginesWrapper.dll", "ReLogic.Native.dll", "GNS_wrapper.dll"}
    assert "NFD_GetError" in libraries["nfd.dll"] and "ImeUi_Initialize" in libraries["ReLogic.Native.dll"]


def test_steam_is_asked_and_never_answered_for():
    """No answer of our own about the player or the game: what is not passed on is 0, and without Steam the start fails."""
    with open(os.path.join(D, "steam_api.c"), encoding="utf-8") as f:
        text = f.read()
    here = re.findall(r"^API [\w *]*?(\w+)\(", text, re.M)
    assert not [n for n in here if re.match(r"SteamAPI_ISteam", n)]  # these are the list's alone, each a call to Steam
    start = text[text.index("API int SteamInternal_SteamAPI_Init("):text.index("API int SteamAPI_InitFlat")]
    assert start.count("return 0;") == 2 and start.index("NO_STEAM") < start.index("started++") and "if (user)\n\t\treturn 0;" in start
