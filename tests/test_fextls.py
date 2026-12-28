"""FEX guest Vulkan needs the TLS audit library, and the shim hides VK_EXT_debug_utils.

Steam's fex-compat-tool deletes LD_PRELOAD and keeps LD_AUDIT. The TLS library is
that audit interface, and it stays inert unless the executable is FEX. The shim
does not open it: loading the fix that late switched the thread pointer and then
segfaulted.
"""
from pathlib import Path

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
    assert "copy_tls_mapping" in TLS
    assert "refresh_bionic_tls" not in TLS
    assert "vulkan.msm8998.so" in TLS
    assert "libbionictls.so" in SHIM
    assert "-lbionictls" not in NATIVE
    assert "posix_memalign" in TLS
    assert "android_dlopen" in TLS
    assert "call_constructors" in TLS
    assert "0x29a3c4" not in TLS
    assert "libquest1_fextls.so" not in SHIM
    assert "quest1_fextls_rescan" not in SHIM


def test_session_enables_the_vulkan_thunk_and_the_audit_fix():
    assert "ThunksDB_Vulkan:1" in STEAM
    assert "LD_AUDIT=/usr/local/lib/libquest1_fextls.so" in STEAM
    assert "libquest1_fextls.so" in NATIVE
    assert "LD_AUDIT=/usr/local/lib/libquest1_fexaudit.so" not in STEAM
