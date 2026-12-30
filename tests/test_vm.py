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
    assert vm.HOOK + "\t\texec switch_root /newroot /usr/lib/systemd/systemd" in init and init.count("q1job.sh ;;") == 1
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


# --- tools/vm/scenarios.sh, its own logic: the machine is a stand-in that says what the real one's console would -------------
FAKE = """import os, sys
a = sys.argv
if a[1] in ("run", "cuts"):
    log = a[a.index("--log") + 1]
    name = os.path.basename(log)[:-4]
    with open(log, "w") as f:
        f.write({"update": "UPDATE DONE", "trial": "holo-init: version 2-abcdef0 (try)", "after":
                 "NOW IN 1-1111111\\nversion 2-abcdef0 was not kept: did not run well", "keep": "KEPT 2-abcdef0",
                 "back": "NOW IN 2-abcdef0\\nGOING BACK", "back2": "NOW IN 1-1111111"}[name]
                if name != os.environ.get("BROKEN") else "Kernel panic")
"""


@pytest.mark.skipif(sys.platform == "win32", reason="needs bash")
@pytest.mark.parametrize("broken", ["", "unplug", "notify", "a32run", "readdir", "fexcheck", "update", "trial", "after", "keep", "back", "back2"])
def test_the_scenarios_notice_what_goes_wrong(tmp_path, broken):
    import shutil
    import subprocess
    d = tmp_path / "tools" / "vm"
    d.mkdir(parents=True)
    shutil.copy(os.path.join(ROOT, "tools/vm/scenarios.sh"), str(d))
    (d / "vm.py").write_text(FAKE)
    (d / "unplug.sh").write_text('#!/bin/sh\n[ "$BROKEN" != unplug ] && echo "ok  unplugged" || { echo "FAILED unplug: Kernel panic"; exit 1; }\n')
    (d / "unplug.sh").chmod(0o755)
    (d / "notify.sh").write_text('#!/bin/sh\n[ "$BROKEN" != notify ] && echo "ok  notified" || { echo "FAILED notify: Kernel panic"; exit 1; }\n')
    (d / "notify.sh").chmod(0o755)
    (d / "a32run.sh").write_text('#!/bin/sh\n[ "$BROKEN" != a32run ] && echo "ok  32-bit code" || { echo "FAILED a32run: Kernel panic"; exit 1; }\n')
    (d / "a32run.sh").chmod(0o755)
    (d / "readdir.sh").write_text('#!/bin/sh\n[ "$BROKEN" != readdir ] && echo "ok  folders" || { echo "FAILED readdir: Kernel panic"; exit 1; }\n')
    (d / "readdir.sh").chmod(0o755)
    (d / "fexcheck.sh").write_text('#!/bin/sh\n[ "$BROKEN" != fexcheck ] && echo "ok  what FEX needs" || { echo "FAILED fexcheck: Kernel panic"; exit 1; }\n')
    (d / "fexcheck.sh").chmod(0o755)
    (tmp_path / "bin").mkdir()
    (tmp_path / "bin" / "qemu-img").write_text("#!/bin/sh\nexit 0\n")
    (tmp_path / "bin" / "qemu-img").chmod(0o755)
    (tmp_path / "next").mkdir()
    (tmp_path / "next" / "manifest.json").write_text('{"commit": "abcdef0123"}')
    r = subprocess.run(["bash", str(d / "scenarios.sh"), "raw", str(tmp_path), str(tmp_path / "next"), "k", str(tmp_path / "w")],
                       capture_output=True, text=True, timeout=30,
                       env=dict(os.environ, PATH="%s:%s" % (tmp_path / "bin", os.environ["PATH"]), PORT="0", BROKEN=broken))
    if broken:
        assert r.returncode == 1 and "FAILED %s:" % broken in r.stdout and "Kernel panic" in r.stdout
    else:
        assert r.returncode == 0 and "ALL SCENARIOS PASSED" in r.stdout and r.stdout.count("ok  ") == 12, r.stdout + r.stderr


@pytest.mark.skipif(sys.platform == "win32", reason="needs sh")
def test_a_version_that_cannot_run_well_is_given_up_sooner_in_the_machine(tmp_path):
    """q1hurry: 7 min of each run of the image check were quest1-update waiting for a headset (2026-12-27). The real unit is not changed."""
    import subprocess
    new = tmp_path / "newroot"
    (new / "proc").mkdir(parents=True)
    unit = new / "run/systemd/system/quest1-update-confirm.service.d/vm.conf"
    script = vm.HOOK.replace("/newroot", str(new))
    for line, there in (("console=ttyAMA0", False), ("console=ttyAMA0 q1hurry", True)):
        (new / "proc/cmdline").write_text(line + "\n")
        subprocess.run(["sh", "-ec", script], check=True, timeout=10)
        assert unit.exists() == there
    assert unit.read_text() == "[Service]\nExecStart=\nExecStart=/usr/local/sbin/quest1-update confirm --timeout 60\n"
