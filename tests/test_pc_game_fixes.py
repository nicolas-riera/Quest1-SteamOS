"""The tree of fixes for PC games (src/steamgames/fixes): what a game is made with, and what it gets for it."""
import importlib.util
import os

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
D = os.path.join(ROOT, "src", "steamgames", "fixes")
spec = importlib.util.spec_from_file_location("q1_fixes", os.path.join(D, "q1_fixes.py"))
f = importlib.util.module_from_spec(spec)
spec.loader.exec_module(f)

SMALL = """[any]
+ A=1 # note
? B=1
- C=1 # no good
[unity]
+ mod:oK@85
[unity 2018]
+ A=2
+ mod:-K
[unity mono]
+ mod:oc@100~15
[unreal 4]
+ E=x:{exe}
"""


def make(folder, **names):
    for name, data in names.items():
        path = os.path.join(folder, *name.split("__")).replace("_dot_", ".").replace("_dash_", "-")
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as out:
            out.write(data)
    return str(folder)


@pytest.fixture
def small(tmp_path):
    (tmp_path / "t").write_text(SMALL)
    return str(tmp_path / "t")


def test_unity_games_of_both_kinds(tmp_path):
    old = b"\0" * 20 + b"2018.4.23f1\0"
    a = f.what(make(tmp_path / "a", UnityPlayer_dot_dll=b"", GameAssembly_dot_dll=b"", G_Data__globalgamemanagers=old,
                    G_Data__Plugins__openvr_api_dot_dll=b""), "400940", "/x/G.exe")
    assert a == {"engine": "unity", "version": "2018.4.23f1", "code": "il2cpp", "vr": True, "app": "400940", "exe": "G.exe"}
    new = b"UnityFS\0\0\0\0\x085.x.x\0" + b"6000.0.32f1\0"  # one packed file, as newer versions make them
    b = f.what(make(tmp_path / "b", UnityPlayer_dot_dll=b"", MonoBleedingEdge__EmbedRuntime__mono_dash_2_dot_0_dash_bdwgc_dot_dll=b"", G_Data__data_dot_unity3d=new))
    assert (b["engine"], b["version"], b["code"], b["vr"]) == ("unity", "6000.0.32f1", "mono", False)


def test_unreal_games_and_others(tmp_path):
    big = b"\0" * 99 + "++UE4+Release-4.27".encode("utf-16-le") + b"\0\0"
    a = f.what(make(tmp_path / "a", G_dot_exe=b"start", G__Binaries__Win64__G_dash_Win64_dash_Shipping_dot_exe=big,
                    Engine__Binaries__Win64__CrashReportClient_dot_exe=big * 9), exe="/x/G.exe")
    assert (a["engine"], a["version"], a["exe"]) == ("unreal", "4.27", "G-Win64-Shipping.exe")
    b = f.what(make(tmp_path / "b", G__Binaries__Win64__G_dot_exe=b"no name in it"))
    assert (b["engine"], b["version"]) == ("unreal", "")
    c = f.what(make(tmp_path / "c", game_dot_exe=b"", mono_dot_dll=b""), exe="game.exe")
    assert (c["engine"], c["code"], c["exe"]) == ("", "", "game.exe")


def test_the_way_through_the_tree(small):
    is_ = {"engine": "unity", "version": "2018.2.10f1", "code": "mono", "vr": True, "app": "1", "exe": "k.exe"}
    env, way = f.fixes(is_, small, mods=True)
    assert way == ["any", "unity", "unity 2018", "unity mono"]
    assert env == {"A": "2", "QUEST1_MOD_ON": "oc@100~15"}  # K taken out, the later number wins, nothing unproven or dropped
    assert f.fixes(is_, small, unproven=True)[0]["B"] == "1"
    assert f.fixes(is_, small)[0] == {"A": "2"}  # no mod unless it is asked for
    assert f.fixes(dict(is_, engine="unreal", version="4.27"), small)[0] == {"A": "1", "E": "x:k.exe"}
    assert f.fixes(dict(is_, engine="unreal", version=""), small)[0] == {"A": "1"}


def test_a_slip_in_the_tree_is_told_and_no_game_is_kept_from_starting(tmp_path, capsys):
    (tmp_path / "t").write_text("[unty]\n+ A=1\n")
    with pytest.raises(ValueError):
        f.read(str(tmp_path / "t"))
    assert f.for_game(["run", "/none/g.exe"], {}, str(tmp_path / "t")) == {}
    assert "no fixes" in capsys.readouterr().err


def test_the_real_tree():
    lines = f.read()
    assert all(note for part, mark, _, note in lines if mark != "+")  # what is off says why
    unknown = {"engine": "", "version": "", "code": "", "vr": True, "app": "5", "exe": "g.exe"}
    assert f.fixes(unknown)[0] == {}  # nothing unproven goes to a game that nobody has tried
    first = f.fixes(dict(unknown, engine="unity", version="2018.4.23f1", code="il2cpp", app="400940"), unproven=True, mods=True)[0]
    assert first["DXVK_BOTH_EYES"] == "1" and "@85" in first["QUEST1_MOD_ON"]
    assert f.for_game(["run", "/none/g.exe"], {"QUEST1_FIXES": "off"}) == {}


def test_launch_options_win(monkeypatch, tmp_path):
    import importlib.machinery
    loader = importlib.machinery.SourceFileLoader("q1_proton_t", os.path.join(ROOT, "src", "steamgames", "q1-proton"))
    q = importlib.util.module_from_spec(importlib.util.spec_from_loader("q1_proton_t", loader))
    loader.exec_module(q)
    env = {"SteamAppId": "5", "STEAM_COMPAT_INSTALL_PATH": make(tmp_path, UnityPlayer_dot_dll=b""), "DXVK_BOTH_EYES": "0"}
    assert "DXVK_SPARED_LOADS" not in q.command(["run", "g.exe"], env, 1400)[1]
    got = q.command(["run", "g.exe"], dict(env, QUEST1_FIXES="all"), 1400)[1]
    assert got["DXVK_BOTH_EYES"] == "0" and got["DXVK_SPARED_LOADS"] == "15"


def test_the_build_ships_it():
    build = open(os.path.join(ROOT, "tools", "build-native.sh")).read()
    assert "$C/fixes" in build and "fixes/q1_fixes.py" in build and "fixes/fixes.tree" in build
