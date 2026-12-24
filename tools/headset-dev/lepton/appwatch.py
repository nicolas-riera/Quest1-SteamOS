#!/usr/bin/python3
"""appwatch.py PROCESS SECONDS [all] | PROCESS stacks: where a program waits (issue #94; docs/lepton-prep.md). As root, on SteamOS, for one in a container too.

PROCESS: its whole command line's first word (an Android application's is its package). First its threads: how much of the time each
ran, waited for a CPU (it could run, others did: /proc/PID/task/TID/schedstat) and slept, with its nice value and its CPUs. Then what
the sleeping ones sleep in, 20 looks at each: the kernel function, and the system call with its first arguments (a futex's address and
time-out). Then who used the CPUs meanwhile, how busy each was, and the GPU. "all": every thread, not the busy ones only.
"stacks": the functions each of its own threads is in, 20 times, the same ones counted together: each thread is held for a millisecond
(ptrace) and its frame pointers followed, with the names its libraries have. Never on vrcompositor (AGENTS.md, section 2)."""
import bisect, collections, ctypes, glob, os, platform, re, shutil, struct, subprocess, sys, time

HZ = os.sysconf("SC_CLK_TCK")
CALLS = {22: "epoll_pwait", 29: "ioctl", 63: "read", 72: "pselect6", 73: "ppoll", 98: "futex", 101: "nanosleep", 115: "clock_nanosleep",
         193: "semop", 192: "semtimedop", 206: "sendto", 207: "recvfrom", 211: "sendmsg", 212: "recvmsg", 134: "rt_sigaction", 133: "rt_sigsuspend"}


def read(path, default=""):
    try:
        with open(path, errors="replace") as f:
            return f.read()
    except OSError:
        return default


KGSL = "/sys/class/kgsl/kgsl-3d0/"


def gpu_busy_us():
    """Time the GPU has worked, all its clocks together. Not gpu_busy_percentage, which stands still while the panels are on: it said 26 % for
    everything (2026-12-24; docs/frame-features.md)."""
    return sum(int(x) for x in read(KGSL + "gpu_clock_stats").split())


def find(name):
    for d in glob.glob("/proc/[0-9]*"):
        if read(d + "/cmdline").split("\0")[0] == name:
            return int(d[6:])
    return None


def syscall(text):
    """'98 0x7f.. 0x0 0x2 0x7e.. ...' -> 'futex(0x7f.., 0x0, 0x2, 0x7e..)'; 'running' and '-1 ...' as they are."""
    w = text.split()
    if not w or not w[0].isdigit():
        return w[0] if w else "?"
    return "%s(%s)" % (CALLS.get(int(w[0]), "call " + w[0]), ", ".join(w[1:5]))


def threads(pid):
    out = {}
    for d in glob.glob("/proc/%d/task/[0-9]*" % pid):
        s = read(d + "/schedstat").split()
        if len(s) == 3:
            out[int(d.rsplit("/", 1)[1])] = (int(s[0]), int(s[1]), int(s[2]))
    return out


def cpus():
    out = {}
    for line in read("/proc/stat").splitlines():
        if re.match(r"cpu\d", line):
            v = [int(x) for x in line.split()[1:9]]
            out[line.split()[0]] = (sum(v), v[3] + v[4])
    return out


def programs():
    out = {}
    for d in glob.glob("/proc/[0-9]*"):
        s = read(d + "/stat")
        if s:
            f = s.rsplit(")", 1)[1].split()
            out[int(d[6:])] = (s.split("(", 1)[1].rsplit(")", 1)[0], int(f[11]) + int(f[12]))
    return out


def shares(before, after, seconds):
    """Percent of the time a thread ran, waited for a CPU, and how often it was put on one a second."""
    ran, waited, times = (after[i] - before[i] for i in range(3))
    return ran / 1e7 / seconds, waited / 1e7 / seconds, times / seconds


# threads of Android's own in every application
ANDROID = re.compile(r"Binder|HwBinder|HeapTask|Finalizer|ReferenceQueue|Signal Catcher|Jit |Profile Saver|RenderThread|ADB-JDWP|perfetto|Runtime worker|hwuiTask")
# where the frame pointer, the return address of a function without a frame, the stack and the program are, in the registers' order
REGS = {"aarch64": (29, 30, 31, 32), "x86_64": (4, None, 19, 16)}


