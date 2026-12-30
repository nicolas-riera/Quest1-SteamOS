"""Quest games are in the headset's language, which is Steam's (src/encore/language.h, docs/headset-languages.md)."""
import subprocess
import sys
from pathlib import Path

from conftest import ROOT

SRC = Path(ROOT) / "src/questgames/files/src"
sys.path.insert(0, str(Path(ROOT) / "src/q1lang"))


def reader(build_native):
    return build_native(r"""
    #include "encore/language.h"
    #include <iostream>
    int main(int, char** v) { std::cout << encore::game_language(v[1]); }""", flags=["-std=c++20", "-I" + str(SRC)])


def test_a_game_gets_steams_language(build_native, tmp_path):
    import q1lang
    exe = reader(build_native)
    registry = tmp_path / ".steam/registry.vdf"

    def tag(text=None):
        if text is not None:
            registry.write_text(text, encoding="utf-8")
        return subprocess.run([exe, tmp_path], check=True, capture_output=True, text=True, timeout=30).stdout

    assert tag() == ""  # Steam never ran
    registry.parent.mkdir()
    whole = '"Registry"\n{\n "HKLM"\n {\n  "Software" { "Valve" { "Steam" { "language" "german" } } }\n }\n "HKCU"\n {\n  "Software"\n  {\n   "Valve"\n   {\n    "Steam"\n    {\n' \
            '     "AutoLoginUser" "a\\"b{"\n     "Apps" { "1" { "language" "dutch" } }\n     "language"\t\t"%s"\n    }\n   }\n  }\n }\n}\n'
    assert tag(whole % "french") == "fr-FR"
    assert tag(whole % "Brazilian") == "pt-BR"
    assert tag(whole % "klingon") == ""
    assert tag(whole.replace("language", "tongue")) == ""
    assert tag("") == "" and tag(whole[:200]) == "" and tag('"HKCU" { "a\\') == ""
    # every language that our own words come in, and the same one
    for steam, ours in q1lang.STEAM.items():
        got = tag(whole % steam)
        assert got.split("-")[0] == ours.split("-")[0] and len(got) == 5, steam
        if ours[-2:].isupper():
            assert got == ours
