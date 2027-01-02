"""Dual boot groundwork (issue #72): file-backed SteamOS beside Horizon OS, the install guards, the initramfs selector
and its tiny menu. These tests never touch a headset, a real partition or a real boot slot."""
import contextlib
import os
import shutil
import subprocess
import sys
import types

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
    # dual layout on the device: refused (the mount succeeds and detect_layout calls it "both")
    monkeypatch.setattr(update, "detect_layout", lambda d, top=None, *a, **k: ("both", {"dual": True, "image": "holo.img", "size": 2 << 20}))
    _mount_ok(monkeypatch)
    with pytest.raises(update.Error, match="may hold both"):
        update.guarded_format(str(dev))
    # A stock, unlabelled userdata with a valid dual marker is refused too: what the guard exists to protect.
    monkeypatch.setattr(update, "label", lambda p: "")
    with pytest.raises(update.Error, match="may hold both"):
        update.guarded_format(str(dev))
    # An ext4 that cannot be mounted read-only (dirty journal) is unknown: the guard fails closed and
    # refuses — a rw mount would replay its journal. Truly blank media (blkid sees no file system) is
    # the accepted wipe: --accept-wipe was given for exactly that, and tests/test_update.py depends on it.
    _mount_fail_no_blkid(monkeypatch)
    with pytest.raises(update.Error, match="may hold both"):
        update.guarded_format(str(dev))
    _mount_fail(monkeypatch)
    update.guarded_format(str(dev))  # blkid sees nothing: blank, the wipe the user accepted
    # The user's deliberate layout change (replace) formats it; and a Horizon-only userdata is allowed through.
    _mount_ok(monkeypatch)
    update.guarded_format(str(dev), replace=True)
    monkeypatch.setattr(update, "detect_layout", lambda d, top=None, *a, **k: ("horizon", {"layout": "horizon"}))
    update.guarded_format(str(dev))


def _mount_ok(monkeypatch):
    class FakeRun:
        def __call__(self, cmd, *a, **k):
            return types.SimpleNamespace(returncode=0)
    monkeypatch.setattr(update.subprocess, "run", FakeRun())
    monkeypatch.setattr(update.sysroot, "is_mount", lambda t: False)


def _mount_fail(monkeypatch):
    """A read-only mount that fails with no file system on the device (blkid rc=1): blank media."""
    class FailRun:
        def __call__(self, cmd, *a, **k):
            if cmd and cmd[0] == "blkid":
                return types.SimpleNamespace(returncode=1)  # no file system at all
            rc = 1 if "mount" in cmd and "ro,noload" in cmd else 0
            return types.SimpleNamespace(returncode=rc)
    monkeypatch.setattr(update.subprocess, "run", FailRun())
    monkeypatch.setattr(update.sysroot, "is_mount", lambda t: False)


def _mount_fail_no_blkid(monkeypatch):
    """An ext4 that cannot be mounted read-only (blkid sees it, the mount fails): the one case the
    format guard refuses for unreadability. Blank media (blkid sees nothing) is the accepted wipe."""
    class FailRun:
        def __call__(self, cmd, *a, **k):
            if cmd and cmd[0] == "blkid":
                return types.SimpleNamespace(returncode=0)  # an ext4 is there
            rc = 1 if "mount" in cmd and "ro,noload" in cmd else 0
            return types.SimpleNamespace(returncode=rc)
    monkeypatch.setattr(update.subprocess, "run", FailRun())
    monkeypatch.setattr(update.sysroot, "is_mount", lambda t: False)


