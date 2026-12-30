"""What src/ builds is in the archive of binaries, and what the archive holds is installed (docs/updates.md, "Parity").

Several times a program ran on the development headset only, built or copied there by hand: Encore was announced while no
install had it (2026-12-25), the WMR shim was built by hand and preloaded by a file made by hand (2026-12-19). These
checks read tools/build-native.sh and device/*.sh; the image checks (tools/ci/image_tests.py --native) then look for each
file of the archive in an installed system.
"""
import glob
import os
import re

from conftest import ROOT

# folders of src/ with C or C++ sources that no headset gets, and why
NOT_SHIPPED = {
    "frameid": "an experiment on Steam's own checks, built by its build.sh",
    "lsetest": "a test of the kernel's LSE emulation",
    "mdptest": "a test of the display controller",
    "q1grid": "the lens calibration grid, built on the headset when calibrating",
    "q1sense": "headers that the SteamVR driver includes, and their tests",
    "qcam": "a camera grabber for development (qcam/build.sh)",
    "sbimu": "a SyncBoss IMU reader for development",
    "sbinput": "a SyncBoss controller reader for development",
    "vdectest": "the video decoder's test program",
    "vk13": "Vulkan 1.2/1.3 for applications, not installed yet (docs/vulkan13.md: started by hand)",
}
# files of the archive that no script names: found by where they are
FOUND_BY_PLACE = {"driver_quest1.so": "SteamVR loads it by driver.vrdrivermanifest"}


def read(*p):
    with open(os.path.join(ROOT, *p), encoding="utf-8", errors="replace") as f:
        return f.read()


def build_native():
    return read("tools", "build-native.sh").replace("\\\n", " ")


def outputs(script):
    """The files build-native.sh writes into the archive's folders ($D, the driver's $V)."""
    return {m.group(1) for m in re.finditer(r'(?:-o|install -D(?:m755)?(?: -m 755)?[^\n]*?|\bcp \$D/\S+)\s+"?\$[DV]/([^\s"]+)',
                                            script)}


def device_text():
    return "".join(read(os.path.relpath(f, ROOT)) for f in sorted(glob.glob(os.path.join(ROOT, "device", "*")))
                   if os.path.isfile(f))


def unbuilt(script, folders):
    return sorted(d for d in folders if d not in NOT_SHIPPED and not re.search(r"(?<![\w-])%s(?![\w-])" % re.escape(d), script))


def source_folders():
    out = []
    for d in sorted(os.listdir(os.path.join(ROOT, "src"))):
        for _, _, names in os.walk(os.path.join(ROOT, "src", d)):
            if any(n.endswith((".c", ".cpp")) for n in names):
                out.append(d)
                break
    return out


def test_every_folder_of_sources_is_built_into_the_archive():
    assert not unbuilt(build_native(), source_folders()), \
        "built by no line of tools/build-native.sh (no headset gets it): add it there, or to NOT_SHIPPED with why"


def test_every_file_of_the_archive_is_installed_or_used():
    names = device_text() + "".join(read("installer", f) for f in ("parts.py", "update.py"))
    got = outputs(build_native())
    assert len(got) > 40, got  # the reading of the script still works
    unused = sorted(o for o in got if os.path.basename(o) not in names and os.path.basename(o) not in FOUND_BY_PLACE)
    assert not unused, "in the archive, and no script of device/ or installer/ names them: " + ", ".join(unused)


def produced(path, built, scripts):
    """Whether something puts a file or folder of this name there: the archive, or a line of a device script that writes it."""
    name = re.escape(os.path.basename(path))
    if any(os.path.basename(o) == os.path.basename(path) or o.startswith(path.lstrip("/") + "/") for o in built):
        return True
    return bool(re.search(r"(?m)^[^#\n]*(?:\binstall\b|\bcp\b|\bln\b|\bmv\b|\bcat\s*>|>|\bmkdir\b|\bG=|-o)\s[^\n]*%s(?![\w.-])" % name,
                          scripts) or re.search(r"(?m)^\s*G=\S*%s\s*$" % name, scripts))


def named(scripts):
    """Our own files under /usr/local that the device scripts name: programs, libraries they preload or start."""
    scripts = re.sub(r"(?m)^\s*(#|rm -f ).*$", "", scripts)  # a comment may name a hand's install; one taken away needs no maker
    found = re.findall(r"/usr/local/(?:lib|bin|sbin|libexec)/[\w./+-]*(?:q1|quest1|encore)[\w./+-]*", scripts)
    return {p.rstrip("./") for p in found if not p.endswith(".new")}


def test_every_program_and_library_of_ours_that_a_script_names_is_made():
    scripts, built = device_text(), outputs(build_native())
    # installed with several files to one folder, from a folder a variable names
    several = {"encore-engine", "encore-cli", "encore-setup.py", "android-api.txt", "java-classes.txt"}
    lines = build_native() + scripts
    missing = sorted(p for p in named(scripts) if not produced(p, built, scripts) and
                     not (os.path.basename(p) in several and os.path.basename(p) in lines))
    assert not missing, "named by a device script, made by nothing in the repository: " + ", ".join(missing)


def test_the_checks_see_a_fault():
    script = build_native()
    without = "\n".join(l for l in script.split("\n") if "memguard" not in l)
    assert unbuilt(without, ["memguard"]) == ["memguard"]
    assert not produced("/usr/local/lib/libquest1_byhand.so", outputs(script), device_text())
    assert "/usr/local/sbin/q1-byhand" in named("ExecStart=/usr/local/sbin/q1-byhand\n")
    assert not named("rm -f /usr/local/bin/quest1-of-before\n")
