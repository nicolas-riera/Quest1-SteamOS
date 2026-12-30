"""Host-runnable checks for the Freedreno-on-KGSL Mesa patch and device integration. What the patched Mesa does with a window's frames is
looked at without a headset by src/freedreno-mesa/fake (it needs the built Mesa and an X server, so it is not run from here)."""
import os
import re
import shutil
import subprocess

import pytest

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


def _run(tmp_path, **env):
    """What quest1-freedreno-run gives a program, with the library's folder and the GPU's node in tmp_path."""
    sh = shutil.which("sh")
    if not sh or os.name == "nt":
        pytest.skip("needs a POSIX shell")
    text = re.search(r"quest1-freedreno-run\.new <<'EOF'\n(.*?)\nEOF\n", _read("device/holo-freedreno.sh"), re.S)[1]
    script = tmp_path / "run"
    script.write_text(text.replace("/opt/quest1-freedreno", str(tmp_path / "opt")).replace("/dev/kgsl-3d0", str(tmp_path / "kgsl")))
    out = subprocess.run([sh, str(script), sh, "-c", "env; echo args=$#", "x", "a b", "c"], env=dict({"PATH": os.environ["PATH"]}, **env),
                         capture_output=True, text=True, check=True).stdout
    return dict(line.split("=", 1) for line in out.splitlines() if "=" in line)


@pytest.fixture
def installed(tmp_path):
    (tmp_path / "opt/lib").mkdir(parents=True)
    (tmp_path / "opt/lib/libEGL_mesa.so.0").touch()
    (tmp_path / "kgsl").touch()
    return tmp_path


def test_a_program_started_with_it_gets_the_gpu(installed):
    lib = str(installed / "opt/lib")
    e = _run(installed, LD_LIBRARY_PATH="/steam", PRESSURE_VESSEL_FILESYSTEMS_RO="/system:/opt/hybris")
    assert e["args"] == "2"
    assert e["LD_LIBRARY_PATH"] == lib + ":/steam"
    # a game's container: where its start script looks for OpenGL, and what games need of Android stays shown
    assert e["SYSTEM_LD_LIBRARY_PATH"] == lib
    assert e["PRESSURE_VESSEL_FILESYSTEMS_RO"] == "/system:/opt/hybris:" + str(installed / "opt")
    # a path that a Flatpak started from there would not have in its sandbox
    assert not [k for k in e if "EGL" in k or k.startswith("LIBGL")]
    assert _run(installed)["LD_LIBRARY_PATH"] == lib
    assert _run(installed, LIBGL_ALWAYS_SOFTWARE="0")["LD_LIBRARY_PATH"] == lib


@pytest.mark.parametrize("why", ["QUEST1_FREEDRENO=0", "LIBGL_ALWAYS_SOFTWARE=1", "LIBGL_ALWAYS_SOFTWARE=true", "no library", "no GPU"])
def test_a_program_keeps_the_system_s_mesa(installed, why):
    """Ours has no software renderer to fall back to: without the GPU it must not be in the way."""
    env = {}
    if "=" in why:
        env = dict([why.split("=")])
    else:
        (installed / ("opt/lib/libEGL_mesa.so.0" if why == "no library" else "kgsl")).unlink()
    e = _run(installed, LD_LIBRARY_PATH="/steam", **env)
    assert e["args"] == "2" and e["LD_LIBRARY_PATH"] == "/steam"
    assert "SYSTEM_LD_LIBRARY_PATH" not in e and "PRESSURE_VESSEL_FILESYSTEMS_RO" not in e


def test_only_the_desktop_starts_with_it():
    """Steam's environment goes to its web pages and to every program that it starts. With Freedreno, SteamVR's web pages stalled for 38 s and
    Steam's were drawn wrong (docs/freedreno-kgsl.md, 2026-12-27)."""
    users = [f for f in sorted(os.listdir(os.path.join(ROOT, "device")))
             if os.path.isfile(os.path.join(ROOT, "device", f)) and "quest1-freedreno" in _read("device/" + f)]
    assert users == ["holo-freedreno.sh", "steamos-nested-desktop"]
    desktop = _read("device/steamos-nested-desktop")
    # q1desktop, which draws through Meta's Vulkan driver, is started before
    assert desktop.index("/usr/local/bin/q1desktop") < desktop.index("gl=/usr/local/bin/quest1-freedreno-run")
    assert "setsid $gl dbus-run-session startplasma-wayland" in desktop
    assert "rm -f /etc/ld.so.conf.d/00-quest1-freedreno.conf" in _read("device/holo-freedreno.sh")
    assert "holo-freedreno.sh install" in _read("device/install-image.sh")


def test_both_recipes_build_the_same_mesa():
    def recipe(rel):
        text = _read(rel)
        options = re.search(r"meson setup build((?: \\\n|.)*?-Dgallium-drivers=freedreno(?:\\\n|.)*)", text)[1]
        return re.search(r"MESA_VER=([\d.]+)", text)[1], re.search(r"MESA_SHA256=(\w+)", text)[1], sorted(re.findall(r"-D\S+", options))
    build = _read("tools/build-native.sh")
    assert recipe("src/freedreno-mesa/build.sh") == recipe("tools/build-native.sh")
    assert "quest1-mesa-kgsl.patch" in build and "--prefix=/opt/quest1-freedreno" in build