def test_format_device_only_formats_after_the_guard(tmp_path, monkeypatch):
    dev = tmp_path / "userdata"
    dev.write_bytes(b"\0" * 4096)
    calls = []
    monkeypatch.setattr(update, "label", lambda p: "")
    monkeypatch.setattr(update, "detect_layout", lambda d, top=None, *a, **k: ("horizon", {"layout": "horizon"}))
    _mount_ok(monkeypatch)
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
    # the stdin escape hatch is built only into the test binary (Q1_MENU_TEST): the shipped one has no
    # pipe to answer, and a regression that turned it back on would fail this test's last line
    subprocess.run(["gcc", "-std=gnu11", "-O2", "-DQ1_MENU_TEST", "-DMENU_TIMEOUT_MS=50", "-DINPUT_DIR=\"/nonexistent\"",
                    "-DFB_PATH=\"/nonexistent\"", "-DFB_TRIES=1", "-o", str(out), src], check=True)
    assert subprocess.run([str(out), "steamos"], input=b"steamos\n", timeout=3).returncode == 0
    assert subprocess.run([str(out), "horizon"], input=b"steamos\n", timeout=3).returncode == 0
    assert subprocess.run([str(out), "steamos"], input=b"horizon\n", timeout=3).returncode == 1
    assert subprocess.run([str(out), "horizon"], input=b"horizon\n", timeout=3).returncode == 1
    assert subprocess.run([str(out), "steamos"], input=b"", timeout=3).returncode == 2
    # without Q1_MENU_TEST (the shipped build): stdin is nobody's to answer. With no key devices in the
    # test tree either, the menu says so (exit 2) and the caller keeps the saved choice — it never read
    # the piped "horizon" as a choice.
    plain = tmp_path / "menu-plain"
    subprocess.run(["gcc", "-std=gnu11", "-O2", "-DMENU_TIMEOUT_MS=50", "-DINPUT_DIR=\"/nonexistent\"",
                    "-DFB_PATH=\"/nonexistent\"", "-DFB_TRIES=1", "-o", str(plain), src], check=True)
    assert subprocess.run([str(plain), "steamos"], input=b"horizon\n", timeout=3).returncode == 2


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


def test_look_returns_two_tuples_on_every_whole_device_path(tmp_path, monkeypatch):
    """Regression (a602212e and its 4-tuple bug): look() unpacks 2, look_with_layout() must return 3 on all
    its paths. The fresh-State path returned 4 once; nothing failed then, because every test mocked around
    this branch. Made with a fake sysroot so no loop device is needed."""
    import types

    class FakeSr:
        def __init__(self, fresh):
            self.d = {"fresh": True} if fresh else {}
            self._cur = None
        def current(self):
            return self._cur
        def info(self, vid):
            return {"commit": "a" * 40, "release": "4-1"}
        def get(self, key):
            return self.d.get(key)
        def valid(self, vid):
            return False
        work = "/tmp/fake-sr-work"

    calls = []
    monkeypatch.setattr(update, "labelled", lambda sr: False)
    # State(sr).d.get("fresh") is the resumable mark: a State whose d says fresh
    monkeypatch.setattr(update, "State", lambda sr: types.SimpleNamespace(d={"fresh": True}))
    monkeypatch.setattr(update, "looked_at", lambda dev: _fake_look(calls, FakeSr(True)))
    kind, more, layout = update.look_with_layout("/dev/null")
    assert (kind, layout) == ("partial", "whole")
    assert update.look("/dev/null") == ("partial", {})
    # and a current version (a started system) is the "steamos" 3-tuple
    sr2 = FakeSr(False)
    sr2._cur = "1-a1a1a1a"
    sr2.info = lambda vid: {"commit": "a" * 40, "release": "4-1"}
    monkeypatch.setattr(update, "looked_at", lambda dev: _fake_look(calls, sr2))
    monkeypatch.setattr(update, "previous", lambda sr: None)
    monkeypatch.setattr(update, "never_ran", lambda sr: False)
    kind, more, layout = update.look_with_layout("/dev/null")
    assert (kind, layout) == ("steamos", "whole")
    assert more["version"] == "1-a1a1a1a"


def _fake_look(calls, sr):
    import contextlib
    @contextlib.contextmanager
    def cm(*args):
        calls.append(args)
        yield sr
    return cm()


