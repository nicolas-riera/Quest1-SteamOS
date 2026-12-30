"""60, 80, 90 and 104 Hz on the panels that take them (issues #57, #139): what the kernel's patches ask of the display, the rate SteamVR
starts at, and the text on its Video page."""
import json
import os
import re
import shutil
import subprocess
import sys
import types
from pathlib import Path

import pytest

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

    def start(chosen, info=INFO % (1, 90), trial=None):
        (tmp_path / "panel").write_text(info)
        (tmp_path / "trial").unlink(missing_ok=True)
        if trial is not None:
            (tmp_path / "trial").write_text(trial)
        d = {"driver_quest1": {}, "steamvr": {} if chosen is None else {"preferredRefreshRate": chosen},
             "vrlink.client": {"preferredRefreshRate": 71.816925}}
        (tmp_path / "steamvr.vrsettings").write_text(json.dumps(d))
        s["main"]()
        d = json.loads((tmp_path / "steamvr.vrsettings").read_text())
        rate = d["steamvr"]["preferredRefreshRate"]
        assert d["vrlink.client"]["preferredRefreshRate"] == rate  # or each stream changes the rate (issue #157)
        return rate

    base = s["FRAME"]["steamvr"]["preferredRefreshRate"]
    both = INFO % (1, 90) + "power_on_fps=104\n"
    assert start(None) == base  # 72 unless somebody chose
    assert start(71.82) == base and start(72.0, both) == base
    assert start(89.775) == 89.775 and start(103.74, both) == 103.74
    assert abs(start(90.0) - 89.773) < 0.001  # vrcompositor takes a rate within 0.1 Hz of one of the panels'
    assert abs(start(104, both) - 103.738) < 0.001
    assert start(79.798) == 79.798 and abs(start(80.0) - 79.798) < 0.001 and start(79.798, both, trial="80\n") == base
    assert start(120.0, both) == base and start("90") == base
    # 60, below 72: on Samsung's panels and on AUO's, which take nothing above
    auo = INFO % (1, 72) + "power_on_fps=0\n"
    for info in (both, auo):
        assert start(59.849, info) == 59.849 and abs(start(60.0, info) - 59.849) < 0.001
        assert start(59.849, info, trial="60\n") == base and start(59.849, info, trial="90\n") == 59.849
    # chosen on a headset, or with a version, that has it, and not offered here: 72
    for info in ("", INFO % (0, 72), auo.replace("min_fps=60", "min_fps=72"), auo.replace("min_fps=60", "min_fps=0")):
        assert start(59.849, info) == base
    # panels that do not take it: AUO's, a kernel without the patches or with the first only
    for info in (INFO % (0, 72) + "power_on_fps=0\n", INFO % (1, 72), ""):
        assert start(89.775, info) == base and start(103.74, info) == base and start(80.0, info) == base
    assert start(103.74) == base
    # the last session ended with a rate on trial
    assert start(89.775, trial="90\n") == base and start(103.74, both, trial="104\n") == base
    assert start(89.775, trial="") == base and start(103.74, both, trial="") == base  # cut short by the power-off
    # tried for a moment weeks ago: no reason to refuse the other one, at each start
    assert start(89.775, both, trial="104\n") == 89.775 and start(103.74, both, trial="90\n") == 103.74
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
    # 80 Hz, between the two, is a whole number of pixel clocks too, and asks nothing more of the kernel
    assert line * 72 % 80 == 0 and porch - line * (80 - 72) // 80 == 159
    # and the display engine's clock is voted for the highest rate: 1440 pixels a line of 1624, 5 % over
    assert "pinfo->panel_max_fps = pinfo->max_fps;" in patch
    assert 1440 * 1624 * 72 * 1.05 < 200e6 < 1440 * 1624 * 90
    build = (Path(root) / "tools/build-boot.sh").read_text(encoding="utf-8")
    assert 'git -C kernel apply "$P/kernel/panel-90hz.patch"' in build


