"""The boot animation (src/q1splash/quest1-boot_450x450.webm, made by tools/bootanim/make_bootanim.py) and how the
boot plays it (device/holo-bootsplash.sh). Run without a headset; the user judged the animation itself (2026-12-21).
"""
import importlib.util
import json
import re
import shutil
import subprocess
from pathlib import Path

import pytest

from conftest import ROOT

MOVIE = Path(ROOT) / "src/q1splash/quest1-boot_450x450.webm"
SPLASH = Path(ROOT) / "device/holo-bootsplash.sh"


def generator():
    for mod in ("numpy", "scipy", "PIL"):
        pytest.importorskip(mod)
    spec = importlib.util.spec_from_file_location("make_bootanim", Path(ROOT) / "tools/bootanim/make_bootanim.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def test_ball_bounces_then_is_the_movies():
    m = generator()
    scale = [m.bounce(k)[0] for k in range(0, m.POP + m.SETTLE + 1)]
    assert scale[0] == pytest.approx(1 + m.OVERSHOOT) and m.bounce(0)[1] == pytest.approx(1)
    # a real bounce (user, 2026-12-21: v20 only went 3 % under): well under, then over again
    assert min(scale) < 0.9 and max(scale[5:]) > 1.03
    # the movie's own ball from the last redrawn frame on: no jump where the movie takes over
    assert m.bounce(m.POP + m.SETTLE) == pytest.approx((1.0, 1.0))


def test_click_just_before_the_hit_and_movie_in_its_own_time():
    m = generator()
    lag = m.sound_lag()
    # the movie's frame JOIN is the intro's last frame, and the sound is delayed by as much
    assert m.HOLD + m.MORPH + m.POP - 1 == m.JOIN + lag
    click = m.CLICK_S * m.FPS + lag
    peak = m.HOLD + m.MORPH - 1
    assert 0 < peak - click <= 2


def test_install_and_play_ours_first():
    text = SPLASH.read_text(encoding="utf-8")
    assert "/../src/q1splash/quest1-boot_450x450.webm" in text
    play = text[text.index("cat > /usr/local/sbin/q1splash-play"):]
    assert play.index("M=/usr/local/share/q1splash/boot.webm") < play.index("steamframe_startup_450x450.webm")
    # q1logo's cached first frame is the new movie's from the next boot on, written whole or not at all
    assert "head -c 810000 > /var/cache/q1splash/first.new" in text
    assert "mv /var/cache/q1splash/first.new /var/cache/q1splash/first.rgba" in text


def test_movie_shape():
    data = MOVIE.read_bytes()
    assert data[:4] == b"\x1a\x45\xdf\xa3" and len(data) < 2_000_000  # WebM (EBML), small
    probe = shutil.which("ffprobe")
    if not probe:
        pytest.skip("no ffprobe")
    out = json.loads(subprocess.run([probe, "-v", "error", "-show_streams", "-of", "json", str(MOVIE)],
                                    capture_output=True, text=True, check=True, timeout=30).stdout)
    v = [s for s in out["streams"] if s["codec_type"] == "video"][0]
    a = [s for s in out["streams"] if s["codec_type"] == "audio"][0]
    # what q1splash-play's pipeline decodes (matroskademux, vp9dec, opusdec) at q1splash's 450x450
    assert (v["codec_name"], v["width"], v["height"], v["r_frame_rate"]) == ("vp9", 450, 450, "60/1")
    assert a["codec_name"] == "opus"


# the bootloader's logo on the panels, read from its own frame (2026-12-21, docs/frame-mode.md): first and last column
# on each panel, first and last row
BOOT_LOGO = (((738, 951), (488, 701)), (795, 936))


def test_first_frame_covers_the_bootloaders_logo():
    """The movie's first frame, as q1logo and q1splash draw it, puts its logo on the bootloader's to the pixel. At
    EYE_X 123 (set by eye) it was 2 px off in each eye and the logo receded slightly (user, 2026-12-21)."""
    ffmpeg = shutil.which("ffmpeg")
    if ffmpeg:
        raw = subprocess.run([ffmpeg, "-v", "error", "-i", str(MOVIE), "-frames:v", "1", "-f", "rawvideo", "-pix_fmt",
                              "rgb24", "-"], capture_output=True, check=True, timeout=30).stdout
        lit = [i // 3 for i in range(2, len(raw), 3) if raw[i] > 90]  # the blue channel; below: the codec's ringing
        logo = (min(i % 450 for i in lit), max(i % 450 for i in lit), min(lit) // 450, max(lit) // 450)
        assert logo == (118, 331, 154, 295)
    x0, x1, y0, y1 = 118, 331, 154, 295
    for name in ("q1splash.c", "q1logo.c"):
        src = (Path(ROOT) / "src/q1splash" / name).read_text(encoding="utf-8")
        eye = int(re.search(r"^#define EYE_X (\d+)$", src, re.M).group(1))
        up = int(re.search(r"lens_x\[2\] = \{PANEL_W / 2 \+ EYE_X, PANEL_W / 2 - EYE_X\}, lens_y = PANEL_H / 2 \+ (\d+);",
                           src).group(1))
        # draw(): the 450x450 frame centred there and turned by 180 degrees
        cols = tuple((c - 225 + 449 - x1, c - 225 + 449 - x0) for c in (720 + eye, 720 - eye))
        top = 800 + up - 225 + 449
        assert (cols, (top - y1, top - y0)) == BOOT_LOGO, name


def test_source_build_finds_the_display_headers():
    """holo-bootsplash.sh install <src/q1splash> compiles q1splash and q1logo; they include <linux/msm_mdp_ext.h>,
    which the repository has under Monado's tree (before 2026-12-21 only an "inc" folder the repository lacks was
    searched, and the build failed)."""
    text = (Path(ROOT) / "device/holo-bootsplash.sh").read_text(encoding="utf-8")
    flags = re.search(r'I="(-I\$2/[^"]*)"', text).group(1).split()
    found = [f for f in flags if (Path(ROOT) / "src/q1splash" / f[len("-I$2/"):] / "linux/msm_mdp_ext.h").is_file()]
    assert found, flags
    for name in ("q1splash.c", "q1logo.c"):
        assert '"$2/%s" $I' % name in text