def test_bootimg_slot_searches_both_slots_and_survives_an_unreadable_one(tmp_path, monkeypatch):
    """bootimg.slot() must find the selector in boot_b when boot_a has none, and must not raise when one
    slot cannot be read (a half-written image of Meta's updater's)."""
    import bootimg
    import struct, gzip
    parts = tmp_path

    def image(with_selector):
        rd = b"etc/holo-mode\x00bin/q1bootmenu\x00dual_saved\x00TRAILER!!!\x00" if with_selector else b"nothing here"
        gz = gzip.compress(rd, mtime=0)
        img = bytearray(4096)
        img[:8] = b"ANDROID!"
        struct.pack_into("<10I", img, 8, 0, 0, len(gz), 0, 0, 0, 0, 4096, 0, 0)
        img[4096:4096 + len(gz)] = gz
        return bytes(img)

    monkeypatch.setattr(bootimg, "PARTS", str(parts))
    monkeypatch.setattr(bootimg, "cmdline_slot", lambda: "a")
    # stock boot_a, selector in boot_b: found (Meta's updater writes the slot that did not boot)
    (parts / "boot_a").write_bytes(image(False))
    (parts / "boot_b").write_bytes(image(True))
    assert bootimg.slot() == image(True)
    # neither slot has a selector: None
    (parts / "boot_b").write_bytes(image(False))
    assert bootimg.slot() is None
    # boot_a unreadable: skipped, not fatal, boot_b's non-selector image still answered None
    monkeypatch.setattr(bootimg, "read", lambda p, n=None: (_ for _ in ()).throw(OSError("half written")) if str(p).endswith("boot_a") else image(False))
    (parts / "boot_a").write_bytes(image(False))
    assert bootimg.slot() is None
    # boot_a unreadable, boot_b holds the selector: still found
    monkeypatch.setattr(bootimg, "read", lambda p, n=None: (_ for _ in ()).throw(OSError("half written")) if str(p).endswith("boot_a") else image(True))
    (parts / "boot_b").write_bytes(image(True))
    assert bootimg.slot() == image(True)


def test_may_format_refuses_an_invalid_marker(tmp_path, monkeypatch):
    """A marker that is there but wrong (corrupt JSON, format != 1) is an unexpected SteamOS, not Horizon
    OS's userdata: the format must be refused, not silently allowed because dual_layout() is None."""
    dev = tmp_path / "userdata"
    dev.write_bytes(b"\0" * 4096)
    monkeypatch.setattr(update, "label", lambda p: "")

    class FakeRun:
        def __call__(self, cmd, *a, **k):
            return types.SimpleNamespace(returncode=0)

    monkeypatch.setattr(update.subprocess, "run", FakeRun())
    monkeypatch.setattr(update.sysroot, "is_mount", lambda t: False)
    monkeypatch.setattr(update, "detect_layout", lambda dev_, top=None, *a, **k: ("horizon", {"dual": False, "unexpected_steamos": True, "layout": "horizon"}))
    with pytest.raises(update.Error, match="may hold both"):
        update.guarded_format(str(dev))
    # and a genuine Horizon-only answer goes through
    monkeypatch.setattr(update, "detect_layout", lambda dev_, top=None, *a, **k: ("horizon", {"layout": "horizon"}))
    update.guarded_format(str(dev))


def test_may_format_refuses_a_valid_marker_whose_image_cannot_be_looked_at(tmp_path, monkeypatch):
    """B3 regression: detect_layout downgrades to "horizon" (no unexpected_steamos) when the marker is valid
    but the image's inner file system cannot be mounted. may_format must ask dual_layout itself, which is
    True there, and refuse — the pre-fix guard did, the previous fix lost it."""
    dev = tmp_path / "userdata"
    dev.write_bytes(b"\0" * 4096)
    monkeypatch.setattr(update, "label", lambda p: "")
    _mount_ok(monkeypatch)
    monkeypatch.setattr(update, "dual_layout", lambda top: {"format": 1, "image": "holo.img", "size": 2 << 20})
    with pytest.raises(update.Error, match="may hold both"):
        update.guarded_format(str(dev))
    # a Horizon-only userdata (no dual marker) still goes through
    monkeypatch.setattr(update, "dual_layout", lambda top: None)
    update.guarded_format(str(dev))


