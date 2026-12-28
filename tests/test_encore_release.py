"""Encore's way to a headset: built on GitHub, in the archive of our binaries, installed by an installation and an update (docs/quest-games.md,
"Building"). Until 2026-12-25 it was only on the headsets where somebody had copied it."""
import os
import re
import subprocess

import pytest

from conftest import ROOT

yaml = pytest.importorskip("yaml")


@pytest.fixture
def jobs(root):
    with open(root + "/.github/workflows/prebuilt.yml", encoding="utf-8") as f:
        return yaml.safe_load(f)["jobs"]


def read(root, path):
    with open(root + "/" + path, encoding="utf-8") as f:
        return f.read()


def test_the_archive_is_built_with_the_engine(jobs, root):
    assert "encore" in jobs["native"]["needs"]
    build = [s["run"] for s in jobs["native"]["steps"] if s.get("name") == "Build"][0]
    assert "ENCORE=/encore" in build and "encore/encore-engine" in build
    native = read(root, "tools/build-native.sh")
    for b in ("encore-engine", "encore-cli", "encore-app"):
        assert "usr/local/lib/encore" in native and b in native


def test_a_failed_engine_publishes_nothing(jobs):
    # native is then skipped, which for the publishing job reads as "nothing changed": the old binaries under the new commit
    assert "encore" in jobs["publish"]["needs"]
    assert "needs.encore.result" in jobs["publish"]["if"]


def test_the_engine_is_kept_until_its_sources_change(jobs):
    key = [s["with"]["key"] for s in jobs["encore"]["steps"] if s.get("id") == "cache"][0]
    assert "src/questgames/**" in key and "tools/build-encore.sh" in key


def test_an_installation_has_it(root):
    assert re.search(r"^if \[ -x /usr/local/lib/encore/encore-engine \]; then sh holo-encore\.sh install; fi$",
                     read(root, "device/install-image.sh"), re.M)
    assert '"usr/local/lib/encore/encore-engine", "exec"' in read(root, "tools/ci/image_tests.py")


@pytest.mark.skipif(subprocess.run(["bash", "-c", "exit 0"], capture_output=True).returncode != 0, reason="no bash")
def test_the_script_says_how(root):
    r = subprocess.run(["bash", "tools/build-encore.sh"], cwd=root, capture_output=True, text=True)
    assert r.returncode == 2 and "deps | build OUT" in r.stderr


def test_a_download_of_a_build_insists():
    """prebuilt failed on eb4b1f49 (2026-12-28): curl gives up at once when a server does not answer, unless told that every error is worth another try."""
    for name in ("tools/build-encore.sh", "tools/build-boot.sh", "tools/build-native.sh", "src/questgames/build.sh", ".github/workflows/prebuilt.yml"):
        text = open(os.path.join(ROOT, name), encoding="utf-8").read()
        calls = [ln for ln in text.splitlines() if re.search(r"\bcurl -\S*L", ln) and not ln.lstrip().startswith("#")]
        assert calls and all("--retry-all-errors" in ln for ln in calls), (name, calls)
