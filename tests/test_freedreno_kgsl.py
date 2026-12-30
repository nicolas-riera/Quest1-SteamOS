"""Host-runnable checks for the Freedreno-on-KGSL Mesa patch and device integration. What the patched Mesa does with a window's frames is
looked at without a headset by src/freedreno-mesa/fake (it needs the built Mesa and an X server, so it is not run from here)."""
import os
import re
import shutil
import subprocess
import sys

import pytest

from conftest import find_compiler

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


def _posix():
    sh = shutil.which("sh")
    if not sh or os.name == "nt":
        pytest.skip("needs a POSIX shell")
    return sh


def _heredoc(rel, target):
    """A script that a device/ script writes, as it is on the headset."""
    return re.search(r"cat > %s <<'EOF'\n(.*?\n)EOF\n" % re.escape(target), _read(rel), re.S)[1]


def _environment(out):
    return dict(line.split("=", 1) for line in out.splitlines() if "=" in line)


def _wrapper(tmp_path):
    """quest1-freedreno-run, with the library's folder and the GPU's node in tmp_path."""
    text = _heredoc("device/holo-freedreno.sh", "/usr/local/bin/quest1-freedreno-run.new")
    script = tmp_path / "quest1-freedreno-run"
    script.write_text(text.replace("/opt/quest1-freedreno", str(tmp_path / "opt")).replace("/dev/kgsl-3d0", str(tmp_path / "kgsl")))
    script.chmod(0o755)
    return str(script)


def _run(tmp_path, **env):
    """What quest1-freedreno-run gives a program."""
    sh = _posix()
    return _environment(subprocess.run([sh, _wrapper(tmp_path), sh, "-c", "env; echo args=$#", "x", "a b", "c"],
                                       env=dict({"PATH": os.environ["PATH"]}, **env), capture_output=True, text=True, check=True).stdout)


@pytest.fixture
def installed(tmp_path):
    (tmp_path / "opt/lib").mkdir(parents=True)
    (tmp_path / "opt/lib/libEGL_mesa.so.0").touch()
    (tmp_path / "kgsl").touch()
    return tmp_path


NO = ["QUEST1_FREEDRENO=0", "LIBGL_ALWAYS_SOFTWARE=1", "LIBGL_ALWAYS_SOFTWARE=true", "no library", "no GPU"]


def _refuse(installed, why):
    if "=" in why:
        return dict([why.split("=")])
    (installed / ("opt/lib/libEGL_mesa.so.0" if why == "no library" else "kgsl")).unlink()
    return {}


def test_a_program_started_with_it_gets_the_gpu(installed):
    lib = str(installed / "opt/lib")
    e = _run(installed, LD_LIBRARY_PATH="/shim:/steam", PRESSURE_VESSEL_FILESYSTEMS_RO="/system:/opt/hybris")
    assert e["args"] == "2"
    assert e["LD_LIBRARY_PATH"] == "/shim:/steam:" + lib
    # a game's container: where its start script looks for OpenGL, and what games need of Android stays shown
    assert e["SYSTEM_LD_LIBRARY_PATH"] == lib
    assert e["PRESSURE_VESSEL_FILESYSTEMS_RO"] == "/system:/opt/hybris:" + str(installed / "opt")
    # a path that a Flatpak started from there would not have in its sandbox
    assert not [k for k in e if "EGL" in k or k.startswith("LIBGL")]
    assert _run(installed)["LD_LIBRARY_PATH"] == lib
    # started with it twice (Desktop mode, from Steam)
    assert _run(installed, **{k: v for k, v in e.items() if "LD_" in k or "PRESSURE" in k})["LD_LIBRARY_PATH"] == "/shim:/steam:" + lib


