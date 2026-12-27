"""Host-runnable checks for the Freedreno-on-KGSL Mesa patch and device integration."""
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PATCH = os.path.join(ROOT, "src/freedreno-mesa/quest1-mesa-kgsl.patch")


def _read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


def test_patch_hunk_counts_valid():
    """Every unified diff hunk in quest1-mesa-kgsl.patch has line counts matching its header."""
    text = _read("src/freedreno-mesa/quest1-mesa-kgsl.patch")
    lines = text.splitlines()
    i = 0
    hunks = 0
    while i < len(lines):
        m = re.match(r"^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@", lines[i])
        if not m:
            i += 1
            continue
        old_n = int(m.group(2)) if m.group(2) is not None else 1
        new_n = int(m.group(4)) if m.group(4) is not None else 1
        i += 1
        old_seen = new_seen = 0
        while i < len(lines) and not lines[i].startswith(("diff ", "--- ", "+++ ", "@@ ")):
            c = lines[i][:1]
            if c == "-":
                old_seen += 1
            elif c == "+":
                new_seen += 1
            elif c == " ":
                old_seen += 1
                new_seen += 1
            elif lines[i].startswith("\\ No newline"):
                pass
            else:
                break
            i += 1
        assert old_seen == old_n and new_seen == new_n, (
            f"hunk mismatch: expected -{old_n},+{new_n} got -{old_seen},+{new_seen}"
        )
        hunks += 1
    assert hunks >= 10


def test_patch_enforces_ring3_lowest_priority():
    """Freedreno KGSL contexts must run on ring 3 (priority 15) below Monado and vrcompositor."""
    text = _read("src/freedreno-mesa/quest1-mesa-kgsl.patch")
    assert "15U << KGSL_CONTEXT_PRIORITY_SHIFT" in text
    assert "KGSL_CONTEXT_PRIORITY_MASK" in text


def test_patch_enables_cached_scanout_and_software_fallback():
    """Writeback-cached scanout BOs and LIBGL_ALWAYS_SOFTWARE fallback must both be present."""
    text = _read("src/freedreno-mesa/quest1-mesa-kgsl.patch")
    assert "KGSL_CACHEMODE_WRITEBACK" in text
    assert "IOCTL_KGSL_GPUMEM_SYNC_CACHE" in text
    assert "PIPE_BIND_SCANOUT" in text
    assert "LIBGL_ALWAYS_SOFTWARE" in text
    assert "loader_is_kgsl_fd" in text


def test_desktop_and_build_wiring():
    """steamos-nested-desktop, install-image.sh, and build-native.sh wire /opt/quest1-freedreno."""
    desktop = _read("device/steamos-nested-desktop")
    assert "/opt/quest1-freedreno/lib" in desktop
    assert "QUEST1_FREEDRENO" in desktop
    # q1desktop must keep its own Vulkan LD_LIBRARY_PATH before Freedreno is exported for Plasma
    assert desktop.index("q1desktop") < desktop.index("/opt/quest1-freedreno/lib")

    install = _read("device/install-image.sh")
    assert "holo-freedreno.sh install" in install

    steam_session = _read("device/holo-steam-session.sh")
    assert "/opt/quest1-freedreno/lib" in steam_session
    assert "PRESSURE_VESSEL_FILESYSTEMS_RO=/opt/quest1-freedreno" in steam_session

    holo_fd = _read("device/holo-freedreno.sh")
    assert "echo /opt/quest1-freedreno/lib > /etc/ld.so.conf.d/00-quest1-freedreno.conf" not in holo_fd
    assert "rm -f /etc/ld.so.conf.d/00-quest1-freedreno.conf" in holo_fd

    build = _read("tools/build-native.sh")
    assert "quest1-mesa-kgsl.patch" in build
    assert "b40232a642011820211aab5a9cdf754e106b0bce15044bc4496b0ac9615892ad" in build
    assert "/opt/quest1-freedreno" in build
