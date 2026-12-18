"""Charger mode (initrd/init, tools/build-boot.sh): plugged in while off, the bootloader starts the boot image with
androidboot.mode=charger, and the initramfs must run our own charger instead of booting SteamOS (issue #29).

What runs off the headset: the detection of the mode on the kernel command line, that charger mode runs only
q1charger (Meta's charger was removed 2026-12-18: its HIDL calls failed at every poll and its battery screen
never drew), and the rules the charger path must keep (nothing mounted, /persist never touched). The charger
itself is checked on the headset (docs/rootfs-build.md, "Charger mode")."""
import os
import re
import shutil
import subprocess

import pytest

from conftest import ROOT

INIT = os.path.join(ROOT, "initrd", "init")
BUILD = os.path.join(ROOT, "tools", "build-boot.sh")


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def shell(name):
    exe = shutil.which(name)
    if not exe:
        pytest.skip("no %s on this machine" % name)
    return exe


def detect(mode, cmdline):
    """Run init's charger test with MODE and a command line; True when it would enter charger mode."""
    text = read(INIT)
    m = re.search(r'\nif \[ "\$MODE" = holo \]; then\n\tcase " \$\(cat /proc/cmdline\) " in\n.*?\nfi\n', text, re.S)
    assert m, "the charger test is gone from initrd/init"
    block = m.group(0).replace("$(cat /proc/cmdline)", "$TEST_CMDLINE").replace("charger_mode ;;", "echo CHARGER ;;")
    env = dict(os.environ, MODE=mode, TEST_CMDLINE=cmdline)
    out = subprocess.run([shell("sh"), "-c", block], capture_output=True, text=True, env=env, check=True).stdout
    return "CHARGER" in out


@pytest.mark.parametrize("mode,cmdline,want", [
    ("holo", "console=ttyMSM0 androidboot.mode=charger kpti=0", True),
    ("holo", "kpti=0 androidboot.mode=charger", True),                  # last on the line
    ("holo", "androidboot.mode=charger", True),                         # alone
    ("holo", "kpti=0 androidboot.mode=normal", False),
    ("holo", "kpti=0 androidboot.mode=chargerx", False),                # only the exact word
    ("holo", "kpti=0 xandroidboot.mode=charger", False),
    ("holo", "kpti=0", False),
    ("shell", "kpti=0 androidboot.mode=charger", False),                # the development shell stays a shell
])
def test_init_detects_charger_mode(mode, cmdline, want):
    assert detect(mode, cmdline) is want


def function_body(text, name):
    m = re.search(r"\n%s\(\) \{\n(.*?)\n\}\n" % name, text, re.S)
    assert m, name
    return m.group(1)


def test_charger_path_never_writes_nor_boots():
    text = read(INIT)
    body = function_body(text, "charger_mode")
    code = "\n".join(l for l in body.split("\n") if not l.lstrip().startswith("#"))
    assert "switch_root" not in code
    assert "mount" not in code                        # nothing is mounted at all now (Meta's tree is gone)
    assert "/persist" not in body
    # the test comes before the root is switched to, so a charger boot never starts SteamOS
    assert text.index('*" androidboot.mode=charger "*)') < text.index("exec switch_root")


def test_charger_mode_runs_only_our_charger():
    """Meta's charging system is gone (2026-12-18): charger mode runs only q1charger, the image build no
    longer bundles the property area Meta's charger needed, and init no longer carries Meta's setup code."""
    text = read(INIT)
    body = function_body(text, "charger_mode")
    code = "\n".join(l for l in body.split("\n") if not l.lstrip().startswith("#"))
    for gone in ("charger_meta_env", "/system/bin/charger", "hwservicemanager", "/android", "/res", "/apex"):
        assert gone not in code, "Meta's charger is still in charger_mode: %s" % gone
    assert "charger_meta_env" not in text, "charger_meta_env is still defined in initrd/init"
    # q1charger still runs, restarted if it ever dies
    assert re.search(r"while :; do /bin/q1charger; .*sleep 1; done", code), "the q1charger loop is gone"
    build = read(BUILD)
    assert "charger-properties" not in build, "the property area is still built for Meta's charger"
    assert "mkproparea" not in build, "the boot image still runs mkproparea.py"
