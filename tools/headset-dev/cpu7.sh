#!/bin/sh
# cpu7.sh CPU SECONDS [CMD...]: who ran on one CPU (sched_switch tracepoint, that CPU only) while CMD runs (or for
# SECONDS): ms per thread, with its priority (prio < 100 = real-time). Restores the trace settings after. Does not
# touch buffer_size_kb (it is per CPU; enlarging it ran the kernel out of memory once). Run on the headset as root.
C=$1; S=$2; shift 2
T=/sys/kernel/debug/tracing
[ -d $T ] || T=/sys/kernel/tracing
mask=$(cat $T/tracing_cpumask)
# also when it is interrupted: later traces would hold this CPU's events alone
restore() { echo 0 > $T/tracing_on; echo > $T/set_event; echo $mask > $T/tracing_cpumask; }
trap 'restore; exit 1' INT TERM HUP
echo 0 > $T/tracing_on; echo > $T/trace
printf '%x' $((1 << C)) > $T/tracing_cpumask
echo sched:sched_switch > $T/set_event
echo 1 > $T/tracing_on
if [ $# -gt 0 ]; then timeout $((S + 30)) "$@"; else sleep $S; fi
restore
cat $T/trace | python3 -c '
import sys, re, collections
run = collections.Counter(); last = None; t0 = t1 = None
for l in sys.stdin:
    m = re.search(r"\s(\d+\.\d+): sched_switch: prev_comm=(.*?) prev_pid=(\d+) prev_prio=(\d+) ", l)
    if not m: continue
    t = float(m.group(1)); t0 = t0 or t; t1 = t
    if last: run[(m.group(2), m.group(3), m.group(4))] += t - last
    last = t
tot = (t1 - t0) if t0 else 0
print(f"cpu {sys.argv[1]}: {tot*1000:.0f} ms traced")
for (c, p, pr), v in run.most_common(25): print(f"{v*1000:8.1f} ms  {c:16s} {p:>7s} prio {pr}")
' $C
echo > $T/trace
