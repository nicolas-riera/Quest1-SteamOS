"""Charger mode (initrd/init, tools/build-boot.sh): plugged in while off, the bootloader starts the boot image with
androidboot.mode=charger, and the initramfs must run our own charger instead of booting SteamOS (issue #29).

What runs off the headset: the detection of the mode on the kernel command line, that charger mode runs only
q1charger (Meta's charger was removed 2026-12-18: its HIDL calls failed at every poll and its battery screen
never drew), and the rules the charger path must keep (nothing mounted, /persist never touched). The charger
itself is checked on the headset (docs/rootfs-build.md, "Charger mode"). The poweroff tests use fake
power supplies, input devices and a framebuffer, with no access to the host's reboot syscall."""
import os
import re
import shutil
import struct
import subprocess
import sys
import time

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
    # userdata is only read, for the picture's font, its journal left alone, and let go before the charger runs
    assert [l.strip() for l in code.split("\n") if "mount" in l] == [
        "if mount -t ext4 -o ro,noload $UD /data 2>/dev/null; then", "umount /data"]
    assert code.index("umount /data") < code.index("/bin/q1charger")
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


def test_poweroff_unit_only_stages_on_poweroff():
    setup = read(os.path.join(ROOT, "device", "holo-battery.sh"))
    unit = setup.split("quest1-charge-poweroff.service <<'EOF'\n", 1)[1].split("\nEOF", 1)[0]
    assert "DefaultDependencies=no" in unit
    assert "RefuseManualStart=yes" in unit
    assert "After=shutdown.target umount.target final.target" in unit
    assert "Before=systemd-poweroff.service" in unit
    assert re.findall(r"^WantedBy=(.+)$", unit, re.M) == ["systemd-poweroff.service"]
    assert "systemctl enable quest1-charge-poweroff.service" in setup
    build = read(os.path.join(ROOT, "tools", "build-native.sh"))
    assert re.search(r"^cc .* -static .*sbin/q1charger.*initrd/q1charger.c", build, re.M)


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="Linux charger uses Linux headers")
def test_check_power_sources_and_key(tmp_path, build_native):
    # A PC on USB can have pc_port online with both usb and dc offline.
    source = read(os.path.join(ROOT, "initrd", "q1charger.c"))
    source = source.replace('"/sys/class/power_supply"', '"supplies"')
    source = source.replace('"/dev/input/event%d"', '"event%d"')
    source = source.replace("ioctl(fd, EVIOCGBIT(EV_KEY, sizeof bits), bits)",
                            "read(fd, bits, sizeof bits)")
    # Never open a real panel, change an LED or reboot the host, even with a regression.
    source = source.replace('"/dev/', '"fake/').replace('"/sys/', '"fake/')
    start, end = source.index("static void sys_reboot"), source.index("int main(")
    source = source[:start] + "static void sys_reboot(int cmd) { exit(99); }\n" + source[end:]
    binary = build_native(source, lang="c", flags=("-lm",))
    for supply in ("usb", "dc", "pc_port", "battery"):
        path = tmp_path / "supplies" / supply
        path.mkdir(parents=True)
        (path / "online").write_text("1" if supply == "battery" else "0")

    def check():
        return subprocess.run([binary, "--check"], cwd=tmp_path, timeout=2).returncode

    assert check() == 1
    # Plugged is enough: no input device or KEY_POWER needed (2026-12-18). A missing key must not
    # fall back to hardware poweroff (firmware then boots Meta's stuck charger screen).
    (tmp_path / "supplies/pc_port/online").write_text("1\n")
    assert check() == 0
    (tmp_path / "event0").write_bytes(bytes(96))
    assert check() == 0  # no KEY_POWER
    (tmp_path / "event1").write_bytes(bytes([255]) * 96)
    assert check() == 0
    (tmp_path / "supplies/pc_port/online").write_text("0")
    assert check() == 1
    (tmp_path / "supplies/usb/online").write_text("1")
    assert check() == 0


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="uses GNU mv and symlinks")
def test_stage_in_ram_only_when_ready(tmp_path):
    script = read(os.path.join(ROOT, "device", "q1-charge-poweroff.sh"))
    source = tmp_path / "stage"
    # Keep the directories inside the staged $dir/run tree intact.
    script = re.sub(r"(?<!\$dir)/run/", "./", script)
    source.write_text(script.replace("/usr/local/sbin/q1charger", "./charger"), encoding="utf-8")
    bb = tmp_path / "holo-init/busybox"
    bb.parent.mkdir()
    bb.write_text("busybox")
    bb.chmod(0o755)
    charger = tmp_path / "charger"
    target = tmp_path / "initramfs"

    def stage():
        subprocess.run([shell("sh"), str(source), "stage"], cwd=tmp_path, check=True, timeout=3)

    stage()
    assert not target.exists()
    charger.write_text('#!/bin/sh\n[ "$1" = --check ] && [ -f "$0.ready" ]\n')
    charger.chmod(0o755)
    stage()
    assert not target.exists()
    (tmp_path / "charger.ready").touch()
    target.mkdir()
    stage()
    assert not list(target.iterdir())  # leave an existing exitrd alone
    target.rmdir()
    stage()
    assert (target / "shutdown").read_bytes() == source.read_bytes()
    assert os.access(target / "shutdown", os.X_OK)
    for d in ("dev", "sys", "proc", "run/credentials", "run/host", "oldroot"):
        assert (target / d).is_dir()
    assert (target / "bin/sh").read_bytes() == bb.read_bytes()
    assert (target / "bin/q1charger").read_bytes() == charger.read_bytes()


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="Linux framebuffer ioctls")
def test_handoff_only_blanks_panel(build_native):
    source = read(os.path.join(ROOT, "initrd", "q1charger.c"))
    panel = source[source.index("static int panels_off"):source.index("// --- the picture")]
    code = r"""
#include <linux/fb.h>
#include <sys/mman.h>
#include <string.h>
#include <unistd.h>
#include <assert.h>
static int result, calls, fb;
#define say(...) ((void)0)
#define open(path, flags) 42
#define ioctl(fd, op, arg) fake_ioctl(fd, op, (long)(arg))
static int fake_ioctl(int fd, int op, long arg) {
    assert(fd == 42);
    assert(op == FBIOBLANK && arg == FB_BLANK_POWERDOWN);
    calls++;
    return result;
}
""" + panel + """
int main(void) {
    assert(panels_off(1) == 0 && calls == 1);
    result = -1;
    assert(panels_off(1) == -1 && calls == 2);
}
"""
    subprocess.run([build_native(code, lang="c")], check=True, timeout=2)


