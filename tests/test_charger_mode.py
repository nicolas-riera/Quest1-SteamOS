"""Charger mode (initrd/init, tools/build-boot.sh): plugged in while off, the bootloader starts the boot image with
androidboot.mode=charger, and the initramfs must run a charger instead of booting SteamOS (issue #29).

What runs off the headset: the detection of the mode on the kernel command line, the property area the image build
writes for Meta's charger, and the rules the charger path must keep (nothing mounted writable, /persist never
touched). The charger itself is checked on the headset (docs/rootfs-build.md, "Charger mode")."""
import os
import re
import shutil
import subprocess
import sys

import pytest

from conftest import ROOT

INIT = os.path.join(ROOT, "initrd", "init")
BUILD = os.path.join(ROOT, "tools", "build-boot.sh")
MKPROP = os.path.join(ROOT, "tools", "mkproparea.py")

PROPS = {
    "ro.hardware": "monterey",
    "ro.boot.hardware": "monterey",
    "ro.board.platform": "msm8998",
    "hwservicemanager.ready": "true",
    "ro.minui.default_rotation": "ROTATION_DOWN",
    "ro.minui.pixel_format": "RGBX_8888",
}


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def shell(name):
    exe = shutil.which(name)
    if not exe:
        pytest.skip("no %s on this machine" % name)
    return exe


def proparea_command():
    """The mkproparea.py command of build-boot.sh's image step, continuation lines joined."""
    lines = read(BUILD).split("\n")
    start = next(i for i, l in enumerate(lines) if "mkproparea.py" in l and "charger-properties" in l)
    cmd = [lines[start]]
    while cmd[-1].rstrip().endswith("\\"):
        start += 1
        cmd.append(lines[start])
    return "\n".join(cmd)


def proparea_args():
    """The arguments that command really passes, as bash splits them."""
    script = 'python3() { printf "%%s\\n" "$@"; }\nP=REPO\n%s\n' % proparea_command()
    out = subprocess.run([shell("bash"), "-c", script], capture_output=True, text=True, check=True).stdout
    return out.split("\n")[:-1]


def test_build_passes_the_properties_as_pairs():
    args = proparea_args()
    assert args[:2] == ["REPO/tools/mkproparea.py", "charger-properties"]
    rest = args[2:]
    # every value comes as "-s key=value": a broken line continuation adds stray words ("n" from a literal \n)
    assert rest[0::2] == ["-s"] * (len(rest) // 2) and len(rest) % 2 == 0, rest
    assert dict(a.split("=", 1) for a in rest[1::2]) == PROPS


def test_property_area_holds_the_values(tmp_path):
    out = tmp_path / "charger-properties"
    args = [a for k, v in PROPS.items() for a in ("-s", "%s=%s" % (k, v))]
    subprocess.run([sys.executable, MKPROP, str(out)] + args, check=True)
    data = out.read_bytes()
    assert len(data) == 128 * 1024
    for k, v in PROPS.items():
        assert k.encode() in data and v.encode() in data, k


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
    body = function_body(text, "charger_mode") + function_body(text, "charger_meta_env")
    code = "\n".join(l for l in body.split("\n") if not l.lstrip().startswith("#"))
    assert "switch_root" not in code
    assert "/persist" not in body
    for line in body.split("\n"):
        if re.search(r"\bmount\b.*-t ext4", line):
            assert re.search(r"-o ro\b", line), line
    # the test comes before the root is switched to, so a charger boot never starts SteamOS
    assert text.index('*" androidboot.mode=charger "*)') < text.index("exec switch_root")
