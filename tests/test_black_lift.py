"""The "Reduce black smearing" toggle (issue #61): from SteamVR's "Oculus Quest" page to Monado's warp. The curve itself is
tested by test_black_lift.c, the shaders by test_lift_shaders.c (src/monado/src/xrt/compositor/main)."""
import json
import os
import re
import subprocess
from pathlib import Path

import pytest

MAIN = "src/monado/src/xrt/compositor/main/"
SETTINGS = "src/steamvr-quest1/quest1/resources/settings/"
FLAG = "/tmp/quest1-black-lift"


def read(root, path):
    return (Path(root) / path).read_text(encoding="utf-8")


def body(text, signature):
    """A function's text, from its signature to the closing brace at the signature's indentation."""
    start = text.index(signature)
    indent = re.match(r"\t*", text[text.rindex("\n", 0, start) + 1:]).group(0)
    return text[start:text.index("\n" + indent + "}\n", start)]


def test_the_page_has_the_toggle_and_it_is_off_by_default(root):
    page = json.loads(read(root, SETTINGS + "quest1_settingsschema.json"))
    entry = [v for v in page["values"] if v["name"] == "/settings/driver_quest1/reduceBlackSmear"]
    assert len(entry) == 1 and entry[0]["control"] == "toggle" and "Off by default" in entry[0]["text"]
    assert json.loads(read(root, SETTINGS + "default.vrsettings"))["driver_quest1"]["reduceBlackSmear"] is False


def test_the_driver_writes_what_monado_reads(root, build_native):
    """The driver's own function, against settings of the test: the file says "on" or "off", is written when the setting
    changes only, and a setting that cannot be read is off."""
    driver = read(root, "src/steamvr-quest1/driver_quest1.cpp")
    assert 'ToggleToFile("reduceBlackSmear", "%s", "on\\n", writtenBlackLift,' % FLAG in driver
    panels = read(root, MAIN + "comp_window_mdp_panels.c")
    assert '#define MDP_BLACK_LIFT_FILE "%s"' % FLAG in panels
    assert 'read_text(MDP_BLACK_LIFT_FILE, lift' in panels and 'strncmp(lift, "on", 2) == 0' in panels
    if os.name == "nt":
        pytest.skip("the file is replaced with POSIX rename()")
    build = build_native("""
#include <stdio.h>
#include <string.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
enum EVRSettingsError { VRSettingsError_None, VRSettingsError_ReadFailed };
static bool value; static EVRSettingsError error; static int logs;
struct Settings { bool GetBool(const char *s, const char *k, EVRSettingsError *e) {
	*e = strcmp(s, "driver_quest1") || strcmp(k, "reduceBlackSmear") ? VRSettingsError_ReadFailed : error; return value; } };
static Settings *VRSettings() { static Settings s; return &s; }
#define Log(...) (logs++, printf(__VA_ARGS__))
struct Driver {
	""" + body(driver, "void ToggleToFile(") + """
	}
};
static std::string content(const char *path)
{
	char b[16] = ""; FILE *f = fopen(path, "r");
	if (!f) return "none";
	b[fread(b, 1, sizeof(b) - 1, f)] = 0; fclose(f); return b;
}
int main(int, char **argv)
{
	Driver d; int written = -1; const char *p = argv[1];
	auto poll = [&] { d.ToggleToFile("reduceBlackSmear", p, "on\\n", written, "lift"); return content(p); };
	if (poll() != "off\\n") return 1;          // told once at the start, whatever an earlier SteamVR left
	value = true;
	if (poll() != "on\\n") return 2;
	unlink(p);
	if (poll() != "none" || logs != 2) return 3; // unchanged: not written again
	value = false;
	if (poll() != "off\\n") return 4;
	value = true, error = VRSettingsError_ReadFailed;
	return poll() == "off\\n" && logs == 3 ? 0 : 5;
}
""")
    flag = Path(build).parent / "flag"
    r = subprocess.run([build, str(flag)], capture_output=True, text=True, timeout=30)
    assert r.returncode == 0, r.stdout


def test_a_change_shows_at_once_and_off_uses_the_pipelines_without_it(root):
    tick = read(root, MAIN + "comp_window_mdp_tick.c")
    # a head that is still keeps the last warp on the panels: a change of the lift has to ask for a new one
    ask = tick[tick.index("D->lift = "):tick.index("bool commit_raw")]
    assert "if (D->lift != D->lift_shown" in ask and "D->need_refresh = true;" in ask
    assert "D->lift_shown = D->lift;" in tick
    render = read(root, MAIN + "comp_window_mdp_warp_render.c")
    assert "const bool lifted = D->lift > 0 && warp_lift_ready(t);" in render
    assert "&V->pipes[lifted]" in render and "V->pipes" not in render.replace("&V->pipes[lifted]", "")
    pushes = [m.start() for m in re.finditer(r"vk->vkCmdPushConstants\(cmd, V->(?:hud_)?pl,", render)]
    assert len(pushes) == 2 and all(render[:p].rstrip().endswith("if (lifted) {") for p in pushes)


def test_the_shaders_hold_one_and_the_same_lift(root):
    """The three shaders that write the panels' picture: the same function, and nothing of it unless LIFT is set."""
    warp, compose = read(root, MAIN + "quest1_warp_spv.h"), read(root, MAIN + "quest1_compose_spv.h")
    pattern = r"// mediump vec3 lift\(.*?\n// }\n.*?// bool in_render\(.*?\n// }\n"
    found = re.findall(pattern, warp + compose, re.S)
    assert len(found) == 3 and len(set(found)) == 1
    for text, n in ((warp, 2), (compose, 1)):
        assert text.count("layout(constant_id = 4) const bool LIFT = false;") == n
        calls = [m.start() for m in re.finditer(r"= lift\(", text)]
        assert len(calls) == 2 and all("if (LIFT" in text[c - 80:c] for c in calls)
