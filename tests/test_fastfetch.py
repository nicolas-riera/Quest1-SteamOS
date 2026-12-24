"""fastfetch is installed by default: the archive takes its pinned release, and the system settings name the headset."""
import json
import re
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent


def test_the_archive_installs_a_pinned_release():
    build = (REPO / "tools" / "build-native.sh").read_text(encoding="utf-8")
    assert re.search(r"^FASTFETCH_SHA256=[0-9a-f]{64}$", build, re.M)
    assert "fetch_tar $FASTFETCH $FASTFETCH_SHA256 " in build
    assert "$D/usr/local/bin/fastfetch" in build


def test_the_system_settings_name_the_headset_without_a_graphics_api():
    script = (REPO / "device" / "holo-desktop.sh").read_text(encoding="utf-8")
    text = re.search(r"cat > /etc/fastfetch/config\.jsonc <<'EOF'\n(.*?)\nEOF\n", script, re.S).group(1)
    modules = json.loads(text)["modules"]
    custom = {m["key"]: m["format"] for m in modules if isinstance(m, dict) and m["type"] == "custom"}
    assert custom == {"Host": "Oculus Quest", "GPU": "Qualcomm Adreno 540"}
    assert "gpu" not in modules and "host" not in modules  # fastfetch's own detection is wrong on this headset