def test_the_kernel_makes_60_of_the_front_porch(root):
    """AUO's three device trees get what Samsung's has from Meta: 60 to 72 Hz by the front porch, and no other number changed."""
    patch = (Path(root) / "kernel/panel-60hz.patch").read_text(encoding="utf-8")
    parts = re.split(r"(?m)^(?=--- a/)", patch)[1:]
    trees = [p for p in parts if "/dsi-panel-auo-lightman-" in p]
    assert len(trees) == 3 and len(parts) == 3
    for dt in trees:
        added = [x[1:].strip() for x in dt.split("\n") if x.startswith("+\t\tqcom,")]
        assert added == ["qcom,mdss-dsi-pan-enable-dynamic-fps;", 'qcom,mdss-dsi-pan-fps-update = "dfps_immediate_porch_mode_hfp";',
                         "qcom,mdss-dsi-min-refresh-rate = <60>;", "qcom,mdss-dsi-max-refresh-rate = <72>;"]
        assert not re.search(r"^-\t", dt, re.M) and "qcom,mdss-dsi-panel-framerate = <72>;" in dt
    # a line of both kinds, 960 pixels or 1440 compressed three to one: what the kernel adds (whole clocks) is 60 Hz within 0.1 %
    for line in (960 + 32, 480 + 32, 320 + 32):
        assert abs(72 * line / (line + line * 12 // 60) - 60) < 0.06
    build = (Path(root) / "tools/build-boot.sh").read_text(encoding="utf-8")
    assert build.index('"$P/kernel/panel-104hz.patch"') < build.index('"$P/kernel/panel-60hz.patch"')


def test_the_kernel_makes_104_of_a_faster_link(root):
    """133 MHz and the link timings that others run these panels with, a line of 788 pixel clocks, only at a power-up."""
    patch = (Path(root) / "kernel/panel-104hz.patch").read_text(encoding="utf-8")
    dt = patch[:patch.index("--- a/drivers")]

    def number(name):
        return int(re.search(r"^\+.*quest1,fast-link-%s = <(\w+)>;" % name, dt, re.M).group(1), 0)

    hz, porch = number("framerate"), number("h-front-porch")
    line = 480 + 70 + 110 + porch
    clock = line * 1624 * hz
    assert (hz, line) == (104, 788) and abs(clock - 133.0056e6) < 0.1e6
    assert 1e6 / (1624 * hz) > 5.9  # us a line: others found the panels' limit at about 6
    assert 135e6 > clock and clock / 6 * 4.5 < 131.25e6  # the byte clock's lowest voltage
    # Meta's timings times 1.25, rounded up: a clock faster by a quarter, the same nanoseconds
    stock = [int(b, 16) for b in "00 17 06 05 21 20 06 06 04 03 04 00".split()]
    fast = [int(b, 16) for b in re.search(r"fast-link-timings = \[\s*\+\s*([0-9a-f ]+)", dt).group(1).split()]
    assert fast == [-(-b * 5 // 4) for b in stock]
    assert (number("t-clk-pre"), number("t-clk-post")) == (-(-0x26 * 5 // 4), -(-0xc * 5 // 4)) and number("t-clk-pre") < 64
    # what the panels start with is untouched, and the live rates are refused on that clock
    assert not [x for x in dt.split("\n") if x.startswith("-\t")]
    assert "if (pdata->panel_info.link_now)\n+\t\treturn -EBUSY;" in patch
    # the display engine: 1440 pixels a line within 275 MHz, 5 % over
    assert 1440 * 1624 * hz * 1.05 < 275e6
    build = (Path(root) / "tools/build-boot.sh").read_text(encoding="utf-8")
    assert build.index('"$P/kernel/panel-90hz.patch"') < build.index('"$P/kernel/panel-104hz.patch"')


# made up for this test, in the shape SteamVR 2.19.3's page has; nothing of Valve's
PAGE = ('var A=(0,i.PA)((e=>{const c=1;if(v.p.refreshRatesAvailable&&v.p.refreshRatesAvailable.length>1){const e=E(c);return e||'
        's.createElement(_.ym,{name:m.Lh,onChange:e=>v.p.setRefreshRateValue(e),comparator:(e,t)=>Math.round(e)==Math.round(t),'
        'label:(0,p.we)("#Settings_Video_RefreshRate_Label_Hz"),items:v.p.refreshRatesAvailable.map((e=>({value:e,sLabel:'
        'Math.round(e).toString()})))})}{const e=2;return e}}));class Q{constructor(r){this.r=r}get refreshRatesAvailable(){return this.r}'
        'setRefreshRateValue(e){i.HR.SetSettingsValue(u.Lh,e)}}')
DRAW = """
const set=[],words=JSON.parse(process.argv[3]),i={PA:f=>f,HR:{SetSettingsValue:(k,x)=>set.push(x)}},u={Lh:'rate'},m={Lh:'rate'},_={ym:'buttons'};
const E=()=>null,p={we:(t,...a)=>(words[t.slice(1)]||t).replace(/%(\\d)\\$s/g,(x,n)=>a[n-1])},s={Fragment:'f',createElement:(t,q,...c)=>({t,q,c})};
const v={};
const text=n=>!n||typeof n!='object'?(typeof n=='string'?n:''):Array.isArray(n)?n.map(text).join(''):text(n.c);
%s
const out={};
for(const r of [[71.82],[71.82,89.77],[71.82,89.77,103.74]]){v.p=new Q(r);const n=A();
  out[r.length]=r.length>1?text(n):'';for(const x of [72,90,104,89.77])v.p.setRefreshRateValue(x);}
for(const [k,r] of [['auo',[59.85,71.82]],['samsung',[59.85,71.82,79.8,89.77,103.74]]]){v.p=new Q(r);out[k]=text(A());}
v.p=new Q(undefined);v.p.setRefreshRateValue(90);
console.log(JSON.stringify({out,set}));
"""


@pytest.fixture
def video_page(root, tmp_path):
    script = Path(root, "device/holo-steamvr.sh").read_text(encoding="utf-8")
    code = next(c for c in re.findall(r"<<'PY'\n(.*?)\nPY\n", script, re.S) if "Quest1Experimental" in c)
    d = tmp_path / "steamvr/resources/webinterface/dashboard"
    (d / "localization").mkdir(parents=True)
    (d / "page.js").write_text(PAGE, encoding="utf-8")
    for name in ("english", "french", "korean"):
        (d / ("localization/vrmonitor_%s.json" % name)).write_text('{\n\t"language": "%s",\n\t"Other": "\u00e9 \\"x\\""\n}\n' % name, encoding="utf-8")

    def install(lang=tmp_path / "none"):
        r = subprocess.run([sys.executable, "-X", "utf8", "-c", code, str(tmp_path / "steamvr"), str(lang)], capture_output=True, text=True,
                           encoding="utf-8")
        assert r.returncode == 0, r.stdout + r.stderr
        return r.stdout + r.stderr
    return types.SimpleNamespace(dir=d, install=install)


def test_the_video_page_says_which_rates_are_experimental(video_page, tmp_path):
    node = shutil.which("node")
    video_page.install()
    page = (video_page.dir / "page.js").read_text(encoding="utf-8")
    assert (video_page.dir / "page.js.orig").read_text(encoding="utf-8") == PAGE
    strings = json.loads((video_page.dir / "localization/vrmonitor_french.json").read_text(encoding="utf-8"))
    assert strings["Settings_Video_RefreshRate_Quest1Experimental"] == "%1$s is experimental." and strings["Other"] == '\u00e9 "x"'
    out = video_page.install()  # again: nothing twice
    assert "already done" in out and (video_page.dir / "page.js").read_text(encoding="utf-8") == page
    if not node:
        pytest.skip("no Node.js")
    test = tmp_path / "draw.js"
    test.write_text(DRAW.replace("%s", page), encoding="utf-8")
    r = subprocess.run([node, str(test), "-", json.dumps(strings)], capture_output=True, text=True, encoding="utf-8", timeout=60)
    assert r.returncode == 0, r.stderr
    got = json.loads(r.stdout)
    assert got["out"] == {"1": "", "2": "90 Hz is experimental.",
                          "3": "90 Hz is experimental. 104 Hz is very experimental: display problems may occur.",
                          # 60 Hz is Meta's own on Samsung's panels, and new on AUO's, which take nothing above 72
                          "auo": "60 Hz is experimental.",
                          "samsung": "80 Hz is experimental. 90 Hz is experimental. 104 Hz is very experimental: display problems may occur."}
    # a rate by its name is the panels' own, when they have it (Steam's quick menu writes 90)
    assert got["set"] == [71.82, 90, 104, 89.77, 71.82, 89.77, 104, 89.77, 71.82, 89.77, 103.74, 89.77, 90]


def test_a_page_edited_before_60_hz_is_brought_up_to_date(video_page):
    video_page.install()
    page = video_page.dir / "page.js"
    now = page.read_text(encoding="utf-8")
    old = now.replace(".filter((q,k,a)=>q>72||q<72&&Math.max(...a)<=72)", ".filter(q=>q>72)")
    assert old != now
    page.write_text(old, encoding="utf-8")
    assert "edited again" in video_page.install() and page.read_text(encoding="utf-8") == now
    assert "edited again" not in video_page.install()


def test_the_text_in_the_headsets_languages(video_page, tmp_path):
    """The words of src/q1lang (docs/headset-languages.md) once they are there; English where a language has none."""
    lang = tmp_path / "q1lang"
    (lang / "lang").mkdir(parents=True)
    (lang / "q1lang.py").write_text('STEAM = {"english": "en", "french": "fr", "koreana": "ko"}\n', encoding="utf-8")
    key = "video.refreshRateExperimental"
    (lang / "lang/fr.json").write_text(json.dumps({key: "Le {0}, un essai."}), encoding="utf-8")
    (lang / "lang/ko.json").write_text("{}", encoding="utf-8")
    video_page.install()
    video_page.install(lang)  # after an update that brings the words
    token = "Settings_Video_RefreshRate_Quest1Experimental"
    got = {n: json.loads((video_page.dir / ("localization/vrmonitor_%s.json" % n)).read_text(encoding="utf-8"))[token]
           for n in ("english", "french", "korean")}
    assert got == {"english": "%1$s is experimental.", "french": "Le %1$s, un essai.", "korean": "%1$s is experimental."}


def test_the_words_are_in_every_language(root, video_page):
    en = json.loads(Path(root, "src/q1lang/lang/en.json").read_text(encoding="utf-8"))
    script = Path(root, "device/holo-steamvr.sh").read_text(encoding="utf-8")
    menu = Path(root, "src/q1qam/inject.js").read_text(encoding="utf-8")
    keys = ("video.refreshRateExperimental", "video.refreshRateVeryExperimental")
    for key in keys:
        assert '"%s"' % en[key] in script and "t('%s', '%s')" % (key, en[key]) in menu
    video_page.install(Path(root, "src/q1lang"))
    ko = json.loads((video_page.dir / "localization/vrmonitor_korean.json").read_text(encoding="utf-8"))  # Steam says koreana
    ours = json.loads(Path(root, "src/q1lang/lang/ko.json").read_text(encoding="utf-8"))
    for key, token in zip(keys, ("Settings_Video_RefreshRate_Quest1Experimental", "Settings_Video_RefreshRate_Quest1VeryExperimental")):
        assert ko[token] == ours[key].replace("{0}", "%1$s")


def test_another_steamvr_keeps_its_page(video_page):
    other = PAGE.replace("comparator:", "compare:")
    (video_page.dir / "page.js").write_text(other, encoding="utf-8")
    assert "left as it is" in video_page.install()
    assert (video_page.dir / "page.js").read_text(encoding="utf-8") == other


def test_one_place_for_the_rates(root):
    proto = (Path(root) / "src/monado/src/xrt/compositor/main/quest1_direct_proto.h").read_text(encoding="utf-8")
    assert "#define Q1D_HZ_BASE 72u" in proto
    # nothing on the frame's path divides by a rate of its own any more
    for f in ("src/monado/src/xrt/compositor/main/comp_window_mdp.c", "src/monado/src/xrt/compositor/main/comp_window_mdp_tick.c",
              "src/steamvr-quest1/driver_quest1.cpp", "src/steamvr-quest1/driver_quest1_display.cpp",
              "src/vklayer-steamvr/quest1_display_vblank.c"):
        text = re.sub(r"//.*", "", (Path(root) / f).read_text(encoding="utf-8"))
        assert not re.search(r"/ *72\b|\b72(\.0)?f?;", text), f


def test_the_tones_follow_the_rate_and_every_power_up(root):
    """Issue #273 (the tables themselves: test_tone.c). The rate is looked at in each round, not twice a second as the brightness is; panels
    that were powered down have lost the table; the display engine takes green, blue, red."""
    main = Path(root) / "src/monado/src/xrt/compositor/main"
    panels = (main / "comp_window_mdp_panels.c").read_text(encoding="utf-8")

    def body(name):
        start = panels.index("\n%s(struct mdp_target *t)\n{" % name)
        return panels[start:panels.index("\n}\n", start)]
    poll, light = body("poll_brightness_locked"), body("set_brightness")
    assert poll.index("apply_tone(t);") < poll.index("return;")
    assert light.index("tone_hz = 0;") < light.index("apply_tone(t);")
    assert ".c0_data = table[1], .c1_data = table[2], .c2_data = table[0]" in body("apply_tone")
    assert "q1_tone_known(info)" in (main / "comp_window_mdp_refresh.c").read_text(encoding="utf-8")
