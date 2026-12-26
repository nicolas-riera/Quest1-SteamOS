"""The warp's objects take 1.5 to 3.2 s to make: before the panels are lit, not at the first picture (issue #227)."""
from pathlib import Path


def test_the_warp_is_made_before_the_panels_are_lit(root):
    main = Path(root) / "src/monado/src/xrt/compositor/main"
    tick = (main / "comp_window_mdp_tick.c").read_text(encoding="utf-8")
    body = tick[tick.index("\ndirect_tick(struct mdp_target *t, int64_t vsync)"):]
    # its knobs are read first: they say whether there is a warp
    assert body.index("warp_read_knobs(D, now)") < body.index("warp_prepare(t)") < body.index("set_panels_locked(t, true)")
    warp = (main / "comp_window_mdp_warp.c").read_text(encoding="utf-8")
    made = warp[warp.index("\nwarp_prepare(struct mdp_target *t)"):]
    made = made[:made.index("\n}\n")]
    assert made.index("ahb != NULL") < made.index("warp_lens_setup(t)") < made.index("warp_init(t)")


def test_a_connected_layer_lights_the_panels_with_its_first_frame(root):
    text = (Path(root) / "src/monado/src/xrt/compositor/main/comp_window_mdp.c").read_text(encoding="utf-8")
    body = text[text.index("\ntarget_check_ready(struct comp_target *ct)"):]
    body = body[:body.index("\n}\n")]
    # nothing else than panels that are lit already, or no layer to do it
    assert "if (t->worn && (t->unblanked || t->direct.client_fd < 0)) {" in body[:body.index("set_panels_locked(t, true)")]
