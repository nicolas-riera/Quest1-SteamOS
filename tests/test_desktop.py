"""The desktop's setup: characters typed whatever the layout (issue #199), the system's languages (#195), no "Return to Gaming
Mode" (#200), System Monitor (#202)."""
import importlib.util
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent


def load(rel, name):
    sys.path.insert(0, str((ROOT / rel).parent))
    try:
        spec = importlib.util.spec_from_file_location(name, ROOT / rel)
        m = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(m)
        return m
    finally:
        sys.path.pop(0)


def test_spare_keys_hold_what_the_layouts_lack():
    m = load("device/quest1-xkb.py", "quest1_xkb")
    chars = m.characters()
    assert len(chars) == len(set(chars))
    for text in ("azertyAZERTY0123456789", "éèàçùêëîïôûüÿœæ€", "äöüßẞ".replace("ẞ", ""), "ñ¿¡", "ąćęłńśźż", "čďěňřšťůž", "ğışİ", "șțăâî", "đơưạếộ",
                 "абвгдеёжзэюяіїєґ", "αβγδεζωάέήίόύώ", "ابتثجحخ", "กขฃคฅ", "あいうアイウー", " !\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~", "«»“”‘’–—…"):
        for c in text:
            assert ord(c) in chars, c


def test_spare_keys_are_no_real_ones():
    m = load("device/quest1-xkb.py", "quest1_xkb")
    f = m.files()
    codes = [int(x) for x in re.findall(r"<Q\d+> = (\d+);", f["keycodes/quest1"])]
    assert min(codes) > 255 and max(codes) <= 775 and len(codes) == len(set(codes))
    names = re.findall(r"key (<Q\d+>)", f["symbols/quest1"])
    assert names == re.findall(r"(<Q\d+>) =", f["keycodes/quest1"])
    assert f["rules/evdev"].rstrip().endswith("! include %S/evdev")
    for rel in ("keycodes", "symbols"):
        assert "! option = %s\n  quest1:spare = +quest1(spare)" % rel in f["rules/evdev"]


@pytest.mark.skipif(not shutil.which("xkbcli"), reason="no xkbcli")
@pytest.mark.parametrize("layout", ["us", "fr", "de", "ru"])
def test_the_keymap_compiles(tmp_path, layout):
    subprocess.run([sys.executable, str(ROOT / "device/quest1-xkb.py"), str(tmp_path)], check=True)
    r = subprocess.run(["xkbcli", "compile-keymap", "--rules", "evdev", "--layout", layout, "--options", "quest1:spare"],
                       env={**os.environ, "XKB_CONFIG_EXTRA_PATH": str(tmp_path)}, capture_output=True, text=True)
    assert r.returncode == 0 and "<Q000>" in r.stdout, r.stderr


def test_kwin_requests_are_at_their_place():
    """Their number is their place in KDE's fake-input.xml, version 6."""
    s = (ROOT / "src/q1desktop/kwin_keys.h").read_text(encoding="utf-8")
    table = s[s.index("kwin_fake_input_requests[] = {"):s.index("static const wl_interface")]
    names = re.findall(r'\{"(\w+)", "', table)
    assert names == ["authenticate", "pointer_motion", "button", "axis", "touch_down", "touch_motion", "touch_up", "touch_cancel",
                     "touch_frame", "pointer_motion_absolute", "keyboard_key", "destroy", "keyboard_keysym"]
    assert int(re.search(r"KWIN_FAKE_INPUT_KEYBOARD_KEYSYM = (\d+)", s).group(1)) == names.index("keyboard_keysym")
    assert '"org_kde_kwin_fake_input", 6, %d,' % len(names) in s


def test_kwin_lets_q1desktop_type():
    s = (ROOT / "device/holo-desktop.sh").read_text(encoding="utf-8")
    assert "Exec=/usr/local/bin/q1desktop\n" in s and "X-KDE-Wayland-Interfaces=org_kde_kwin_fake_input\n" in s
    assert "Q1D_WAYLAND=" in (ROOT / "device/steamos-nested-desktop").read_text(encoding="utf-8")


def test_no_return_to_gaming_mode():
    m = load("installer/parts.py", "parts")
    skip = next(c.KDE_SKIP for c in vars(m).values() if hasattr(c, "KDE_SKIP"))
    for f in ("etc/skel/Desktop/Return.desktop", "etc/xdg/plasma-workspace/env/set-return-icon.sh"):
        assert f.startswith(skip)
    assert not "etc/xdg/plasma-workspace/env/plasma-sync-steam-language.sh".startswith(skip)


def test_system_monitor_is_installed():
    words = [w for line in (ROOT / "device/packages.txt").read_text(encoding="utf-8").splitlines() if not line.startswith("#")
             for w in line.split()]
    assert "plasma-systemmonitor" in words


@pytest.mark.skipif(os.name == "nt" or sys.platform == "darwin", reason="GNU userland")
def test_locales_are_made_once(tmp_path):
    """holo-locale.sh with a localedef that only notes what it is asked."""
    fake, root = tmp_path / "bin", tmp_path / "root"
    fake.mkdir()
    (fake / "localedef").write_bytes(rb"""#!/bin/sh
R=; for a; do case $a in --prefix=*) R=${a#--prefix=};; esac; done
A=$R/usr/lib/locale/archive
case "$*" in
*--list-archive*) cat "$A" 2>/dev/null ;;
*--no-archive*) for a; do l=$a; done; mkdir -p "$l"; echo x > "$l/LC_CTYPE"; echo "made $l" >> "$R$LOG" ;;
*--add-to-archive*) for a; do l=$a; done; basename "$l" | sed 's/UTF-8/utf8/' >> "$A" ;;
esac
""")
    (fake / "localedef").chmod(0o755)
    log = tmp_path / "log"
    env = {**os.environ, "PATH": "%s:%s" % (fake, os.environ["PATH"]), "Q1_LOCALE_ROOT": str(root), "LOG": str(log)}
    run = lambda: subprocess.run(["sh", str(ROOT / "device/holo-locale.sh"), "install"], env=env, capture_output=True, text=True)
    r = run()
    assert r.returncode == 0, r.stderr
    have = (root / "usr/lib/locale/archive").read_text().split()
    gen = (root / "etc/locale.gen").read_text().splitlines()
    assert "en_US.utf8" in have and "fr_FR.utf8" in have and len(have) == len(gen) == len(log.read_text().splitlines())
    r = run()  # nothing left to make
    assert r.returncode == 0 and len(log.read_text().splitlines()) == len(gen)
