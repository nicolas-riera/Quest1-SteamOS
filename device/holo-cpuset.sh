#!/bin/sh
# Keep Meta's tracking on CPUs 0-3 for itself, and everything else in userspace on CPUs 4-7 (run as root on the native
# Holo system; idempotent). Install: sh holo-cpuset.sh
#
# Why: trackingservice needs ~3 of the four little cores (IOTcam ~1.2, controllers ~0.85, the SyncBoss thread, the
# sensors HAL). Android keeps everything else off them; here vrserver, Steam and its webhelpers ran there too, and the
# engine answered with "Map tracking did not run" and "Bad map tracking" 30-50 times a minute, then lost its map and
# opened new ones (2026-11-12/13, docs/boundary.md "Tracking starved of CPU"). A live `taskset` of everything to 4-7
# fixed it (0-1 bad frames a minute) but was lost at each restart, and Steam pins its own webhelpers to CPUs 2-6 by
# itself, which no CPUAffinity= can beat.
#
# How: a cpuset v1 hierarchy (compiled into the 4.4 kernel; cgroup2 only has memory+pids, no AllowedCPUs), mounted on
# /run/q1cpuset (/dev/cpuset is the RAM-file stand-in of Android's cpusets for libosutils, leave it). Three sets:
#   tracking  CPUs 0-3  the android-* units (Meta's stack)
#   ui        CPUs 0-7  Steam's web pages (steamwebhelper), since 2026-12-24 (below)
#   rest      CPUs 4-7  every other userspace task, SteamVR, Monado, q1apps, sshd...
# A cpuset is a hard limit: when Steam calls sched_setaffinity(2-6) the kernel cuts it to 4-6. Children inherit the set,
# and PID 1 is in `rest`, so every unit systemd starts later is born there. Kernel threads stay in the root set
# (per-CPU kthreads cannot move and must not). The cgroup2 tree systemd uses is untouched: a v1 hierarchy with a
# controller cgroup2 does not own coexists with it.
# Two exceptions in `rest` although they are android-* units: q1trackd (feeds the poses to Monado, which presents at
# 72 Hz, and itself only waits on binder and copies; on the little cores it would queue behind trackingservice's 3
# busy cores) and q1anchord (a poll loop). Monado stays in `rest` with its RT threads (vsync 98, compositor 51-53).
# android-* units must not set CPUAffinity=0-3 any more: from inside `rest` that mask is empty and the start fails.
# Instead they run `q1-cpuset quick %n` as ExecStartPost to place the new service's threads.
#
# Interrupts: every device interrupt lands on CPU 0 by default (affinity 0-7, the GIC delivers to the first CPU), so
# the Wi-Fi's too, and with it the receive path of the Steam Link VR stream: its softirq work, once it runs long, goes
# to ksoftirqd/0, a normal thread that tracking's realtime threads (IOTcam, controllers) starve (RT_RUNTIME_SHARE lets
# them borrow the other CPUs' runtime too). Worn, with the controllers tracked, the stream stopped for 1.4-3 s at a
# time, every few minutes, the PC reporting "Bad link event"s; a 3 s FIFO 45 spinner on CPU 0 cut what wlan0 received
# from ~8,300 to 1,500-4,800 packets per 0.5 s, and ksoftirqd/0 waited +780 ms (2026-11-30). With the Wi-Fi's
# interrupts on CPU 7: the same spinner, 7,900-8,700, no missing picture. IRQS: name prefix -> CPU, applied at each
# pass (the Wi-Fi's are registered only when the modem's firmware is up, after `setup`).
# The USB controller's interrupt (dwc3) too, since 2026-12-13: with the cable in, Steam Link VR's multi-link can send
# the stream over the USB network as well, and the USB's receive work ran on CPU 0 (8.6 million dwc3 interrupts there
# in a 5-hour development boot, from ssh and benches).
#
# Steam's webhelpers on CPU 7 too: Valve's steamwebhelper.sh runs them under `taskset 0x7c` (CPUs 2-6), which `rest`
# cuts to 4-6, so Steam's UI got three big cores, shared with vrcompositor's real-time render thread, while CPU 7 had
# room. A navigation in Steam's VR window (home -> library and back) costs its renderer's main thread 1.5-2.2 s of CPU;
# panels on, it also waited 0.5-1 s for a CPU (schedstat, 2026-12-05). All of Steam's webhelper threads on 4-7, A/B
# interleaved, 8 clicks each, panels on: the renderer's main thread ran 1.96 s instead of 2.09 and waited 0.50 s
# instead of 0.67 a click (-0.3 s, -11 %), Steam's GPU process waited less too (nice -10 on top of 4-7 gave little
# more: not kept).
# Since 2026-12-12 CPU 7 goes to the renderers' main threads alone, the rest of the webhelpers on 4-6. A click is mostly
# Valve's React on that one thread (V8 profile: 1.5-1.9 s in React's work loop; the big cores already at their top
# clock: a fixed top clock changed nothing; V8 flags (--always-sparkplug) 0-5 %, within the noise). Panels on, A/B
# interleaved, home -> library and back: all on 4-7, the main thread waited 345-817 ms a click and a click settled in
# 1.91-2.02 s (library) / 2.21-2.89 s (back); main thread alone on 7, the rest on 4-6: 145-289 ms, 1.80-1.85 s /
# 1.89-2.07 s. Main thread on 4-7 with the rest on 4-6 was in between. An animated box on Steam's VR page (22-24 fps)
# and vrcompositor (71.8 fps) did not change. A renderer is a steamwebhelper with a thread named "Compositor" (cc's
# compositor thread, which Chromium's renderers have and its GPU and browser processes do not); its main thread is the
# one whose id is the process id. If no steamwebhelper has such a thread (a later Chromium naming it otherwise), every
# webhelper thread gets 4-7 as before. Each pass sets only the threads whose affinity is one of the sets this file
# gives (or Valve's 4-6): a thread a renderer's main thread starts inherits CPU 7 until the next pass (30 s at most).
# ksoftirqd/7, which takes over the Wi-Fi's receive work when it runs long (interrupts above), goes to nice -10 so
# Steam's threads (nice -1) on CPU 7 do not delay it.
# CPU 7 also has no realtime thread of userspace (Monado's, PipeWire's data loops, vrlink's, the compositors'): each
# pass takes CPU 7 out of their affinity (q1-cpuset keep_rt_off; the shim does the same for vrlink's threads as it
# makes them realtime, src/v4l2shim/quest1_vrlink.c). ksoftirqd/7 is a normal thread, so a realtime thread on CPU 7
# runs before it for as long as it wants, while the Wi-Fi's receive rings fill and the radio drops what does not fit,
# before the kernel counts anything. Worn, a 30-minute PCVR session on Wi-Fi only (2026-12-05) froze 3-8 s nine times:
# each time vrlink lost a frame, reset, and lost the frames it waited for after each reset again, every second
# (docs/streaming.md); ksoftirqd/7 had waited up to 472 ms at once since the boot. Normal threads stay on 4-7 (they
# yield to it: nice -10).
#
# Since 2026-12-24 the webhelpers' other threads have the tracking's CPUs too (`ui`, 0-7: they go on 0-6). With a stream at 104 Hz and Steam's
# page open CPUs 4-6 were 98 % busy, 0-3 half idle, and Steam's GPU process waited three times as long as it ran. What that split was made
# for (above: the maps and the boundary that moved) cannot come back this way: 98 % of what the tracking does is real-time now and goes first
# whatever runs there; the 3 % that is not, the map's thread among it, has a weight of nice -10 against them (`weigh`). Ten seconds of
# scrolling each: the real-time threads waited 1.6 % of the time with Steam kept off, 1.7 with it there, the others 5.6 and 6.9, "Bad map
# tracking" 8 lines and 3. The same path through Steam over the stream, before and after: the library opened in 3.4 and 2.5 s, the home
# in 3.8 and 2.6, a long scroll in 12.0 and 8.5, vrcompositor at 103.4 and 103.7 fps.
#
# Steam's UI path in cpu cgroups of its own (2026-12-15). The kernel's autogroups are on (sched_autogroup_enabled=1):
# every session, so every systemd service, is a scheduling group of its own, and the groups share a CPU equally
# whatever their threads' nice values. Steam's UI renderer's main thread (nice -1, alone on CPU 7 by the pass above)
# competed there as part of one group against vrserver's, the SteamVR dashboard's, the driver's... and any app's:
# renicing it to -10 changed nothing (nice only orders threads inside their group). Panels on, opening Steam's quick
# settings from its VR bar (tools/headset-dev/popuplat.py, with the overlay upload probe), the main thread waited
# 0.25-0.9 s for a CPU per click, 0.6-1.8 s with an app's load (3 busy threads in a unit of their own), and the frame
# path behind it (the renderer's compositor thread, the GPU process, the browser's upload) waited as much on 4-6.
# Each pass now puts those threads, and only those, in two cpu cgroups (cgroup v1 `cpu` controller on /run/q1cpu; a
# task in a cpu cgroup leaves its autogroup), each with cpu.shares 4096, the weight of four ordinary sessions:
#   steamui-main  the renderers' main threads (on CPU 7)
#   steamui       the renderers' "Compositor" threads, the GPU process's main thread and "VizCompositorTh", the browser
#                 process's main thread (it uploads each page frame into the VR overlay): all on 4-6
# Two groups, because a group's weight is split between CPUs by its load there: in one group the frame path's load on
# 4-6 left the main thread on CPU 7 about a third of it (A/B: it still waited 0.4-0.8 s a click under load).
# The rest of Steam stays in its autogroup, and ksoftirqd/7 (nice -10: weight 9548) still runs first on CPU 7. Threads
# are recognised by Chromium's names (a renderer has a "Compositor" thread, the GPU process a "VizCompositorTh", the
# browser has no --type= argument); any other thread found in a group (a thread one of them started inherits it) goes
# back to the root group, so back to its autogroup.
#
# A Quest game's engine (Encore, src/encore) has a third group, "game", with the same weight (2026-12-24, not measured
# yet): without one, all its threads together weigh as much as one background service. All its threads: engines have as many workers as cores.
# Known by the file it runs, not by its process' name: an Unreal game calls itself "MainThread-UE4" and had no group (Phantom, 2026-12-26).
# Its main and render threads are SCHED_FIFO 1 (the engine asks, questgames' patch 21), as Horizon OS had them on the big cores, below
# SteamVR's and Monado's: with nice -10 in this group they still waited 14 % of the time for a CPU, 3 % this way (Beat Saber,
# 2026-12-24). This kernel (RT_GROUP_SCHED) refuses a realtime thread to a group without a budget, and the sound's too: 90 %
# of each 100 ms on a CPU, so that a game that spins leaves the rest a tenth. The game's start is seen by a path unit, not by
# the timer, up to 30 s later.
# That tenth was never left before 2026-12-28: the kernel lends a CPU the budgets that the others do not use (its feature RT_RUNTIME_SHARE), so a
# thread of the group could have all of one. Measured with one that spins on CPU 6, for 3 s: an ordinary thread there ran for 16 ms, after a
# wait of 2982; with nothing lent 264 ms, 190 at the longest. This matters beyond that thread: one stopped in the middle of a read section of RCU
# keeps all that the kernel frees that way, for as long as it waits. A game that needed more memory than there is (Eleven Table Tennis) ended so, that
# night: its own starter stood in mem_cgroup_iter for 270 s, until the power button (docs/performance.md, "2026-12-28"). Nothing is lent any more,
# and the threads outside the groups (Monado's, SteamVR's, the tracking's) have 99 % instead of 95: a stop of 50 ms would show. In a heavy
# song of Beat Saber the group takes at most 55 ms of its 90 on a CPU, the others 526 of 990.
#
# The desktop has a fourth group, "desktop", with a quarter of a service's weight (2026-12-26, issue #208). The nice 10 it starts with counts among
# its own threads only: each application that Plasma starts is a session, so an autogroup, and Plasma, Chromium and Discover together weighed as three
# services against the stream's client and SteamVR. steamos-nested-desktop goes into the group as it starts and all that it starts is born there; a pass
# only makes the group and gives it to the user. Over a simulated stream at 90 Hz with Discover and Chromium's three heavy tabs, every CPU full and
# the tab of the dashboard changed every 10 s, by turns of 13 s, twice: the stream showed 18.5 pictures a second before and 25.4 with it, and Steam's page
# answered in 4.3 s at worst before, 1.4 with it. With CPUs to spare a weight changes nothing. The sound's threads of its applications are realtime: a
# small budget for them, as the game's.
#
# CPU 6 for the thread that draws a game's picture, since 2026-12-26 (the engine gives it to it, as CPU 7 to the one that waits for the frames,
# questgames' files/src/encore/frame_thread.h): on 4-6 it still waited 16 % of the time, pushed off 3000 times a second by realtime threads that run
# for some microseconds each. While a game's thread has that CPU alone, a pass keeps every other realtime thread of userspace off it too, and gives
# it back after the game. Beat Saber, one song, by turns of 11 s: 70.2 pictures a second shown with it and 67.6 without, vrcompositor at 71.8 and no
# frame of Monado's late in both. The engine writes to the path unit's file as it takes the CPU, so the pass comes at once.
set -e

