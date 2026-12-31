"""tools/headset-dev/parity.py: a headset against what the repository installs, on a made-up system (docs/updates.md, "Parity")."""
import hashlib
import json
import os
import subprocess
import sys
import time

import pytest

from conftest import ROOT

sys.path.insert(0, os.path.join(ROOT, "tools", "headset-dev"))
import parity  # noqa: E402

UNIT = "[Service]\nExecStart=/usr/local/sbin/tool\n"
SCRIPT = "cat > /etc/systemd/system/a.service <<'EOF'\n" + UNIT + "EOF\n"


def write(root, rel, text, when=None):
    p = os.path.join(root, *rel.split("/"))
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w", newline="\n") as f:
        f.write(text)
    if when:
        os.utime(p, (when, when))
    return p


class Headset:
    """A repository of two files and a root that was installed from it an hour ago."""

    def __init__(self, tmp, manifest=True):
        self.root, self.repo = str(tmp / "root"), str(tmp / "repo")
        write(self.repo, "device/install-image.sh", SCRIPT)
        write(self.repo, "device/packages.txt", "vlc\n")

        def git(*a):
            return subprocess.run(["git", "-C", self.repo, "-c", "user.name=t", "-c", "user.email=t@example.com",
                                   "-c", "core.autocrlf=false", *a], check=True, stdout=subprocess.PIPE).stdout.decode().strip()
        git("init", "-q")
        git("add", "-A")
        git("commit", "-qm", "x")
        self.git, self.commit = git, git("rev-parse", "HEAD")
        self.built = time.time() - 3600
        old = self.built - 100
        write(self.root, "usr/local/sbin/tool", "tool v1\n", old)
        write(self.root, "etc/systemd/system/a.service", UNIT, old)
        write(self.root, "usr/lib/quest1/components.json", json.dumps(
            {"commit": self.commit, "id": "1-x", "built": time.strftime("%Y-%m-%dT%H:%M:%S", time.localtime(self.built))}), old)
        write(self.root, "var/lib/pacman/local/vlc-1/desc", "%NAME%\nvlc\n\n%INSTALLDATE%\n100\n\n")
        write(self.root, "var/lib/pacman/local/vlc-1/files", "%FILES%\nusr/bin/vlc\n\n")
        write(self.root, "usr/bin/vlc", "vlc\n", old)
        created = {"usr/local/sbin/tool": "", "etc/systemd/system/a.service": self.sig("etc/systemd/system/a.service")}
        write(self.root, "usr/lib/quest1/ours.json", json.dumps({"created": created, "modified": {}}), old)
        if manifest:
            write(self.root, "usr/lib/quest1/manifest.json", json.dumps(
                {"commit": self.commit, "files": {r: self.sig(r) for r in created}}), old)

    def sig(self, rel):
        return parity.signature(os.path.join(self.root, *rel.split("/")))

    def compare(self, native=None):
        h = json.loads(json.dumps(parity.collect(self.root)))
        finds, unverified, _ = parity.compare(h, self.repo, "HEAD", native)
        return finds, unverified

    def lines(self, native=None):
        return [k + " | " + l for k, v in self.compare(native)[0].items() for l in v]


def test_an_installed_headset_is_the_same(tmp_path):
    h = Headset(tmp_path)
    assert h.compare() == ({}, [])


@pytest.mark.parametrize("fault,expect", [
    ("a binary replaced by hand", "not the file the install put there | usr/local/sbin/tool"),
    ("a unit removed", "missing (installed by the version, gone or disabled) | etc/systemd/system/a.service"),
    ("a program put there by hand", "installed by nothing (no package, no record of the install) | usr/local/bin/byhand"),
    ("a unit enabled by hand", "installed by nothing (no package, no record of the install) | etc/systemd/system/q1-byhand.service"),
    ("a package's file edited", "changed after the version was built | usr/bin/vlc"),
    ("a drop-in left in /run", "left in /run (no script of ours writes it; gone at the next boot) | run/systemd/system/steam.service.d/zz.conf"),
])
def test_each_fault_is_found(tmp_path, fault, expect):
    h = Headset(tmp_path)
    if fault == "a binary replaced by hand":
        write(h.root, "usr/local/sbin/tool", "tool built on the PC\n")
    elif fault == "a unit removed":
        os.remove(os.path.join(h.root, "etc", "systemd", "system", "a.service"))
    elif fault == "a program put there by hand":
        write(h.root, "usr/local/bin/byhand", "x\n", h.built - 100)  # (copied with its times kept: still found)
    elif fault == "a unit enabled by hand":
        write(h.root, "etc/systemd/system/q1-byhand.service", UNIT)
    elif fault == "a package's file edited":
        write(h.root, "usr/bin/vlc", "patched\n")
    else:
        write(h.root, "run/systemd/system/steam.service.d/zz.conf", "[Service]\n")
    got = h.lines()
    assert any(l.startswith(expect) for l in got), got


def test_without_a_manifest_an_unknown_file_is_said_to_be_unverified(tmp_path):
    h = Headset(tmp_path, manifest=False)
    finds, unverified = h.compare()
    assert not finds and unverified == ["usr/local/sbin/tool"]
    # the native archive verifies it, and catches it when it is not the one
    assert h.compare({"usr/local/sbin/tool": hashlib.sha256(b"tool v1\n").hexdigest()}) == ({}, [])
    assert "differs from the native archive" in " ".join(h.lines({"usr/local/sbin/tool": "0" * 64}))


def test_a_newer_repository_is_said(tmp_path):
    h = Headset(tmp_path)
    write(h.repo, "src/tool/tool.c", "int main(){}\n")
    write(h.repo, "device/install-image.sh", SCRIPT + "echo\n")
    h.git("add", "-A")
    h.git("commit", "-qm", "y")
    got = " ".join(h.lines())
    assert "behind HEAD" in got and "need an update (device/install-image.sh)" in got


def test_the_users_choices_are_allowed_and_private_names_never_listed(tmp_path):
    h = Headset(tmp_path)
    write(h.root, "etc/localtime", "x\n")
    write(h.root, "etc/NetworkManager/system-connections/q1-a-network.nmconnection", "secret\n")
    state = parity.collect(h.root)
    assert not any("system-connections" in p for p in state["found"])
    assert h.compare()[0] == {}


def test_heredocs_are_the_files_a_script_writes():
    assert parity.heredocs(SCRIPT) == [UNIT.encode()]


def test_the_report_exits_as_it_says(capsys):
    assert parity.report({}, [], 0) == 0
    assert parity.report({"k": ["a/b"]}, [], 0) == 1
    assert parity.report({}, ["a"], 0) == 2
    lines = ["opt/a/b/c/d/%d: why" % i for i in range(20)]
    assert parity.folded(lines) == ["opt/a/b/c/d/ (20 files): why"]
    capsys.readouterr()


def test_what_newer_installs_leave_out_of_the_frame_is_not_missing(root):
    """A headset first installed before 2026-12-26 has them in its list of the Frame's files, and no longer on its disk (2026-12-30)."""
    sys.path.insert(0, os.path.join(str(root), "installer"))
    import parts
    for p in ("etc/skel/Desktop/Return.desktop", "etc/xdg/plasma-workspace/env/set-return-icon.sh"):
        assert p.startswith(parts.Context.KDE_SKIP)
        assert parity.allowed(p)
    assert not parity.allowed("etc/xdg/plasma-workspace/env/other.sh")