def test_file_backed_device_refuses_an_invalid_marker(tmp_path, monkeypatch):
    """S3 regression: a present-but-invalid marker is an unexpected SteamOS, not Horizon-only — the repair
    must not fsck the outer device, and a format must not take it for blank."""
    dev = tmp_path / "userdata"
    dev.write_bytes(b"\0" * 4096)
    monkeypatch.setattr(update, "label", lambda p: "")
    _mount_ok(monkeypatch)
    monkeypatch.setattr(update, "dual_layout", lambda top: None)
    monkeypatch.setattr(update.os.path, "isdir", lambda p: p.endswith("/steamos"))
    monkeypatch.setattr(update.os.path, "exists", lambda p: p.endswith("layout.json"))
    with pytest.raises(update.Error, match="not a valid file-backed layout"):
        update.file_backed_device(str(dev))


def test_selector_preflight_uses_the_real_image(tmp_path, monkeypatch):
    """B1 regression: the preflight must look at the actual boot image (downloaded or local), not the
    manifest row — every published version has the row, only the dual-boot ones have the selector in it."""
    import bootimg

    class A:
        prebuilt = None
        device = "/dev/null"
        top = None
        manifest = None

    class FakeSr:
        work = str(tmp_path)
    # a manifest row but no selector in the downloaded image, and no slot: refused
    (tmp_path / "dl").mkdir()
    (tmp_path / "dl" / "boot-native-holo.img").write_bytes(b"x" * 1024)
    monkeypatch.setattr(bootimg, "PARTS", str(tmp_path))  # no boot_a/boot_b files: slot() is None
    monkeypatch.setattr(bootimg, "cmdline_slot", lambda: "a")
    assert update.selector_ready(A(), FakeSr()) is False
    # the image has the selector: allowed
    import struct, gzip
    rd = b"etc/holo-mode\x00bin/q1bootmenu\x00dual_saved\x00TRAILER!!!\x00"
    gz = gzip.compress(rd, mtime=0)
    img = bytearray(4096)
    img[:8] = b"ANDROID!"
    struct.pack_into("<10I", img, 8, 0, 0, len(gz), 0, 0, 0, 0, 4096, 0, 0)
    img[4096:4096 + len(gz)] = gz
    (tmp_path / "dl" / "boot-native-holo.img").write_bytes(bytes(img))
    assert update.selector_ready(A(), FakeSr()) is True


def test_beside_refusal_removes_only_an_image_it_made(tmp_path, monkeypatch):
    """B1 regression (MiMo review): a refused beside attempt that *reused* an existing 46 GiB dual
    image (e.g. Meta's updater replaced both boot slots and no version has the selector) must keep
    that image and its marker; deleting it there destroys the install the user is trying to repair."""
    import bootimg
    import struct, gzip

    top = tmp_path / "userdata"
    top.mkdir()
    d = top / "steamos"
    d.mkdir()
    img = d / "holo.img"
    img.write_bytes(b"\0" * (2 << 20))
    sb = bytearray(2048)
    sb[1080:1082] = b"\x53\xef"  # ext4 magic
    with open(img, "r+b") as f:
        f.write(sb)
    marker = d / "layout.json"
    marker.write_text('{"format": 1, "image": "holo.img", "size": 2097152}\n')
    monkeypatch.setattr(update, "detect_layout", lambda *a, **k: ("both", {}))
    monkeypatch.setattr(update, "_mounted_image", lambda p, **k: contextlib.nullcontext(FakeSr()))
    monkeypatch.setattr(update, "beside_image", lambda t, s: str(img))  # reuse the existing image
    monkeypatch.setattr(bootimg, "PARTS", str(tmp_path))
    monkeypatch.setattr(bootimg, "cmdline_slot", lambda: "a")

    class A:
        beside = True
        device = None
        command = "fresh"
        size = 24.0
    A.top = top

    class FakeSr:
        work = str(tmp_path)
        dual = False
    FakeSr.top = str(top)

    with pytest.raises(update.BesideRefused):
        with update.mounted(A()) as sr:
            raise update.BesideRefused(A.top)
    assert img.exists() and marker.exists(), "an existing dual install must never be deleted by a refusal"

    # Fresh (no prior layout): the refusal removes the image and marker it made, so the headset is
    # not left falsely marked dual.
    (top / "steamos").rename(top / "saved")
    monkeypatch.setattr(update, "detect_layout", lambda *a, **k: ("horizon", {}))
    monkeypatch.setattr(update, "beside_image", lambda t, s: (os.makedirs(os.path.join(t, "steamos"), exist_ok=True),
                                                             open(os.path.join(t, "steamos/holo.img"), "wb").close(),
                                                             open(os.path.join(t, "steamos/layout.json"), "w").write("{}"),
                                                             os.path.join(t, "steamos/holo.img"))[3])
    with pytest.raises(update.BesideRefused):
        with update.mounted(A()) as sr:
            raise update.BesideRefused(A.top)
    assert not (top / "steamos").exists(), "a fresh image made by a refused attempt must be removed again"