cat > /usr/local/sbin/q1-cpuset <<'EOF'
#!/usr/bin/python3
# q1-cpuset setup | reconcile | quick | status: see device/holo-cpuset.sh
import os, sys

SYSTEM_SLICE = "/sys/fs/cgroup/system.slice"
M = "/run/q1cpuset"
SETS = {"tracking": "0-3", "rest": "4-7", "ui": "0-7"}
# android-* units that belong in `rest` (see holo-cpuset.sh)
REST_UNITS = ("android-q1trackd.service", "android-q1anchord.service", "android-q1anchord-restore.service")
# interrupts kept off the tracking CPUs (see holo-cpuset.sh): name prefix in /proc/interrupts -> CPU
IRQS = {"WLAN_CE_": "7", "dwc3": "7"}
# Steam's webhelpers (see holo-cpuset.sh): the renderers' main threads on CPU 7, every other thread on 0-6; 0-7 for all
# when no renderer is recognised. Only threads whose affinity is one of these sets are changed, or Valve's (2-6), or what `rest` leaves of it.
WEBHELPER = "steamwebhelper"
RENDERER_THREAD = "Compositor"
RENDERER_MAIN, WEBHELPER_REST, WEBHELPER_ALL = {7}, set(range(7)), set(range(8))
KNOWN = (RENDERER_MAIN, WEBHELPER_REST, WEBHELPER_ALL, {2, 3, 4, 5, 6}, {4, 5, 6}, {4, 5, 6, 7})
# the weight of the tracking's threads that are not real-time, against Steam's on the same CPUs (its autogroup's nice value)
TRACKING_NICE = "-10"
# the softirq thread of the Wi-Fi's CPU and its nice value (see holo-cpuset.sh)
SOFTIRQ = ("ksoftirqd/7", -10)
# the Wi-Fi's receive CPU, kept free of userspace realtime threads (see holo-cpuset.sh)
WIFI_CPU = 7
# the CPU of the thread that draws a game's picture, while there is one (see holo-cpuset.sh)
DRAW_CPU = 6
# Steam's UI path in two cpu cgroups (see holo-cpuset.sh): where, their weights, the threads besides the main threads,
# the thread that tells the GPU process
CPU_M = "/run/q1cpu"
STEAMUI = {"steamui-main": "4096", "steamui": "4096", "game": "4096"}
DESKTOP, DESKTOP_SHARES, DESKTOP_RT_US = "desktop", "256", ("100000", "4000")  # it goes in there itself (steamos-nested-desktop)
GAME = "encore-engine"  # a Quest game (src/encore)
GAME_PROGRAMS = (GAME, "encore-cli")  # and what starts it: its children are born in its group
RT_US = ("100000", "90000")  # the group's realtime threads: a period, and how much of it they may take of a CPU
# every realtime thread together, of each second on a CPU, and the kernel's switch for the budgets lent between CPUs (see holo-cpuset.sh)
ROOT_RT_US = "990000"
RT_GLOBAL, SCHED_FEATURES = "/proc/sys/kernel/sched_rt_runtime_us", "/sys/kernel/debug/sched_features"
STEAMUI_THREADS = ("Compositor", "VizCompositorTh")
GPU_THREAD = "VizCompositorTh"


