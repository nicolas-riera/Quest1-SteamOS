"""Dual boot groundwork (issue #72): file-backed SteamOS beside Horizon OS, the install guards, the initramfs selector
and its tiny menu. These tests never touch a headset, a real partition or a real boot slot."""
import os
import shutil
import subprocess
import sys

import pytest

from conftest import ROOT

sys.path.insert(0, os.path.join(ROOT, "installer"))
if sys.platform != "win32":
    import update  # noqa: E402 (update.py needs fcntl)
else:
    update = None
pytestmark = pytest.mark.skipif(update is None, reason="installer/update.py needs fcntl (not Windows)")


def ext4_file(path, size=2 << 20):
    with open(path, "wb") as f:
        f.truncate(size)
        f.seek(1080)
        f.write(b"\x53\xef")


def dual_tree(tmp_path, marker="layout.json", magic=True):
    d = tmp_path / "steamos"
    d.mkdir(parents=True)
    f = d / "holo.img"
    if magic:
        ext4_file(f)
    else:
        f.write_bytes(b"not an ext4 image")
    if marker:
        (d / marker).write_text('{"format": 1, "image": "holo.img", "size": 2097152}\n')
    return tmp_path


def test_dual_image_needs_its_versioned_marker_and_ext4(tmp_path):
    top = dual_tree(tmp_path)
    assert update.dual_layout(str(top))["image"] == "holo.img"
    assert update.dual_layout(str(top))["size"] == 2097152
    # a bare holo.img, an old marker, a marker without the image, or a non-ext4 file is never called a dual-boot image
    assert update.dual_layout(str(dual_tree(tmp_path / "a", magic=False))) is None
    assert update.dual_layout(str(dual_tree(tmp_path / "b", marker=""))) is None
    top = dual_tree(tmp_path / "c")
    (top / "steamos/layout.json").write_text('{"format": 2, "image": "holo.img"}\n')
    assert update.dual_layout(str(top)) is None


def test_guarded_format_refuses_a_dual_boot_headset_and_allows_horizon_only(tmp_path, monkeypatch):
    dev = tmp_path / "userdata"
    dev.write_bytes(b"Android data")
    monkeypatch.setattr(update, "label", lambda p: "data")
    monkeypatch.setattr(update, "has_dual_layout", lambda p: True)
    with pytest.raises(update.Error, match="may hold both"):
        update.guarded_format(str(dev))
    # A stock, unlabelled userdata is refused too: that is what the guard exists to protect.
    monkeypatch.setattr(update, "label", lambda p: "")
    with pytest.raises(update.Error, match="may hold both"):
        update.guarded_format(str(dev))
    # The check itself failing (dirty journal, read-only mount refused) is unknown, not "no dual layout":
    # the guard fails closed and refuses the format as well.
    monkeypatch.setattr(update, "has_dual_layout", lambda p: None)
    with pytest.raises(update.Error, match="may hold both"):
        update.guarded_format(str(dev))
    # The user's deliberate layout change (replace) formats it; and a Horizon-only userdata is allowed through.
    monkeypatch.setattr(update, "has_dual_layout", lambda p: True)
    update.guarded_format(str(dev), replace=True)
    monkeypatch.setattr(update, "has_dual_layout", lambda p: False)
    update.guarded_format(str(dev))


def test_format_device_only_formats_after_the_guard(tmp_path, monkeypatch):
    dev = tmp_path / "userdata"
    dev.write_bytes(b"\0" * 4096)
    calls = []
    monkeypatch.setattr(update, "label", lambda p: "")
    monkeypatch.setattr(update, "has_dual_layout", lambda p: False)
    monkeypatch.setattr(update, "run", lambda *a: calls.append(a))
    update.format_device(str(dev))
    assert calls and calls[0][0] == "mkfs.ext4"


def test_beside_image_refuses_too_small_and_nonempty_stale_dir(tmp_path, monkeypatch):
    (tmp_path / "steamos").mkdir()
    (tmp_path / "steamos/old").write_text("x")
    monkeypatch.setattr(update, "detect_layout", lambda dev, top=None: ("horizon", {}))
    with pytest.raises(update.Error, match="exists but is not a valid"):
        update.beside_image(str(tmp_path), 16.0)
    (tmp_path / "steamos/old").unlink()
    monkeypatch.setattr(update.sysroot, "free_space", lambda t: 1 << 40)
    with pytest.raises(update.Error, match="at least 16 GiB"):
        update.beside_image(str(tmp_path), 8.0)


