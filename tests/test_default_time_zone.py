"""A fresh image has a time zone: device/holo-identity.sh sets UTC when none is set.

Without /etc/localtime Steam passed "Etc/Unknown" to its UI, and the SteamVR dashboard's bottom bar threw
"RangeError: Invalid time zone specified" and never drew (2026-12-20). No headset: the script is read, not run.
"""
import re
from pathlib import Path

from conftest import ROOT

TEXT = (Path(ROOT) / "device" / "holo-identity.sh").read_text(encoding="utf-8")

def commands():
    return [ln.strip() for ln in TEXT.splitlines() if ln.strip() and not ln.strip().startswith("#")]

def test_localtime_defaults():
    assert any(re.fullmatch(r"\[ -e /etc/localtime \] \|\| ln -sf \S*zoneinfo/\S+ /etc/localtime", c) for c in commands())

def test_no_timezone_file_is_written():
    # timedated rewrites /etc/localtime only: a /etc/timezone written once would say UTC for good
    assert not any("/etc/timezone" in c for c in commands())

def test_a_chosen_zone_is_kept():
    # the line only runs when the file is missing: a zone the user picked survives a re-run
    assert all(c.startswith("[ -e ") for c in commands() if "/etc/localtime" in c)
