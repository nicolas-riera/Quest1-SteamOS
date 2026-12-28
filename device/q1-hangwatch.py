#!/usr/bin/python3
"""q1-hangwatch: log what blocks the headset, into the kernel log (kept across a reboot in pstore's console-ramoops,
which an Android `adb bugreport` shows as LAST KMSG).

The kernel has neither the hung task detector nor the lockup detector. On 2026-11-08 the headset stopped answering
SSH for 35 min while Monado and journald kept running, then froze when the panels came on, and nothing in the log said
why. Every 5 s this reads /proc and writes to /dev/kmsg only when something is wrong:
  - a user thread in uninterruptible sleep (D) in two samples in a row: its kernel stack (once per thread and
    minute). Kernel threads are left out, some of them idle in D, unless three user threads stand still at once:
    then the one that they all wait for may be among them (2026-12-27: the storage's wake, behind a lock that the
    GPU's bus vote held; the log had 150 threads that waited for the storage, and not why);
  - a real-time thread that used more than 80 % of a CPU over the last interval (a spinning RT thread starves the
    per-CPU kworkers of its CPU, and anything waiting for them hangs);
  - a heartbeat once a minute: load, available memory, swap in/out pages a second.
And it restarts the headset when its storage is dead: requests that wait, and not one done for DEAD s. The storage's driver gives a request
30 s, so nothing that still works looks like that. Nobody can do anything then but hold the power button: no program gets a page of a file or
of the swap any more (worn, 2026-12-27). What was logged is still there after the restart.
It runs SCHED_FIFO 1 (above every normal thread, below the display, tracking and audio threads: a scan takes 30-60 ms, in slices)
with its memory locked, so it still runs when normal threads starve it or the disk stalls; it costs
~1 % of a CPU.
"""
import ctypes, os, re, threading, time

INTERVAL = 5.0
MOST = 24  # stacks logged in one go
DEAD = 60.0
SLICE, PAUSE = 48, 0.003  # a scan stops for PAUSE s every SLICE files (threads())
HZ = os.sysconf("SC_CLK_TCK")

libc = ctypes.CDLL(None, use_errno=True)
# Locked memory stays in RAM for good, so keep it small (2026-12-04: 48 MB locked, measured in /proc/<pid>/smaps): the
# stack readers' threads had glibc's 8 MB stacks (all locked by MCL_FUTURE, and glibc keeps a finished thread's stack
# for the next), and each thread its own malloc arena. One arena, and stacks of 256 KiB (a reader only reads a file).
libc.mallopt(-8, 1)  # M_ARENA_MAX
threading.stack_size(256 * 1024)
libc.mlockall(3)  # MCL_CURRENT | MCL_FUTURE
try:
    os.sched_setscheduler(0, os.SCHED_FIFO, os.sched_param(1))
except OSError:
    pass

kmsg = os.open("/dev/kmsg", os.O_WRONLY)


def log(msg):
    for line in msg.splitlines():
        try:
            os.write(kmsg, (("<4>q1hang: " + line)[:900] + "\n").encode())
        except OSError:
            pass


def read(path):
    try:
        with open(path, "rb") as f:
            return f.read().decode(errors="replace")
    except OSError:
        return ""


_stuck = []


def read_stack(path):
    """/proc/<pid>/task/<tid>/stack takes the task's exec lock: a task blocked in execve on a page from a stalled disk
    holds it, and a plain read would hang this loop too (2026-11-08). Read it in a helper thread, give up after 0.3 s."""
    global _stuck
    _stuck = [t for t in _stuck if t.is_alive()]
    if len(_stuck) >= 8:
        return "(not read: earlier reads still blocked)"
    box = []
    t = threading.Thread(target=lambda: box.append(read(path)), daemon=True)
    t.start()
    t.join(0.3)
    if box:
        return box[0]
    _stuck.append(t)
    return "(not readable: the task holds its exec lock)"


def threads():
    """The threads the checks look at: user threads in D, and real-time threads. A scan reads ~1070 stat files; kept
    as bytes, and only those threads parsed further (2026-12-05): 15.3 -> 11.7 ms of CPU a second with the headset idle
    (schedstat, 60 s each, same boot; 50 -> 28-31 ms a scan in a loop on a busy big core), time this
    real-time thread takes from everything else at once every INTERVAL. In slices of ~1.5 ms since 2026-12-22: in one go,
    whatever ran on its CPU (Steam's UI, SteamVR's normal threads) waited 30-60 ms, two to four frames."""
    out, n = {}, 0
    for pid in os.listdir("/proc"):
        if not pid.isdigit():
            continue
        base = "/proc/" + pid + "/task/"
        try:
            tids = os.listdir(base)
        except OSError:
            continue
        for tid in tids:
            n += 1
            if n % SLICE == 0:
                time.sleep(PAUSE)
            try:
                fd = os.open(base + tid + "/stat", os.O_RDONLY)
                try:
                    s = os.read(fd, 1024)
                finally:
                    os.close(fd)
            except OSError:
                continue
            r = s.rfind(b")")
            if r < 0:
                continue
            f = s[r + 2:].split()
            # f[0] = state (field 3); flags 9, utime 14, stime 15, processor 39, rt_priority 40, policy 41.
            # Kernel threads (PF_KTHREAD) are left out of the D check: many idle in uninterruptible sleep.
            state, rt = f[0], f[38] in (b"1", b"2")
            if state == b"D" and int(f[6]) & 0x00200000:
                state = b"K"
            if state not in (b"D", b"K") and not rt:
                continue
            out[int(tid)] = (s[s.find(b"(") + 1:r].decode(errors="replace"), state.decode(), int(f[11]) + int(f[12]),
                             int(f[36]), int(f[37]), int(f[38]), int(pid))
    return out


