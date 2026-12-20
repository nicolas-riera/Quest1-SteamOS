"""The clock is set after boot: device/firstboot.sh enables systemd-timesyncd.

The Quest has no battery-backed clock (its RTC reads 1972), and with the date months off Steam's TLS connections
failed and its sign-in did nothing (2026-12-20). No headset: the script is read, not run.
"""
import re
from pathlib import Path

from conftest import ROOT

TEXT = (Path(ROOT) / "device" / "firstboot.sh").read_text(encoding="utf-8")

def commands():
    return [ln.strip() for ln in TEXT.splitlines() if ln.strip() and not ln.strip().startswith("#")]

def test_timesyncd_enabled():
    assert any(re.fullmatch(r"systemctl enable( \S+)* systemd-timesyncd\.service( \S+)*", c) for c in commands())

def test_timesyncd_keeps_its_network_group():
    assert "SupplementaryGroups=aid_inet" in TEXT
