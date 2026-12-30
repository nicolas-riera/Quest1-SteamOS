"""tools/ci/winget.py: the package for Windows' winget holds what the release's own file says, and no app that would spoil it is offered."""
import hashlib
import os
import re
import sys

import pytest

from conftest import ROOT

sys.path.insert(0, os.path.join(ROOT, "tools", "ci"))
import releases  # noqa: E402
import winget  # noqa: E402
from releases import Refused  # noqa: E402


def exe(version="0.1.2", *more):
    return b"MZ" + "ProductVersion\0\0".encode("utf-16-le") + (version + "\0").encode("utf-16-le") + b"..".join((b"", *more))


KNOWS = b"WinGetInstallerType"


class Hub:
    """Two releases, a withdrawn one and a draft. lies: GitHub's digest is another file's."""

    def __init__(self, program=exe("0.1.2", KNOWS), lies=False):
        self.program, self.lies = program, lies

    def releases(self):
        return [dict(tag=t, prerelease=p, draft=d, title=t) for t, p, d in
                (("v0.1.3", True, False), ("v0.1.2", False, False), ("v0.1.10", False, True), ("v0.1.1", False, False), ("test", True, False))]

    def download(self, tag, name, folder):
        with open(os.path.join(folder, name), "wb") as f:
            f.write(self.program)

    def asset(self, tag, name):
        return {"digest": "sha256:" + ("0" * 64 if self.lies else hashlib.sha256(self.program).hexdigest()), "date": "2026-12-31"}


def read(folder):
    return {n: open(os.path.join(folder, n), encoding="utf-8").read() for n in os.listdir(folder)}


def values(text, key):
    return re.findall(r"^[- ]*%s: (.+)$" % key, text, re.M)


def test_the_last_release_in_three_files_where_winget_pkgs_has_them(tmp_path):
    folder = winget.make(Hub(), str(tmp_path))
    id_ = winget.PACKAGE
    assert os.path.relpath(folder, str(tmp_path)).replace(os.sep, "/") == "manifests/%s/%s/0.1.2" % (id_[0].lower(), id_.replace(".", "/"))
    files = read(folder)
    assert set(files) == {id_ + ".yaml", id_ + ".installer.yaml", id_ + ".locale.en-US.yaml"}
    for t in files.values():
        kind, = values(t, "ManifestType")
        assert t.startswith("# yaml-language-server: $schema=https://aka.ms/winget-manifest.%s.%s.schema.json\n" % (kind, *values(t, "ManifestVersion")))
        assert (values(t, "PackageIdentifier"), values(t, "PackageVersion")) == ([id_], ["0.1.2"]) and "%" not in t
    t = files[id_ + ".installer.yaml"]
    assert values(t, "InstallerSha256") == [hashlib.sha256(Hub().program).hexdigest().upper()]
    assert values(t, "InstallerUrl") == ["https://github.com/nicolas-riera/Quest1-SteamOS/releases/download/v0.1.2/Quest1-SteamOS.exe"]
    assert values(t, "ReleaseDate") == ["2026-12-31"] and "Dependencies" not in t


def test_the_file_and_the_command_are_what_a_release_has(tmp_path):
    t = read(winget.make(Hub(), str(tmp_path)))[winget.PACKAGE + ".installer.yaml"]
    assert winget.APP in releases.APPS
    # capitals alone between the two: winget removes the program as it installs it
    assert re.search(r"^Commands:\n- (.+)$", t, re.M).group(1) + ".exe" == winget.APP


def test_an_app_that_replaces_itself_is_not_for_winget(tmp_path):
    hub = Hub(exe("0.1.2"))
    with pytest.raises(Refused, match="replaces itself"):
        winget.make(hub, str(tmp_path))
    assert not os.listdir(tmp_path)
    assert os.listdir(winget.make(hub, str(tmp_path), trial=True))


def test_the_program_says_its_version_and_what_it_needs(tmp_path):
    with pytest.raises(Refused, match="says that it is version 0.1.1, not 0.1.2"):
        winget.make(Hub(exe("0.1.1", KNOWS)), str(tmp_path))
    t = read(winget.make(Hub(exe("0.1.2", KNOWS, b"VCRUNTIME140.dll")), str(tmp_path)))[winget.PACKAGE + ".installer.yaml"]
    assert values(t, "PackageIdentifier") == [winget.PACKAGE, winget.RUNTIME]


def test_only_a_release_that_people_are_offered(tmp_path):
    for tag in ("v0.1.3", "v0.1.10", "test", "v9.9.9"):
        with pytest.raises(Refused, match="not a release"):
            winget.make(Hub(), str(tmp_path), tag)
    with pytest.raises(Refused, match="another sha256"):
        winget.make(Hub(lies=True), str(tmp_path))


def test_the_app_looks_for_what_is_asked_here():
    with open(os.path.join(ROOT, "app", "src", "sys.rs"), encoding="utf-8") as f:
        assert '"%s"' % KNOWS.decode() in f.read()
