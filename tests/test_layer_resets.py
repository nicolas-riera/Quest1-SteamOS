"""What the Vulkan layer keeps for each image of the swapchain, or for its connection to Monado, goes with it: every part of the layer that has
something to forget is told at each place where the others are (review of 2026-12-24: Steam's page left on the panels after the dashboard
closed over a stream, and never handed to a Monado that had started anew, as one part was missing from one list)."""
import re
from pathlib import Path

LAYER = Path(__file__).resolve().parent.parent / "src/vklayer-steamvr"


def parts(suffix):
    """The functions of the layer called <part><suffix>."""
    text = "\n".join(p.read_text(encoding="utf-8") for p in sorted(LAYER.glob("quest1_*.c")))
    return set(re.findall(r"^static void (q\w+%s)\(" % suffix, text, re.M))


def body(name, start, end):
    text = (LAYER / name).read_text(encoding="utf-8")
    at = text.index(start)
    return text[at:text.index(end, at)]


def test_an_image_given_out_forgets_its_last_frame():
    resets = parts("_reserved")
    assert {"qmc_reserved", "qbd_reserved", "qpg_reserved"} <= resets
    eyes = body("quest1_scanout_passes.c", "static int qs_reserve(", "\n}\n")
    assert not [f for f in resets if f + "(" not in eyes]
    # without an eye's pass nothing was reserved; what the eyes' buffers hold (qer) does not change then
    none = body("quest1_display_present.c", "if (!reserved) {", "sc->next =")
    assert not [f for f in resets - {"qer_reserved"} if f + "(" not in none]


def test_a_new_connection_gets_everything_again():
    told = parts("_mon_connected")
    connect = body("quest1_scanout_commit.c", "sc->mon_sock = fd;", "pthread_mutex_unlock")
    assert not [f for f in told if f + "(" not in connect]
    # whoever remembers what it sent by the socket has such a function
    for p in LAYER.glob("quest1_*.c"):
        text = p.read_text(encoding="utf-8")
        if re.search(r"sent_sock = (ok \? )?sc->mon_sock \+ 1", text) and "hud_sent_sock" not in text:
            assert "_mon_connected(void)" in text, p.name


def test_a_buffer_written_whole_is_no_longer_known():
    cmds = (LAYER / "quest1_scanout_cmds.c").read_text(encoding="utf-8")
    for at in ("s.framebuffer = stream_fb;", "if (qs_scene_copy(cb, half_img))"):
        i = cmds.index(at)
        assert "qer_overwritten(half_img)" in cmds[max(0, i - 200):i + 200], at
