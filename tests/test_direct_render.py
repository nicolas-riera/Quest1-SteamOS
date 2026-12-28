"""SteamVR and Monado have the Adreno driver draw straight to memory (docs/direct-scanout.md, 2026-11-07 and 2026-12-28): both units bind the driver's
settings file that holo-frame-mode.sh writes for them, and nothing else gets it (Steam froze the headset with it)."""
import os
import re

FILE = "/etc/quest1/qgl_config-steamvr.txt"
BIND = "BindReadOnlyPaths=-%s:/data/vendor/gpu/qgl_config.txt" % FILE


def units(root):
    """{unit: its text}, of all the here-documents of device/*.sh"""
    out = {}
    for name in sorted(os.listdir(os.path.join(root, "device"))):
        if name.endswith(".sh"):
            text = open(os.path.join(root, "device", name), encoding="utf-8").read()
            for m in re.finditer(r"(?ms)^cat > \S*/([\w@.-]+\.service) <<-?'?(\w+)'?\n(.*?)^\2$", text):
                out[m[1]] = m[3]
    return out


def test_steamvr_and_monado_alone_draw_straight_to_memory(root):
    have = {name for name, text in units(root).items() if BIND in text.split("\n")}
    assert have == {"quest1-steamvr.service", "monado.service"}


def test_the_file_is_the_systems_with_that_key(root):
    script = open(os.path.join(root, "device", "holo-frame-mode.sh"), encoding="utf-8").read()
    made = re.search(r"(?ms)^\{ grep -v \"RenderMode\" /data/vendor/gpu/qgl_config\.txt.*?\} > (\S+)$", script)
    assert made and made[1] == FILE and "0x1fd41fd8=direct" in made[0]
