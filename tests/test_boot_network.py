"""The boot never waits for a network (#114): both wait-online units are turned off by device/holo-wifi.sh.

systemd-networkd only runs usb0, which has no carrier on a wireless boot, so its wait-online (enabled by Holo's preset)
runs to its 120 s timeout; NetworkManager's waits 30 s when no Wi-Fi network is around. No headset: the script is
read, not run. The boot itself is checked on the headset (docs/rootfs-build.md, "Still only on the headset").
"""
import re
from pathlib import Path

from conftest import ROOT

SCRIPT = Path(ROOT) / "device" / "holo-wifi.sh"


def commands():
    return [ln.strip() for ln in SCRIPT.read_text(encoding="utf-8").splitlines()
            if ln.strip() and not ln.strip().startswith("#")]


def turned_off(unit):
    return any(re.fullmatch(r"systemctl (disable|mask)( \S+)* " + re.escape(unit) + r"( \S+)*", c)
               for c in commands())


def test_networkd_wait_online_masked():
    # masked, not only disabled: the preset would enable it again on `systemctl preset-all`
    assert any(re.fullmatch(r"systemctl mask( \S+)* systemd-networkd-wait-online\.service( \S+)*", c)
               for c in commands())


def test_networkmanager_wait_online_off():
    assert turned_off("NetworkManager-wait-online.service")


def test_no_unit_enables_a_wait_online():
    for path in (Path(ROOT) / "device").glob("*.sh"):
        for ln in path.read_text(encoding="utf-8").splitlines():
            assert not re.match(r"\s*systemctl (enable|unmask)\b.*wait-online", ln), f"{path.name}: {ln}"


def test_usb0_never_offered_as_a_network():
    """#137: Steam's first-boot setup listed "Wired connection 1" (usb0, no Internet) and let it pass the network step.
    NetworkManager must not manage usb0 nor make default profiles, and the file must sort after the base image's."""
    text = SCRIPT.read_text(encoding="utf-8")
    assert "/etc/NetworkManager/conf.d/99-holo-quest.conf" in text
    assert "no-auto-default=*" in text
    assert re.search(r"\[device-[^\]]+\]\nmatch-device=interface-name:usb0\nmanaged=0", text)
    assert "unmanaged-devices=*,except:interface-name:wlan0" in text
    assert "type=ethernet" in text, "stale ethernet profiles must be removed"
