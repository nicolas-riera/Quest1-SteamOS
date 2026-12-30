#!/usr/bin/env python3
"""winget.py: the PC app's package for Windows' winget, made from a release (issue #275, docs/app.md "winget"). Nothing is sent anywhere: it writes
the three manifests that https://github.com/microsoft/winget-pkgs asks for, with the version, the sha256 and the date of the release's own file.

    winget.py OUT [--tag v1.2.3] [--try]     the last release's, or that one's; the last line is the folder to validate and submit

Needs `gh`, signed in or with GH_TOKEN. --try: also for a release whose app must not be given to winget, to look at the manifests."""
import argparse
import json
import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import releases  # noqa: E402
from releases import Refused  # noqa: E402

# The maintainer's choice, here and nowhere else: the app reads its own from what winget keeps. It cannot be changed once the package is accepted.
PACKAGE = "nicolas-riera.Quest1-SteamOS"
PUBLISHER = "nicolas-riera"

REPO = "nicolas-riera/Quest1-SteamOS"
APP = "Quest1-SteamOS.exe"
SCHEMA = "1.28.0"  # the newest that winget-pkgs takes (its doc/manifest/README.md); winget itself may know a later one
WINDOWS = "10.0.17763.0"  # what winget runs on, and what the app was tried on is later (Windows 10 22H2, 11)
RUNTIME = "Microsoft.VCRedist.2015+.x64"

VERSION = """PackageIdentifier: %(package)s
PackageVersion: %(version)s
DefaultLocale: en-US
"""
# Commands: winget makes a second file for a command that is not written as the program is, capitals included. With capitals alone between them the two
# are one file on Windows, which it removes before it copies it (winget-cli, PortableFlow.cpp and PortableInstaller.cpp, 1.30)
INSTALLER = """PackageIdentifier: %(package)s
PackageVersion: %(version)s
Platform:
- Windows.Desktop
MinimumOSVersion: %(windows)s
InstallerType: portable
Commands:
- %(command)s
%(needs)sReleaseDate: %(date)s
Installers:
- Architecture: x64
  InstallerUrl: %(site)s/releases/download/%(tag)s/%(app)s
  InstallerSha256: %(sha256)s
"""
NEEDS = """Dependencies:
  PackageDependencies:
  - PackageIdentifier: %s
"""
LOCALE = """PackageIdentifier: %(package)s
PackageVersion: %(version)s
PackageLocale: en-US
Publisher: %(publisher)s
PublisherUrl: https://github.com/%(owner)s
PublisherSupportUrl: %(site)s/issues
PackageName: Quest1-SteamOS
PackageUrl: https://%(owner)s.github.io/Quest1-SteamOS/
License: MIT
LicenseUrl: %(site)s/blob/%(tag)s/LICENSE
ShortDescription: Installs SteamOS on an Oculus Quest 1 and looks after it
Description: |-
  Installs SteamOS on an Oculus Quest 1 plugged in by USB, then updates it, repairs it and opens its files.
  Installing erases the headset: the app offers a backup first, and can bring Horizon OS back.
  An unofficial project, not affiliated with Meta or Valve.
Tags:
- oculus-quest
- quest-1
- steamos
- steamvr
- vr
ReleaseNotesUrl: %(site)s/releases/tag/%(tag)s
"""


def product_version(exe):
    """The version in the program's own resources, "" without one."""
    m = re.search("ProductVersion".encode("utf-16-le") + rb"(?:\0\0)+((?:[0-9.]\0)+)", exe)
    return m.group(1).decode("utf-16-le") if m else ""


def against(exe, version):
    """What speaks against giving this program to winget."""
    out = []
    if product_version(exe) != version:
        out.append("%s says that it is version %s, not %s" % (APP, product_version(exe) or "?", version))
    # (what it looks for in winget's list: app/src/sys.rs)
    if b"WinGetInstallerType" not in exe:
        out.append("this app replaces itself by the next release, even where winget installed it: winget then finds a modified program, and neither "
                   "updates nor removes it. The first release with an app that knows winget is the first one to submit")
    return out


def manifests(tag, exe, date, package=PACKAGE, publisher=PUBLISHER, repo=REPO):
    """{file name: text} of the package's version that is this program."""
    v = {"package": package, "version": tag.lstrip("v"), "tag": tag, "publisher": publisher, "owner": repo.split("/")[0], "app": APP,
         "site": "https://github.com/" + repo, "windows": WINDOWS, "command": APP[:-len(".exe")], "date": date, "sha256": exe[1].upper(),
         "needs": NEEDS % RUNTIME if b"VCRUNTIME140.dll" in exe[0] else ""}
    out = {}
    for name, kind, text in (("", "version", VERSION), (".installer", "installer", INSTALLER), (".locale.en-US", "defaultLocale", LOCALE)):
        out[package + name + ".yaml"] = ("# yaml-language-server: $schema=https://aka.ms/winget-manifest.%s.%s.schema.json\n\n" % (kind, SCHEMA)
                                         + text % v + "ManifestType: %s\nManifestVersion: %s\n" % (kind, SCHEMA))
    return out


def make(hub, out, tag="", trial=False):
    """The manifests, in the folders they have in winget-pkgs; the last of these."""
    offered = [r["tag"] for r in releases.stable(hub)]
    tag = tag or (offered or [""])[0]
    if tag not in offered:  # (a draft, a withdrawn one, the test version)
        raise Refused("%s is not a release that people are offered" % (tag or "there"))
    with tempfile.TemporaryDirectory() as t:
        hub.download(tag, APP, t)
        path = os.path.join(t, APP)
        with open(path, "rb") as f:
            exe = f.read(), releases.sha256(path)
    asset = hub.asset(tag, APP)
    if asset["digest"] != "sha256:" + exe[1]:
        raise Refused("%s came with another sha256 than GitHub says" % APP)
    why = against(exe[0], tag.lstrip("v"))
    if why and not trial:
        raise Refused("\n".join(why))
    for w in why:
        print("not to submit: " + w, file=sys.stderr)
    folder = os.path.join(out, "manifests", PACKAGE[0].lower(), *PACKAGE.split("."), tag.lstrip("v"))
    os.makedirs(folder, exist_ok=True)
    for name, text in manifests(tag, exe, asset["date"]).items():
        with open(os.path.join(folder, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    return folder


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0], epilog=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out")
    ap.add_argument("--tag", default="")
    ap.add_argument("--try", dest="trial", action="store_true")
    a = ap.parse_args()
    try:
        print(make(releases.GitHub(REPO), a.out, a.tag, a.trial))
    except Refused as e:
        sys.exit("refused: %s" % e)


if __name__ == "__main__":
    main()