def test_mounted_beside_does_not_create_an_image_for_status(tmp_path, monkeypatch):
    """S3 regression: status/rollback/confirm with --beside on a Horizon-only userdata look at the
    plain top; they must not create a 24 GiB image as a side effect (nor run the size check)."""
    top = tmp_path / "userdata"
    top.mkdir()
    monkeypatch.setattr(update, "detect_layout", lambda *a, **k: ("horizon", {}))
    monkeypatch.setattr(update, "beside_image", lambda *a: pytest.fail("beside_image must not run for status"))

    class A:
        beside = True
        device = None
        command = "status"
    A.top = top

    with update.mounted(A()) as sr:
        assert sr.top == str(top)


def test_child_flags_reads_the_downloaded_tree(tmp_path):
    """S1 regression: start() hands --dual/--no-selector-ok only to a release tree whose own
    update.py defines them — a pre-PR release would die with argparse's 'unrecognized arguments'."""
    tree = tmp_path / "old"
    (tree / "installer").mkdir(parents=True)
    (tree / "installer/update.py").write_text('ap.add_argument("--top")\nap.add_argument("--no-boot")\n')
    assert update.child_flags(str(tree)) == {"top", "no-boot"}
    (tree / "installer/update.py").write_text('ap.add_argument("--dual")\nap.add_argument("--no-selector-ok")\n')
    assert update.child_flags(str(tree)) == {"dual", "no-selector-ok"}


def test_ramdisk_rejects_an_out_of_bounds_size():
    """S3 regression: a boot header claiming rsize beyond the data must not make ramdisk() copy the
    whole buffer or raise; it returns None."""
    import bootimg
    import struct
    img = bytearray(4096)
    img[:8] = b"ANDROID!"
    struct.pack_into("<8I", img, 8, 0, 0, 1 << 30, 0, 0, 0, 0, 4096)
    assert bootimg.ramdisk(bytes(img)) is None
    # a valid small header still works (the check did not disable ramdisk altogether)
    import gzip
    gz = gzip.compress(b"etc/holo-mode\x00bin/q1bootmenu\x00", mtime=0)
    good = bytearray(4096)
    good[:8] = b"ANDROID!"
    struct.pack_into("<8I", good, 8, 0, 0, len(gz), 0, 0, 0, 0, 4096)
    good[4096:4096 + len(gz)] = gz
    assert bootimg.has_selector(bytes(good)) is False  # cpio has no dual_saved
    assert b"etc/holo-mode" in bootimg.ramdisk(bytes(good))


