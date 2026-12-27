"""tools/ci/image_tests.py: the parsing parts of the full image checks (.github/workflows/full-image.yml).

What only a GitHub run checks: the mounts, chroot, ldd, pacman and the container boot on the built image (issue #119).
"""
import argparse
import gzip
import json
import os
import stat
import struct
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools", "ci"))
import image_tests as it  # noqa: E402

posix_modes = pytest.mark.skipif(os.name == "nt", reason="no Unix modes on Windows")


# --- boot images ---------------------------------------------------------------------------------------------------

def cpio(entries):
    """A newc archive of (name, mode, contents), as gen_init_cpio / cpio -H newc write it."""
    out = b""
    for i, (name, mode, body) in enumerate(list(entries) + [("TRAILER!!!", 0, b"")]):
        n = name.encode() + b"\0"
        f = [i + 1, mode, 0, 0, 1, 0, len(body), 0, 0, 0, 0, len(n), 0]
        out += b"070701" + b"".join(b"%08X" % v for v in f) + n
        out += b"\0" * (-len(out) % 4) + body
        out += b"\0" * (-len(out) % 4)
    return out


def mkboot(kernel, ramdisk, cmdline=b"console=ttyMSM0"):
    """The same header as tools/build-boot.sh mkboot (v0, 4 KiB pages)."""
    bid = it.boot_id(kernel, ramdisk)
    hdr = struct.pack("<8s10I16s512s32s1024s", b"ANDROID!", len(kernel), 0x8000, len(ramdisk), 0x1000000, 0,
                      0xf00000, 0x100, 4096, 0, 0, b"", cmdline, bid, b"")

    def pad(b):
        return b + b"\0" * (-len(b) % 4096)
    return pad(hdr) + pad(kernel) + pad(ramdisk) + b"AVB signature"


IMAGE = b"\0" * 56 + b"ARM\x64" + b"\0" * 200
DTB = b"\xd0\x0d\xfe\xed" + b"\0" * 60
REG, LNK = stat.S_IFREG, stat.S_IFLNK


def ramdisk(init=b"#!/bin/busybox sh\necho hi\n"):
    return gzip.compress(cpio([(".", stat.S_IFDIR | 0o755, b""), ("init", REG | 0o755, init),
                               ("bin/busybox", REG | 0o755, b"\x7fELF..."), ("bin/sh", LNK | 0o777, b"busybox"),
                               ("etc/holo-mode", REG | 0o644, b"holo\n")]))


def test_boot_header_round_trip():
    k, rd = gzip.compress(IMAGE) + DTB, ramdisk()
    b = it.parse_boot_header(mkboot(k, rd))
    assert (b["page"], b["header_version"], b["cmdline"]) == (4096, 0, "console=ttyMSM0")
    assert b["kernel"] == k and b["ramdisk"] == rd and b["second"] == b""
    assert b["id"][:20] == it.boot_id(k, rd)
    image, dtb = it.split_kernel(b["kernel"])
    assert it.is_arm64_image(image) and dtb == DTB
    assert not it.is_arm64_image(b"\0" * 64)


def test_boot_header_rejects():
    with pytest.raises(ValueError):
        it.parse_boot_header(b"NOTANDROID" + b"\0" * 2000)
    with pytest.raises(ValueError):  # the header lists more than the file holds
        it.parse_boot_header(mkboot(b"k" * 5000, b"r" * 5000)[:4096 * 2])


def test_cpio_and_links():
    e = it.cpio_newc(gzip.decompress(ramdisk()))
    assert set(e) == {"init", "bin/busybox", "bin/sh", "etc/holo-mode"}
    assert stat.S_ISLNK(e["bin/sh"][0]) and e["etc/holo-mode"][1] == b"holo\n"
    assert it.cpio_resolve(e, "/bin/sh") == "bin/busybox"
    assert it.cpio_resolve(e, "/bin/nothing") is None
    loop = {"a": (LNK | 0o777, b"b"), "b": (LNK | 0o777, b"/a")}
    assert it.cpio_resolve(loop, "a") is None
    # find . | cpio names entries "./init"
    assert set(it.cpio_newc(cpio([("./init", REG | 0o755, b"x")]))) == {"init"}
    with pytest.raises(ValueError):
        it.cpio_newc(b"garbage" * 40)