def standing_still(cur, prev, reported, now):
    """The threads to report: in D in both samples, and not within the last minute. Kernel threads come first, and only
    with three user threads or more."""
    both = {s: [t for t, c in cur.items() if c[1] == s and t in prev and prev[t][1] == s] for s in "DK"}
    kernel = both["K"] if len(both["D"]) >= 3 else []
    return [t for t in kernel + both["D"] if now - reported.get(t, -1e9) > 60]


def vm():
    v = {}
    for line in read("/proc/vmstat").splitlines():
        k, _, n = line.partition(" ")
        if k in ("pswpin", "pswpout"):
            v[k] = int(n)
    for line in read("/proc/meminfo").splitlines():
        if line.startswith("MemAvailable:"):
            v["avail"] = int(line.split()[1]) // 1024
    return v


class Storage:
    """Since when the disks have done nothing with requests waiting. look() gives (seconds, requests that wait)."""

    def __init__(self, now):
        self.done, self.since = None, now

    def look(self, now):
        done, waiting = 0, 0
        for disk in DISKS:
            f = read("/sys/block/%s/stat" % disk).split()
            if len(f) > 8:
                done += int(f[0]) + int(f[4])  # reads and writes completed
                waiting += int(f[8])
        if done != self.done or not waiting:
            self.done, self.since = done, now
        return now - self.since, waiting


def restart():
    """At once, by the kernel: a clean one would wait for the storage."""
    with open("/proc/sysrq-trigger", "w") as f:
        f.write("b")


DISKS = [d for d in sorted(os.listdir("/sys/block")) if re.match(r"sd[a-z]+$", d)]  # zram and the loops wait for these
prev, prev_t, prev_vm = threads(), time.monotonic(), vm()
storage = Storage(prev_t)
reported = {}
last_beat = 0.0
log("started")
while True:
    time.sleep(INTERVAL)
    cur, now = threads(), time.monotonic()
    dt = now - prev_t
    still = standing_still(cur, prev, reported, now)
    reported.update((tid, now) for tid in still)
    if len(still) > MOST:  # pstore keeps 128 KB: 150 stacks a minute pushed the start of the hang out of it (2026-12-27)
        log("%d more threads in D" % (len(still) - MOST))
    for tid in still[:MOST]:
        comm, state, *_, pid = cur[tid]
        stack = read_stack("/proc/%d/task/%d/stack" % (pid, tid)).replace("\n", " | ")
        log("D for >%.0f s: %s pid %d tid %d wchan %s: %s" %
            (dt, comm, pid, tid, read("/proc/%d/task/%d/wchan" % (pid, tid)), stack))
    for tid, (comm, state, ticks, cpu, rtprio, policy, pid) in cur.items():
        p = prev.get(tid)
        if not p:
            continue
        if policy in (1, 2):
            use = (ticks - p[2]) / HZ / dt
            if use > 0.8:
                log("RT thread %s pid %d tid %d (%s %d, cpu %d) ran %.0f %% of a CPU over %.0f s" %
                    (comm, pid, tid, "FIFO" if policy == 1 else "RR", rtprio, cpu, use * 100, dt))
    dead, waiting = storage.look(now)
    if dead >= DEAD:
        log("the storage has done nothing for %.0f s, %d requests wait: the headset restarts" % (dead, waiting))
        time.sleep(0.5)  # (the log's last lines)
        restart()
    if now - last_beat >= 60:
        v = vm()
        log("load %s, available %d MB, swap in %.0f out %.0f pages/s" %
            (" ".join(read("/proc/loadavg").split()[:3]), v.get("avail", 0),
             (v.get("pswpin", 0) - prev_vm.get("pswpin", 0)) / max(now - last_beat, 1),
             (v.get("pswpout", 0) - prev_vm.get("pswpout", 0)) / max(now - last_beat, 1)) if last_beat else
            "load %s, available %d MB" % (" ".join(read("/proc/loadavg").split()[:3]), v.get("avail", 0)))
        prev_vm, last_beat = v, now
    reported = {t: r for t, r in reported.items() if t in cur}
    prev, prev_t = cur, now
