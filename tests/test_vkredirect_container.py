"""Proton's container sees host /usr at /run/host/usr (docs/games-scouting.md, 2026-12-27).

Steam sets QUEST1_VK_REDIRECT to /usr/local/lib/quest1-vk-steam/libvulkan.so.1. That path is
missing inside the container, so vkredirect must fall back to the /run/host copy. The container
also needs the Android partitions libhybris loads the Adreno driver from.
"""
from pathlib import Path

import re

import pytest

from test_boot_units import sh_or_skip

ROOT = Path(__file__).resolve().parents[1]
REDIRECT = (ROOT / "src/vklayer-steamvr/quest1_vkredirect.c").read_text(encoding="utf-8")
STEAM = (ROOT / "device/holo-steam-session.sh").read_text(encoding="utf-8")


def test_vkredirect_falls_back_to_the_container_host_path():
    assert "/run/host%s" in REDIRECT
    assert "access(target, R_OK)" in REDIRECT
    assert "QUEST1_VK_REDIRECT" in REDIRECT


def test_steam_session_shares_android_partitions_with_proton():
    assert "PRESSURE_VESSEL_FILESYSTEMS_RO=/system:/vendor:/apex" in STEAM
    assert STEAM.count("PRESSURE_VESSEL_FILESYSTEMS_RO=/system:/vendor:/apex") >= 2


def test_fex_mesa_link_succeeds_without_the_rootfs(tmp_path):
    """Without /userdata/fex/ArchLinux the old `[ -d … ] && ln` ended Steam's ExecStartPre with status 1."""
    import re
    import subprocess

    sh = sh_or_skip()
    line = re.search(r"ExecStartPre=\+/bin/sh -c '([^']*fex-mesa[^']*)'", STEAM)
    assert line, "steam.service no longer links the FEX RootFS"
    guest = tmp_path / "guestos"
    rootfs = tmp_path / "ArchLinux"
    cmd = line.group(1).replace("/usr/share/guestos", str(guest)).replace("/userdata/fex/ArchLinux", str(rootfs))
    subprocess.run([sh, "-c", cmd], check=True)
    assert guest.is_dir() and not (guest / "fex-mesa").exists()
    rootfs.mkdir()
    subprocess.run([sh, "-c", cmd], check=True)
    assert (guest / "fex-mesa").resolve() == rootfs.resolve()


def test_placed_maps_stay_off_outside_wine():
    shim = (ROOT / "src/vklayer-steamvr/quest1_vkshim.c").read_text(encoding="utf-8")
    assert "QUEST1_VKSHIM_PLACED" in shim and "WINEPREFIX" in shim
    assert "if (!placed_enabled())" in shim
    assert "munmap(original" not in shim
    assert "munmap(ptr" not in shim


def test_sarek_is_a_compatibility_tool_and_does_not_mount_proton():
    assert "quest1-sarek-tool" in STEAM
    assert "mount --bind" not in STEAM
    assert STEAM.count("quest1-bind-sarek") == 1 and "rm -f /usr/local/bin/quest1-bind-sarek" in STEAM
    assert "compatibilitytools.d/quest1-sarek" in STEAM
    assert "/usr/local/share/quest1/dxvk-sarek" in STEAM
    assert "Proton with DXVK-Sarek" in STEAM
    assert "umount" in STEAM
    assert "link_tree" not in STEAM