def test_shebang():
    assert it.shebang(b"#!/bin/busybox-static sh\nset -e\n") == ("/bin/busybox-static", ["sh"])
    assert it.shebang(b"\x7fELF") is None


def bootimg(tmp_path, data, expect=()):
    p = tmp_path / "boot.img"
    p.write_bytes(data)
    return it.cmd_bootimg(argparse.Namespace(image=str(p), expect=list(expect)))


def test_cmd_bootimg(tmp_path, monkeypatch):
    monkeypatch.delenv("GITHUB_STEP_SUMMARY", raising=False)
    k = gzip.compress(IMAGE) + DTB
    # an init that is a binary: no shell needed on the PC that runs the test
    good = mkboot(k, ramdisk(init=b"\x7fELF binary"))
    assert bootimg(tmp_path, good, ["bin/busybox", "/etc/holo-mode"]) == 0
    assert bootimg(tmp_path, good, ["installer/agent.py"]) == 1
    assert bootimg(tmp_path, mkboot(gzip.compress(b"\0" * 300) + DTB, ramdisk(init=b"\x7fELF")), []) == 1  # no Image
    assert bootimg(tmp_path, good[:100], []) == 1


def test_step_summary(tmp_path, monkeypatch):
    s = tmp_path / "summary.md"
    monkeypatch.setenv("GITHUB_STEP_SUMMARY", str(s))
    r = it.Report("T")
    r.ok("a", "x|y")
    r.warn("b")
    assert r.finish() == 0
    r.fail("c", "two\nlines")
    assert r.finish() == 1
    text = s.read_text(encoding="utf-8")
    assert "| ok | a | x\\|y |" in text and "| **FAIL** | c | two<br>lines |" in text


# --- file system ---------------------------------------------------------------------------------------------------

DUMPE2FS = """dumpe2fs 1.47.0 (5-Feb-2023)
Filesystem volume name:   steamos
Filesystem features:      has_journal ext_attr resize_inode dir_index filetype extent 64bit flex_bg sparse_super large_file huge_file dir_nlink extra_isize
Filesystem state:         clean
Block count:              13694451
Block size:               4096
"""


def test_dumpe2fs_and_features():
    info = it.parse_dumpe2fs(DUMPE2FS)
    assert info["Filesystem state"] == "clean" and info["Filesystem volume name"] == "steamos"
    assert int(info["Block count"]) * int(info["Block size"]) == it.USERDATA_BYTES
    assert it.bad_ext4_features(info["Filesystem features"].split()) == []
    # what update.py turns off, and what newer e2fsprogs turn on by default
    assert it.bad_ext4_features(["has_journal", "metadata_csum", "orphan_file"]) == ["metadata_csum", "orphan_file"]


def test_unit_exec_paths():
    text = """[Unit]
Description=x
[Service]
ExecStartPre=-/usr/bin/mkdir -p /run/x
ExecStart=
ExecStart=!!/usr/local/bin/q1 --flag
ExecStart=@/usr/bin/python3 fakelogd -u /usr/local/lib/holo/fakelogd.py
ExecStop=+"/opt/my dir/stop" now
ExecReload=kill -HUP $MAINPID
# ExecStart=/commented
ExecStartPost=/usr/bin/sh -c \\
    'echo done'
"""
    got = it.unit_exec_paths(text)
    assert got == [("ExecStartPre", "/usr/bin/mkdir"),
                   ("ExecStart", "/usr/local/bin/q1"), ("ExecStart", "/usr/bin/python3"),
                   ("ExecStop", "/opt/my dir/stop"), ("ExecReload", "kill"), ("ExecStartPost", "/usr/bin/sh")]


