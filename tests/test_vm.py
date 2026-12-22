"""tools/vm/vm.py: the initramfs it makes out of a boot image is the boot image's, with the job hook in it."""
import gzip
import os
import struct
import sys

import pytest

from conftest import ROOT

sys.path.insert(0, os.path.join(ROOT, "tools", "vm"))
sys.path.insert(0, os.path.join(ROOT, "tools", "ci"))
import image_tests  # noqa: E402
import vm  # noqa: E402


def boot_image(tmp_path, entries):
    rd = gzip.compress(vm.newc(entries))
    head = struct.pack("<8s10I16s512s32s1024s", b"ANDROID!", 1, 0, len(rd), 0, 0, 0, 0, 4096, 0, 0, b"", b"", b"", b"")
    p = tmp_path / "boot.img"
    p.write_bytes(head.ljust(4096, b"\0") + b"k".ljust(4096, b"\0") + rd.ljust(-(-len(rd) // 4096) * 4096, b"\0"))
    return str(p)


def test_the_initramfs_runs_this_trees_init_with_a_job(tmp_path):
    boot = boot_image(tmp_path, {"bin": (0o40755, b""), "bin/busybox": (0o100755, b"bb"), "bin/sh": (0o120777, b"busybox"),
                                 "dev/console": (0o20600, b""), "init": (0o100755, b"old")})
    out = str(tmp_path / "rd.gz")
    vm.initrd(out, boot, ROOT)
    with open(out, "rb") as f:
        e = image_tests.cpio_newc(gzip.decompress(f.read()))
    assert e["bin/busybox"] == (0o100755, b"bb") and e["bin/sh"][1] == b"busybox" and "dev/console" not in e
    init = e["init"][1].decode()
    with open(os.path.join(ROOT, "initrd", "init"), encoding="utf-8") as f:
        assert init.replace(vm.HOOK, "") == f.read()
    # the hook comes right before the hand-over to systemd, once everything of init is done
    assert init.index("q1job.sh ;;") < init.index("exec switch_root /newroot /usr/lib/systemd/systemd") < init.index("q1job.sh ;;") + 60
    assert e["rootsel.sh"][1] and e["q1job.sh"][1].startswith(b"#!/run/holo-init/sh")


def test_the_installers_agent_answers_on_the_machines_network(tmp_path):
    boot = boot_image(tmp_path, {"init": (0o100755, b"old"), "installer/agent.py": (0o100644, b"old")})
    out = str(tmp_path / "rd.gz")
    vm.initrd(out, boot, ROOT)
    with open(out, "rb") as f:
        e = image_tests.cpio_newc(gzip.decompress(f.read()))
    assert b"--listen 0.0.0.0" in e["init"][1] and b"eth0" in e["init"][1]
    with open(os.path.join(ROOT, "installer", "agent.py"), "rb") as f:
        assert "installer/update.py" in e and "installer/sources.json" in e
        assert e["installer/agent.py"][1] == f.read().replace(b"\r", b"")


def test_an_init_it_does_not_know_is_refused():
    for f in (vm.with_job, vm.with_network):
        with pytest.raises(SystemExit):
            f("nothing here")