@pytest.mark.parametrize("why", NO)
def test_a_program_keeps_the_system_s_mesa(installed, why):
    """Ours has no software renderer to fall back to: without the GPU it must not be in the way, nor what an earlier start gave."""
    before = _run(installed, LD_LIBRARY_PATH="/shim:/steam", PRESSURE_VESSEL_FILESYSTEMS_RO="/system")
    refused = _refuse(installed, why)
    for given in (dict(LD_LIBRARY_PATH="/shim:/steam", PRESSURE_VESSEL_FILESYSTEMS_RO="/system"),
                  {k: before[k] for k in ("LD_LIBRARY_PATH", "SYSTEM_LD_LIBRARY_PATH", "PRESSURE_VESSEL_FILESYSTEMS_RO")}):
        e = _run(installed, **given, **refused)
        assert e["args"] == "2" and e["LD_LIBRARY_PATH"] == "/shim:/steam" and e["PRESSURE_VESSEL_FILESYSTEMS_RO"] == "/system"
        assert "SYSTEM_LD_LIBRARY_PATH" not in e
    assert "LD_LIBRARY_PATH" not in _run(installed, **refused)


def _steam(installed, **env):
    """The environment that steam-q1 gives Steam, with Steam and our folders in installed."""
    if not shutil.which("bash") or os.name == "nt":
        pytest.skip("needs bash")
    home, own = installed / "home", installed / "bin"
    steam = home / ".local/share/Steam"
    (steam / "steamrtarm64").mkdir(parents=True)
    own.mkdir()
    (steam / "config").mkdir()
    (steam / "config/loginusers.vdf").write_text('"AccountName"')
    _wrapper(installed)
    (installed / "quest1-freedreno-run").rename(own / "quest1-freedreno-run")
    for path, text in ((steam / "steamrtarm64/steam", "#!/bin/sh\nenv\n"), (own / "q1-steam-update", "#!/bin/sh\nexit 1\n")):
        path.write_text(text)
        path.chmod(0o755)
    script = installed / "steam-q1"
    script.write_text(_heredoc("device/holo-steam-session.sh", "/usr/local/bin/steam-q1").replace("/usr/local/bin/", str(own) + "/")
                      .replace("/home/steamos", str(home)).replace("/etc/steamos-oobe-image", str(installed / "none")))
    unit = re.search(r"cat > /etc/systemd/system/steam\.service <<'EOF'\n(.*?)\nEOF", _read("device/holo-steam-session.sh"), re.S)[1]
    service = dict(v.split("=", 1) for line in re.findall(r'^Environment=(.*)$', unit, re.M)
                   for v in ([line[1:-1]] if line[0] == '"' else line.split()))
    r = subprocess.run(["bash", str(script), "-gamepadui"], capture_output=True, text=True, timeout=60,
                       env=dict(service, PATH=os.environ["PATH"], HOME=str(home), **env))
    assert r.returncode == 0, r.stderr
    return _environment(r.stdout), str(steam / "steamrtarm64"), service


def test_steam_starts_with_it_behind_the_vulkan_shim(installed):
    e, runtime, service = _steam(installed)
    lib = str(installed / "opt/lib")
    assert e["LD_LIBRARY_PATH"] == ":".join(["/usr/local/lib/quest1-vk-steam", runtime, lib])
    assert e["SYSTEM_LD_LIBRARY_PATH"] == lib
    assert e["PRESSURE_VESSEL_FILESYSTEMS_RO"].split(":") == ["/system", "/vendor", "/apex", "/opt/hybris", str(installed / "opt")]
    # emptied, it froze the headset twice
    assert "-GL_EXT_memory_object " in e["MESA_EXTENSION_OVERRIDE"] and e["MESA_EXTENSION_OVERRIDE"] == service["MESA_EXTENSION_OVERRIDE"]
    # Steam's pages stay on Vulkan
    assert e["STEAM_CEF_GPU_CMD_PREFIX"] == "steam-webhelper-gpu" and e["QUEST1_VK_REDIRECT"] == "/usr/local/lib/quest1-vk-steam/libvulkan.so.1"