def symlink_or_skip(target, link):
    try:
        os.symlink(target, link)
    except (OSError, NotImplementedError):
        pytest.skip("no symbolic links on this PC")


def test_resolve_in_root(tmp_path):
    root = tmp_path / "root"
    (root / "usr" / "bin").mkdir(parents=True)
    (root / "usr" / "bin" / "agetty").write_text("x")
    symlink_or_skip("usr/bin", str(root / "sbin"))  # Arch: /sbin -> usr/bin
    symlink_or_skip("/usr/bin/agetty", str(root / "usr" / "bin" / "getty"))  # absolute: the image's, not the host's
    symlink_or_skip("loop2", str(root / "loop1"))
    symlink_or_skip("loop1", str(root / "loop2"))
    r = str(root)
    assert it.resolve_in_root(r, "/sbin/agetty") == os.path.join(r, "usr", "bin", "agetty")
    assert it.resolve_in_root(r, "/sbin/getty") == os.path.join(r, "usr", "bin", "agetty")
    assert it.resolve_in_root(r, "/usr/../../../usr/bin/agetty") == os.path.join(r, "usr", "bin", "agetty")
    assert it.resolve_in_root(r, "/loop1") is None


@posix_modes
def test_unit_checks_on_a_fake_root(tmp_path):
    root = tmp_path / "root"
    s = root / "etc" / "systemd" / "system"
    (s / "multi-user.target.wants").mkdir(parents=True)
    (root / "usr" / "lib" / "systemd" / "system").mkdir(parents=True)
    (root / "usr" / "bin").mkdir(parents=True)
    (root / "usr" / "local" / "bin").mkdir(parents=True)
    tool = root / "usr" / "local" / "bin" / "q1tool"
    tool.write_text("#!/bin/sh\n")
    tool.chmod(0o755)
    (root / "usr" / "bin" / "notexec").write_text("x")
    (s / "ours.service").write_text("[Service]\nExecStart=/usr/local/bin/q1tool\nExecStartPre=q1tool\n"
                                    "ExecStartPost=/system/bin/meta\n")
    (s / "bad.service").write_text("[Service]\nExecStart=/usr/bin/notexec\nExecStop=/usr/bin/gone\n")
    # run from a bind mount's target, in the image at its source (android-q1trackd): found
    (s / "bound.service").write_text("[Service]\nBindReadOnlyPaths=/usr/local/bin/q1tool:/data/local/tmp/q1tool\n"
                                     "ExecStart=/data/local/tmp/q1tool serve\n")
    (s / "ours.service.d").mkdir()
    (s / "ours.service.d" / "x.conf").write_text("[Service]\nExecStart=\nExecStart=%h/bin/x\n")
    (root / "usr" / "lib" / "systemd" / "system" / "vendor.service").write_text("[Service]\n")
    symlink_or_skip("/usr/lib/systemd/system/vendor.service", str(s / "multi-user.target.wants" / "vendor.service"))
    symlink_or_skip("/etc/systemd/system/ours.service", str(s / "multi-user.target.wants" / "ours.service"))
    symlink_or_skip("/usr/lib/systemd/system/gone.service", str(s / "multi-user.target.wants" / "gone.service"))
    r = it.Report("t")
    it.check_unit_links(r, str(root))
    it.check_unit_execs(r, str(root))
    rows = {c: (st, d) for st, c, d in r.rows}
    assert rows["enabled unit links"][0] == "fail"
    assert "gone.service" in rows["enabled unit links"][1] and "vendor.service" not in rows["enabled unit links"][1]
    st, d = rows["units' programs"]
    assert st == "fail" and "/usr/bin/notexec" in d and "/usr/bin/gone" in d and "q1tool" not in d
    assert rows["units' programs on run-time mounts"][0] == "warn"
    assert "/system/bin/meta" in rows["units' programs on run-time mounts"][1]