@pytest.mark.skipif(not shutil.which("sh"), reason="needs a shell")
def test_init_dual_present_executes_against_the_real_marker(tmp_path):
    """B1 regression (Qwen4 review): dual_present's grep must be a valid regex that accepts the marker
    the installer actually writes ({"format": 1, "image": "holo.img", ...}) and rejects format: 10.
    Checking the source string for 'format' cannot catch a bad bracket expression — run the function."""
    init = open(os.path.join(ROOT, "initrd/init"), encoding="utf-8").read()
    body = init[init.index("dual_present() {"):init.index("# Does userdata hold a whole-device")]
    d = tmp_path / "steamos"
    d.mkdir()
    (d / "holo.img").write_bytes(b"\0" * 1024)
    script = f'DUAL_DIR="{d}"\nDUAL_IMG="{d}/holo.img"\n{body}\ndual_present && echo YES || echo NO\n'

    def run(marker):
        (d / "layout.json").write_text(marker)
        return subprocess.run(["sh", "-c", script], capture_output=True, text=True)

    for good in ('{"format": 1, "image": "holo.img", "size": 2097152}\n',
                 '{"format":1,"image":"holo.img"}\n',
                 '{"image": "holo.img", "format": 1}'):
        r = run(good)
        assert r.returncode == 0 and "YES" in r.stdout, (good, r.stdout, r.stderr)
    for bad in ('{"format": 10, "image": "holo.img"}\n',
                '{"format": 2, "image": "holo.img"}\n',
                '{"format": 1, "image": "other.img"}\n'):
        r = run(bad)
        assert r.returncode == 0 and "NO" in r.stdout, (bad, r.stdout, r.stderr)


def test_ready_recovers_a_dual_headset_after_meta_updated_the_other_slot(tmp_path, monkeypatch):
    """B2 regression (Qwen4 review): ready()'s dual path writes this version's own selector image into
    the other slot even though Meta's updater put a stock image there — bootimg.write's foreign-slot
    guard must be lifted deliberately there, or every later update fails forever."""
    import bootimg
    import gzip, struct

    def image(selector, extra=b""):
        rd = (b"etc/holo-mode\x00bin/q1bootmenu\x00dual_saved\x00TRAILER!!!\x00" + extra) if selector else b"Meta stock boot"
        gz = gzip.compress(rd, mtime=0)
        img = bytearray(4096)
        img[:8] = b"ANDROID!"
        struct.pack_into("<10I", img, 8, 0, 0, len(gz), 0, 0, 0, 0, 4096, 0, 0)
        img[4096:4096 + len(gz)] = gz
        return bytes(img)

    ours, meta, active = image(True, b"v2"), image(False), image(True, b"v1")
    parts = tmp_path / "parts"
    parts.mkdir()
    (parts / "boot_a").write_bytes(active)
    (parts / "boot_b").write_bytes(meta)
    monkeypatch.setattr(bootimg, "PARTS", str(parts))
    monkeypatch.setattr(bootimg, "cmdline_slot", lambda: "a")
    monkeypatch.setattr(update, "boot_file", lambda sr, vid: ours)
    monkeypatch.setattr(update, "battery_ok", lambda: None)
    monkeypatch.setattr(update, "file_backed", lambda sr: True)
    monkeypatch.setattr(bootimg, "tell", lambda *a: None)

    class FakeSr:
        top = str(tmp_path / "image")
        def path(self, *a): return self.top
        def unset(self, k): pass
        def get(self, k): return None
        def set(self, k, *a): pass
        def info(self, v): return {}
    assert update.ready(FakeSr(), "v2", "v1", False) == "a"
    assert (parts / "boot_b").read_bytes() == ours, "Meta's image must be replaced by the selector image"
    assert (parts / "boot_a").read_bytes() == ours


def test_may_format_refuses_an_unlabelled_whole_device_steamos(tmp_path, monkeypatch):
    """S3 regression (Qwen4 review): an unlabelled whole-device SteamOS (quest1/ present, detected by
    contents, not by the ext4 label) must not be wiped by an ordinary --accept-wipe install."""
    dev = tmp_path / "userdata"
    dev.write_bytes(b"\0" * 4096)
    monkeypatch.setattr(update, "label", lambda p: "")
    _mount_ok(monkeypatch)
    real_run = update.subprocess.run

    def mount_with_quest1(cmd, *a, **k):
        if cmd and "mount" in cmd:
            os.makedirs(os.path.join(cmd[-1], "quest1"), exist_ok=True)
        return real_run(cmd, *a, **k)
    monkeypatch.setattr(update.subprocess, "run", mount_with_quest1)
    with pytest.raises(update.Error, match="unlabelled SteamOS"):
        update.guarded_format(str(dev))
