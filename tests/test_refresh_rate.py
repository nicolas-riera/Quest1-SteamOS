"""90 Hz on the panels that take it (issue #57): what the kernel's patch asks of the display, and the rate SteamVR starts at."""
import json
import os
import re
import types
from pathlib import Path

INFO = "pu_en=0\nmin_w=0\ndyn_fps_en=%d\nmin_fps=60\nmax_fps=%d\npanel_name=Dual Samsung video mode dsi panel\nprimary_panel=1\n"


def settings_script(root, tmp_path):
    script = (Path(root) / "device/holo-frame-mode.sh").read_text(encoding="utf-8")
    start = script.index("cat > /usr/local/sbin/quest1-frame-settings <<")
    scope = {"__name__": "quest1_frame_settings"}
    exec(compile(script[script.index("\n", start) + 1:script.index("\nEOF\n", start)], "quest1-frame-settings", "exec"), scope)
    if not hasattr(os, "chown"):
        scope["os"] = types.SimpleNamespace(**{k: getattr(os, k) for k in dir(os)}, chown=lambda *a: None)
    scope.update(P=str(tmp_path / "steamvr.vrsettings"), PATHS=str(tmp_path / "none"), LOGS=str(tmp_path / "steamvr" / "logs"),
                 PANEL=str(tmp_path / "panel"), TRIAL=str(tmp_path / "trial"))
    return scope


def test_the_rate_steamvr_starts_at(root, tmp_path):
    s = settings_script(root, tmp_path)

    def start(chosen, info=INFO % (1, 90), trial=False):
        (tmp_path / "panel").write_text(info)
        (tmp_path / "trial").unlink(missing_ok=True)
        if trial:
            (tmp_path / "trial").write_text("")
        d = {"driver_quest1": {}, "steamvr": {} if chosen is None else {"preferredRefreshRate": chosen},
             "vrlink.client": {"preferredRefreshRate": 71.816925}}
        (tmp_path / "steamvr.vrsettings").write_text(json.dumps(d))
        s["main"]()
        d = json.loads((tmp_path / "steamvr.vrsettings").read_text())
        rate = d["steamvr"]["preferredRefreshRate"]
        assert d["vrlink.client"]["preferredRefreshRate"] == rate  # or each stream changes the rate (issue #157)
        return rate

    base = s["FRAME"]["steamvr"]["preferredRefreshRate"]
    assert start(None) == base  # 72 unless somebody chose
    assert start(71.82) == base
    assert start(89.775) == 89.775
    assert abs(start(90.0) - 89.773) < 0.001  # vrcompositor takes a rate within 0.1 Hz of one of the panels'
    assert start(120.0) == base and start("90") == base
    # panels that do not take it: AUO's, or a kernel without the patch
    assert start(89.775, INFO % (0, 72)) == base
    assert start(89.775, INFO % (1, 72)) == base
    assert start(89.775, "") == base
    # the last session ended with 90 Hz on trial
    assert start(89.775, trial=True) == base
    os.unlink(tmp_path / "panel")
    assert s["refresh_rate"](89.775) == base


def test_the_kernel_makes_90_of_the_front_porch(root):
    """The DSI clock stays Meta's: a line's 910 pixel clocks at 72 Hz become 728, all of it from the front porch."""
    patch = (Path(root) / "kernel/panel-90hz.patch").read_text(encoding="utf-8")
    dt = patch[:patch.index("--- a/drivers")]
    added = [line for line in dt.split("\n") if line.startswith("+") and "qcom," in line]
    assert added == ["+\t\tqcom,mdss-dsi-max-refresh-rate = <90>;"]
    assert "qcom,mdss-dsi-panel-framerate = <72>;" in dt and "dfps_immediate_porch_mode_hfp" in dt
    porch = int(re.search(r"h-front-porch = <(\d+)>", dt).group(1))
    line = 480 + 70 + 110 + porch
    assert line * 72 % 90 == 0
    assert (line * 72 // 90, porch - line * (90 - 72) // 90) == (728, 68)
    # and the display engine's clock is voted for the highest rate: 1440 pixels a line of 1624, 5 % over
    assert "pinfo->panel_max_fps = pinfo->max_fps;" in patch
    assert 1440 * 1624 * 72 * 1.05 < 200e6 < 1440 * 1624 * 90
    build = (Path(root) / "tools/build-boot.sh").read_text(encoding="utf-8")
    assert 'git -C kernel apply "$P/kernel/panel-90hz.patch"' in build


def test_one_place_for_the_rates(root):
    proto = (Path(root) / "src/monado/src/xrt/compositor/main/quest1_direct_proto.h").read_text(encoding="utf-8")
    assert "#define Q1D_HZ_BASE 72u" in proto and "#define Q1D_HZ_HIGH 90u" in proto
    # nothing on the frame's path divides by a rate of its own any more
    for f in ("src/monado/src/xrt/compositor/main/comp_window_mdp.c", "src/monado/src/xrt/compositor/main/comp_window_mdp_tick.c",
              "src/steamvr-quest1/driver_quest1.cpp", "src/steamvr-quest1/driver_quest1_display.cpp",
              "src/vklayer-steamvr/quest1_display_vblank.c"):
        text = re.sub(r"//.*", "", (Path(root) / f).read_text(encoding="utf-8"))
        assert not re.search(r"/ *72\b|\b72(\.0)?f?;", text), f
