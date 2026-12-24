"""tools/headset-dev/lepton and the test kernel of issue #94: when an experiment is ended, what Valve's podman command becomes
here, and that nothing of it reaches the boot image of a release. The container itself is the headset's (docs/lepton-prep.md)."""
import importlib.util
import os
import re
import shutil
import socket
import subprocess
import sys

import pytest

HERE = os.path.join("tools", "headset-dev", "lepton")


@pytest.fixture
def guard(root):
    spec = importlib.util.spec_from_file_location("lepton_guard", os.path.join(root, HERE, "guard.py"))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def looks(guard, values, **kw):
    """(available MB, storage pages a second) twice a second: the look that ended it, and why."""
    w, a = guard.Watch(260, 600), dict(battery=None, worn=False)
    a.update(kw)
    for i, (avail, faults) in enumerate(values):
        why = w.look(i / 2, 0.5, avail, faults, a["battery"], a["worn"])
        if why:
            return i, why
    return None, None


def test_memory_under_the_floor_twice_ends_it(guard):
    assert looks(guard, [(800, 0)] * 50) == (None, None)
    assert looks(guard, [(800, 0), (200, 0), (300, 0), (200, 0), (800, 0)]) == (None, None)
    i, why = looks(guard, [(800, 0), (250, 0), (240, 0)])
    assert i == 2 and why.startswith("memory")


def test_storage_read_back_ends_it_only_when_memory_is_short(guard):
    assert looks(guard, [(900, 5000)] * 100) == (None, None)  # a big program that loads
    i, why = looks(guard, [(300, 5000)] * 100)
    assert i == 5 and why.startswith("storage")


def test_time_battery_and_a_wearer_end_it(guard):
    i, why = looks(guard, [(900, 0)] * 2000)
    assert i == 1200 and why.startswith("time")
    assert looks(guard, [(900, 0)], battery=12)[1].startswith("battery")
    assert looks(guard, [(900, 0)], battery=13) == (None, None)
    assert looks(guard, [(900, 0)], worn=True)[1]


def run_args(root, net, *args):
    bash = shutil.which("bash")
    if not bash or os.name == "nt":
        pytest.skip("needs a Linux bash")
    script = 'source "$0"; q1_run_args "$@"; printf "%s\\n" "${Q1_ARGS[@]}"'
    env = dict(os.environ, Q1_LEPTON_TEST="1", Q1_LEPTON_NET=net)
    r = subprocess.run([bash, "-euc", script, os.path.join(root, HERE, "liblepton-q1.sh"), *args], env=env, text=True,
                       capture_output=True)
    assert r.returncode == 0, r.stderr
    return r.stdout.splitlines()


PASTA = "--network=pasta:-I,eth0,-a,10.0.2.15,--map-gw,-t,auto,-u,auto,--no-splice,--log-file=/dev/null"


def test_podman_arguments(root):
    given = ["--replace", "--cgroupns=private", "--ulimit", "nice=20:20", "--mount", "type=bind,source=/sys/kernel/debug,destination=/sys/kernel/debug,rw",
             "--mount", "type=bind,source=/dev/dri/renderD128,destination=/dev/kgsl-3d0,rw", "--mount",
             "type=bind,source=/dev/kgsl-3d0,destination=/dev/kgsl-3d0,rw", "--ulimit", "nofile=1:1", "--mount",
             "type=devpts,destination=/dev/pts,mode=644,ptmxmode=666", PASTA, "--rootfs", "/a b:O", "/init"]
    kept = ["--cgroups=disabled", "--replace", "--cgroupns=host", "--mount", "type=bind,source=/dev/kgsl-3d0,destination=/dev/kgsl-3d0,rw", "--ulimit", "nofile=1:1",
            "--mount", "type=devpts,destination=/dev/pts,mode=644,ptmxmode=666,newinstance"]
    assert run_args(root, "none", *given) == kept + ["--network=none", "--rootfs", "/a b:O", "/init"]
    assert run_args(root, "host", *given)[-4] == "--network=host"
    net = run_args(root, "pasta", *given)[-4]
    # the container reaches the network, nobody reaches the container (its adb asks no password)
    assert net.startswith("--network=pasta:-I,eth0") and net.endswith(",-t,none,-u,none") and "auto" not in net


def layer(root, here, **env):
    """The layer that liblepton-q1.sh picks, or None when it stops."""
    bash = shutil.which("bash")
    if not bash or os.name == "nt":
        pytest.skip("needs a Linux bash")
    e = dict(os.environ, Q1_LEPTON_TEST="1", Q1_LEPTON_HERE=str(here), **env)
    r = subprocess.run([bash, "-euc", 'source "$0"; q1_find_layer; echo "$Q1_LAYER"', os.path.join(root, HERE, "liblepton-q1.sh")],
                       env=e, text=True, capture_output=True)
    return r.stdout.strip() if r.returncode == 0 else None


