#!/usr/bin/python3
"""Who keeps the SoC's crystal (XO) on, so that it never reaches vlow/vmin (docs/sleep.md, 2026-12-23, issue #102).

  socsleep.py now [SECONDS]            read only: who votes for the XO over SECONDS (20), awake
  socsleep.py sleep OUT [N] [MINUTES]  waits for N kernel suspends (2), MINUTES at most (30); for each one, who held the XO
                                       and which of the kernel's bus clocks were still voted. Writes OUT.

As root, on the headset. `sleep` sets the kernel's own debug switch /sys/kernel/debug/clk/debug_suspend (it prints the enabled
clocks in dmesg at each suspend) and puts it back at the end; nothing else is written. As a service, because an ssh session keeps
the Wi-Fi awake:
  systemd-run --unit=q1-socsleep --collect python3 -u /root/socsleep.py sleep /userdata/socsleep.txt

"client votes" of /sys/kernel/debug/rpm_stats is what the RPM's firmware shows of its /xo/cxo resource, the only thing its deep
sleep waits for: one byte per state, the newest in the low byte, one bit per master (the order of rpm_master_stats), and 0x80
when the RPM's own clock driver holds the XO, that is when a bus clock (snoc, cnoc, bimc, aggre...) is still voted by someone.
Read in the firmware (RPM.BF.1.7-00129) and checked by running its code in an emulator, 2026-12-23.
"""
import os
import re
import signal
import subprocess
import sys
import time

DEBUG = "/sys/kernel/debug"
MASTERS = ("APSS", "MPSS", "ADSP", "SLPI", "TZ", "SPSS")
CLOCKS = "bus clocks"
TICKS = 19200000  # the RPM's times are in ticks of the 19.2 MHz counter
# The clocks the kernel asks of the RPM for the sleep too. Their twins in _a_clk / _ao are for the awake state only.
RPM_CLOCKS = ("cxo_clk_src", "snoc_clk", "cnoc_clk", "cnoc_periph_clk", "bimc_clk", "mmssnoc_axi_clk", "aggre1_noc_clk",
              "aggre2_noc_clk", "ipa_clk", "ce1_clk", "qdss_clk")


def parse_stats(text):
    """rpm_stats: {"vlow": {"count", "msec", "votes"}, "vmin": ...}"""
    out = {}
    for block in text.split("RPM Mode:")[1:]:
        num = lambda key: int(re.search(re.escape(key) + r"\s*:\s*(\w+)", block).group(1), 0)
        out[block.split()[0]] = {"count": num("count"), "msec": num("actual last sleep(msec)"), "votes": num("client votes")}
    return out


def parse_masters(text):
    """rpm_master_stats: {"APSS": {"xo_count": 3, ...}, ...}"""
    out = {}
    cur = None
    for line in text.splitlines():
        m = re.match(r"\s+(\w+):(0x[0-9a-fA-F]+)$", line)
        if m and cur is not None:
            cur[m.group(1)] = int(m.group(2), 16)
        elif re.match(r"\w+$", line):
            cur = out.setdefault(line, {})
    return out


def decode_votes(votes):
    """The last four states of the XO's voters, the newest first."""
    states = []
    for i in range(4):
        b = votes >> (8 * i) & 0xFF
        states.append(tuple(n for j, n in enumerate(MASTERS) if b >> j & 1) + ((CLOCKS,) if b & 0x80 else ()))
    return states


def parse_clocks(dmesg):
    """The last "Enabled clocks:" list: [(chain of names from the user to the root, rate of each)]"""
    if "Enabled clocks:" not in dmesg:
        return []
    chains = []
    for line in dmesg.rsplit("Enabled clocks:", 1)[1].splitlines():
        if "Enabled clock count" in line:
            break
        c = re.findall(r"([\w.]+):(\d+):\d+ \[(-?\d+)", line)
        if c:
            chains.append([(name, int(rate)) for name, _, rate in c])
    return chains


def sleep_votes(chains):
    """The RPM clocks still voted for the sleep: {clock: (rate, [what uses it])}"""
    out = {}
    for c in chains:
        if c[0][0] in RPM_CLOCKS and c[0][1] > 0:
            out.setdefault(c[0][0], (c[0][1], []))
    for c in chains:
        for (user, rate), (parent, _) in zip(c[:1], c[1:2]):
            # a bus's own voter with a rate of 0 asks for nothing
            if parent in out and rate > 0:
                out[parent][1].append(user)
    return out