def mount():
    if not os.path.isdir(M + "/tracking"):
        os.makedirs(M, exist_ok=True)
        if os.system("mountpoint -q " + M) != 0:
            if os.system("mount -t cgroup -o cpuset none " + M) != 0:
                sys.exit("q1-cpuset: cannot mount the cpuset hierarchy")
    for name, cpus in SETS.items():
        d = "%s/%s" % (M, name)
        os.makedirs(d, exist_ok=True)
        open(d + "/cpuset.cpus", "w").write(cpus)
        open(d + "/cpuset.mems", "w").write("0")


def target(pid):
    try:
        with open("/proc/%s/stat" % pid) as f:
            name, st = f.read().rsplit(")", 1)
        st = st.split()
        if st[0] == "Z" or int(st[6]) & 0x200000:  # zombie, PF_KTHREAD
            return None
        for line in open("/proc/%s/cgroup" % pid):
            path = line.rstrip().split(":", 2)[2]
            # every component: a service's sub-cgroup too
            for part in path.split("/"):
                if part.startswith("android-") and part.endswith(".service"):
                    return "rest" if part in REST_UNITS else "tracking"
        return "ui" if name.endswith("(" + WEBHELPER) else "rest"
    except (OSError, IndexError, ValueError):
        return None


def cur(tid):
    try:
        return os.path.basename(open("/proc/%s/cpuset" % tid).read().strip()) or "/"
    except OSError:
        return None


