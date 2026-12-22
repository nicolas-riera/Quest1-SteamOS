"""What Monado's direct path takes for each buffer of the layer goes back with it (src/monado, src/vklayer-steamvr)."""
from pathlib import Path
import re

MAIN = "src/monado/src/xrt/compositor/main/"


def read(root, path):
    return (Path(root) / path).read_text(encoding="utf-8", errors="replace")


def test_a_buffers_descriptor_sets_go_back_to_the_pool(root):
    """The pool holds one set of buffers. Each stream took 4 more and never gave them back (2026-12-22): in a pool made
    without FREE_DESCRIPTOR_SET they can't be."""
    warp = read(root, MAIN + "comp_window_mdp_warp.c")
    pool = warp[warp.index("VkDescriptorPoolCreateInfo dpci"):]
    assert "VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT" in pool[:pool.index("};")]
    body = warp[warp.index("\nwarp_free_buf_vk("):]
    body = body[:body.index("\n}\n")]
    assert "vkFreeDescriptorSets" in body and "b->set" in body and "b->combo" in body


def test_a_buffer_taken_back_comes_without_a_handle(root):
    """The layer frees buffers that nothing shows by sending them again with width 0, and no handle after: waiting for one
    there would take the next message for it. Both kinds: the stream's, the head-locked overlays'."""
    direct = read(root, MAIN + "comp_window_mdp_direct.c")
    kinds = re.findall(r"if \(m\.type == Q1D_BUFFER && (\(?m\.half == [^{]*)\{(.*?)recv_handle\(", direct, re.S)
    assert len(kinds) == 2
    for _, before in kinds:
        assert "if (m.width == 0) {" in before and before.rstrip().split("\n")[-1].strip().startswith("if (D->")
        assert "warp_free_buf_vk" in before and "continue;" in before
    hud = read(root, "src/vklayer-steamvr/quest1_hud.c")
    release = hud[hud.index("static void qh_release_idle_locked("):]
    release = release[:release.index("\n}\n")]
    assert release.index("sc->hud_of[i]") < release.index("DestroyImage")  # never under a frame that shows it
