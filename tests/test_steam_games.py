"""What a PC game gets from Steam's tool "Proton with DXVK-Sarek" (src/steamgames/q1-proton). The tool's folder: test_vkredirect_container.py."""
import importlib.machinery
import importlib.util
import os
import re

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
D = os.path.join(ROOT, "src", "steamgames")
loader = importlib.machinery.SourceFileLoader("q1_proton", os.path.join(D, "q1-proton"))
q = importlib.util.module_from_spec(importlib.util.spec_from_loader("q1_proton", loader))
loader.exec_module(q)

pytestmark = pytest.mark.skipif(os.name == "nt", reason="paths of Linux")


def test_a_game_gets_ours_and_its_launch_options_win():
    env = {"QUEST1_VR_SIZE": "800x890", "LD_PRELOAD": "steam's.so", "HOME": "/h"}
    cmd, got = q.command(["waitforexitandrun", "g.exe"], env, 1100)
    assert cmd[1:] == [os.path.join(D, "proton"), "waitforexitandrun", "g.exe"] and got["HOME"] == "/h"
    assert got["QUEST1_VR_SIZE"] == "800x890" and got["QUEST1_VKSHIM_BC"] == "1" and got["QUEST1_VKSHIM_BC_MAX"] == "512"
    assert [os.path.basename(p) for p in got["LD_PRELOAD"].split(":")] == \
        ["libbionictls.so", "libquest1_vkredirect.so", "libquest1_games.so"]
    assert q.settings(1400)["QUEST1_VKSHIM_BC_MAX"] == "1024"
    # what a VR game does not need, and glibc keeping less free per heap
    s = q.settings(1400)
    assert "unitycrashhandler64.exe" in s["WINEDLLOVERRIDES"] and "tabtip.exe" in s["WINEDLLOVERRIDES"]
    assert s["MALLOC_MMAP_THRESHOLD_"] == s["MALLOC_TRIM_THRESHOLD_"] == "1048576"
    assert env["LD_PRELOAD"] == "steam's.so"
    assert got["QUEST1_SNDSIM_PID"] == str(os.getpid())  # q1-sndsim finds the game by this


def test_a_vr_games_flat_window_is_not_drawn():
    """Our Direct3D did this on one headset for days without being in the tree, and an update took it away again."""
    patch = open(os.path.join(D, "dxvk", "quest1.patch")).read()
    assert '"d3d11.hideWindowInVr", true)' in patch and "hideWindowInVr" not in q.settings(1400)["DXVK_CONFIG"]
    added = re.findall(r"^\+\s+(.*)$", patch, re.M)
    assert "m_device->NotifyVrSubmit();" in added and "} else if (UpdateVrHidden()) {" in added  # counted, and looked at with each present


def test_a_game_leaves_the_disk_service_alone():
    """Wine asked it for its whole list four times a second. Steam's container has set the bus's address by then."""
    env = {"DBUS_SYSTEM_BUS_ADDRESS": "unix:path=/run/dbus/system_bus_socket", "DBUS_SESSION_BUS_ADDRESS": "unix:path=/s"}
    got = q.command(["run"], env, 1100)[1]
    assert got["DBUS_SYSTEM_BUS_ADDRESS"] == "unix:path=/dev/null" and got["DBUS_SESSION_BUS_ADDRESS"] == "unix:path=/s"
    kept = q.command(["run"], dict(env, QUEST1_SYSTEM_BUS="1"), 1100)[1]
    assert kept["DBUS_SYSTEM_BUS_ADDRESS"] == env["DBUS_SYSTEM_BUS_ADDRESS"]


def test_an_xna_game_draws_with_opengl_unless_its_launch_options_say_otherwise():
    """FNA tries Vulkan first: Terraria never showed its window with it (2026-12-30)."""
    assert q.command(["run", "g.exe"], {"HOME": "/h"}, 1400)[1]["FNA3D_FORCE_DRIVER"] == "OpenGL"
    own = {"HOME": "/h", "FNA3D_FORCE_DRIVER": "D3D11"}
    assert q.command(["run", "g.exe"], own, 1400)[1]["FNA3D_FORCE_DRIVER"] == "D3D11"


def test_a_game_is_not_told_of_both_eyes_in_one_drawing():
    """The driver layer claims it for SteamVR and drops it: Unity drew both eyes into one picture, and the other was black."""
    layer = open(os.path.join(ROOT, "src", "vklayer-steamvr", "quest1_compat.c")).read()
    listed = re.search(r"default_fake\[\] = \{(.*?)\n\};", layer, re.S)[1]
    claimed = [n.replace("_", "").lower() for n in re.findall(r"^\s*(VK_\w+)_EXTENSION_NAME", listed, re.M)]
    told = [n.replace("_", "").lower() for n in q.settings(1400)["QUEST1_COMPAT_FAKE_EXTS"].split(",")]
    assert "vkextshaderviewportindexlayer" in claimed
    assert told == [n for n in claimed if n != "vkextshaderviewportindexlayer"]


