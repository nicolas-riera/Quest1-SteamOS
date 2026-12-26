"""A fresh image has a time zone: device/holo-identity.sh sets UTC when none is set.

Without /etc/localtime Steam passed "Etc/Unknown" to its UI, and the SteamVR dashboard's bottom bar threw
"RangeError: Invalid time zone specified" and never drew (2026-12-20). No headset: the script is read, not run.

The launchers give that zone by its name: every service has TZ=:/etc/localtime, which Chromium's ICU reads as a zone
called "/etc/localtime", and Steam's page crashed on an update's notes (2026-12-26). Their lines are run with sh.
"""
import os
import re
import subprocess
import sys
from pathlib import Path

import pytest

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

LAUNCHERS = {"steam-q1": "holo-steam-session.sh", "steamvr-q1": "holo-steamvr.sh"}

def zone_lines(launcher):
    script = (Path(ROOT) / "device" / LAUNCHERS[launcher]).read_text(encoding="utf-8")
    body = re.search(r"""^cat > \S*/%s"? <<'(\w+)'\n(.*?)^\1$""" % launcher, script, re.M | re.S).group(2)
    found = re.search(r"^z=\$\(readlink /etc/localtime\)\ncase .*esac$", body, re.M)
    assert found, launcher + " does not name the time zone"
    return found.group(0)

@pytest.mark.parametrize("launcher", LAUNCHERS)
def test_launcher_names_the_zone(launcher):
    assert "/etc/localtime" in zone_lines(launcher)

@pytest.mark.skipif(sys.platform == "win32", reason="needs sh and symbolic links")
@pytest.mark.parametrize("launcher", LAUNCHERS)
@pytest.mark.parametrize("target, tz", [
    ("../usr/share/zoneinfo/Europe/Paris", ":Europe/Paris"),
    ("/usr/share/zoneinfo/America/Argentina/Buenos_Aires", ":America/Argentina/Buenos_Aires"),
    ("../usr/share/zoneinfo/UTC", ":UTC"),
    (None, ":/etc/localtime"),                  # no link: TZ as the service gave it
    ("/somewhere/else", ":/etc/localtime"),     # not into zoneinfo
])
def test_zone_name_from_the_link(tmp_path, launcher, target, tz):
    link = tmp_path / "localtime"
    if target:
        link.symlink_to(target)
    script = zone_lines(launcher).replace("/etc/localtime", str(link)) + '\nprintf %s "$TZ"\n'
    env = dict(os.environ, TZ=":/etc/localtime")
    assert subprocess.run(["sh", "-c", script], env=env, capture_output=True, text=True, check=True).stdout == tz