class Library:
    """The functions of an ELF file, by the address they have in it."""

    def __init__(self, path):
        self.loads, self.at, self.names = [], [], []
        try:
            with open(path, "rb") as f:
                d = f.read()
        except OSError:
            return
        if d[:5] != b"\x7fELF\x02":
            return
        phoff, shoff = struct.unpack_from("<QQ", d, 32)
        phsize, phnum, shsize, shnum = struct.unpack_from("<HHHH", d, 54)
        for i in range(phnum):
            kind, _, off, vaddr, _, size = struct.unpack_from("<IIQQQQ", d, phoff + i * phsize)
            if kind == 1:
                self.loads.append((off, vaddr, size))
        sections = [struct.unpack_from("<IIQQQQIIQQ", d, shoff + i * shsize) for i in range(shnum)]
        found = {}
        for s in sections:
            if s[1] in (2, 11):  # SYMTAB, DYNSYM
                strings = sections[s[6]][4]
                for at in range(s[4], s[4] + s[5], 24):
                    name, info, _, _, value, size = struct.unpack_from("<IBBHQQ", d, at)
                    if info & 15 == 2 and value:
                        found[value] = (strings + name, size)
        self.at = sorted(found)
        self.names = [d[found[a][0]:d.index(b"\0", found[a][0])].decode(errors="replace") for a in self.at]
        self.ends = [a + found[a][1] for a in self.at]

    def name(self, offset):
        for off, vaddr, size in self.loads:
            if off <= offset < off + size:
                a = offset - off + vaddr
                i = bisect.bisect_right(self.at, a) - 1
                if i < 0:
                    return "+0x%x" % a
                # a library without its private names: the one before says only whereabouts
                return self.names[i] if a < self.ends[i] else "somewhere after " + self.names[i]
        return "+0x%x" % offset


def stack(libc, pid, tid, arch):
    """The addresses a thread is in, innermost first."""
    fp, lr, _, pc = REGS[arch]
    ptrace = lambda request, address, data: libc.ptrace(request, tid, address, data)
    if ptrace(0x4206, None, None) != 0:  # SEIZE: a tracer that dies lets go of it
        return []
    out = []
    try:
        ptrace(0x4207, None, None)  # INTERRUPT
        os.waitpid(tid, 0x40000000)  # __WALL
        regs = (ctypes.c_uint64 * 40)()
        iov = (ctypes.c_uint64 * 2)(ctypes.addressof(regs), ctypes.sizeof(regs))
        if ptrace(0x4204, 1, ctypes.byref(iov)) == 0:  # GETREGSET, NT_PRSTATUS
            out.append(regs[pc])
            if lr is not None:
                out.append(regs[lr])
            frame = regs[fp]
            with open("/proc/%d/mem" % pid, "rb", 0) as mem:
                while frame and len(out) < 40:
                    try:
                        mem.seek(frame)
                        above, back = struct.unpack("<QQ", mem.read(16))
                    except (OSError, ValueError, struct.error, OverflowError):
                        break
                    if back and back != out[-1]:
                        out.append(back)
                    if above <= frame:
                        break
                    frame = above
    finally:
        ptrace(17, None, None)  # DETACH
    return out