def test_the_build_fills_the_folders_that_the_tool_reads():
    session = open(os.path.join(ROOT, "device", "holo-steam-session.sh")).read()
    build = open(os.path.join(ROOT, "tools", "build-native.sh")).read()
    sarek, games = (re.search(r"^%s=(/\S+)$" % n, session, re.M)[1] for n in ("SAREK", "GAMES"))
    assert "$S/dxvk-sarek $D%s >" % sarek in build and "C=$D%s\n" % games in build
    assert '"$R/src/steamgames/q1-proton" $C/' in build and "-o $C/libquest1_games.so" in build
    assert games + "/libquest1_games.so" == q.PRELOAD[2]
    shown = re.findall(r"PRESSURE_VESSEL_FILESYSTEMS_RO=(\S+)", session)
    assert len(shown) == 2  # the session's and steam.service's
    for s in shown:  # the container has the headset's /usr, not its /opt
        assert "/" + "/".join(q.PRELOAD[0].split("/")[1:3]) in s.split(":")


def test_the_sound_simulator_helper_runs_only_when_asked_for(monkeypatch):
    """q1-proton starts q1-sndsim (src/steamgames/q1_sndsim.c) only with QUEST1_SNDSIM=1 in the launch options, with the game's
    launcher pid; without it, or with any other value, the game is left alone."""
    calls = []
    monkeypatch.setattr(q.subprocess, "Popen", lambda *a, **k: calls.append((a, k)))
    monkeypatch.setattr(q, "HELPER", __file__)
    monkeypatch.delenv("QUEST1_SNDSIM", raising=False)
    q.start_sndsim(4242)
    assert not calls
    for v in ("0", "", "yes"):
        monkeypatch.setenv("QUEST1_SNDSIM", v)
        q.start_sndsim(4242)
        assert not calls
    monkeypatch.setenv("QUEST1_SNDSIM", "1")
    q.start_sndsim(4242)
    assert len(calls) == 1 and calls[0][0][0] == [__file__, "--parent", "4242"] and calls[0][1]["start_new_session"]
    calls.clear()
    monkeypatch.setattr(q, "HELPER", "/nonexistent/q1-sndsim")
    q.start_sndsim(4242)
    assert not calls


def test_the_build_makes_the_sound_simulator_helper():
    build = open(os.path.join(ROOT, "tools", "build-native.sh")).read()
    assert 'q1-sndsim "$R/src/steamgames/q1_sndsim.c"' in build and q.HELPER.endswith("/games/q1-sndsim")


def test_an_install_script_is_looked_through_twice_and_then_no_more(tmp_path, monkeypatch):
    """Steam has it done before each start of a game: the whole of Wine for nothing, 11 s of Terraria's 31 (2026-12-30)."""
    steam, data, tool = tmp_path / "Steam", tmp_path / "compatdata/105600", tmp_path / "tool"
    for d in (steam / "legacycompat", data / "pfx", tool):
        d.mkdir(parents=True)
    script, version = steam / "legacycompat/evaluatorscript_105600.vdf", tool / "version"
    script.write_text("one"), version.write_text("11.0-3"), (data / "pfx/system.reg").write_text("")
    monkeypatch.setattr(q, "HERE", str(tool))
    argv = ["run", str(steam / "legacycompat/iscriptevaluator.exe"), "legacycompat\\evaluatorscript_105600.vdf"]
    env = {"STEAM_COMPAT_DATA_PATH": str(data)}

    def start(status=0):
        done, ended = q.script_done(argv, env)
        if not done:
            ended(status)
        return done

    assert [start() for _ in range(4)] == [False, False, True, True]
    script.write_text("two")  # the game was updated
    assert [start(), start(1), start(), start(), start()] == [False, False, False, False, True]  # (one that failed does not count)
    version.write_text("11.0-4")
    assert [start(), start(), start()] == [False, False, True]
    (data / "pfx/system.reg").unlink()  # the prefix is gone
    assert not start()
    (data / "quest1-install-script").write_text("[")
    (data / "pfx/system.reg").write_text("")
    assert [start(), start(), start()] == [False, False, True]
    # a game's own start, and a script that is not there: as always
    assert q.script_done(["waitforexitandrun", "/g/Terraria.exe"], env) is None
    script.unlink()
    assert q.script_done(argv, env) is None and q.script_done(argv, {}) is None