def test_beside_image_resumes_its_own_leftovers_and_refuses_foreign_files(tmp_path, monkeypatch):
    monkeypatch.setattr(update, "detect_layout", lambda dev, top=None: ("horizon", {}))
    monkeypatch.setattr(update.sysroot, "free_space", lambda t: 1 << 40)
    seen = []

    def fake_mkfs(*a):
        seen.append(a)
        with open(a[-1], "r+b") as f:
            f.seek(1080)
            f.write(b"\x53\xef")

    monkeypatch.setattr(update, "run", fake_mkfs)
    monkeypatch.setattr(update, "posix_fallocate", lambda fd, size: None)
    d = tmp_path / "steamos"
    d.mkdir()
    # a cut write left holo.img.new and an unmarked, completed holo.img: both are ours to resume
    (d / "holo.img.new").write_bytes(b"partial")
    ext4_file(d / "holo.img")
    assert update.beside_image(str(tmp_path), 16.0) == str(d / "holo.img")
    assert not (d / "holo.img.new").exists()
    assert seen and seen[0][0] == "mkfs.ext4"
    with open(d / "layout.json") as f:
        assert '"format": 1' in f.read()

    # a foreign file in the folder is still refused
    (d / "not-ours").write_text("x")
    (d / "layout.json").unlink()
    with pytest.raises(update.Error, match="not a valid file-backed layout"):
        update.beside_image(str(tmp_path), 16.0)


def test_init_does_not_hand_a_steamos_labelled_userdata_to_android():
    init = open(os.path.join(ROOT, "initrd/init"), encoding="utf-8").read()
    # the label is read from the ext4 superblock: this initramfs has no blkid (busybox has no such applet)
    assert 'fs_label "$UD"' in init
    assert '"$(fs_label "$UD")" = steamos' in init
    # the whole-device check runs before the dual offer: a stale /data/data/steamos of an older layout must
    # not make the selector offer Horizon OS, whose choice would hand a SteamOS file system to Android
    label_check = init.index('whole_steamos /data || [ "$(fs_label')
    dual_check = init.index("dual_present; then")
    assert 0 < label_check < dual_check
    assert 'rmdir "$G/os_desc"' in init
    assert 'rm -f "$G/os_desc"' in init


def test_beside_image_creates_allocated_image_and_marker(tmp_path, monkeypatch):
    monkeypatch.setattr(update, "detect_layout", lambda dev, top=None: ("horizon", {}))
    monkeypatch.setattr(update.sysroot, "free_space", lambda t: 1 << 40)
    allocated = []
    monkeypatch.setattr(update, "posix_fallocate", lambda fd, size: allocated.append(size))
    seen = []

    def fake_mkfs(*a):
        seen.append(a)
        p = a[-1]
        with open(p, "r+b") as f:
            f.seek(1080)
            f.write(b"\x53\xef")

    monkeypatch.setattr(update, "run", fake_mkfs)
    # 16 GiB sparse file is cheap on ext4/tmpfs; the marker is written only after the image exists
    path = update.beside_image(str(tmp_path), 16.0)
    assert path == str(tmp_path / "steamos/holo.img")
    assert os.path.getsize(path) == 16 << 30
    assert allocated == [16 << 30] and seen and seen[0][0] == "mkfs.ext4"
    with open(tmp_path / "steamos/layout.json") as f:
        assert '"format": 1' in f.read()


def test_init_selector_has_one_shot_last_choice_and_horizon_handoff():
    init = open(os.path.join(ROOT, "initrd/init"), encoding="utf-8").read()
    assert "dual_oneshot" in init and "dual_save" in init and "boot_horizon" in init
    assert "rm -f \"$DUAL_DIR/boot-next\"" in init
    # the selector runs only in holo mode, before the root is mounted
    assert init.index("# --- dual boot selection") < init.index("phase discover-start")
    # no partition, slot or misc write is in the selector or handoff
    block = init[init.index("# --- dual-boot selector"):init.index("# --- display smoke test")]
    for bad in ("gpt", "fastboot", "set_active"):
        assert bad not in block, bad
    # the handoff reads the active slot's system partition; it never writes a partition
    assert "mount -t ext4 -o ro,noload" in block
    # horizon mounts the active slot read-only, unmounts the initramfs mounts, then switch_root
    handoff = init[init.index("boot_horizon()"):init.index("# Is this a headset")]
    assert "mount -t ext4 -o ro,noload" in handoff
    assert "umount /dev" in handoff and "exec switch_root /newroot /init" in handoff