def test_the_applications_vulkan_layer(root, tmp_path):
    ours, other = tmp_path / "libVkLayer_quest1_android.so", tmp_path / "layer.so"
    assert layer(root, tmp_path, Q1_LEPTON_GPU="blob") == ""
    ours.write_text("")
    other.write_text("")
    assert layer(root, tmp_path, Q1_LEPTON_GPU="blob") == str(ours)
    assert layer(root, tmp_path) == ""  # software: no Meta driver to complete
    assert layer(root, tmp_path, Q1_LEPTON_GPU="blob", Q1_LEPTON_LAYER="none") == ""
    assert layer(root, "/nowhere", Q1_LEPTON_LAYER=str(ours)) == str(ours)
    # a name Android's loader passes by, a file that is not there: every vkCreateInstance would fail
    assert layer(root, tmp_path, Q1_LEPTON_LAYER=str(other)) is None
    assert layer(root, tmp_path, Q1_LEPTON_LAYER=str(tmp_path / "libVkLayer_x.so")) is None


def test_metas_driver_never_without_its_door(root, tmp_path):
    bash = shutil.which("bash")
    if not bash or os.name == "nt":
        pytest.skip("needs a Linux bash")

    def go(gpu):
        e = dict(os.environ, Q1_LEPTON_TEST="1", Q1_LEPTON_HERE=str(tmp_path), Q1_LEPTON_GPU=gpu)
        return subprocess.run([bash, "-euc", 'source "$0"; q1_find_hal', os.path.join(root, HERE, "liblepton-q1.sh")], env=e).returncode
    assert go("blob") != 0 and go("software") == 0
    (tmp_path / "libquest1_vkhal.so").write_text("")
    assert go("blob") == 0


def test_metas_driver_comes_with_its_compiler(root):
    """Opened with the first shader only, so nothing misses it before."""
    text = open(os.path.join(root, HERE, "liblepton-q1.sh"), encoding="utf-8").read()
    libs = re.search(r"^Q1_BLOBS=\((.*)\)$", text, re.M).group(1).split()
    assert set(libs) == {"libgsl.so", "libadreno_utils.so", "libllvm-glnext.so", "libllvm-qgl.so"}
    assert 'for f in "${Q1_BLOBS[@]}"' in text


WAITS = r"""
#define _GNU_SOURCE
#include <errno.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
static int never;
__attribute__((noinline)) long waits_for_a_frame(void)
{
    struct timespec t = {30, 0};
    long r = syscall(SYS_futex, &never, FUTEX_WAIT, 0, &t, 0, 0);
    return r + errno;
}
static void *frame_loop(void *a) { return (void *)(waits_for_a_frame() + 1); }
int main(void) { pthread_t t; pthread_create(&t, 0, frame_loop, 0); pthread_setname_np(t, "frames"); pthread_join(t, 0); return 0; }
"""


@pytest.fixture
def appwatch(root):
    if os.name == "nt":
        pytest.skip("reads Linux' /proc")
    spec = importlib.util.spec_from_file_location("appwatch", os.path.join(root, HERE, "appwatch.py"))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def test_where_a_program_waits(root, appwatch, build_native):
    if not sys.platform.startswith("linux") or os.uname().machine not in appwatch.REGS:
        pytest.skip("needs Linux")
    exe = build_native(WAITS, lang="c", flags=["-pthread", "-fno-omit-frame-pointer", "-rdynamic"])
    p = subprocess.Popen([exe])
    try:
        script = os.path.join(root, HERE, "appwatch.py")
        seen = subprocess.run([sys.executable, script, exe, "1", "all"], capture_output=True, text=True, timeout=60)
        # (its calls are for whoever may trace it: not another program of the same user, as Ubuntu is set)
        if re.search(r"\n +20 x S \S+ +\?", seen.stdout):
            pytest.skip("no program may look at another's calls here")
        assert re.search(r"frames +ran +0\.0 %.*\n +20 x S \S+ +(futex|call 202)\(0x[0-9a-f]+, 0x0, 0x0, 0x[0-9a-f]+\)", seen.stdout), seen.stdout + seen.stderr
        held = subprocess.run([sys.executable, script, exe, "stacks"], capture_output=True, text=True, timeout=60)
        if "20 x" not in held.stdout.split("frames")[-1]:
            pytest.skip("no ptrace here: " + held.stdout[-300:])
        assert re.search(r"thread \d+ frames\n +20 x .*(\n +< .*)*\n +< frame_loop \[", held.stdout), held.stdout
        if os.uname().machine == "aarch64":  # (x86 keeps no return address of a call without a frame)
            assert "< waits_for_a_frame [" in held.stdout
        assert p.poll() is None  # let go of, and still waiting
    finally:
        p.kill()
        p.wait()