# --- libraries, users ----------------------------------------------------------------------------------------------

READELF = """ELF Header:
  Class:                             ELF64
  Machine:                           AArch64
Program Headers:
      [Requesting program interpreter: /system/bin/linker64]
Dynamic section at offset 0x1d0 contains 20 entries:
  Tag        Type                         Name/Value
 0x0000000000000001 (NEEDED)             Shared library: [libc.so]
 0x0000000000000001 (NEEDED)             Shared library: [libm.so]
"""


def test_readelf_and_bionic():
    machine, interp, needed = it.parse_readelf(READELF)
    assert (machine, interp, needed) == ("AArch64", "/system/bin/linker64", ["libc.so", "libm.so"])
    assert it.is_bionic(interp, needed)
    assert it.is_bionic(None, ["libc.so", "libdl.so"])  # a bionic library: no interpreter
    assert not it.is_bionic("/lib/ld-linux-aarch64.so.1", ["libc.so.6", "libm.so.6"])
    assert it.parse_readelf("Machine: Advanced Micro Devices X86-64\n") == ("Advanced Micro Devices X86-64", None, [])


def test_parse_ldd():
    out = """\tlinux-vdso.so.1 (0x0000ffff9a3d0000)
\tlibopenvr_api.so => not found
\tlibc.so.6 => /usr/lib/libc.so.6 (0x0000ffff9a1c0000)
\tlibhybris-common.so.1 => not found
"""
    assert it.parse_ldd(out) == ["libopenvr_api.so", "libhybris-common.so.1"]
    assert it.parse_ldd("\tlibc.so.6 => /usr/lib/libc.so.6 (0x1)\n") == []


def test_users_and_vrpath():
    users = it.parse_passwd("root:x:0:0::/root:/bin/bash\nsteamos:x:1000:1000::/home/steamos:/bin/bash\n")
    assert users["steamos"] == (1000, 1000, "/home/steamos", "/bin/bash")
    groups = it.parse_group_members("video:x:985:steamos\nwheel:x:998:root,steamos\nempty:x:5:\n")
    assert groups == {"video": {"steamos"}, "wheel": {"root", "steamos"}, "empty": set()}
    good = '{"external_drivers": ["/opt/quest1-steamvr/quest1"], "runtime": ["/opt/steamvr"], "version": 1}'
    assert it.vrpath_problems(good) == []
    assert len(it.vrpath_problems('{"runtime": []}')) == 2
    assert it.vrpath_problems("{")[0].startswith("not JSON")


# --- container boot ------------------------------------------------------------------------------------------------

def test_contents_on_an_empty_root(tmp_path):
    """check_contents reports, never raises (the first GitHub run, 2026-12-18: a TypeError on the steamos row ended
    the step before its summary)."""
    root = tmp_path / "root"
    (root / "etc").mkdir(parents=True)
    (root / "etc" / "passwd").write_text("root:x:0:0::/root:/bin/sh\nsteamos:x:1001:1001::/home/steamos:/bin/bash\n")
    (root / "etc" / "group").write_text("wheel:x:10:steamos\n")
    r = it.Report("t")
    it.check_contents(r, str(root))
    rows = {c: (st, d) for st, c, d in r.rows}
    assert rows["user steamos"] == ("fail", "uid/gid 1001/1001")
    assert rows["/usr/lib/quest1/version"][0] == "fail"


