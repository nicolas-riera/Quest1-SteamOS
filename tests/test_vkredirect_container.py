"""Proton's container sees host /usr at /run/host/usr (docs/games-scouting.md, 2026-12-27).

Steam sets QUEST1_VK_REDIRECT to /usr/local/lib/quest1-vk-steam/libvulkan.so.1. That path is
missing inside the container, so vkredirect must fall back to the /run/host copy. The container
also needs the Android partitions libhybris loads the Adreno driver from.
"""
from pathlib import Path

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


def test_steam_binds_sarek_over_proton_dxvk():
    assert "quest1-bind-sarek" in STEAM
    assert "/usr/local/share/quest1/dxvk-sarek/aarch64-windows" in STEAM
    assert "/usr/local/share/quest1/dxvk-sarek/i386-windows" in STEAM
    assert "openvr_api_dxvk.dll" in STEAM
    assert "mount --bind" in STEAM
    assert "findmnt -n --mountpoint" in STEAM
