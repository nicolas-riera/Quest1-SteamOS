#!/usr/bin/python3
# stallcatch.py SECONDS [OUTDIR] [MS]: a flight recorder for the tracking's rare stalls (root, on the headset). Meta's
# sensor HAL says when its SyncBoss thread took long over a packet ("Long processing time ... (212887us)", one in a day,
# 2026-12-16: 207 IMU samples and 8 camera frames lost, the view frozen for that time). A ftrace instance of its own
# keeps the last seconds of who blocked and where (sched_blocked_reason), direct memory reclaim, the storage's
# requests and the long sleeps of Meta's and Monado's threads; at a stall of MS (default 15) or more it is stopped and
# saved as OUTDIR/stall-<time>.txt (default /userdata/stallcatch: it survives a reboot), then starts again.
# The instance's buffer is made smaller than the default, never larger (AGENTS.md section 2).
import os, re, signal, subprocess, sys, time
signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))  # through the `finally` that takes the trace instance away

T = '/sys/kernel/debug/tracing/instances/q1stall'
EVENTS = ['sched/sched_blocked_reason', 'vmscan/mm_vmscan_direct_reclaim_begin', 'vmscan/mm_vmscan_direct_reclaim_end',
          'block/block_rq_issue', 'block/block_rq_complete', 'compaction/mm_compaction_begin', 'compaction/mm_compaction_end']


def put(name, text):
    with open(os.path.join(T, name), 'w') as f:
        f.write(text)


def main():
    end = time.time() + float(sys.argv[1])
    out = sys.argv[2] if len(sys.argv) > 2 else '/userdata/stallcatch'
    limit = float(sys.argv[3]) if len(sys.argv) > 3 else 15
    os.makedirs(out, exist_ok=True)
    os.makedirs(T, exist_ok=True)
    log = subprocess.Popen(['journalctl', '-f', '-n', '0', '-o', 'cat'], stdout=subprocess.PIPE)
    os.set_blocking(log.stdout.fileno(), False)
    try:
        put('buffer_size_kb', '512')
        for e in EVENTS:
            if os.path.exists(f'{T}/events/{e}/enable'):
                put(f'events/{e}/enable', '1')
        put('tracing_on', '1')
        buf = b''
        while time.time() < end:
            buf += log.stdout.read() or b''
            lines, _, buf = buf.rpartition(b'\n')
            for us in re.findall(rb'Long processing time.*?\((\d+)us\)', lines):
                if int(us) / 1e3 < limit:
                    continue
                put('tracing_on', '0')
                name = f'{out}/stall-{time.strftime("%H%M%S")}-{int(us) // 1000}ms.txt'
                with open(f'{T}/trace') as t, open(name, 'w') as f:
                    f.write(open('/proc/vmstat').read() + open('/proc/meminfo').read())
                    for l in t:
                        f.write(l)
                print(time.strftime('%T'), name, flush=True)
                put('trace', '')
                put('tracing_on', '1')
            time.sleep(0.05)
    finally:
        log.kill()
        put('tracing_on', '0')
        for e in EVENTS:
            if os.path.exists(f'{T}/events/{e}/enable'):
                put(f'events/{e}/enable', '0')
        os.rmdir(T)


main()