def fake_sarek_install(tmp_path):
    """A made-up Steam folder with a Proton and Sarek's DLLs, and quest1-sarek-tool pointed at them."""
    import os
    import re

    script = re.search(
        r"cat > /usr/local/bin/quest1-sarek-tool <<'EOF'\n(.*?)\nEOF\n",
        STEAM,
        re.S,
    ).group(1)
    steam = tmp_path / "Steam"
    sarek = tmp_path / "sarek"
    proton = steam / "steamapps/common/Proton 11.0 (ARM64)"
    dxvk = proton / "files/lib/wine/dxvk"
    for arch in ("aarch64-windows", "i386-windows"):
        (dxvk / arch).mkdir(parents=True)
        (sarek / arch).mkdir(parents=True)
        for name in ("dxgi.dll", "d3d11.dll", "d3d10core.dll", "d3d9.dll", "d3d8.dll"):
            (dxvk / arch / name).write_bytes(b"valve-" + name.encode())
            (sarek / arch / name).write_bytes(b"sarek-" + name.encode())
        (dxvk / arch / "openvr_api_dxvk.dll").write_bytes(b"openvr")
    (dxvk / "version").write_text("dxvk\n")
    (proton / "files/bin-arm64").mkdir(parents=True)
    (proton / "files/bin-arm64/wine").write_text("wine\n")
    (proton / "__pycache__").mkdir()
    (proton / "__pycache__/filelock.pyc").write_bytes(b"pyc")
    (proton / "proton").write_text("#!/bin/sh\n")
    (proton / "proton").chmod(0o755)
    (proton / "toolmanifest.vdf").write_text("manifest\n")
    (proton / "version").write_text("1\n")
    os.symlink(proton / "files", proton / "files-link")

    tool_script = tmp_path / "quest1-sarek-tool"
    tool_script.write_text(
        script.replace("STEAM=/home/steamos/.local/share/Steam", f"STEAM={steam}")
        .replace("SAREK=/usr/local/share/quest1/dxvk-sarek", f"SAREK={sarek}")
        .replace("chown -R steamos:steamos", "true")
        .replace("chown steamos:steamos", "true")
    )
    return tool_script, steam, proton


def test_the_tool_starts_a_game_through_q1_proton(tmp_path):
    """Named in the tool's manifest only when it is there: a build without it has Proton's own script."""
    import subprocess

    sh = sh_or_skip()
    tool_script, steam, proton = fake_sarek_install(tmp_path)
    games = tmp_path / "games"
    text = tool_script.read_text()
    assert text.count("GAMES=/usr/local/share/quest1/games\n") == 1
    tool_script.write_text(text.replace("GAMES=/usr/local/share/quest1/games", f"GAMES={games}"))
    valves = '"commandline" "/proton %verb%"\n'
    (proton / "toolmanifest.vdf").write_text(valves)
    tool = steam / "compatibilitytools.d/quest1-sarek"
    subprocess.run([sh, str(tool_script)], check=True)
    assert (tool / "toolmanifest.vdf").read_text() == valves and not (tool / "q1-proton").exists()
    games.mkdir()
    (games / "q1-proton").write_text("ours\n")
    subprocess.run([sh, str(tool_script)], check=True)
    assert (tool / "toolmanifest.vdf").read_text() == '"commandline" "/q1-proton %verb%"\n'
    assert (tool / "q1-proton").read_text() == "ours\n" and (tool / "q1-proton").stat().st_mode & 0o111 == 0o111
    mods = steam / "compatibilitytools.d/quest1-sarek-mods"
    assert "(anti-cheat friendly)" in (tool / "compatibilitytool.vdf").read_text()
    listed = (mods / "compatibilitytool.vdf").read_text()
    assert '"quest1-sarek-mods"' in listed and "(with mods)" in listed and "anti-cheat" not in listed
    assert (mods / "toolmanifest.vdf").read_text() == '"commandline" "/q1-proton-mods %verb%"\n'
    (tool / "q1-proton").write_text('#!/bin/sh\necho "$QUEST1_MODS $*"\n')  # what the second entry starts, and with what
    ran = subprocess.run([sh, str(mods / "q1-proton-mods"), "run", "a b.exe"], capture_output=True, text=True, check=True)
    assert ran.stdout == "1 run a b.exe\n"
    assert (proton / "toolmanifest.vdf").read_text() == valves


