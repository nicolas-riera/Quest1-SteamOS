#!/usr/bin/env python3
"""Offline Linux test of the exact helper, udev override and unit installed by holo-steam-session.sh."""
import os
from pathlib import Path
import subprocess
import tempfile

source = (Path(__file__).resolve().parents[1] / "device/holo-steam-session.sh").read_text(encoding="utf-8")


def installed(path):
    return source.split(f"cat > {path} <<'EOF'\n", 1)[1].split("\nEOF", 1)[0]


# 2026-12-18: video32/video33 must skip v4l_id (its open blocks the udev event on the venus firmware) before
# the IMPORT{program}="v4l_id $devnode" line, while the rest of the rule file stays. The camera nodes skip
# v4l_id too (its QUERYCAP raises a kernel WARNING stack dump on them), but keep path_id and the by-path links.
v4l = installed("/etc/udev/rules.d/60-persistent-v4l.rules")
assert 'KERNEL=="video32|video33", GOTO="persistent_v4l_end"' in v4l
assert v4l.index('KERNEL=="video32|video33"') < v4l.index('IMPORT{program}="v4l_id $devnode"')
assert 'KERNEL=="video*", GOTO="persistent_v4l_no_id"' in v4l
assert v4l.index('KERNEL=="video*", GOTO="persistent_v4l_no_id"') < v4l.index('IMPORT{program}="v4l_id $devnode"')
assert v4l.index('IMPORT{program}="v4l_id $devnode"') < v4l.index('LABEL="persistent_v4l_no_id"')
assert v4l.index('LABEL="persistent_v4l_no_id"') < v4l.index('IMPORT{builtin}="path_id"')
assert 'IMPORT{program}="v4l_id $devnode"' in v4l
assert 'LABEL="persistent_v4l_end"' in v4l

helper_source = installed("/usr/local/bin/q1-video-nodes")
assert "udevadm trigger" not in helper_source
unit = installed("/etc/systemd/system/quest1-video-nodes.service")
assert "timeout -k 2 60 /usr/local/bin/q1-video-nodes" in unit

with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    helper = root / "q1-video-nodes"
    body = helper_source.replace("/dev/video", folder + "/video")
    helper.write_text(body)
    helper.chmod(0o755)
    command = unit.split("ExecStart=", 1)[1].splitlines()[0]
    command = command.replace("/usr/local/bin/q1-video-nodes", str(helper))
    command = command.replace(" 60 ", " 1 ")
    env = dict(os.environ, PATH=folder + ":/usr/bin:/bin")
    # Exercise the access checks as the invoking user. Never send real udev events.
    (root / "setpriv").write_text('''#!/bin/sh
[ "$1 $2 $3 $4" = "--reuid=steamos --regid=steamos --init-groups --" ] || exit 2
shift 4
exec "$@"
''')
    # Ownership changes are the service's root job; record them without touching /dev/null or /dev/zero.
    (root / "chgrp").write_text('#!/bin/sh\necho "chgrp $*" >> calls\n')
    (root / "chmod").write_text('#!/bin/sh\necho "chmod $*" >> calls\n')
    (root / "sleep").write_text('''#!/bin/sh
if [ -n "$CREATE_VIDEO33" ] && [ ! -e .sleep-ran ]; then
    touch .sleep-ran
    ln -s /dev/zero video33
fi
exec /bin/sleep "$@"
''')
    for name in ("setpriv", "chgrp", "chmod", "sleep"):
        (root / name).chmod(0o755)
    calls = root / "calls"

    def reset(create_nodes=True):
        for name in ("video32", "video33", "video-dec0", "video-enc0", ".sleep-ran"):
            p = root / name
            if p.is_symlink() or p.exists():
                p.unlink()
        calls.write_text("")
        if create_nodes:
            (root / "video32").symlink_to("/dev/null")
            (root / "video33").symlink_to("/dev/zero")

    def run(timeout=5, **extra):
        return subprocess.run(command, cwd=root, env=dict(env, **extra),
                              shell=True, timeout=timeout)

    def node(name):
        return (root / name).resolve()

    # Both aliases already point at the nodes: no ownership change or rewrite, and no wait.
    reset()
    (root / "video-dec0").symlink_to("video32")
    (root / "video-enc0").symlink_to("video33")
    result = run()
    assert result.returncode == 0, result
    assert calls.read_text() == "", calls.read_text()
    print("PASS already ready")

    # Nodes present but the aliases are missing: the helper sets permissions and creates them itself.
    reset()
    result = run()
    assert result.returncode == 0, result
    assert (root / "video-dec0").is_symlink() and (root / "video-dec0").readlink() == Path("video32")
    assert (root / "video-enc0").is_symlink() and (root / "video-enc0").readlink() == Path("video33")
    assert "chgrp video" in calls.read_text() and "chmod 0660" in calls.read_text(), calls.read_text()
    print("PASS aliases created without udev")

    # A wrong alias is corrected.
    reset()
    (root / "video-dec0").symlink_to("video33")
    (root / "video-enc0").symlink_to("video33")
    result = run()
    assert result.returncode == 0, result
    assert (root / "video-dec0").readlink() == Path("video32")
    print("PASS wrong decoder corrected")

    # Encoder node appears a moment later: the helper waits for it, then sets up.
    reset(create_nodes=False)
    (root / "video32").symlink_to("/dev/null")
    result = run(CREATE_VIDEO33="yes")
    assert result.returncode == 0, result
    assert (root / "video33").is_symlink()
    assert (root / "video-dec0").is_symlink() and (root / "video-enc0").is_symlink()
    print("PASS delayed encoder node")

    # A node that never appears hits the timeout and leaves no aliases behind.
    reset(create_nodes=False)
    result = run(timeout=3)
    assert result.returncode != 0, result
    assert not (root / "video-dec0").exists() and not (root / "video-enc0").exists()
    print("PASS missing nodes time out")

    # A non-device path also times out instead of succeeding or hanging past the ceiling.
    reset(create_nodes=False)
    (root / "video32").touch()
    (root / "video33").symlink_to("/dev/zero")
    result = run(timeout=3)
    assert result.returncode != 0, result
    print("PASS non-device times out")
