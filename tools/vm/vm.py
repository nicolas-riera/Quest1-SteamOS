#!/usr/bin/env python3
"""The installed system started in a virtual machine: QEMU's arm64 "virt" board with the headset's kernel (Meta's tree and
our patches, built for it by tools/build-boot.sh vm), our own initramfs, and a disk laid out as the headset's. Nothing of
the headset's hardware is there (no GPU, tracking, display, modem), but what decides whether a system boots, updates and
comes back is: Linux 4.4's ext4 and overlayfs, initrd/init, rootsel.sh, systemd, the update's services, and the power cut.

    vm.py disk OUT.raw USERDATA.raw BOOT.img             a disk with boot_a, boot_b and userdata, made from an installed
                                                         system's file (installer/update.py fresh --device on a loop device)
    vm.py initrd OUT.gz BOOT.img [--tree DIR]            the boot image's initramfs, able to run a job (below); --tree: with
                                                         this source tree's initrd/init and rootsel.sh
                                                         A boot image that is the installer's (tools/build-boot.sh
                                                         installer): its agent then answers on the machine's network
                                                         (run --forward 8077), and --tree gives it this tree's installer/
    vm.py run DISK --kernel Image.vm --initrd OUT.gz --log FILE [--job FILE --share DIR] [--slot a|b] [--timeout S]
                                                         start it, until it powers off or restarts. Without a job: systemd
    vm.py cuts DISK ... --job FILE --times N             the same job, the power cut N times at random moments, each time
                                                         started again; then once to its end

A job is a shell script run in the root in place of systemd (python3 and the rest of the system are there); the folder
--share is /run/share in it. The console, with the kernel's and our init's messages, goes to --log.
Needs qemu-system-aarch64, sgdisk, losetup (root) for "disk". docs/updates.md, "Tests"."""
import argparse, gzip, os, random, re, shlex, shutil, signal, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "ci"))
from image_tests import cpio_newc, parse_boot_header  # noqa: E402

MB = 1 << 20
JOB = """#!/run/holo-init/sh
export PATH=/usr/local/sbin:/usr/local/bin:/usr/bin:/usr/sbin HOME=/root
exec </dev/console >/dev/console 2>&1
B=/run/holo-init/busybox
mount -t tmpfs tmpfs /tmp; mkdir -p /dev/shm; mount -t tmpfs tmpfs /dev/shm
$B ifconfig lo 127.0.0.1 up; $B ifconfig eth0 10.0.2.15 netmask 255.255.255.0 up; $B route add default gw 10.0.2.2
mkdir -p /run/share; mount -t 9p -o trans=virtio,version=9p2000.L,msize=262144 share /run/share
echo "JOB START in version $(cat /run/quest1-root), Linux $(uname -r)"
$B sh /run/share/.job; echo "JOB EXIT $?"
sync; $B poweroff -f
"""
HOOK = """		case " $(cat /newroot/proc/cmdline) " in *" q1job "*)
			cp /q1job.sh /newroot/run/; exec switch_root /newroot /run/holo-init/sh /run/q1job.sh ;;
		*" q1hurry "*) # a version that cannot run well here is given up after 1 min, not after 7
			q1d=/newroot/run/systemd/system/quest1-update-confirm.service.d; mkdir -p $q1d
			printf '[Service]\\nExecStart=\\nExecStart=/usr/local/sbin/quest1-update confirm --timeout 60\\n' > $q1d/vm.conf ;;
		esac
"""
SWITCH = "\t\texec switch_root /newroot /usr/lib/systemd/systemd"


