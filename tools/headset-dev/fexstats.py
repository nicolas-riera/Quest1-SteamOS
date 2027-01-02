#!/usr/bin/env python3
"""fexstats.py: how much of a PC game's start FEX spends on translating x86 code, and how much it finds kept from the start before.

  python3 fexstats.py SECONDS [--every 5] [--mhz 19.2] [--dir /dev/shm]     on the headset, started just before "Play"

Proton has FEX keep counters for each of its processes in /dev/shm/fex-<pid>-stats (ProfileStats, FEXCore/Utils/SHMStats.h, version 2). This reads
them, changes nothing, and prints for each process as it goes: its age, the seconds spent in the translator (of that, looking for kept translations),
the blocks translated and the blocks found kept, the writes into translated code (each a fault), the seconds in faults. The times are the sum of its threads.
--mhz is the rate of the CPU's counter (CNTFRQ_EL0): 19.2 on the Snapdragon 835.
"""
import argparse
import glob
import os
import struct
import sys
import time

HEADER = struct.Struct("<BBH48sIII")
FIELDS = ("jit", "signal", "sigbus", "smc", "float", "miss", "rlock", "wlock", "blocks", "kept", "notkept", "lookup")
SLOT = struct.Struct("<II%dQ" % len(FIELDS))
KIND = {0: "Linux 32", 1: "Linux 64", 2: "64-bit", 3: "32-bit"}


def parse(data):
    """(FEX's version, kind, {thread: its counters}) of one file, or None when it is not one that this understands."""
    if len(data) < HEADER.size:
        return None
    version, kind, slot, fex, _, _, _ = HEADER.unpack_from(data)
    if version != 2 or slot < SLOT.size:
        return None
    threads = {}
    for at in range(HEADER.size, len(data) - slot + 1, slot):
        _, tid, *values = SLOT.unpack_from(data, at)
        if tid:
            threads[tid] = dict(zip(FIELDS, values))
    return fex.split(b"\0")[0].decode("ascii", "replace"), KIND.get(kind, str(kind)), threads


class Process:
    """The counters of one process. A thread that ended takes its slot with it: its last values are kept in the sum, and a thread id that
    starts again from less is another thread."""

    def __init__(self):
        self.now, self.ended = {}, dict.fromkeys(FIELDS, 0)

    def add(self, threads):
        for tid, old in self.now.items():
            new = threads.get(tid)
            if new is None or new["jit"] < old["jit"]:
                for f in FIELDS:
                    self.ended[f] += old[f]
        self.now = threads

    def total(self):
        return {f: self.ended[f] + sum(t[f] for t in self.now.values()) for f in FIELDS}


def line(total, hz):
    asked = total["kept"] + total["notkept"]
    return "%6.1f s translating (%.1f s looking), %d blocks translated, %d kept (%d %%), %d writes into code, %.1f s in faults" % (
        total["jit"] / hz, total["lookup"] / hz, total["blocks"], total["kept"], 100 * total["kept"] / asked if asked else 0,
        total["smc"], total["signal"] / hz)


def name_and_age(pid):
    try:
        with open("/proc/%s/comm" % pid) as f:
            name = f.read().strip()
        with open("/proc/%s/stat" % pid) as f:
            started = int(f.read().rsplit(")", 1)[1].split()[19]) / os.sysconf("SC_CLK_TCK")
        with open("/proc/uptime") as f:
            return name, float(f.read().split()[0]) - started
    except (OSError, IndexError):
        return None, 0


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("seconds", type=float)
    a.add_argument("--every", type=float, default=5)
    a.add_argument("--mhz", type=float, default=19.2)
    a.add_argument("--dir", default="/dev/shm")
    a = a.parse_args()
    end, seen, printed = time.monotonic() + a.seconds, {}, 0
    while time.monotonic() < end:
        show = time.monotonic() - printed >= a.every
        for path in sorted(glob.glob(os.path.join(a.dir, "fex-*-stats"))):
            pid = os.path.basename(path).split("-")[1]
            name, age = name_and_age(pid)
            if name is None:
                continue  # left by a process that is gone
            try:
                with open(path, "rb") as f:
                    got = parse(f.read())
            except OSError:
                continue
            if got is None:
                continue
            p = seen.setdefault((pid, name), Process())
            p.add(got[2])
            p.age, p.what = age, "%s, %s" % got[1::-1]
            if show:
                print("%-16s %5.0f s  %s" % (name, age, line(p.total(), a.mhz * 1e6)), flush=True)
        if show:
            printed = time.monotonic()
        time.sleep(min(1, a.every))
    print("\nin all:")
    for (pid, name), p in seen.items():
        print("%-16s %5.0f s  %s  (%s)" % (name, p.age, line(p.total(), a.mhz * 1e6), p.what))
    return 0 if seen else "no process of FEX's with counters in %s" % a.dir


if __name__ == "__main__":
    sys.exit(main())