def move(pid, want):
    # all threads (the tasks file is per thread); again until nothing is left behind: a thread created while
    # we were moving inherits the creator's old set
    n = 0
    for _ in range(4):
        try:
            tids = os.listdir("/proc/%s/task" % pid)
        except OSError:
            break
        k = 0
        for t in tids:
            if cur(t) == want:
                continue
            try:
                with open("%s/%s/tasks" % (M, want), "w") as f:
                    f.write(t)
                k += 1
            except OSError:
                pass  # exited meanwhile, or not movable
        n += k
        if k == 0:
            break
    return n


def irqs():
    try:
        lines = open("/proc/interrupts").read().splitlines()[1:]
    except OSError:
        return
    for line in lines:
        f = line.split()
        if not f or not f[0].endswith(":") or not f[0][:-1].isdigit():
            continue
        cpu = next((c for p, c in IRQS.items() if f[-1].startswith(p)), None)
        if cpu is None:
            continue
        a = "/proc/irq/%s/smp_affinity_list" % f[0][:-1]
        try:
            if open(a).read().strip() != cpu:
                open(a, "w").write(cpu)
        except OSError:
            pass


def comm(pid):
    try:
        return open("/proc/%s/comm" % pid).read().strip()
    except OSError:
        return None


def program(pid):
    """The file it runs: a game names its process as it likes (Unreal's are "MainThread-UE4": such a game had no group, 2026-12-26)."""
    try:
        return os.path.basename(os.readlink("/proc/%s/exe" % pid)).split(" ")[0]  # (" (deleted)" after an update)
    except OSError:
        return None


