"""FEX guest Vulkan needs the TLS audit library, and the shim hides VK_EXT_debug_utils.

Steam's fex-compat-tool deletes LD_PRELOAD and keeps LD_AUDIT. The TLS library is
that audit interface, and it stays inert unless the executable is FEX. LD_AUDIT
is set when that helper starts, not for Steam's whole session. The shim does not
open the library: loading the fix that late switched the thread pointer and then
segfaulted.
"""
import os
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
SHIM = (ROOT / "src/vklayer-steamvr/quest1_vkshim.c").read_text(encoding="utf-8")
TLS = (ROOT / "src/fextls/quest1_fextls.c").read_text(encoding="utf-8")
STEAM = (ROOT / "device/holo-steam-session.sh").read_text(encoding="utf-8")
NATIVE = (ROOT / "tools/build-native.sh").read_text(encoding="utf-8")


def test_shim_hides_debug_utils():
    assert "VK_EXT_DEBUG_UTILS_EXTENSION_NAME" in SHIM
    assert SHIM.count("VK_EXT_DEBUG_UTILS_EXTENSION_NAME") >= 2


def test_tls_fix_is_an_fex_audit_library():
    assert 'strcmp(exe + n - 4, "/FEX")' in TLS
    assert "la_version" in TLS
    assert "la_symbind64" in TLS
    assert "prepare_bionic_tls" in TLS
    assert "thread_in_bionic" in TLS
    assert "table_is_rela" in TLS
    assert "q1_vk_generic" in TLS
    assert "st->map_end && tp >= st->map_start" not in TLS
    assert "span > 1024 * 1024" not in TLS
    assert "vulkan.msm8998.so" in TLS
    assert "libbionictls.so" in SHIM
    assert "-lbionictls" not in NATIVE
    assert "posix_memalign" in TLS
    assert "android_dlopen" in TLS
    assert "call_constructors" in TLS
    assert "0x29a3c4" not in TLS
    assert "libquest1_fextls.so" not in SHIM
    assert "quest1_fextls_rescan" not in SHIM
    assert "pthread_key_create(" not in TLS  # test_fextls_audit.py
    assert "q1_thread_token" in TLS
    assert "side_stacks" not in TLS
    assert "MAX_THREADS" not in TLS
    assert "PROT_READ | PROT_WRITE | PROT_EXEC" not in TLS
    assert "hybris_set_hook_callback" in TLS
    assert "la_objsearch" in TLS
    assert "/usr/local/lib/quest1-vk-steam/libvulkan.so.1" in TLS
    assert "/run/host/usr/local/lib/quest1-vk-steam/libvulkan.so.1" in TLS
    assert "/run/host/usr/lib/libwayland-server.so.0" in TLS
    assert "/run/host/usr/lib/libwayland-egl.so.1" in TLS


def test_session_enables_the_vulkan_thunk_and_the_audit_fix():
    assert "ThunksDB_Vulkan:1" in STEAM
    assert "export LD_AUDIT=/usr/local/lib/libquest1_fextls.so" not in STEAM
    assert "export LD_AUDIT=$lib" in STEAM
    assert "quest1-fextls" in STEAM
    assert "fex-compat-tool.quest1-real" in STEAM
    assert 'if [ -z "${STEAM_COMPAT_FEX_CONFIG:-}" ]; then' in STEAM
    assert "STEAM_COMPAT_FEX_CONFIG=ThunksDB_Vulkan:1" in STEAM
    assert "QUEST1_VKSHIM_LAYER=none" in STEAM
    assert "/run/host/usr/local/lib/quest1-vk-steam" in STEAM
    assert "/run/host/usr/local/lib/quest1-fex-host" in STEAM
    assert "libwayland-server.so.0" in STEAM
    assert "libwayland-egl.so.1" in STEAM
    assert "mkdir -p /usr/local/lib/quest1-fex-host" in STEAM
    WSI = (ROOT / "src/vklayer-steamvr/quest1_wsi_x11.c").read_text(encoding="utf-8")
    assert "wsi_thread_alloc_init" in WSI
    assert "wsi_thread_alloc_init" in (ROOT / "src/vklayer-steamvr/quest1_wsi_x11_swapchains.c").read_text(encoding="utf-8")
    assert "libquest1_fextls.so" in STEAM
    assert "libquest1_fextls.so" in NATIVE
    assert "LD_AUDIT=/usr/local/lib/libquest1_fexaudit.so" not in STEAM


