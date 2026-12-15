#!/bin/sh
# ktab.sh LABEL [COMMAND...]: kgsl trace (batches submitted and retired, preemptions) while COMMAND runs (default:
# sleep 20), to /root/kt-LABEL.txt; analyse it with ktab.py on the PC. Panels on for meaningful numbers (README).
# The kernel's per-CPU trace buffer is left at its size (AGENTS.md). docs/steam-gpu.md, 2026-12-15.
T=/sys/kernel/debug/tracing; L=$1; shift
[ $# -gt 0 ] || set -- sleep 20
EV="adreno_cmdbatch_submitted adreno_cmdbatch_retired adreno_preempt_trigger adreno_preempt_done"
echo 0 > $T/tracing_on; echo > $T/trace
for e in $EV; do echo 1 > $T/events/kgsl/$e/enable; done
echo 1 > $T/tracing_on
timeout 120 "$@"
echo 0 > $T/tracing_on
for e in $EV; do echo 0 > $T/events/kgsl/$e/enable; done
cat $T/trace > /root/kt-$L.txt; echo > $T/trace
echo "$L: $(wc -l < /root/kt-$L.txt) lines"