@pytest.mark.parametrize("action,detach,expected", [
    ("poweroff", "ok", ["sync", "umount -l /oldroot", "charger --handoff", "poweroff -f"]),
    ("poweroff", "fail", ["sync", "umount -l /oldroot", "poweroff -f"]),
    ("reboot", "ok", ["sync", "reboot -f"]),
    ("halt", "ok", ["sync", "halt -f"]),
])
def test_exitrd_fallback(tmp_path, action, detach, expected):
    # Simulate a charger that returns an error. PID 1 must still finish the requested
    # action, even when the old root cannot be detached. No real BusyBox calls here.
    script = read(os.path.join(ROOT, "device", "q1-charge-poweroff.sh"))
    body = script.split('exec >/dev/kmsg 2>&1\n', 1)[1]
    body = body.replace('/bin/busybox', 'fake_busybox').replace('/bin/q1charger', 'fake_charger')
    body = body.replace('/sys/devices/system/cpu/cpufreq/', './')
    body = body.replace('/sys/class/hwmon/', './')
    assert "/bin/" not in body and "/sys/" not in body
    mocks = """
fake_busybox() {
    echo "$*" >> calls
    case "$1" in
        umount) [ "$2" = -l ] && [ "$3" = /oldroot ] && [ "$DETACH" = ok ] ;;
        poweroff|reboot|halt) exit 0 ;;
        sync) return 0 ;;
        *) exit 9 ;;
    esac
}
fake_charger() { echo "charger $*" >> calls; return 1; }
"""
    subprocess.run([shell("sh"), "-c", mocks + body, "shutdown", action, "--timeout=1s"],
                   check=True, cwd=tmp_path, env=dict(os.environ, DETACH=detach), timeout=2)
    assert (tmp_path / "calls").read_text().splitlines() == expected


# --- the picture and the LED (2026-12-23: the user took dark panels and a red LED after the unplug for faults) ---------

DRAW = r"""
int main(int argc, char **argv) {
    load_font();
    draw_level(atoi(argv[1]), atoi(argv[2]));
    fwrite(pic, 1, sizeof pic, stdout);
    return argc > 3;
}
"""