def stacks(name, pid, arch=platform.machine()):
    libc = ctypes.CDLL(None, use_errno=True)
    libc.ptrace.argtypes, libc.ptrace.restype = [ctypes.c_long, ctypes.c_long, ctypes.c_void_p, ctypes.c_void_p], ctypes.c_long
    maps, libraries, seen = [], {}, collections.defaultdict(collections.Counter)
    for line in read("/proc/%d/maps" % pid).splitlines():
        w = line.split(None, 5)
        if len(w) == 6 and w[5].startswith("/"):
            a, b = (int(x, 16) for x in w[0].split("-"))
            maps.append((a, b, int(w[2], 16), w[5]))

    def where(address):
        for a, b, off, path in maps:
            if a <= address < b:
                if path not in libraries:
                    libraries[path] = Library("/proc/%d/root%s" % (pid, path))
                return "%s [%s]" % (libraries[path].name(address - a + off), path.rsplit("/", 1)[1])
        return "0x%x" % address
    for i in range(20):
        for tid in threads(pid):
            comm = read("/proc/%d/task/%d/comm" % (pid, tid)).strip()
            if not ANDROID.match(comm):
                seen["%d %s" % (tid, comm)][tuple(stack(libc, pid, tid, arch))] += 1
        time.sleep(0.05 + 0.007 * i)
    lines = ["%s: process %d, 20 looks at each thread" % (name, pid)]
    for thread, all_ in seen.items():
        same = collections.Counter()
        for addresses, n in all_.items():
            same[tuple(where(x) for x in addresses[:16])] += n
        lines.append("  thread " + thread)
        for calls, n in same.most_common(5):
            lines.append("    %2d x %s" % (n, "\n           < ".join(calls)))
    text = "\n".join(lines)
    if shutil.which("c++filt"):
        text = subprocess.run(["c++filt"], input=text, capture_output=True, text=True).stdout or text
    print("\n".join(x[:190] for x in text.splitlines()))


def main():
    name = sys.argv[1]
    pid = find(name)
    if not pid:
        sys.exit("appwatch: %s does not run" % name)
    if sys.argv[2] == "stacks":
        return stacks(name, pid)
    seconds, everything = float(sys.argv[2]), "all" in sys.argv[3:]
    t0, th0, cpu0, pr0 = time.monotonic(), threads(pid), cpus(), programs()
    seen, clocks, busy0 = collections.defaultdict(collections.Counter), [], gpu_busy_us()
    for i in range(20):
        for tid in threads(pid):
            d = "/proc/%d/task/%d/" % (pid, tid)
            state = read(d + "status").split("State:\t")[-1][:1]
            seen[tid]["%s %-24s %s" % (state, read(d + "wchan") or "-", syscall(read(d + "syscall")))] += 1
        clocks.append(read(KGSL + "gpuclk").strip()[:-6] + " MHz")
        # not in step with the frames
        time.sleep(max(0.0, seconds / 20 * (0.7 + 0.03 * i) - 0.0))
    dt, th1, cpu1, pr1 = time.monotonic() - t0, threads(pid), cpus(), programs()
    print("%s: process %d, %.1f s, autogroup%s" % (name, pid, dt, read("/proc/%d/autogroup" % pid).strip().replace("/autogroup", "")))
    rows = sorted(((shares(th0[t], th1[t], dt), t) for t in th1 if t in th0), reverse=True)
    for (ran, waited, times), tid in rows:
        if not everything and ran < 0.1 and waited < 0.1 and times < 2:
            continue
        d = "/proc/%d/task/%d/" % (pid, tid)
        nice = read(d + "stat").rsplit(")", 1)[-1].split()
        allowed = re.search(r"Cpus_allowed_list:\s*(\S+)", read(d + "status"))
        print("  %6d %-15s ran %5.1f %%, waited for a CPU %5.1f %%, %5.0f times/s, nice %s, CPUs %s" % (
            tid, read(d + "comm").strip(), ran, waited, times, nice[16] if len(nice) > 16 else "?", allowed.group(1) if allowed else "?"))
        for what, n in seen[tid].most_common(4):
            print("           %2d x %s" % (n, what))
    print("  CPUs busy: " + ", ".join("%s %.0f %%" % (c[3:], 100 - 100 * (cpu1[c][1] - cpu0[c][1]) / max(1, cpu1[c][0] - cpu0[c][0]))
                                      for c in sorted(cpu1) if c in cpu0))
    used = sorted(((pr1[p][1] - pr0[p][1]) / HZ * 100 / dt, p) for p in pr1 if p in pr0)[::-1][:14]
    print("  who used them: " + ", ".join("%s %.0f %%" % (pr1[p][0], u) for u, p in used if u >= 1))
    print("  GPU: busy %.0f %%, at %s" % ((gpu_busy_us() - busy0) / dt / 1e4,
                                        ", ".join("%s x %d" % x for x in collections.Counter(clocks).most_common(6))))


if __name__ == "__main__":
    main()
