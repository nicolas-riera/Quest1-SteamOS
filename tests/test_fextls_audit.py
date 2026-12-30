"""quest1_fextls in its real place: an LD_AUDIT library of a program named FEX, in a link namespace with a libc of its own.

test_fextls_threads.c includes the library's source, in the program's own namespace, and could not see that the library's pthread
key was the program's first key (2026-12-30). The PC's own machine is enough for that one. The rest runs the library's arm64 code
on a stand-in for libhybris: on an arm64 PC, or with an arm64 compiler and qemu-aarch64."""
import platform
import re
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

SOURCE = Path(__file__).resolve().parents[1] / "src/fextls"
FLAGS = ["-std=gnu11", "-O2", "-Wall"]  # tools/build-native.sh's

pytestmark = pytest.mark.skipif(not sys.platform.startswith("linux"), reason="LD_AUDIT is glibc's")


def build(folder, cc, hybris=False):
    subprocess.run([cc, *FLAGS, "-fPIC", "-shared", "-o", folder / "libquest1_fextls.so", SOURCE / "quest1_fextls.c", "-ldl", "-lpthread"], check=True)
    libs = []
    if hybris:
        libs = [folder / "libhybris-common.so.1", "-Wl,-rpath," + str(folder)]
        subprocess.run([cc, *FLAGS, "-fPIC", "-shared", "-Wl,-soname,libhybris-common.so.1", "-o", libs[0], SOURCE / "test_audit_hybris.c", "-ldl"], check=True)
        (folder / "vendor").mkdir()
        subprocess.run([cc, *FLAGS, "-fPIC", "-shared", "-Wl,-z,now", "-o", folder / "vendor/libdriver.so", SOURCE / "test_audit_driver.c", "-ldl", "-lpthread"], check=True)
        subprocess.run([cc, *FLAGS, "-fPIC", "-shared", "-o", folder / "late1.so", SOURCE / "test_audit_tls.c", "-ldl"], check=True)
        for i in range(2, 25):
            shutil.copy(folder / "late1.so", folder / ("late%d.so" % i))
        libs.append("-Wl,--export-dynamic-symbol=library_opened")
    subprocess.run([cc, *FLAGS, "-pthread", "-o", folder / "FEX", SOURCE / "test_audit_fex.c", *libs, "-ldl"], check=True)


def run(folder, what, emulator=(), *more):
    audit = "LD_AUDIT=%s" % (folder / "libquest1_fextls.so")
    # qemu gives the variable to the program, not to the PC's own ld.so
    command = [*emulator, "-E", audit] if emulator else ["env", audit]
    return subprocess.run([*command, folder / "FEX", what, *more], capture_output=True, text=True, timeout=300)


def loads_an_auditor(folder, cc, emulator=()):
    """musl has no LD_AUDIT, and an emulator may lack the arm64 libc."""
    (folder / "a.c").write_text('#include <unistd.h>\nunsigned la_version(unsigned v) { return write(1, "loaded", 6) == 6 ? v : 0; }\n')
    (folder / "p.c").write_text("int main(void) { return 0; }\n")
    for command in (["-fPIC", "-shared", "-o", folder / "a.so", folder / "a.c"], ["-o", folder / "p", folder / "p.c"]):
        if subprocess.run([cc, *command], capture_output=True).returncode != 0:
            return False
    audit = "LD_AUDIT=%s" % (folder / "a.so")
    r = subprocess.run([*emulator, "-E", audit, folder / "p"] if emulator else ["env", audit, folder / "p"], capture_output=True, text=True)
    return r.returncode == 0 and "loaded" in r.stdout


def test_the_programs_keys_stay_its_own(tmp_path):
    cc = shutil.which("gcc")
    if not cc or not loads_an_auditor(tmp_path, cc):
        pytest.skip("needs gcc and a libc with LD_AUDIT")
    build(tmp_path, cc)
    r = run(tmp_path, "keys")
    assert r.returncode == 0, r.stdout + r.stderr


@pytest.fixture(scope="module")
def arm64(tmp_path_factory):
    folder = tmp_path_factory.mktemp("fextls")
    if platform.machine() == "aarch64":
        cc, emulator = shutil.which("gcc"), ()
    else:
        cc, qemu = shutil.which("aarch64-linux-gnu-gcc"), shutil.which("qemu-aarch64") or shutil.which("qemu-aarch64-static")
        emulator = (qemu, "-L", "/usr/aarch64-linux-gnu") if qemu else None
    if not cc or emulator is None or not loads_an_auditor(folder, cc, emulator):
        pytest.skip("needs an arm64 PC, or an arm64 compiler with its libc and qemu-aarch64")
    build(folder, cc, hybris=True)
    return folder, emulator


def test_the_arm64_programs_keys_stay_its_own(arm64):
    r = run(arm64[0], "keys", arm64[1])
    assert r.returncode == 0, r.stdout + r.stderr


def test_ended_threads_leave_no_memory(arm64):
    """400 of them, one after the other. On the headset, 2026-12-30: 256 KB resident when ended threads are taken back, 8256 KB when they are not,
    which the limit of before (30000 KB) let pass."""
    r = run(arm64[0], "ended", arm64[1])
    assert r.returncode == 0, r.stdout + r.stderr
    mapped, resident = (int(n) for n in re.findall(r"(-?\d+) KB", r.stdout))
    assert mapped < 2000, r.stdout
    assert arm64[1] or resident < 2000, r.stdout  # an emulator's own memory counts in it


def test_a_function_looked_up_leaves_the_others_callable(arm64):
    for _ in range(3):
        r = run(arm64[0], "lookup", arm64[1])
        assert r.returncode == 0, (r.returncode, r.stdout + r.stderr)


def test_a_default_stack_gets_the_tls_copy(arm64):
    """The default stack shares its mapping with the pthread, and that mapping is larger than 1 MB."""
    r = run(arm64[0], "stack", arm64[1])
    assert r.returncode == 0, r.stdout + r.stderr


def test_a_word_written_on_the_copy_is_kept(arm64):
    r = run(arm64[0], "keep", arm64[1])
    assert r.returncode == 0, r.stdout + r.stderr


def test_a_thread_with_any_stack_has_the_copy(arm64):
    """The default stack is 8 MB. A second thread's stack shares its mapping with a neighbour, which goes away between two calls."""
    r = run(arm64[0], "stacks", arm64[1])
    assert r.returncode == 0, (r.returncode, r.stdout + r.stderr)


def test_what_the_driver_keeps_for_a_thread_is_kept(arm64):
    """Values, errno, the stack guard while FEX's allocator runs, the threads that the driver starts."""
    r = run(arm64[0], "driver", arm64[1], arm64[0] / "vendor/libdriver.so")
    assert r.returncode == 0, (r.returncode, r.stdout + r.stderr)
    assert not r.stderr


def test_the_programs_own_variables_are_the_same_on_both_sides(arm64):
    """Changed between two calls and in a callback, with libraries opened meanwhile, which moves the thread's table of modules."""
    r = run(arm64[0], "host", arm64[1], arm64[0] / "vendor/libdriver.so", arm64[0] / "late")
    assert r.returncode == 0, (r.returncode, r.stdout + r.stderr)
    assert not r.stderr
