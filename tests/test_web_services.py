"""SteamVR's web UI runs its sound service in its own process (device/holo-steamvr.sh; Steam's: src/memtrim/test_fewprocs.c)."""
import subprocess
import sys

import pytest

from test_settings_page import RENDERER, RENDERER_FILE, install_controls

# the lines of SteamVR's vrwebhelper.sh that our edits look for, around a program that only says what it was given
SCRIPT = """#!/bin/bash
SCRIPT_DIR=.
cd "${SCRIPT_DIR}"
if ! timeout 1s xset q &>/dev/null; then
\ttrue
fi
exec ./vrwebhelper "$@"
"""


@pytest.mark.skipif(sys.platform == "win32", reason="needs bash")
def test_the_script_asks_for_it(root, tmp_path):
    for name, text in {"bin/linuxarm64/vrcompositor-launcher.sh": "QUEST1_STEAMVR_COMPAT libquest1_texhold", RENDERER_FILE: RENDERER,
                       "bin/vrwebhelper/linuxarm64/vrwebhelper.sh": SCRIPT,
                       "resources/safe_mode_driver_whitelist.json": '{"drivers": ["quest1"]}'}.items():
        p = tmp_path / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(text.encode())
    web = tmp_path / "bin/vrwebhelper/linuxarm64"
    (web / "vrwebhelper").write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
    (web / "vrwebhelper").chmod(0o755)
    for _ in range(2):  # an update runs it again
        r = install_controls(root, tmp_path)
        assert r.returncode == 0, r.stdout + r.stderr
        r = subprocess.run(["bash", "vrwebhelper.sh", "-lang=en_us", "a b"], cwd=web, capture_output=True, text=True, timeout=60)
        assert r.stdout.splitlines() == ["-lang=en_us", "a b", "--disable-features=AudioServiceOutOfProcess"], r.stderr