def webhelpers():
    """Steam's webhelper processes: {pid: (renderer?, [tids])}; a Quest game's engine under GAME, if one runs."""
    out = {}
    for pid in os.listdir("/proc"):
        if not pid.isdigit():
            continue
        c = comm(pid)
        if c == SOFTIRQ[0]:
            try:
                if os.getpriority(os.PRIO_PROCESS, int(pid)) != SOFTIRQ[1]:
                    os.setpriority(os.PRIO_PROCESS, int(pid), SOFTIRQ[1])
            except OSError:
                pass
        if program(pid) in GAME_PROGRAMS:
            out.setdefault(GAME, []).append(pid)
        if c != WEBHELPER:
            continue
        try:
            tids = os.listdir("/proc/%s/task" % pid)
        except OSError:
            continue
        out[pid] = (any(comm("%s/task/%s" % (pid, t)) == RENDERER_THREAD for t in tids), tids)
    return out


def widen(procs):
    split = any(r for r, _ in procs.values())
    for pid, (renderer, tids) in procs.items():
        for t in tids:
            if not split:
                want = WEBHELPER_ALL
            elif renderer and t == pid:
                want = RENDERER_MAIN
            else:
                want = WEBHELPER_REST
            try:
                have = os.sched_getaffinity(int(t))
                if have in KNOWN and have != want:
                    os.sched_setaffinity(int(t), want)
            except OSError:
                pass  # exited meanwhile