def test_sarek_tool_links_proton_and_keeps_sarek_dlls(tmp_path):
    """The recursive linker reused its loop variables and wrote Proton's top level into __pycache__."""
    import subprocess

    sh = sh_or_skip()
    tool_script, steam, proton = fake_sarek_install(tmp_path)
    dxvk = proton / "files/lib/wine/dxvk"
    subprocess.run([sh, str(tool_script)], check=True)

    tool = steam / "compatibilitytools.d/quest1-sarek"
    assert (tool / "proton").is_file() and not (tool / "proton").is_symlink()
    assert (tool / "files").is_dir() and not (tool / "files").is_symlink()
    assert (tool / "files/lib/wine/dxvk/aarch64-windows").is_dir()
    assert not (tool / "files/lib/wine/dxvk/aarch64-windows").is_symlink()
    assert (tool / "files/bin-arm64").is_symlink()
    assert (tool / "files-link").is_symlink()
    assert (tool / "__pycache__").is_dir() and not (tool / "__pycache__").is_symlink()
    assert not (tool / "__pycache__/files").exists()
    assert (tool / "files/lib/wine/dxvk/aarch64-windows/dxgi.dll").read_bytes() == b"sarek-dxgi.dll"
    assert (tool / "files/lib/wine/dxvk/i386-windows/d3d9.dll").read_bytes() == b"sarek-d3d9.dll"
    assert (tool / "files/lib/wine/dxvk/aarch64-windows/openvr_api_dxvk.dll").is_symlink()
    assert (dxvk / "aarch64-windows/dxgi.dll").read_bytes() == b"valve-dxgi.dll"
    assert "Proton with DXVK-Sarek" in (tool / "compatibilitytool.vdf").read_text()
    assert (tool / "toolmanifest.vdf").read_text() == "manifest\n"


@pytest.mark.parametrize(
    "command, failure",
    [
        # the disk is full while a DLL is copied
        ("cp", 'case "$2" in *d3d9.dll) echo half > "$2"; exit 1 ;; esac'),
        # ... or while the file that makes Steam list the tool is written
        ("cat", "echo half; exit 1"),
        # the copy hangs until the unit's `timeout` sends SIGTERM to the script and to the copy
        ("cp", 'case "$2" in *d3d9.dll) kill -TERM "$PPID"; exit 143 ;; esac'),
    ],
    ids=["dll", "vdf", "timeout"],
)
def test_sarek_tool_that_fails_is_not_listed_says_so_and_is_made_again(tmp_path, command, failure):
    import os
    import shutil
    import subprocess

    sh = sh_or_skip()
    tool_script, steam, _ = fake_sarek_install(tmp_path)
    vdf = steam / "compatibilitytools.d/quest1-sarek/compatibilitytool.vdf"
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    fake = bin_dir / command
    fake.write_text(f'#!/bin/sh\n{failure}\nexec {shutil.which(command)} "$@"\n')
    fake.chmod(0o755)
    # a complete tool from an earlier start, which the failing start replaces
    subprocess.run([sh, str(tool_script)], check=True)
    assert vdf.is_file()

    env = dict(os.environ, PATH=f"{bin_dir}{os.pathsep}{os.environ['PATH']}")
    r = subprocess.run([sh, str(tool_script)], env=env, capture_output=True, text=True, timeout=30)
    assert r.returncode != 0
    assert not vdf.exists()
    assert len([l for l in r.stderr.splitlines() if l.startswith("quest1-sarek-tool: failed")]) == 1, r.stderr

    subprocess.run([sh, str(tool_script)], check=True)
    assert "Proton with DXVK-Sarek" in vdf.read_text()


