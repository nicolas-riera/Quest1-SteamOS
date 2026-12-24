#!/usr/bin/python3
"""guard.py: run one experiment on the headset so that it cannot take the headset down (issue #94; docs/lepton-prep.md).

    guard.py NAME --minutes N [--max-mb 900] [--floor-mb 260] [--need-mb 900] [--env K=V ...] -- command [args...]

As root. The command runs as steamos in a systemd unit of its own (q1exp-NAME): a memory limit, a limit of tasks, a time limit
that systemd enforces by itself, low priorities, and everything in it is ended together. Beside it this program looks twice a
second, with its memory locked and at a real-time priority, and ends every process of the unit when
  - MemAvailable stays under the floor for two looks (the limit alone does not see the GPU's memory nor what went to zram),
  - storage is read back faster than FAULTS pages a second for 3 s with little memory left (what came before each freeze),
  - the headset's battery is at 12 %, or someone starts wearing it (/run/q1-user-testing), or the time is over.
It does not start when memory is short, the headset is worn or asleep, or another experiment runs. The log, written at once
(fsync: it is what a freeze leaves), is /userdata/lepton-prep/NAME-DATE/: guard.log, out.log (capped), dmesg.log at the end.
Exit: the command's own code, 124 ended here, 125 not started."""
import argparse, ctypes, glob, os, signal, subprocess, sys, time

LOGS = "/userdata/lepton-prep"
FAULTS = 700  # pages read back from storage a second: q1-memguard's own limit (src/memguard/q1_memguard.c)
OUT_CAP = 8 << 20


class Watch:
    """The decision, without the headset: feed it looks, it says why to end the experiment (tests/test_lepton_prep.py)."""

    def __init__(self, floor_mb, seconds):
        self.floor, self.seconds, self.low, self.faulty = floor_mb, seconds, 0, 0.0

    def look(self, elapsed, dt, avail_mb, faults_s, battery, worn):
        self.low = self.low + 1 if avail_mb < self.floor else 0
        self.faulty = self.faulty + dt if faults_s > FAULTS and avail_mb < 1.5 * self.floor else 0.0
        if self.low >= 2:
            return "memory: %d MB available, floor %d" % (avail_mb, self.floor)
        if self.faulty >= 3:
            return "storage: %d pages read back a second, %d MB available" % (faults_s, avail_mb)
        if elapsed >= self.seconds:
            return "time: %d s" % self.seconds
        if battery is not None and battery <= 12:
            return "battery: %d %%" % battery
        if worn:
            return "the headset is in use"
        return None


def fields(path):
    out = {}
    with open(path) as f:
        for line in f:
            k, v = line.split()[:2]
            out[k.rstrip(":")] = int(v)
    return out


def battery():
    for p in glob.glob("/sys/class/power_supply/battery/capacity"):
        with open(p) as f:
            return int(f.read())
    return None


def pids(cgroup):
    out = []
    for d, _, _ in os.walk(cgroup):
        try:
            with open(d + "/cgroup.procs") as f:
                out += [int(x) for x in f if int(x) > 0]
        except OSError:
            pass
    return out


def usage(cgroup):
    """MB of the unit's processes: resident and in swap (memory.current leaves out what is in zram)."""
    kb = {"VmRSS": 0, "VmSwap": 0}
    for p in pids(cgroup):
        try:
            with open("/proc/%d/status" % p) as f:
                for line in f:
                    k = line.split(":")[0]
                    if k in kb:
                        kb[k] += int(line.split()[1])
        except OSError:
            pass
    return kb["VmRSS"] // 1024, kb["VmSwap"] // 1024


def end(cgroup):
    """No cgroup.kill on 4.4: again until nothing is left, as a process may have started another meanwhile."""
    for _ in range(40):
        left = pids(cgroup)
        if not left:
            return True
        for p in left:
            try:
                os.kill(p, signal.SIGKILL)
            except OSError:
                pass
        time.sleep(0.1)
    return False