def verdict(asleep, slept_deep):
    """asleep: the states of the XO's voters seen while the application CPUs were asleep."""
    if slept_deep:
        return "the SoC reached vlow/vmin"
    if not asleep:
        return "not known: the states of the sleep were already overwritten, run it again"
    always = set(asleep[0]).intersection(*asleep[1:])
    if always:
        return "the XO was held by: " + ", ".join(sorted(always))
    return "nobody held the XO all along: " + " | ".join(names(s) for s in asleep)


def names(state):
    return "+".join(state) or "nobody"


def read(name):
    with open(os.path.join(DEBUG, name)) as f:
        return f.read()


def snap():
    return parse_stats(read("rpm_stats")), parse_masters(read("rpm_master_stats"))


def deep(before, after):
    return any(after[m]["count"] != before[m]["count"] for m in after)


def xo_lines(before, after, secs):
    out = []
    for m in after:
        d = (after[m]["xo_accumulated_duration"] - before[m]["xo_accumulated_duration"]) / TICKS
        n = after[m]["xo_count"] - before[m]["xo_count"]
        out.append(f"  {m:5} XO given up {n} times, {d:.1f} s of {secs:.1f}, active_cores {after[m]['active_cores']:#x}")
    return out


def clock_lines(votes):
    return [f"  {c} {rate} Hz, used by: {', '.join(users) or 'itself'}" for c, (rate, users) in sorted(votes.items())] \
        or ["  none"]


def now(secs):
    s0, m0 = snap()
    t0 = time.monotonic()
    seen = {}
    while time.monotonic() - t0 < secs:
        for st in decode_votes(parse_stats(read("rpm_stats"))["vlow"]["votes"]):
            seen[st] = seen.get(st, 0) + 1
        time.sleep(0.05)
    s1, m1 = snap()
    print("vlow/vmin counts:", {m: s1[m]["count"] for m in s1})
    print("states of the XO's voters, the most seen first:")
    for st, n in sorted(seen.items(), key=lambda x: -x[1]):
        print(f"  {n:5}  {names(st)}")
    print("\n".join(xo_lines(m0, m1, time.monotonic() - t0)))
    print("RPM clocks the kernel votes now, sleep included:")
    print("\n".join(clock_lines(sleep_votes(parse_clocks("Enabled clocks:\n" + read("clk/enabled_clocks"))))))


def sleep(out, count, minutes):
    switch = os.path.join(DEBUG, "clk/debug_suspend")
    was = read("clk/debug_suspend").strip()
    signal.signal(signal.SIGTERM, lambda *a: sys.exit(1))  # the finally below must run
    away = lambda: time.clock_gettime(time.CLOCK_BOOTTIME) - time.monotonic()
    end = time.clock_gettime(time.CLOCK_BOOTTIME) + 60 * minutes
    with open(out, "w") as f:
        def say(s):
            print(s, flush=True)
            f.write(s + "\n")
            f.flush()
            os.fsync(f.fileno())
        try:
            with open(switch, "w") as s:
                s.write("1")
            n = 0
            stats, masters = snap()
            t, a = time.monotonic(), away()
            say(f"waiting for {count} suspends, {minutes:g} min at most")
            while n < count and time.clock_gettime(time.CLOCK_BOOTTIME) < end:
                time.sleep(0.05)
                slept = away() - a
                if slept < 2:
                    if time.monotonic() - t > 5:
                        stats, masters = snap()
                        t, a = time.monotonic(), away()
                    continue
                s1, m1 = snap()  # first of all: the next votes push the sleep's states out
                n += 1
                votes = s1["vlow"]["votes"]
                asleep = [st for st in decode_votes(votes) if "APSS" not in st]
                say(f"== suspend {n}: {slept:.0f} s, client votes {votes:#010x} (newest first: "
                    + " | ".join(names(st) for st in decode_votes(votes)) + ")")
                say("  -> " + verdict(asleep, deep(stats, s1)))
                say("\n".join(xo_lines(masters, m1, slept)))
                log = subprocess.run(["dmesg"], capture_output=True, text=True, errors="replace").stdout
                chains = parse_clocks(log)
                say(f"RPM clocks voted for the sleep ({len(chains)} clocks enabled at the suspend):")
                say("\n".join(clock_lines(sleep_votes(chains))))
                stats, masters = snap()
                t, a = time.monotonic(), away()
            say("done" if n >= count else "time is up")
        finally:
            with open(switch, "w") as s:
                s.write(was or "0")


def main(argv):
    if argv[:1] == ["now"]:
        now(float(argv[1]) if len(argv) > 1 else 20)
    elif argv[:1] == ["sleep"] and len(argv) > 1:
        sleep(argv[1], int(argv[2]) if len(argv) > 2 else 2, float(argv[3]) if len(argv) > 3 else 30)
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
