"""q1-wifikeys takes SAE out of a Wi-Fi PSK network: device/holo-wifi.sh writes it, this test runs it.

NetworkManager gives wpa_supplicant key_mgmt "WPA-PSK FT-PSK WPA-PSK-SHA256 SAE FT-SAE" for a WPA2 network; the Quest's
driver refuses an association with SAE next to WPA-PSK ("Association request to the driver failed"), while WPA-PSK, FT-PSK
and SHA256 join (measured on a headset, 2026-12-20; the kernel's part of it: test_wifi_wpa3.py). The script runs here against a fake wpa_cli.
"""
import os
import re
import shutil
import subprocess
from pathlib import Path

import pytest

from conftest import ROOT

TEXT = (Path(ROOT) / "device" / "holo-wifi.sh").read_text(encoding="utf-8")

def commands():
    return [ln.strip() for ln in TEXT.splitlines() if ln.strip() and not ln.strip().startswith("#")]

def script_text():
    m = re.search(r"cat > /usr/local/sbin/q1-wifikeys <<'EOF2'\n(.*?)\nEOF2\n", TEXT, re.S)
    assert m
    return m.group(1) + "\n"

FAKE_WPA_CLI = """#!/bin/sh
# usage: wpa_cli -p DIR -i IF CMD [ARGS]
cmd=$5
case "$cmd" in
	list_networks) printf 'network id / ssid / bssid / flags\\n0\\tx\\tany\\t[CURRENT]\\n';;
	get_network) cat "$FAKE_KEYS";;
	*) echo "$cmd $6 $7 $8" >> "$FAKE_LOG";;
esac
"""

def run_once(tmp_path, key_mgmt):
    if not shutil.which("sh"):
        pytest.skip("no sh")
    (tmp_path / "wpa_cli").write_text(FAKE_WPA_CLI)
    (tmp_path / "wpa_cli").chmod(0o755)
    (tmp_path / "keys").write_text(key_mgmt + "\n")
    (tmp_path / "q1-wifikeys").write_text(script_text())
    env = dict(os.environ, PATH=f"{tmp_path}:{os.environ['PATH']}", FAKE_KEYS=str(tmp_path / "keys"),
               FAKE_LOG=str(tmp_path / "log"))
    subprocess.run(["sh", str(tmp_path / "q1-wifikeys"), "once"], env=env, check=True, capture_output=True, timeout=20)
    log = tmp_path / "log"
    return log.read_text().splitlines() if log.exists() else []

def test_wifikeys_service_enabled():
    assert "/usr/local/sbin/q1-wifikeys" in TEXT
    assert any(re.fullmatch(r"systemctl enable( \S+)* q1-wifikeys\.service( \S+)*", c) for c in commands())

def test_wifikeys_does_not_poll():
    assert "sleep 1\n" not in script_text()
    assert "SSID-TEMP-DISABLED" in script_text()

@pytest.mark.parametrize("before,after", [
    ("WPA-PSK FT-PSK WPA-PSK-SHA256 SAE FT-SAE", "WPA-PSK FT-PSK WPA-PSK-SHA256"),  # what NetworkManager sends
    ("WPA-PSK SAE", "WPA-PSK"),                                                      # transition mode
    ("WPA-PSK WPA-PSK-SHA256 SAE", "WPA-PSK WPA-PSK-SHA256"),
])
def test_sae_is_taken_out_of_a_psk_network(tmp_path, before, after):
    log = run_once(tmp_path, before)
    assert log == [f"set_network 0 key_mgmt {after}", "select_network 0  "]

@pytest.mark.parametrize("key_mgmt", [
    "WPA-PSK",                        # WPA2 only
    "WPA-PSK FT-PSK WPA-PSK-SHA256",  # WPA2 with fast transition: FT and SHA256 stay
    "SAE",                            # WPA3 only
    "SAE FT-SAE",
    "WPA-EAP",
])
def test_other_networks_are_not_touched(tmp_path, key_mgmt):
    assert run_once(tmp_path, key_mgmt) == []