def refuse(a):
    mem = fields("/proc/meminfo")["MemAvailable"] // 1024
    if mem < a.need_mb:
        return "%d MB available, %d wanted: stop SteamVR and Steam first, or restart Steam" % (mem, a.need_mb)
    for p, why in (("/run/q1-user-testing", "someone wears the headset"), ("/run/quest1-standby", "the headset sleeps")):
        if os.path.exists(p):
            return why
    b = battery()
    if b is not None and b <= 20:
        return "battery at %d %%" % b
    if glob.glob("/sys/fs/cgroup/system.slice/q1exp-*"):
        return "another experiment runs"
    return None


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("name")
    p.add_argument("--minutes", type=float, required=True)
    p.add_argument("--max-mb", type=int, default=900)
    p.add_argument("--floor-mb", type=int, default=260)
    p.add_argument("--need-mb", type=int, default=900)
    p.add_argument("--env", action="append", default=[])
    p.add_argument("command", nargs="+")
    a = p.parse_args()
    why = refuse(a)
    if why:
        print("guard: not started: " + why, file=sys.stderr)
        return 125
    libc = ctypes.CDLL(None)
    libc.mallopt(-8, 1)
    libc.mlockall(3)
    os.sched_setscheduler(0, os.SCHED_FIFO | os.SCHED_RESET_ON_FORK, os.sched_param(2))
    d = "%s/%s-%s" % (LOGS, a.name, time.strftime("%m%d-%H%M%S"))
    os.makedirs(d)
    log = open(d + "/guard.log", "w")

    def say(s):
        log.write("%s %s\n" % (time.strftime("%T"), s))
        log.flush()
        os.fsync(log.fileno())

    unit, seconds = "q1exp-" + a.name, int(a.minutes * 60)
    say("%s: %s" % (unit, " ".join(a.command)))
    env = ["HOME=/home/steamos", "USER=steamos", "XDG_RUNTIME_DIR=/run/user/1000", "TERM=dumb",
           "DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus"] + a.env
    props = ["User=steamos", "Delegate=yes", "MemoryMax=%dM" % a.max_mb, "TasksMax=1200", "Nice=10", "OOMScoreAdjust=900",
             "RuntimeMaxSec=%d" % (seconds + 15), "TimeoutStopSec=5", "KillMode=control-group", "LimitCORE=0",
             "IOSchedulingClass=idle"]
    # its output comes through a pipe and is cut here: the experiment cannot fill the storage
    run = subprocess.Popen(["systemd-run", "--quiet", "--pipe", "--wait", "--collect", "--unit=" + unit] +
                           ["--property=" + x for x in props] + ["--setenv=" + x for x in env] + ["--"] + a.command,
                           stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    os.set_blocking(run.stdout.fileno(), False)
    out, written = open(d + "/out.log", "wb"), 0
    cgroup = "/sys/fs/cgroup/system.slice/%s.service" % unit
    watch, t0, why, n, low = Watch(a.floor_mb, seconds), time.monotonic(), None, 0, 1 << 30
    last, before = t0, fields("/proc/vmstat")
    while run.poll() is None:
        time.sleep(0.5)
        chunk = run.stdout.read()
        if chunk and written < OUT_CAP:
            out.write(chunk)
            out.flush()
            written += len(chunk)
        now, vm, mem = time.monotonic(), fields("/proc/vmstat"), fields("/proc/meminfo")
        dt, last = now - last, now
        # major faults less those that zram and the swap file served
        back = vm["pgmajfault"] - before["pgmajfault"] - vm.get("pswpin", 0) + before.get("pswpin", 0)
        before, avail = vm, mem["MemAvailable"] // 1024
        low = min(low, avail)
        why = watch.look(now - t0, dt, avail, max(back, 0) / dt, battery() if n % 20 == 0 else None,
                         os.path.exists("/run/q1-user-testing"))
        if n % 10 == 0 or why:
            say("%4d s: %d MB available, %d swap free; the unit: %d resident, %d swapped, %d processes" % (
                (now - t0, avail, mem["SwapFree"] // 1024) + usage(cgroup) + (len(pids(cgroup)),)))
        n += 1
        if why:
            say("ENDED: " + why)
            say("all its processes gone: %s" % end(cgroup))
            break
    code = run.wait(timeout=30)
    out.write(run.stdout.read() or b"")
    out.close()
    say("exit %s, lowest available %d MB" % (code, low))
    with open(d + "/dmesg.log", "wb") as f:
        f.write(subprocess.run(["dmesg"], stdout=subprocess.PIPE).stdout[-(1 << 20):])
    print("%s: exit %s%s, lowest available %d MB, log %s" % (unit, code, ", ended: " + why if why else "", low, d))
    return 124 if why else code


if __name__ == "__main__":
    sys.exit(main())