@pytest.fixture
def steam_start(tmp_path):
    """One start of Steam, as far as the FEX tool goes: steam-q1's own lines, on a tool in a temporary folder."""
    if os.name == "nt" or not shutil.which("bash"):
        pytest.skip("needs a POSIX shell")
    begin, end = STEAM.index("\tfextool=$S/"), STEAM.index("\t# Proton's pressure-vessel hides host")
    tool = tmp_path / "steamapps/common/FEX-Emu/fex-compat-tool"
    tool.parent.mkdir(parents=True)
    guest = tmp_path / "fex-mesa"  # the x86 libraries, without which such a game does not start
    guest.mkdir()
    lines = STEAM[begin:end].replace("/usr/share/guestos/fex-mesa", str(guest))
    assert str(guest) in lines
    broken = tmp_path / "broken"
    broken.mkdir()

    def start(without=None):
        """without: a program that writes half of its output and fails, as on a full disk"""
        for p in broken.iterdir():
            p.unlink()
        if without:
            half = 'for to; do :; done; echo "#!/bin/sh" > "$to"; exit 1' if without == "cp" else 'echo "#!/bin/sh"; exit 1'
            (broken / without).write_text("#!/bin/sh\n%s\n" % half)
            (broken / without).chmod(0o755)
        subprocess.run(["bash", "-c", lines], check=True, timeout=30, stderr=subprocess.DEVNULL if without else None,
                       env={"S": str(tmp_path), "PATH": "%s:%s" % (broken, os.environ["PATH"])})

    return tool, start


def valve_gives(tool, version):
    """Steam writes a file beside, then moves it."""
    new = tool.with_name("download")
    new.write_text('#!/bin/sh\necho "%s ${STEAM_COMPAT_FEX_CONFIG:-without} $*"\n' % version)
    new.chmod(0o755)
    new.replace(tool)


def says(tool):
    env = {k: v for k, v in os.environ.items() if k not in ("STEAM_COMPAT_FEX_CONFIG", "LD_AUDIT")}
    return subprocess.run([str(tool), "run", "a game"], capture_output=True, text=True, timeout=30, env=env).stdout.strip()


def test_steams_newest_fex_tool_is_the_one_that_runs(steam_start):
    tool, start = steam_start
    start()  # no x86 game was installed yet
    assert not list(tool.parent.iterdir())
    valve_gives(tool, "first")
    start()
    assert says(tool) == "first ThunksDB_Vulkan:1 run a game"
    start()
    assert says(tool) == "first ThunksDB_Vulkan:1 run a game"
    valve_gives(tool, "second")
    start()
    assert says(tool) == "second ThunksDB_Vulkan:1 run a game"
    start()
    assert says(tool) == "second ThunksDB_Vulkan:1 run a game"
    tool.unlink()  # Steam removes its own files, and brings the tool back later
    start()
    assert not tool.exists()
    valve_gives(tool, "third")
    start()
    assert says(tool) == "third ThunksDB_Vulkan:1 run a game"
    assert sorted(p.name for p in tool.parent.iterdir()) == ["fex-compat-tool", "fex-compat-tool.quest1-real"]


def test_steams_tool_is_untouched_where_no_such_game_can_start(steam_start, tmp_path):
    tool, start = steam_start
    guest = tmp_path / "fex-mesa"
    guest.rmdir()
    start()
    assert not list(tool.parent.iterdir())
    valve_gives(tool, "first")
    before = tool.read_bytes(), tool.stat().st_mtime_ns
    start()
    assert (tool.read_bytes(), tool.stat().st_mtime_ns) == before
    assert [p.name for p in tool.parent.iterdir()] == ["fex-compat-tool"]
    guest.mkdir()
    start()
    assert says(tool) == "first ThunksDB_Vulkan:1 run a game"
    guest.rmdir()  # and it comes back by itself
    start()
    assert (tool.read_bytes(), tool.stat().st_mtime_ns) == before
    assert [p.name for p in tool.parent.iterdir()] == ["fex-compat-tool"]
    guest.mkdir()
    start()
    guest.rmdir()
    valve_gives(tool, "second")  # updated meanwhile: the older one does not come back
    start()
    assert says(tool) == "second without run a game"
    assert [p.name for p in tool.parent.iterdir()] == ["fex-compat-tool"]


def test_the_session_itself_has_nothing_of_it():
    """Only the wrapper, between its two marks, sets what a game on FEX needs: Steam and every other game start as before."""
    begin, end = STEAM.index("<<'WRAP'"), STEAM.index("\nWRAP\n")
    session = "\n".join(l for l in (STEAM[:begin] + STEAM[end:]).splitlines() if not l.lstrip().startswith("#"))
    for word in ("LD_AUDIT", "STEAM_COMPAT_FEX_CONFIG"):
        assert word in STEAM[begin:end] and word not in session


@pytest.mark.parametrize("without", ["cp", "cat"])
def test_a_half_written_file_is_never_the_fex_tool(steam_start, without):
    tool, start = steam_start
    for version in ("first", "second"):
        valve_gives(tool, version)
        start(without)
        assert says(tool) == version + " without run a game"
        start()
        assert says(tool) == version + " ThunksDB_Vulkan:1 run a game"