@pytest.mark.parametrize("why", NO)
def test_steam_starts_as_before_without_it(installed, why):
    e, runtime, _ = _steam(installed, **_refuse(installed, why))
    assert e["LD_LIBRARY_PATH"] == "/usr/local/lib/quest1-vk-steam:" + runtime and "SYSTEM_LD_LIBRARY_PATH" not in e
    assert e["PRESSURE_VESSEL_FILESYSTEMS_RO"] == "/system:/vendor:/apex:/opt/hybris"


def test_a_game_s_launch_options_can_say_no(tmp_path):
    """As Steam starts a game, "sh -c '<launch options>'", with the library that steam-q1 preloads: src/memtrim/quest1_glchoice.h."""
    cc = find_compiler("c")
    if not sys.platform.startswith("linux") or not cc:
        pytest.skip("needs Linux and a C compiler")
    c, so = tmp_path / "p.c", tmp_path / "p.so"
    c.write_text('#define _GNU_SOURCE\n#include "quest1_glchoice.h"\n#include <unistd.h>\n'
                 '__attribute__((constructor)) static void init(void)\n'
                 '{ char e[256] = {0}; if (readlink("/proc/self/exe", e, 255) > 0) glchoice_init(e); }\n')
    subprocess.run([*(cc if isinstance(cc, list) else [cc]), "-shared", "-fPIC", "-I", os.path.join(ROOT, "src/memtrim"), "-o", str(so), str(c)], check=True)
    lib = "/opt/quest1-freedreno/lib"
    env = dict(PATH=os.environ["PATH"], LD_PRELOAD=str(so), LD_LIBRARY_PATH="/shim:" + lib, SYSTEM_LD_LIBRARY_PATH=lib)
    for options, want in (("%s", "/shim:" + lib), ("QUEST1_FREEDRENO=0 %s", "/shim"), ("LIBGL_ALWAYS_SOFTWARE=1 %s", "/shim")):
        for command in ("sh -c 'env; true'", "env"):  # through a script, and at once
            out = subprocess.run(["sh", "-c", options % command], env=env, capture_output=True, text=True, check=True).stdout
            assert _environment(out)["LD_LIBRARY_PATH"] == want, (options, command)
    # the same constructor is in the library that Steam's processes load, before it leaves those that are not web pages alone
    text = _read("src/memtrim/quest1_memtrim.c")
    assert text.index("glchoice_init(exe);") < text.index('"steamwebhelper") != 0')
    assert "libquest1_memtrim.so" in _heredoc("device/holo-steam-session.sh", "/usr/local/bin/steam-q1")


def test_who_starts_with_it():
    """Steam and the desktop, each through quest1-freedreno-run. SteamVR's units are not among them: its web pages stalled for 38 s with it
    (docs/freedreno-kgsl.md, 2026-12-27)."""
    users = [f for f in sorted(os.listdir(os.path.join(ROOT, "device")))
             if os.path.isfile(os.path.join(ROOT, "device", f)) and "quest1-freedreno" in _read("device/" + f)]
    assert users == ["holo-freedreno.sh", "holo-steam-session.sh", "steamos-nested-desktop"]
    # its environment is in one place
    assert not [f for f in users[1:] if "/opt/quest1-freedreno" in _read("device/" + f)]
    desktop = _read("device/steamos-nested-desktop")
    # q1desktop, which draws through Meta's Vulkan driver, is started before
    assert desktop.index("/usr/local/bin/q1desktop") < desktop.index("gl=/usr/local/bin/quest1-freedreno-run")
    assert "setsid $gl dbus-run-session startplasma-wayland" in desktop
    # SteamVR's units take nothing over from Steam's service or from the user's session
    assert "steam.service.d" not in _read("device/holo-steamvr.sh") and "PassEnvironment" not in _read("device/holo-frame-mode.sh")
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