def test_unit_list_and_verdict():
    text = ("serial-getty@ttyGS0.service loaded failed failed Serial Getty on ttyGS0\n"
            "\u25cf holo-android-blobs.service loaded failed failed Meta's Android blobs\n"
            "\n")
    units = it.parse_unit_list(text)
    assert [u[0] for u in units] == ["serial-getty@ttyGS0.service", "holo-android-blobs.service"]
    assert units[0][1:] == ("loaded", "failed", "failed")
    core = {u: "active" for u in it.CORE_UNITS}
    failed = [u[0] for u in units]
    assert it.boot_verdict("degraded", core, failed, {"serial-getty@ttyGS0.service"}) == \
        ([], ["holo-android-blobs.service"])
    assert it.boot_verdict("running", core, [], set()) == ([], [])
    problems, _ = it.boot_verdict("maintenance", dict(core, **{"dbus.socket": "failed"}), [], set())
    assert problems == ["system state: maintenance", "dbus.socket is failed"]


def test_expected_failed_are_units_we_install():
    # a unit renamed or removed must leave the allowlist too, or it would hide nothing and rot there
    device = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "device")
    text = ""
    for name in os.listdir(device):
        if name.endswith((".sh", ".py")):
            with open(os.path.join(device, name), encoding="utf-8") as f:
                text += f.read()
    assert it.EXPECTED_FAILED
    for unit in it.EXPECTED_FAILED:
        assert unit in text, unit


# --- an updated system against a fresh install ---------------------------------------------------------------------

def tree(files, ours=(), packages=()):
    return {"files": files, "ours": list(ours), "packages": list(packages)}


def test_an_updated_system_that_differs_from_a_fresh_one_fails():
    same = {"usr/local/bin/tool": "f755:a", "etc/systemd/system/a.service": "f644:b", "usr/share/x.cache": "f644:c"}
    ours = ["usr/local/bin/tool", "usr/share/applications/ours.desktop"]
    assert it.compare_trees(tree(same, ours), tree(dict(same), ours)) == ([], [])
    updated = dict(same, **{"usr/local/bin/tool": "f755:old",              # not renewed
                            "etc/systemd/system/gone.service": "f644:d",   # left over from the release
                            "usr/share/applications/ours.desktop": "f644:e",  # recorded as ours, anywhere
                            "usr/share/x.cache": "f644:other",             # a cache: listed, no failure
                            "etc/passwd": "f644:f", "etc/ssh/ssh_host_key": "f600:g",
                            "usr/lib/quest1/components.json": "f644:h"})
    bad, other = it.compare_trees(tree(same, ours), tree(updated, ours))
    assert bad == ["/etc/systemd/system/gone.service only in the updated system", "/usr/local/bin/tool differs",
                   "/usr/share/applications/ours.desktop only in the updated system"]
    assert other == ["/usr/share/x.cache differs"]


def test_compare_reports_and_fails(tmp_path):
    for name, sig in (("fresh", "f755:a"), ("updated", "f755:b")):
        (tmp_path / name).write_text(json.dumps(tree({"usr/local/bin/tool": sig})), encoding="utf-8")
    a = argparse.Namespace(fresh=str(tmp_path / "fresh"), updated=str(tmp_path / "updated"))
    assert it.cmd_compare(a) == 1
    a.updated = a.fresh
    assert it.cmd_compare(a) == 0


def test_every_file_of_the_native_archive_must_be_installed(tmp_path):
    import io
    import tarfile
    root, arc = tmp_path / "root", tmp_path / "native.tar"
    files = {"usr/local/bin/tool": b"tool\n", "data/local/tmp/tap.so": b"tap\n"}
    with tarfile.open(arc, "w") as t:
        for name, data in files.items():
            m = tarfile.TarInfo("./" + name)
            m.size = len(data)
            t.addfile(m, io.BytesIO(data))
    for name, data in files.items():
        p = root / ("usr/lib/quest1/seed/" + name if name.startswith("data/") else name)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
    r = it.Report("t")
    it.check_native(r, str(root), str(arc))
    assert not r.failed(), r.rows
    (root / "usr/local/bin/tool").write_bytes(b"older\n")
    r = it.Report("t")
    it.check_native(r, str(root), str(arc))
    assert r.failed() and "/usr/local/bin/tool differs" in r.rows[0][2]