@pytest.mark.skipif(sys.platform != "linux" or not shutil.which("gcc"), reason="needs Linux headers and gcc")
def test_bootmenu_exit_codes_and_timeout(tmp_path):
    src = os.path.join(ROOT, "initrd/q1bootmenu.c")
    out = tmp_path / "menu"
    subprocess.run(["gcc", "-std=gnu11", "-O2", "-DMENU_TIMEOUT_MS=50", "-DINPUT_DIR=\"/nonexistent\"",
                    "-DFB_PATH=\"/nonexistent\"", "-DFB_TRIES=1", "-o", str(out), src], check=True)
    assert subprocess.run([str(out), "steamos"], input=b"steamos\n", timeout=3).returncode == 0
    assert subprocess.run([str(out), "horizon"], input=b"steamos\n", timeout=3).returncode == 0
    assert subprocess.run([str(out), "steamos"], input=b"horizon\n", timeout=3).returncode == 1
    assert subprocess.run([str(out), "horizon"], input=b"horizon\n", timeout=3).returncode == 1
    assert subprocess.run([str(out), "steamos"], input=b"", timeout=3).returncode == 2


def test_agent_refuses_wipe_on_file_backed_headset_and_accepts_beside(monkeypatch):
    import argparse
    import threading
    from http.server import ThreadingHTTPServer
    import agent, remote
    monkeypatch.setattr(agent, "LEDS", "/nonexistent")
    monkeypatch.setattr(agent, "A", argparse.Namespace(userdata="/dev/null", tunnel=False, args=""))
    before = dict(agent.system)
    before_state = dict(agent.state)
    before_lines = list(agent.lines)
    agent.system.clear()
    agent.system.update(system="both", layout="file", horizon={"build": "x", "date": "1"})
    agent.state.clear()
    agent.state.update(job=None, state="idle", rc=None)
    agent.lines.clear()
    calls = []
    monkeypatch.setattr(agent, "start_job", lambda name, *a, **k: calls.append((name, a, k)) or True)
    srv = ThreadingHTTPServer(("127.0.0.1", 0), agent.H)
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    try:
        ag = remote.Agent("http://127.0.0.1:%d" % srv.server_port)
        with pytest.raises(RuntimeError, match="409"):
            ag.json("POST", "/install", {"wipe": True, "logs": "off"})
        with pytest.raises(RuntimeError, match="409"):
            ag.json("POST", "/stock", {"wipe": True})
        with pytest.raises(RuntimeError, match="409"):
            ag.json("POST", "/restore", {"wipe": True})
        with pytest.raises(RuntimeError, match="409"):
            ag.json("GET", "/parts")
        assert ag.json("POST", "/install", {"mode": "beside", "size": 20, "logs": "off"})["state"] == "running"
        assert calls and calls[-1][0] == "install" and calls[-1][1][:4] == ("fresh", "--beside", "--size", "20.0")
        # A deliberate switch from beside to whole-device is accepted with replace=true.
        agent.state.update(job=None, state="idle", rc=None)
        agent.system.update(system="both", layout="file")
        assert ag.json("POST", "/install", {"wipe": True, "replace": True, "logs": "off"})["state"] == "running"
        assert calls[-1][1][:3] == ("fresh", "--accept-wipe", "--replace")
    finally:
        srv.shutdown()
        srv.server_close()
        agent.system.clear()
        agent.system.update(before)
        agent.state.clear()
        agent.state.update(before_state)
        agent.lines.clear()
        agent.lines.extend(before_lines)


@pytest.mark.skipif(not shutil.which("sh"), reason="needs POSIX sh")
def test_init_dual_choice_helpers(tmp_path):
    """The initramfs helpers: one-shot choice is consumed; the saved choice is validated and written atomically."""
    init = open(os.path.join(ROOT, "initrd/init"), encoding="utf-8").read()
    body = init[init.index("DUAL_DIR="):init.index("# Start Horizon OS")]
    body = body.replace("/data/steamos", str(tmp_path))
    (tmp_path / "boot-next").write_text("horizon\n")
    script = body + '\nprintf "%s|" "$(dual_oneshot)"; [ -e "$DUAL_DIR/boot-next" ] && echo STILL || echo GONE; dual_save steamos; dual_saved\n'
    r = subprocess.run(["sh", "-ec", script], capture_output=True, text=True, timeout=10)
    assert r.returncode == 0, r.stderr
    assert r.stdout.splitlines() == ["horizon|GONE", "steamos"]
    # invalid content is ignored, never executed or passed to the boot branch
    (tmp_path / "boot-next").write_text("../../etc/passwd\n")
    r = subprocess.run(["sh", "-ec", body + '\nprintf "X%sY\\n" "$(dual_oneshot)"'], capture_output=True, text=True, timeout=10)
    assert r.stdout.strip() == "XY"