def test_the_tool_is_listed_before_steam_has_proton_and_filled_once_it_does(tmp_path):
    """Steam reads its tools as it starts and gets Proton with the first Windows game: that game ran without our settings (2026-12-29)."""
    import json
    import shutil
    import subprocess

    sh = sh_or_skip()
    tool_script, steam, proton = fake_sarek_install(tmp_path)
    games = tmp_path / "games"
    games.mkdir()
    (games / "q1-proton").write_text("ours\n")
    tool_script.write_text(tool_script.read_text().replace("GAMES=/usr/local/share/quest1/games", f"GAMES={games}"))
    (proton / "toolmanifest.vdf").write_text('"commandline" "/proton %verb%"\n')
    aside = tmp_path / "aside"
    shutil.move(proton, aside)
    (steam / "steamapps/common/Proton 9.0/files/lib/wine/dxvk").mkdir(parents=True)  # (one for x86 is none for us)
    (steam / "steamapps/common/Proton 9.0/proton").write_text("")
    (steam / "steamapps/common/Proton 9.0/proton").chmod(0o755)
    tool, new = steam / "compatibilitytools.d/quest1-sarek", steam / ".quest1-sarek.new"
    dll = tool / "files/lib/wine/dxvk/aarch64-windows/dxgi.dll"

    def run(*args):
        r = subprocess.run([sh, str(tool_script), *args], check=True, capture_output=True, text=True)
        assert not new.exists() and not (steam / ".quest1-sarek.new.old").exists()
        assert not [l for l in r.stderr.splitlines() if "findmnt" not in l], r.stderr  # (macOS has none)

    run()
    assert "Proton with DXVK-Sarek" in (tool / "compatibilitytool.vdf").read_text() and (tool / "q1-proton").exists() and not dll.exists()
    manifest = json.loads("{" + re.sub(r'"\n  "', '",\n  "', (tool / "toolmanifest.vdf").read_text().replace('"manifest"', '"manifest":')).replace('" "', '": "') + "}")
    assert manifest["manifest"]["commandline"] == "/q1-proton %verb%" and manifest["manifest"]["require_tool_appid"] == "4185400"
    run("--if-new")
    assert not dll.exists()
    shutil.move(aside, proton)
    acf = steam / "steamapps/appmanifest_4628740.acf"
    acf.write_text('"AppState"\n{\n\t"StateFlags"\t\t"1026"\n}\n')  # (Steam still writes it)
    run("--if-new")
    assert not dll.exists()
    acf.write_text('"AppState"\n{\n\t"StateFlags"\t\t"4"\n}\n')
    run("--if-new")
    assert dll.read_bytes() == b"sarek-dxgi.dll" and (tool / "made-from").read_text() == "1\n"
    # once: Steam and a game may be reading it. Then again for a new version of Proton
    (tool / "mark").write_text("")
    run("--if-new")
    assert (tool / "mark").exists()
    (proton / "version").write_text("2\n")
    run("--if-new")
    assert not (tool / "mark").exists() and (tool / "made-from").read_text() == "2\n"


def test_steam_starts_whatever_the_sarek_tool_does():
    """An ExecStartPre that fails, or outlasts the start limit, keeps the whole unit from starting."""
    import re

    lines = [l for l in STEAM.splitlines() if l.startswith("ExecStartPre=") and "quest1-sarek-tool" in l]
    assert len(lines) == 1
    m = re.fullmatch(r"ExecStartPre=-\+/usr/bin/timeout -k (\d+) (\d+) /usr/local/bin/quest1-sarek-tool", lines[0])
    assert m, lines[0]
    assert int(m[1]) + int(m[2]) < 90


def test_proton_gets_steamvr_as_the_openxr_runtime():
    """Beat Saber (Windows OpenXR under Proton) failed with XR_ERROR_RUNTIME_UNAVAILABLE: the native Khronos loader in
    Steam's pressure-vessel container has no active runtime manifest unless XR_RUNTIME_JSON is set."""
    import importlib.machinery
    import importlib.util
    loader = importlib.machinery.SourceFileLoader("q1_proton", str(ROOT / "src/steamgames/q1-proton"))
    spec = importlib.util.spec_from_loader("q1_proton", loader)
    q1_proton = importlib.util.module_from_spec(spec)
    loader.exec_module(q1_proton)
    runtime = "/opt/steamvr/steamxr_linuxarm64.json"
    import os
    want = runtime if os.path.exists(runtime) else "/run/host" + runtime
    assert q1_proton.settings(1200)["XR_RUNTIME_JSON"] == want
    assert q1_proton.command([], {}, 1200)[1]["XR_RUNTIME_JSON"] == want
    assert q1_proton.command([], {"XR_RUNTIME_JSON": "custom"}, 1200)[1]["XR_RUNTIME_JSON"] == "custom"