def test_the_scripts_run_from_anywhere(root):
    """podman as steamos refuses to start from root's own folder, where a script is often called."""
    common = open(os.path.join(root, HERE, "try-common.sh"), encoding="utf-8").read()
    assert common.index("\ncd / ") < common.index("podman exec")
    for f in ("blob-try.sh", "hello-try.sh", "seen-try.sh"):
        text = open(os.path.join(root, HERE, f), encoding="utf-8").read()
        assert "/try-common.sh" in text and text.index("/try-common.sh") < text.index("install_app")


def test_the_gpus_time(appwatch, monkeypatch):
    # every clock's microseconds together; no such file (the PC): nothing, and no error
    monkeypatch.setattr(appwatch, "read", lambda path, default="": "120 30 0 5 \n" if path.endswith("gpu_clock_stats") else default)
    assert appwatch.gpu_busy_us() == 155
    monkeypatch.setattr(appwatch, "read", lambda path, default="": default)
    assert appwatch.gpu_busy_us() == 0


def test_a_threads_time(appwatch):
    # 2 s: ran 0.5, waited for a CPU 1.0, put on one 30 times
    assert appwatch.shares((0, 0, 10), (500000000, 1000000000, 40), 2.0) == (25.0, 50.0, 15.0)
    assert appwatch.syscall("98 0x7f 0x0 0x2 0x7e 0x0 0x0 0x7fe 0x7f8\n") == "futex(0x7f, 0x0, 0x2, 0x7e)"
    assert appwatch.syscall("running\n") == "running"


def test_a_dead_compositors_socket_is_not_taken_for_a_live_one(root, tmp_path):
    """The file stays when the guard kills weston: Android's display service then never comes up, nor Android."""
    if not sys.platform.startswith("linux") or not shutil.which("bash"):  # (a socket's path is too long in macOS' temporary folder)
        pytest.skip("needs Linux")
    run, tool, bins = tmp_path / "r", tmp_path / "Lepton", tmp_path / "bin"
    for d in (run, tool / "images" / "rootfs", tool / "liblepton", bins):
        d.mkdir(parents=True)
    path = str(run / "wayland-lepton")
    dead = socket.socket(socket.AF_UNIX)
    dead.bind(path)
    dead.close()
    ask = "python3 -c 'import socket; socket.socket(socket.AF_UNIX).connect(\"%s\")'" % path
    listen = ("import os, socket, time\nif os.path.exists('%s'): os.unlink('%s')\ns = socket.socket(socket.AF_UNIX)\ns.bind('%s')\n"
              "s.listen()\ntime.sleep(20)\n" % (path, path, path))
    for f, text in ((tool / "lepton", "#!/bin/sh\n%s && echo connected\n" % ask), (tool / "liblepton" / "liblepton.sh", ""),
                    (bins / "weston", "#!%s\n%s" % (sys.executable, listen))):
        f.write_text(text)
        f.chmod(0o755)
    env = dict(os.environ, HOME=str(tmp_path), XDG_RUNTIME_DIR=str(run), LEPTON_Q1_SOURCE=str(tool), PATH="%s:%s" % (bins, os.environ["PATH"]))
    go = lambda: subprocess.run(["bash", os.path.join(root, HERE, "lepton-q1"), "start", "dev"], env=env, text=True,
                                capture_output=True, timeout=60)
    r = go()
    assert r.returncode == 0 and "connected" in r.stdout, r.stderr
    os.unlink(path)
    (bins / "weston").write_text("#!/bin/sh\necho no display >&2\nexit 1\n")
    r = go()
    assert r.returncode == 1 and "no display" in r.stderr


def test_a_release_kernel_has_nothing_of_it(root):
    build = open(os.path.join(root, "tools", "build-boot.sh"), encoding="utf-8").read()
    block = re.search(r"\n\tLEPTON=/dev/null\n\tif \[ -n \"\$\{Q1_LEPTON:-\}\" \]; then\n(.*?)\n\tfi\n", build, re.S)
    assert "fuse-userns.patch" in block.group(1) and "lepton.config" in block.group(1)
    rest = re.sub(r"(?m)^\s*#.*$", "", build.replace(block.group(0), ""))
    assert "fuse-userns.patch" not in rest and "lepton.config" not in rest
    for folder in (".github", os.path.join("tools", "ci"), "installer"):
        for d, _, files in os.walk(os.path.join(root, folder)):
            for f in files:
                with open(os.path.join(d, f), encoding="utf-8", errors="replace") as h:
                    assert "Q1_LEPTON" not in h.read(), f


def test_fuse_in_a_user_namespace_comes_with_foreign_mounts_as_nosuid(root):
    patch = open(os.path.join(root, "kernel", "fuse-userns.patch"), encoding="utf-8").read()
    added = [l for l in patch.splitlines() if l.startswith("+")]
    assert any("FS_USERNS_MOUNT" in l for l in added)
    for f in ("fs/exec.c", "security/commoncap.c", "security/selinux/hooks.c"):
        part = patch.split("diff --git a/%s " % f)[1].split("diff --git")[0]
        assert re.search(r"^\+.*mnt_may_suid\(bprm->file->f_path\.mnt\)", part, re.M), f
