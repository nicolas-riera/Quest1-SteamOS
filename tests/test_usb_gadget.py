"""The headset's USB network as Windows 10 needs it (issue #165): both boot images say "WINNCM" in Microsoft's descriptors, with a
kernel that can (kernel/ncm-os-desc.patch), and go on as before without."""
import os
import re
import shutil
import subprocess

import pytest

from conftest import ROOT

INITS = ("initrd/init", "installer/micro-init")


def block(name):
    text = open("%s/%s" % (ROOT, name), encoding="utf-8").read()
    m = re.search(r"^if \[ -e functions/ncm\.usb0/os_desc \]; then\n.*?^fi\n", text, re.S | re.M)
    assert m and text.index(m.group(0)) < text.index("> UDC"), name  # before the gadget is given to the controller
    return m.group(0)


def test_both_images_do_the_same():
    assert block(INITS[0]) == block(INITS[1])
    build = open("%s/tools/build-boot.sh" % ROOT, encoding="utf-8").read()
    assert "ncm-os-desc.patch" in build and "ncm-mac-case.patch" in build


@pytest.mark.skipif(os.name == "nt" or not shutil.which("sh"), reason="needs a POSIX sh and links")
@pytest.mark.parametrize("patched", [True, False])
def test_what_it_sets(tmp_path, patched):
    (tmp_path / "configs/c.1").mkdir(parents=True)
    (tmp_path / "functions/ncm.usb0").mkdir(parents=True)
    if patched:
        (tmp_path / "functions/ncm.usb0/os_desc/interface.ncm").mkdir(parents=True)
        (tmp_path / "os_desc").mkdir()
    r = subprocess.run(["sh", "-ec", block(INITS[0])], cwd=str(tmp_path), capture_output=True, text=True)
    assert r.returncode == 0 and not r.stderr, r.stderr
    said = tmp_path / "functions/ncm.usb0/os_desc/interface.ncm/compatible_id"
    assert said.exists() == patched == (tmp_path / "bcdDevice").exists()
    if patched:
        assert said.read_text() == "WINNCM\n" and (tmp_path / "os_desc/use").read_text() == "1\n"
        assert (tmp_path / "os_desc/qw_sign").read_text() == "MSFT100\n" and (tmp_path / "os_desc/c.1").exists() | (tmp_path / "os_desc/c.1").is_symlink()
