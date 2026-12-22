#!/usr/bin/python3
# decwait.py [SECONDS]: how long Steam Link VR's decoded pictures wait before vrlink submits them. As root, during a stream.
# The end of each decode is the kernel's msm_vidc trace (the buffer's address), each submit is what our shim publishes
# (/dev/shm/quest1-vrlink-poses: the time, and which of vrlink's frame buffers). Which address is which buffer is found from the
# trace itself: the pairing under which every picture waits a short and steady time. The PC's own log (vrlink_aftm) has the same
# figure, "Decode End" to "Decode Query", but only for the first seconds of a stream.
import collections, mmap, os, re, struct, sys, threading, time

T = "/sys/kernel/debug/tracing/"
S = float(sys.argv[1]) if len(sys.argv) > 1 else 5


def put(f, v):
    with open(T + f, "w") as o:
        o.write(v)


def submits(out, until):
    fd = os.open("/dev/shm/quest1-vrlink-poses", os.O_RDONLY)
    m = mmap.mmap(fd, 0, mmap.MAP_SHARED, mmap.PROT_READ)
    seen = struct.unpack_from("<I", m, 0)[0]
    while time.monotonic() < until:
        n = struct.unpack_from("<I", m, 0)[0]
        for k in range(seen, n):
            seq, frame, t = struct.unpack_from("<IiQ", m, 8 + 64 * (k % 16))
            if seq == k + 1:
                out.append((t / 1e6, frame))
        seen = n
        time.sleep(0.002)


put("tracing_on", "0"); put("trace", ""); put("events/msm_vidc/msm_v4l2_vidc_buffer_event_end/enable", "1"); put("tracing_on", "1")
sub = []
th = threading.Thread(target=submits, args=(sub, time.monotonic() + S))
th.start()
put("trace_marker", "mono %d" % time.monotonic_ns())
th.join()
put("tracing_on", "0")
with open(T + "trace", errors="replace") as f:
    text = f.read()
put("events/msm_vidc/msm_v4l2_vidc_buffer_event_end/enable", "0"); put("trace", ""); put("tracing_on", "1")
shift, dec = 0, []
for l in text.splitlines():
    m = re.search(r"\s(\d+\.\d+): (\S+): (.*)", l)
    if not m:
        continue
    t = float(m.group(1)) * 1000
    k = re.search(r"mono (\d+)", l)
    if k:
        shift = int(k.group(1)) / 1e6 - t
    else:  # a CAPTURE buffer given back full: "FTB, device_addr : 0x73400000, ... filled_len : 0x600000, ..."
        a = re.match(r"FTB, device_addr : 0x([0-9a-f]+),.*filled_len : 0x([0-9a-f]+)", m.group(3))
        if a and int(a.group(2), 16):
            dec.append((t, a.group(1)))
if not dec or not sub:
    sys.exit("%d decodes, %d submits seen; the trace has: %s" % (len(dec), len(sub), collections.Counter(
        w.group(1) for w in (re.search(r": (msm\S+|tracing_mark_write): (?:.*?event_type:? ?(\S+))?", l) for l in text.splitlines()) if w)))
dec = [(t + shift, a) for t, a in dec]
first, last = [], None
for t, f in sub:
    if f != last:
        first.append((t, f))  # a picture's first submit; again under another pose: shown twice
    last = f
by_f, by_a = collections.defaultdict(list), collections.defaultdict(list)
for t, f in first:
    by_f[f].append(t)
for t, a in dec:
    by_a[a].append(t)


def waits(ta, tf):
    out, j = [], 0
    for t in tf:
        while j + 1 < len(ta) and ta[j + 1] <= t:
            j += 1
        if ta and ta[j] <= t:
            out.append(t - ta[j])
    return out


all_ = []
for f, tf in by_f.items():
    best = min(by_a, key=lambda a: (lambda w: sorted(w)[len(w) * 9 // 10] if len(w) > len(tf) // 2 else 1e9)(waits(by_a[a], tf)))
    all_ += waits(by_a[best], tf)
all_.sort()
q = lambda v, p: v[min(len(v) - 1, int(len(v) * p))]
gaps = sorted(b[0] - a[0] for a, b in zip(sub, sub[1:]))
print("%d decoded, %d submitted (%d again), in %.0f s" % (len(dec), len(first), len(sub) - len(first), S))
print("decoded to submitted: p10 %.1f  p50 %.1f  p90 %.1f  p99 %.1f ms" % tuple(q(all_, p) for p in (.1, .5, .9, .99)))
print("between submits: p1 %.1f  p50 %.1f  p99 %.1f ms" % tuple(q(gaps, p) for p in (.01, .5, .99)))
