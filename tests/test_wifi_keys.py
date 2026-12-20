"""A WPA2 network joins on a fresh image: device/holo-wifi.sh installs q1-wifikeys.

NetworkManager gives wpa_supplicant key_mgmt "WPA-PSK FT-PSK WPA-PSK-SHA256 SAE FT-SAE" for a WPA2 network; the chip's
driver refuses that request at once ("Association request to the driver failed") while plain WPA-PSK joins. Found on a
headset flashed from a built image (2026-12-20). No headset: the script is read, not run.
"""
import re
from pathlib import Path

from conftest import ROOT

TEXT = (Path(ROOT) / "device" / "holo-wifi.sh").read_text(encoding="utf-8")

def commands():
    return [ln.strip() for ln in TEXT.splitlines() if ln.strip() and not ln.strip().startswith("#")]

def test_wifikeys_service_enabled():
    assert "/usr/local/sbin/q1-wifikeys" in TEXT
    assert any(re.fullmatch(r"systemctl enable( \S+)* q1-wifikeys\.service( \S+)*", c) for c in commands())

def test_wifikeys_trims_psk_networks_only():
    # a network that offers WPA-PSK next to SAE, FT or SHA256 is cut to WPA-PSK; SAE-only networks are left alone
    assert "*WPA-PSK*SAE*|*WPA-PSK*FT-*|*WPA-PSK*SHA256*)" in TEXT
    assert "set_network $id key_mgmt WPA-PSK" in TEXT
    assert "select_network $id" in TEXT