def picture(build_native, tmp_path, level, state, font=None):
    """The charger's picture as rows of (r, g, b); font: the bytes of the file it finds, None for no file."""
    source = read(os.path.join(ROOT, "initrd", "q1charger.c"))
    source = source.replace("int main(int argc", "static __attribute__((unused)) int charger_main(int argc")
    source = source.replace('#define FONT "/q1charger.ttf"', '#define FONT "font.ttf"')
    f = tmp_path / "font.ttf"
    f.unlink(missing_ok=True)
    if font is not None:
        f.write_bytes(font)
    binary = build_native(source + DRAW, lang="c", flags=("-lm", "-fsanitize=address,undefined"))
    raw = subprocess.run([binary, str(level), str(state)], cwd=tmp_path, check=True, timeout=20, capture_output=True).stdout
    w, h = 320, 76
    assert len(raw) == w * h * 3
    return [[tuple(raw[(y * w + x) * 3:(y * w + x) * 3 + 3]) for x in range(w)] for y in range(h)]


def count(pic, rgb):
    return sum(px == rgb for row in pic for px in row)


GREEN, PINK, WHITE = (0x59, 0xbf, 0x40), (0xe0, 0x1d, 0x79), (255, 255, 255)
IDLE, CHARGING, FULL = 0, 1, 2
linux = pytest.mark.skipif(not sys.platform.startswith("linux"), reason="Linux charger uses Linux headers")


@linux
def test_picture_shows_the_level(build_native, tmp_path):
    half, most = (count(picture(build_native, tmp_path, n, IDLE), GREEN) for n in (45, 90))
    assert half and 1.9 < most / half < 2.1
    low = picture(build_native, tmp_path, 20, IDLE)
    assert count(low, PINK) and not count(low, GREEN)
    # a bolt while charging, over the fill
    assert count(picture(build_native, tmp_path, 90, CHARGING), GREEN) < most
    # what is left of the battery is the text, there without a font too
    assert sum(px == WHITE for row in low for px in row[:140]) > 200


def one_glyph_font(cut=None):
    """A font whose every glyph is a box, 100 to 550 wide and 0 to 700 high, as the tables q1charger reads."""
    glyph = struct.pack(">hhhhh", 1, 100, 0, 550, 700) + struct.pack(">HH", 3, 0) + bytes([1] * 4) + \
        struct.pack(">hhhh", 100, 0, 450, 0) + struct.pack(">hhhh", 0, 700, 0, -700)
    n = 800
    glyph += bytes(-len(glyph) % 4)
    tables = {b"glyf": glyph * n, b"head": bytes(50) + struct.pack(">hh", 1, 0),
              b"loca": b"".join(struct.pack(">L", i * len(glyph)) for i in range(n + 1)),
              b"maxp": struct.pack(">LH", 0x10000, n)}
    out, at = struct.pack(">LHHHH", 0x10000, len(tables), 0, 0, 0), 12 + 16 * len(tables)
    body = b""
    for tag, data in tables.items():
        out += tag + struct.pack(">LLL", 0, at + len(body), len(data))
        body += data + bytes(-len(data) % 4)
    return (out + body)[:cut]


@linux
def test_picture_uses_the_font_or_does_without(build_native, tmp_path):
    drawn = picture(build_native, tmp_path, 45, IDLE)
    boxes = picture(build_native, tmp_path, 45, IDLE, one_glyph_font())
    assert boxes != drawn
    # two digits and the sign, each a box of 450 x 700 units at 64 pixels for 1000
    white = sum(px == WHITE for row in boxes for px in row[:140])
    assert 0.85 < white / (3 * 450 * 700 * .064 ** 2) < 1.02
    # a file that is not a font, or was cut short: our own digits, and no read outside of it (the sanitizers would say)
    for bad in (b"", b"<html>301 Moved</html>", bytes(range(256)) * 40, one_glyph_font(300)):
        assert picture(build_native, tmp_path, 45, IDLE, bad) == drawn