def disk(out, userdata, boot):
    size = os.path.getsize(userdata)
    with open(out, "wb") as f:
        f.truncate(size + 256 * MB)
    subprocess.run(["sgdisk", "-n", "1:0:+64M", "-c", "1:boot_a", "-n", "2:0:+64M", "-c", "2:boot_b", "-n",
                    "3:0:+%dK" % (size // 1024), "-c", "3:userdata", out], check=True, stdout=subprocess.DEVNULL)

    def start(n):
        text = subprocess.run(["sgdisk", "-i", str(n), out], check=True, capture_output=True, text=True).stdout
        return int(re.search(r"First sector: (\d+)", text).group(1)) * 512
    for n in (1, 2):
        with open(boot, "rb") as i, open(out, "r+b") as o:
            o.seek(start(n))
            shutil.copyfileobj(i, o)
    loop = subprocess.run(["losetup", "-f", "--show", "-o", str(start(3)), "--sizelimit", str(size), out], check=True,
                          capture_output=True, text=True).stdout.strip()
    try:
        subprocess.run(["dd", "if=" + userdata, "of=" + loop, "bs=4M", "conv=sparse,notrunc", "status=none"], check=True)
        subprocess.run(["sync"])
    finally:
        subprocess.run(["losetup", "-d", loop])


def with_job(init):
    """initrd/init that starts a job in place of systemd when the kernel's command line has q1job."""
    if init.count(SWITCH) != 1:
        raise SystemExit("initrd/init changed: no single switch_root to systemd")
    return init.replace(SWITCH, HOOK + SWITCH)


AGENT = "python3 -u /installer/agent.py"


def with_network(init, args=""):
    """installer/micro-init with its agent on the virtual machine's network (the USB one leads nowhere), its errors on the
    console."""
    if init.count(AGENT) != 1:
        raise SystemExit("installer/micro-init changed: no single start of the agent")
    net = "ifconfig eth0 10.0.2.15 netmask 255.255.255.0 up; route add default gw 10.0.2.2\n"
    return init.replace("while :; do\n\t" + AGENT, net + "while :; do\n\t" + AGENT + " --listen 0.0.0.0 --args " + shlex.quote(args)).replace(
        ">> /run/agent.log 2>&1", "> /dev/console 2>&1")


def newc(entries):
    """A newc cpio archive of {path: (mode, contents)}."""
    out = bytearray()

    def add(name, mode, data, ino):
        n = name.encode() + b"\0"
        out.extend(b"070701" + b"".join(b"%08X" % v for v in (ino, mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(n), 0)) + n)
        out.extend(bytes(-len(out) % 4))
        out.extend(data)
        out.extend(bytes(-len(out) % 4))
    for i, (name, (mode, data)) in enumerate(entries.items()):
        add(name, mode, data, i + 1)
    add("TRAILER!!!", 0, b"", 0)
    return bytes(out)


def initrd(out, boot, tree=None, args=""):
    with open(boot, "rb") as f:
        entries = cpio_newc(gzip.decompress(parse_boot_header(f.read())["ramdisk"]))
    # (its device nodes are left out: initrd/init mounts devtmpfs first, and the kernel's console is on it)
    entries = {k: v for k, v in entries.items() if not k.startswith("dev/")}
    if "installer/agent.py" in entries:
        if tree:
            with open(os.path.join(tree, "tools", "build-boot.sh"), encoding="utf-8") as f:
                files = re.search(r"cp (agent\.py[^\"]*)", f.read()).group(1).replace("\\", " ").split()
            entries = {k: v for k, v in entries.items() if not k.startswith("installer/")}
            for n in files:
                with open(os.path.join(tree, "installer", n), "rb") as f:
                    entries["installer/" + n] = (0o100644, f.read().replace(b"\r", b""))
            with open(os.path.join(tree, "installer", "micro-init"), "rb") as f:
                entries["init"] = (0o100755, f.read().replace(b"\r", b""))
        entries["init"] = (0o100755, with_network(entries["init"][1].decode(), args).encode())
        with open(out, "wb") as f:
            f.write(gzip.compress(newc(entries), 1))
        return
    for n in ("init", "rootsel.sh") if tree else ():
        with open(os.path.join(tree, "initrd", n), "rb") as f:
            entries[n] = (0o100755, f.read().replace(b"\r", b""))
    entries["init"] = (0o100755, with_job(entries["init"][1].decode()).encode())
    entries["q1job.sh"] = (0o100755, JOB.encode())
    with open(out, "wb") as f:
        f.write(gzip.compress(newc(entries), 1))


def command(a, log):
    share = a.share or tempfile.mkdtemp(prefix="q1vm-")
    if a.job:
        shutil.copyfile(a.job, os.path.join(share, ".job"))
    # (rng_core.default_quality: as on the headset, tools/build-boot.sh: the hardware's random numbers count at once, or
    # Python waits for minutes)
    append = "console=ttyAMA0 loglevel=7 rng_core.default_quality=700 androidboot.slot_suffix=_%s %s %s" % (a.slot, "q1job" if a.job else "", a.append)
    fmt = "qcow2" if a.disk.endswith(".qcow2") else "raw"
    return [*shlex.split(a.qemu), "-M", "virt", "-cpu", "cortex-a76", "-smp", str(a.cpus), "-m", a.memory, "-accel",
            "tcg,thread=multi", "-kernel", a.kernel, "-initrd", a.initrd, "-append", append, "-device", "virtio-scsi-pci,romfile=",
            # writeback: what the machine has flushed is kept when QEMU is killed, what it still had in memory is lost
            "-drive", "file=%s,format=%s,if=none,id=d,cache=writeback,discard=unmap" % (a.disk, fmt), "-device", "scsi-hd,drive=d",
            "-netdev", "user,id=n" + "".join(",hostfwd=tcp:127.0.0.1:%d-:%d" % (p, p) for p in a.forward), "-device", "virtio-net-pci,netdev=n,romfile=", "-device",
            "virtio-rng-pci,romfile=", "-virtfs",
            "local,path=%s,mount_tag=share,security_model=none" % share, "-display", "none", "-serial", "file:" + log, "-monitor",
            "none", "-no-reboot"]


def run(a, log, cut=None):
    """Until it ends by itself, or cut seconds after its start: killed, as when the power goes. True when it ended."""
    p = subprocess.Popen(command(a, log))
    try:
        p.wait(cut or a.timeout)
        return True
    except subprocess.TimeoutExpired:
        p.send_signal(signal.SIGKILL)
        p.wait()
        if cut is None:
            print("still running after %d s: stopped" % a.timeout)
        return False


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0], formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__)
    sub = ap.add_subparsers(dest="cmd", required=True)
    d = sub.add_parser("disk")
    d.add_argument("out")
    d.add_argument("userdata")
    d.add_argument("boot")
    i = sub.add_parser("initrd")
    i.add_argument("out")
    i.add_argument("boot")
    i.add_argument("--tree")
    i.add_argument("--update-args", default="", help="the installer's: more arguments for update.py (--base URL)")
    for name in ("run", "cuts"):
        r = sub.add_parser(name)
        r.add_argument("disk")
        r.add_argument("--kernel", required=True)
        r.add_argument("--initrd", required=True)
        r.add_argument("--log", required=True)
        r.add_argument("--job", required=name == "cuts")
        r.add_argument("--share")
        r.add_argument("--slot", default="a", choices=("a", "b"))
        r.add_argument("--forward", type=int, action="append", default=[], help="a port of the machine, on this one")
        r.add_argument("--append", default="", help="more for the kernel's command line")
        r.add_argument("--timeout", type=int, default=3600)
        r.add_argument("--cpus", type=int, default=2)
        r.add_argument("--memory", default="3G")
        r.add_argument("--qemu", default="qemu-system-aarch64")
        if name == "cuts":
            r.add_argument("--times", type=int, default=5)
            r.add_argument("--first", type=float, default=5, help="no cut before this many seconds")
            r.add_argument("--last", type=float, default=300, help="nor after this many")
            r.add_argument("--seed", type=int)
    a = ap.parse_args()
    if a.cmd == "disk":
        disk(a.out, a.userdata, a.boot)
    elif a.cmd == "initrd":
        initrd(a.out, a.boot, a.tree, a.update_args)
    elif a.cmd == "run":
        sys.exit(0 if run(a, a.log) else 1)
    else:
        rnd = random.Random(a.seed)
        for n in range(a.times):
            t = rnd.uniform(a.first, a.last)
            t0 = time.time()
            if run(a, "%s.%d" % (a.log, n + 1), t):
                print("start %d: ended by itself after %d s" % (n + 1, time.time() - t0), flush=True)
                break
            print("start %d: power cut after %.1f s" % (n + 1, t), flush=True)
        else:
            sys.exit(0 if run(a, a.log) else 1)
        shutil.copyfile("%s.%d" % (a.log, n + 1), a.log)


if __name__ == "__main__":
    main()
