"""tools/pack-local.py: a version out of the working copy, as it is, with what was not built here taken from what is published."""
import importlib.util
import json
import os
import subprocess
import zipfile

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
spec = importlib.util.spec_from_file_location("pack_local", os.path.join(ROOT, "tools", "pack-local.py"))
pl = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pl)
BINARIES = pl.releases.BINARIES


@pytest.fixture
def repo(tmp_path):
    r = tmp_path / "repo"
    (r / "device").mkdir(parents=True)

    def git(*a):
        return subprocess.run(["git", "-C", str(r), "-c", "user.name=t", "-c", "user.email=t@example.com", "-c", "core.autocrlf=false", *a],
                              stdout=subprocess.PIPE, check=True).stdout.decode().strip()
    git("init", "-q")
    (r / ".gitattributes").write_bytes(b"* text=auto eol=lf\n")  # as the repository's own
    (r / "device" / "a.sh").write_bytes(b"one\n")
    git("add", ".")
    git("commit", "-q", "-m", "first")
    git("config", "user.name", "t")
    git("config", "user.email", "t@example.com")
    return r, git, tmp_path


def packed(out):
    man = json.loads((out / "manifest.json").read_text())
    with zipfile.ZipFile(out / "tree.zip") as z:
        return man, z.read("repo/device/a.sh")


def test_the_changes_that_are_not_committed_are_in_it_and_nothing_moves(repo):
    r, git, tmp = repo
    files, out = tmp / "files", tmp / "out"
    files.mkdir()
    for n in BINARIES:
        (files / n).write_bytes(n.encode())
    none = lambda *a: pytest.fail("everything was built here")
    commit, changed, have, lacks, _ = pl.pack(str(files), str(out), str(r), none)
    assert not changed and commit == git("rev-parse", "HEAD") and list(have) == list(BINARIES) and not lacks
    assert packed(out)[1] == b"one\n"

    (r / "device" / "a.sh").write_bytes(b"two\n")
    before = git("status", "--porcelain"), git("rev-parse", "HEAD")
    commit, changed, *_ = pl.pack(str(files), str(out), str(r), none)
    man, text = packed(out)
    assert changed and commit != before[1] and man["commit"] == commit and text == b"two\n"
    assert (git("status", "--porcelain"), git("rev-parse", "HEAD")) == before and git("stash", "list") == ""
    assert sorted(os.listdir(tmp)) == ["files", "out", "repo"]


def test_what_was_not_built_here_is_fetched(repo):
    r, _, tmp = repo
    files, out = tmp / "files", tmp / "out"
    files.mkdir()
    (files / BINARIES[0]).write_bytes(b"mine")

    def fetch(names, folder):
        for n in names:
            with open(os.path.join(folder, n), "wb") as f:
                f.write(b"theirs")
        return "the test version"
    _, _, have, lacks, origin = pl.pack(str(files), str(out), str(r), fetch)
    assert have == [BINARIES[0]] and lacks == list(BINARIES[1:]) and origin == "the test version"
    assert (out / BINARIES[0]).read_bytes() == b"mine" and (out / BINARIES[1]).read_bytes() == b"theirs"
    pl.releases.check(str(out))
