"""device/q1-steam-update.sh: when steam-q1 lets Steam install the client update it downloaded (issue #108)."""
import os
import shutil
import subprocess

import pytest

from conftest import ROOT

SCRIPT = os.path.join(ROOT, "device", "q1-steam-update.sh")
BRANCH = "linux_arm64_beta_0123"
NAME = "steam_client_%s_linuxarm64" % BRANCH
TWO = [("ui_all", "ui_all.zip.aa", 30, "ui_all.zip.vz.bb_10"), ("strings_all", "strings_all.zip.cc", 7, None)]

pytestmark = pytest.mark.skipif(os.name == "nt" or not all(map(shutil.which, ("sh", "awk", "stat"))),
                                reason="needs a POSIX system with sh, awk and GNU stat")


def manifest(version, packages=TWO):
    out = ['"linuxarm64"', "{", '\t"version"\t\t"%d"' % version]
    for name, file, size, zipvz in packages:
        out += ['\t"%s"' % name, "\t{", '\t\t"file"\t\t"%s"' % file, '\t\t"size"\t\t"%d"' % size, '\t\t"sha2"\t\t"00"']
        if zipvz:
            out += ['\t\t"zipvz"\t\t"%s"' % zipvz, '\t\t"sha2vz"\t\t"00"']
        out.append("\t}")
    return "\n".join(out + ["}", '"kvsignatures"', "{", '\t"linuxarm64"\t\t"9faa"', "}", ""])


@pytest.fixture
def package(tmp_path):
    (tmp_path / "beta").write_text(BRANCH)  # as Steam leaves it: no end of line
    (tmp_path / (NAME + ".manifest")).write_text(manifest(100))
    (tmp_path / NAME).write_text(manifest(200))
    (tmp_path / "ui_all.zip.vz.bb_10").write_bytes(b"x" * 10)
    (tmp_path / "strings_all.zip.cc").write_bytes(b"x" * 7)
    return tmp_path


def ready(path):
    r = subprocess.run(["sh", SCRIPT, str(path)], capture_output=True, text=True, timeout=20)
    assert r.returncode in (0, 1) and r.stderr == ""
    return r.stdout.strip() if r.returncode == 0 else None


def test_downloaded_update(package):
    assert ready(package) == "200"


def test_no_update(package):
    (package / NAME).write_text(manifest(100))
    assert ready(package) is None


def test_download_not_finished(package):
    (package / "ui_all.zip.vz.bb_10").write_bytes(b"x" * 9)
    assert ready(package) is None
    (package / "ui_all.zip.vz.bb_10").unlink()
    assert ready(package) is None


def test_fresh_install(package):
    """Nothing but the branch: the flag must stay, or the first boot needs the network."""
    for f in list(package.iterdir()):
        if f.name != "beta":
            f.unlink()
    assert ready(package) is None


def test_first_update_of_a_fresh_install(package):
    (package / (NAME + ".manifest")).unlink()
    assert ready(package) == "200"


def test_broken_manifest(package):
    (package / NAME).write_text("<html>captive portal</html>")
    assert ready(package) is None
    assert ready(package / "nowhere") is None
