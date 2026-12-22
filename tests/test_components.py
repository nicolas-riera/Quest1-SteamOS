"""Checks of the component manifest (tests/components.py), and the compile checks it lists.

- every code file of the repository belongs to a component: a new folder fails here until it has an entry;
- every test a component lists exists, and each native one is in tests/test_native.py;
- every file tools/build-native.sh compiles belongs to a component;
- each component that builds on a PC compiles (-fsyntax-only, the host's compiler): "host" ones on Linux, "sdk" ones
  when Q1_SDK_DIR holds the public headers (openvr/headers, OpenXR-SDK/include, Vulkan-Headers/include), "go" when
  Go is installed. Skipped, never failed, for what the PC lacks.
"""
import os
import re
import shutil
import subprocess
import sys

import pytest

from conftest import ROOT, find_compiler
from components import CHECKED, COMPONENTS, NOT_CODE, owner
from test_native import NATIVE


def tracked_files():
    try:
        r = subprocess.run(["git", "ls-files"], cwd=ROOT, capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.SubprocessError):
        r = None
    if not r or r.returncode:
        pytest.skip("not a git checkout")
    return r.stdout.splitlines()


def test_every_code_file_has_a_component():
    orphans = [f for f in tracked_files()
               if f.startswith(CHECKED) and not f.startswith(NOT_CODE) and not f.endswith(".md") and owner(f) is None]
    assert not orphans, "no component in tests/components.py owns: " + ", ".join(sorted(orphans)[:20])


def test_listed_tests_exist():
    missing = [(n, t) for n, c in COMPONENTS.items() for t in c["tests"] if not os.path.exists(os.path.join(ROOT, t))]
    assert not missing, missing


def test_native_tests_are_run():
    native = {s for s, _, _ in NATIVE}
    listed = {t for c in COMPONENTS.values() for t in c["tests"] if t.endswith((".c", ".cpp"))}
    # a native test listed by a component and not built by test_native.py is never run
    assert listed <= native | {"src/q1track/q1room_test.c"}, sorted(listed - native)


def test_build_native_files_have_a_component():
    with open(os.path.join(ROOT, "tools", "build-native.sh"), encoding="utf-8") as f:
        text = f.read()
    built = set(re.findall(r"\b([a-z0-9_-]+/[A-Za-z0-9_./-]+\.(?:c|cpp))\b", text))
    built = {b if b.startswith(("src/", "initrd/")) else "src/" + b for b in built}  # ("$R/src/..." and, from src, "...")
    orphans = [b for b in built if os.path.exists(os.path.join(ROOT, b)) and owner(b) is None]
    assert not orphans, orphans


def sdk_flags():
    d = os.environ.get("Q1_SDK_DIR")
    if not d:
        return None
    inc = [os.path.join(d, "openvr", "headers"), os.path.join(d, "OpenXR-SDK", "include"),
           os.path.join(d, "Vulkan-Headers", "include")]
    return ["-I" + i for i in inc] if all(os.path.isdir(i) for i in inc) else None


BUILDS = [(n, e, f) for n, c in sorted(COMPONENTS.items()) if c["build"] in ("host", "sdk")
          for e, f in c.get("entries", [])]


@pytest.mark.parametrize("name,entry,flags", BUILDS, ids=["%s:%s" % (n, os.path.basename(e)) for n, e, _ in BUILDS])
def test_compiles(name, entry, flags):
    c = COMPONENTS[name]
    if not sys.platform.startswith("linux"):
        pytest.skip("the headset's code needs Linux headers (linux/*.h, glibc)")
    extra = []
    if c["build"] == "sdk":
        extra = sdk_flags()
        if extra is None:
            pytest.skip("set Q1_SDK_DIR to the public OpenVR, OpenXR and Vulkan headers")
    cc = find_compiler(c["lang"])
    if not cc:
        pytest.skip("no %s compiler" % c["lang"])
    flags = [f if not f.startswith("-I") else "-I" + os.path.join(ROOT, f[2:]) for f in flags]
    src = os.path.join(ROOT, entry)
    r = subprocess.run([cc, "-fsyntax-only", "-w", "-I", os.path.dirname(src), *flags, *extra, src],
                       capture_output=True, text=True, timeout=300)
    assert r.returncode == 0, r.stderr[-3000:]


def test_app_builds(tmp_path):
    """The Windows app (app/) vets and builds for Windows on any PC with Go. build.sh fetches Google's platform-tools
    into app/platform-tools (never committed) and the app embeds them: a copy of app/ gets an empty stand-in."""
    go = shutil.which("go")
    if not go:
        pytest.skip("no Go")
    app = tmp_path / "app"
    shutil.copytree(os.path.join(ROOT, "app"), str(app), ignore=shutil.ignore_patterns("platform-tools", "*.exe"))
    (app / "platform-tools").mkdir()
    (app / "platform-tools" / "NOTICE.txt").write_text("stand-in for the test\n", encoding="utf-8")
    env = dict(os.environ, GOOS="windows", GOARCH="amd64", CGO_ENABLED="0")
    for cmd in (["vet", "./..."], ["build", "-o", str(tmp_path / "app.exe"), "."]):
        r = subprocess.run([go, *cmd], cwd=str(app), capture_output=True, text=True, timeout=900, env=env)
        assert r.returncode == 0, r.stderr[-3000:]