def steamui(procs, games=()):
    """Steam's UI path in its two cpu cgroups and a Quest game in its own, nothing else (see holo-cpuset.sh)."""
    want = {g: set() for g in STEAMUI}
    for pid in games:
        try:
            want["game"].update(os.listdir("/proc/%s/task" % pid))
        except OSError:
            pass  # it ended meanwhile
    for pid, (renderer, tids) in procs.items():
        names = {t: comm("%s/task/%s" % (pid, t)) for t in tids}
        try:
            browser = b"--type=" not in open("/proc/%s/cmdline" % pid, "rb").read()
        except OSError:
            continue
        if renderer:
            want["steamui-main"].add(pid)
        if renderer or browser or GPU_THREAD in names.values():
            want["steamui"].update(t for t, n in names.items() if n in STEAMUI_THREADS or (t == pid and not renderer))
    for g, shares in STEAMUI.items():
        d = "%s/%s" % (CPU_M, g)
        try:
            if not os.path.isdir(d):
                os.makedirs(CPU_M, exist_ok=True)
                if os.system("mountpoint -q " + CPU_M) != 0 and \
                        os.system("mount -t cgroup -o cpu none " + CPU_M) != 0:
                    return
                os.makedirs(d, exist_ok=True)
            if open(d + "/cpu.shares").read().strip() != shares:
                open(d + "/cpu.shares", "w").write(shares)
            if g == "game" and open(d + "/cpu.rt_runtime_us").read().strip() != RT_US[1]:  # (0: no realtime thread at all)
                open(d + "/cpu.rt_period_us", "w").write(RT_US[0])
                open(d + "/cpu.rt_runtime_us", "w").write(RT_US[1])
            have = set(open(d + "/tasks").read().split())
        except OSError:
            return
        for tids, where in ((want[g] - have, d), (have - want[g], CPU_M)):
            for t in tids:
                try:
                    with open(where + "/tasks", "w") as f:
                        f.write(t)
                except OSError:
                    pass  # exited meanwhile


def desktop():
    """The desktop's group, which it enters by itself: nobody is moved in or out here."""
    d = "%s/%s" % (CPU_M, DESKTOP)
    try:
        if not os.path.isdir(d):
            if os.system("mountpoint -q " + CPU_M) != 0:
                return
            os.makedirs(d, exist_ok=True)
        for name, value in (("cpu.shares", DESKTOP_SHARES), ("cpu.rt_period_us", DESKTOP_RT_US[0]), ("cpu.rt_runtime_us", DESKTOP_RT_US[1])):
            if open(d + "/" + name).read().strip() != value:
                open(d + "/" + name, "w").write(value)
        os.chown(d + "/cgroup.procs", 1000, 1000)
    except OSError:
        pass


def budgets():
    """The realtime budgets are what a group gets on a CPU, never lent to another one (see holo-cpuset.sh)."""
    try:
        with open(SCHED_FEATURES) as f:
            if "RT_RUNTIME_SHARE" not in f.read().split():
                return  # done, or a kernel without it
        with open(SCHED_FEATURES, "w") as f:
            f.write("NO_RT_RUNTIME_SHARE")
        with open(RT_GLOBAL, "w") as f:
            f.write(ROOT_RT_US)
    except OSError:
        return  # (debugfs comes after the first pass)
    # written again, each takes back what it had lent
    for d, us in ((CPU_M, ROOT_RT_US), (CPU_M + "/game", RT_US[1]), (CPU_M + "/" + DESKTOP, DESKTOP_RT_US[1])):
        try:
            with open(d + "/cpu.rt_runtime_us", "w") as f:
                f.write(us)
        except OSError:
            pass


def weigh(pid):
    """A process of the tracking's: its scheduling group before Steam's on their CPUs."""
    try:
        with open("/proc/%s/autogroup" % pid) as f:
            if f.read().split()[-1] == TRACKING_NICE:
                return
        with open("/proc/%s/autogroup" % pid, "w") as f:
            f.write(TRACKING_NICE)
    except (OSError, IndexError):
        pass  # exited meanwhile


def draws(games):
    """Whether a thread of a game has CPU 6 alone."""
    for pid in games:
        try:
            tids = os.listdir("/proc/%s/task" % pid)
        except OSError:
            continue
        for t in tids:
            try:
                if os.sched_getaffinity(int(t)) == {DRAW_CPU}:
                    return True
            except OSError:
                pass  # exited meanwhile
    return False


def keep_rt_off(games=()):
    """CPU 7 out of the affinity of every userspace realtime thread in `rest` that has other CPUs, and CPU 6 while a game draws there (see
    holo-cpuset.sh)."""
    n = 0
    off = {WIFI_CPU, DRAW_CPU} if draws(games) else {WIFI_CPU}
    for pid in os.listdir("/proc"):
        if not pid.isdigit() or target(pid) != "rest":
            continue
        try:
            tids = os.listdir("/proc/%s/task" % pid)
        except OSError:
            continue
        for t in tids:
            try:
                # (PipeWire's and RealtimeKit's threads have SCHED_RESET_ON_FORK in their policy)
                if os.sched_getscheduler(int(t)) & ~os.SCHED_RESET_ON_FORK not in (os.SCHED_FIFO, os.SCHED_RR):
                    continue
                cpus = os.sched_getaffinity(int(t))
                want = cpus - off or cpus
                if DRAW_CPU not in off and cpus == {4, 5}:
                    want = {4, 5, DRAW_CPU}  # the game is over
                if want != cpus:
                    os.sched_setaffinity(int(t), want)
                    n += 1
            except OSError:
                pass  # exited meanwhile
    return n


