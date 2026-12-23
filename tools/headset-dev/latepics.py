#!/usr/bin/python3
# latepics.py SECONDS [STEP]: a Steam Link VR stream's latency and its late pictures, together. As root on the headset, during a
# stream, horizon.py next to it; reads only. Every STEP s (15) and in all:
#   - ms: from the start of the game's picture on the PC to the light, as the PC times it (horizon.py: median, p95);
#   - late: how many times vrlink showed a picture again because the next was not there (what our shim publishes of each submit,
#     /dev/shm/quest1-vrlink-poses), by how many periods in a row: "1:3 2:1" is three alone and one of two periods;
#   - gaps: submits more than 1.5 periods apart (vrlink itself late).
# Pictures the PC never made count as late too: compare two builds with the same scene on the PC.
import collections, mmap, os, struct, sys, threading, time


class Runs:
    """Pictures shown again, by length: feed it the frame buffer of each submit."""

    def __init__(self):
        self.last, self.run, self.lengths, self.submits = None, 0, collections.Counter(), 0

    def add(self, frame):
        self.submits += 1
        if frame == self.last:
            self.run += 1
            return
        if self.run:
            self.lengths[self.run] += 1
        self.last, self.run = frame, 0

    def take(self):
        r = (self.submits, self.lengths)
        self.submits, self.lengths = 0, collections.Counter()
        return r


def watch(out, until):
    fd = os.open("/dev/shm/quest1-vrlink-poses", os.O_RDONLY)
    m = mmap.mmap(fd, 0, mmap.MAP_SHARED, mmap.PROT_READ)
    seen = struct.unpack_from("<I", m, 0)[0]
    while time.monotonic() < until:
        n = struct.unpack_from("<I", m, 0)[0]
        for k in range(max(seen, n - 15), n):
            seq, frame, t = struct.unpack_from("<IiQ", m, 8 + 64 * (k % 16))
            if seq == k + 1:
                out.append((t, frame))
        seen = n
        time.sleep(0.02)


def text(secs, ms, submits, lengths, gaps):
    ms = sorted(ms) or [0]
    late = sum(k * v for k, v in lengths.items())
    return "%5.1f ms (p95 %5.1f), %5.1f submits/s, late %4d (%.1f a minute): %s, gaps %d" % (
        ms[len(ms) // 2], ms[int(len(ms) * .95)], submits / secs, late, late * 60 / secs,
        " ".join("%d:%d" % x for x in sorted(lengths.items())) or "none", gaps)


def main():
    import socket
    import horizon
    secs, step = float(sys.argv[1]), float(sys.argv[2]) if len(sys.argv) > 2 else 15
    s = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(0x800))
    s.bind(("wlan0", 0))
    s.settimeout(0.5)
    start = begin = time.monotonic()
    subs, runs, seen, ms = [], Runs(), None, []
    total_ms, total, total_n, total_gaps, prev = [], collections.Counter(), 0, 0, None
    threading.Thread(target=watch, args=(subs, start + secs), daemon=True).start()
    while time.monotonic() - start < secs:
        try:
            p, a = s.recvfrom(4096)
        except socket.timeout:
            p, a = b"", (0, 0, 4)
        h = horizon.header(p) if a[2] != socket.PACKET_OUTGOING else None
        if h and h[0] != seen:
            seen = h[0]
            ms.append(horizon.signed(h[2] - h[1]) / 1e3)
        now = time.monotonic()
        if now - begin >= step:
            new, subs[:] = subs[:], []
            gaps = 0
            for t, frame in new:
                runs.add(frame)
                gaps += prev is not None and t - prev > 20900000
                prev = t
            n, lengths = runs.take()
            print(time.strftime("%H:%M:%S ") + text(now - begin, ms, n, lengths, gaps), flush=True)
            total_ms += ms
            total += lengths
            total_n, total_gaps, ms, begin = total_n + n, total_gaps + gaps, [], now
    print("in all   " + text(begin - start, total_ms, total_n, total, total_gaps))


if __name__ == "__main__":
    main()