@linux
def test_picture_moves_a_little_each_time(build_native):
    """On both panels alike, never where it was the time before, and all of it inside the panels."""
    source = read(os.path.join(ROOT, "initrd", "q1charger.c"))
    source = source.replace("int main(int argc", "static __attribute__((unused)) int charger_main(int argc")
    source = source.replace("ioctl(fb,", "fake_ioctl(").replace("static int fb = -1;", """static int fb = -1;
static int fake_ioctl(int op, ...) { (void)op; return 0; }""")
    source += r"""
int main(void) {
    memset(pic, 200, sizeof pic);
    fb_v.xres = 2 * PANEL_W, fb_v.yres = fb_v.yres_virtual = PANEL_H;
    fb_v.green.offset = 8, fb_v.blue.offset = 16;
    fb_f.line_length = 2 * PANEL_W * 4, fb_f.smem_len = 2 * PANEL_W * 4 * PANEL_H;
    fb_mem = malloc(fb_f.smem_len);
    for (int n = 0; n < 40; n++) {
        int at[2][4];
        memset(fb_mem, 0, fb_f.smem_len);
        shift_picture();
        commit(1, 1);
        for (int e = 0; e < 2; e++) {
            int *a = at[e], lit_px = 0;
            a[0] = a[1] = 9999, a[2] = a[3] = -1;
            for (int y = 0; y < PANEL_H; y++)
                for (int x = 0; x < PANEL_W; x++)
                    if (((uint32_t *)fb_mem)[y * 2 * PANEL_W + e * PANEL_W + x] & 0xffffff) {
                        lit_px++;
                        if (x < a[0]) a[0] = x;
                        if (y < a[1]) a[1] = y;
                        if (x > a[2]) a[2] = x;
                        if (y > a[3]) a[3] = y;
                    }
            if (lit_px != PIC_W * PIC_H)
                return 1;
        }
        printf("%d %d %d %d\n", at[0][0], at[0][1], at[1][0], at[1][1]);
    }
}
"""
    out = subprocess.run([build_native(source, lang="c", flags=("-lm",))], check=True, capture_output=True, text=True,
                         timeout=20).stdout
    places = [tuple(map(int, line.split())) for line in out.splitlines()]
    assert len(places) == 40
    assert len({right - left for left, _, right, _ in places}) == 1  # one depth
    assert all(y == y2 for _, y, _, y2 in places)
    assert all(a != b for a, b in zip(places, places[1:]))
    for axis in (0, 1):
        got = [p[axis] for p in places]
        assert 6 <= max(got) - min(got) <= 16


@linux
def test_led_goes_off_with_the_cable(build_native, tmp_path):
    source = read(os.path.join(ROOT, "initrd", "q1charger.c"))
    for a, b in (('"/sys/class/power_supply"', '"supplies"'), ('"/sys/class/leds"', '"leds"'), ('"/dev/', '"fake/'),
                 ("i < 100 && fd < 0", "i < 1 && fd < 0"), ("#define UNPLUG_MS 10000", "#define UNPLUG_MS 1500"),
                 ("open(path, O_WRONLY)", "open(path, O_WRONLY | O_TRUNC)")):  # a file keeps what is not written over
        assert a in source, a
        source = source.replace(a, b)
    assert '"/dev/' not in source and '"/sys/' not in source
    start, end = source.index("static void sys_reboot"), source.index("int main(")
    source = source[:start] + "static void sys_reboot(int cmd) { exit(cmd == (int)LINUX_REBOOT_CMD_POWER_OFF ? 42 : 43); }\n" + \
        source[end:]
    binary = build_native(source, lang="c", flags=("-lm",))
    for path, text in (("supplies/battery/status", "Charging"), ("supplies/battery/capacity", "50"),
                       ("supplies/usb/online", "1"), ("leds/red/brightness", ""), ("leds/green/brightness", ""),
                       ("leds/blue/brightness", "")):
        (tmp_path / path).parent.mkdir(parents=True, exist_ok=True)
        (tmp_path / path).write_text(text)

    def leds():
        # (-1: caught between the cut and the write)
        return [int((tmp_path / "leds" / c / "brightness").read_text() or -1) for c in ("red", "green", "blue")]

    def wait(want):
        for _ in range(60):
            if leds() == want:
                return True
            time.sleep(.05)
        return False

    p = subprocess.Popen([binary], cwd=tmp_path)
    try:
        assert wait([70, 19, 0]), leds()
        (tmp_path / "supplies/battery/status").write_text("Discharging")
        (tmp_path / "supplies/usb/online").write_text("0")
        seen = set()
        while p.poll() is None:
            seen.add(tuple(leds()))
            time.sleep(.02)
        assert not any(red == 70 and green == 0 for red, green, _ in seen), seen  # never a fault's red
        assert leds() == [0, 0, 0]
        assert p.returncode == 42
    finally:
        p.kill()