def run(full, passes):
    mount()
    irqs()
    procs = webhelpers()
    games = procs.pop(GAME, [])
    for pid in procs:  # (into `ui` first: in `rest` the kernel refuses them CPUs 0-3)
        if cur(pid) != "ui":
            move(pid, "ui")
    widen(procs)
    steamui(procs, games)
    desktop()
    budgets()
    keep_rt_off(games)
    total = 0
    for _ in range(passes):
        n = 0
        for pid in os.listdir("/proc"):
            if not pid.isdigit():
                continue
            want = target(pid)
            if want is None:
                continue
            if want == "tracking":
                weigh(pid)
            # quick: only look at the process leader (new threads inherit the set of their creator)
            if full or cur(pid) != want:
                n += move(pid, want)
        total += n
        if n == 0:
            break
    return total


def quick(unit):
    # 2026-12-19: parallel HAL starts each scanned all of /proc, including
    # Steam and every RT thread. Keep global passes at binder startup and
    # after hand preparation for modem, IRQ and UI placement, plus the timer.
    if (not unit or unit in ("android-ovrstub.service", "android-q1handsd.service")
            or not all(os.path.isdir(M + "/" + name) for name in SETS)):
        return run(False, 1)
    try:
        with open("%s/%s/cgroup.procs" % (SYSTEM_SLICE, unit)) as f:
            pids = f.read().split()
    except OSError:
        return run(False, 1)
    for pid in pids:
        if pid == str(os.getpid()):
            continue
        want = target(pid)
        if want == "tracking":
            weigh(pid)
        if want:
            move(pid, want)


def status():
    out = {}
    for pid in os.listdir("/proc"):
        if pid.isdigit() and target(pid):
            out.setdefault(cur(pid), set()).add(pid)
    for k, v in sorted(out.items()):
        print("%s: %d processes" % (k, len(v)))


cmd = sys.argv[1] if len(sys.argv) > 1 else "setup"
if cmd in ("setup", "reconcile"):
    print("q1-cpuset: moved %d tasks" % run(True, 3))
elif cmd == "quick":
    quick(sys.argv[2] if len(sys.argv) > 2 else None)
elif cmd == "status":
    status()
else:
    sys.exit("usage: q1-cpuset setup|reconcile|quick|status")
EOF
chmod 755 /usr/local/sbin/q1-cpuset

# Before the other units, so that none starts in the root set; the timer is the safety net (a process whose
# parent was outside the sets, a unit started by hand before the boot service ran)
cat > /etc/systemd/system/q1-cpuset.service <<'EOF'
[Unit]
Description=Quest 1 cpusets: Meta's tracking on CPUs 0-3, everything else on 4-7
DefaultDependencies=no
After=local-fs.target
Before=sysinit.target

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/local/sbin/q1-cpuset setup

[Install]
WantedBy=sysinit.target
EOF
cat > /etc/systemd/system/q1-cpuset-quick.service <<'EOF'
[Unit]
Description=Quest 1 cpusets: put strays back in their set
After=q1-cpuset.service
StartLimitIntervalSec=0

[Service]
Type=oneshot
ExecStart=/usr/local/sbin/q1-cpuset quick
EOF
cat > /etc/systemd/system/q1-cpuset-quick.timer <<'EOF'
[Unit]
Description=Quest 1 cpusets: put strays back in their set

[Timer]
OnBootSec=30
OnUnitActiveSec=30
AccuracySec=1s

[Install]
WantedBy=timers.target
EOF
# A Quest game starts: encore-run writes the PID of its program there
cat > /etc/systemd/system/q1-cpuset-game.path <<'EOF'
[Unit]
Description=Quest 1 cpusets: a Quest game starts

[Path]
PathChanged=/run/user/1000/encore-game
Unit=q1-cpuset-quick.service

[Install]
WantedBy=multi-user.target
EOF
systemctl daemon-reload
systemctl enable q1-cpuset.service q1-cpuset-quick.timer q1-cpuset-game.path
echo "holo-cpuset: installed (q1-cpuset setup moves everything now; q1-cpuset status)"
