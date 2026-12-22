#!/usr/bin/python3
# horizon.py SECONDS [STEP]: how long the PC of a Steam Link VR stream allows from the time it starts a picture to the time it wants
# it seen, every STEP s (1): the median over the video frames' headers (message 05 02: +0x100 less +0), read off wlan0. In a note
# after it when they matter: how many pictures came, and how late the latest header came (ms). As root on the headset, during a
# stream; reads only. 64 ms on the table, 2026-12-22 (docs/streaming.md "A picture that comes late made the next ones late too").
import socket, struct, sys, time


def signed(v):
    return (v + 2**31) % 2**32 - 2**31


def header(p):
    """The payload of an IPv4/UDP Ethernet frame -> (the picture's number, the PC's time, when it is to be seen), or None"""
    if len(p) < 34 or p[23] != 17:
        return None
    u = p[14 + (p[14] & 15) * 4 + 8:]
    if len(u) < 16 + 0x104 or u[8] != 5 or u[9] != 2:
        return None
    return struct.unpack_from("<H", u, 10)[0], struct.unpack_from("<I", u, 16)[0], struct.unpack_from("<I", u, 16 + 0x100)[0]


def main():
    secs, step = float(sys.argv[1]), float(sys.argv[2]) if len(sys.argv) > 2 else 1
    s = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(0x800))
    s.bind(("wlan0", 0))
    s.settimeout(1)
    start = begin = time.monotonic()
    allowed, late, last, seen, out = [], [0], None, None, []
    while begin - start < secs:
        try:
            p, a = s.recvfrom(4096)
        except socket.timeout:
            p, a = b"", (0, 0, 4)
        now = time.monotonic()
        h = header(p) if a[2] != socket.PACKET_OUTGOING else None
        if h and h[0] != seen:
            seen = h[0]
            allowed.append(signed(h[2] - h[1]) / 1e3)
            if last:
                late.append((now - last[0]) * 1e3 - signed(h[1] - last[1]) / 1e3)
            last = (now, h[1])
        if now - begin >= step:
            allowed.sort()
            note = "(%d, +%.0f)" % (len(allowed), max(late)) if len(allowed) < 71 * step - 2 or max(late) > 9 else ""
            out.append("%s%s" % ("%.0f" % allowed[len(allowed) // 2] if allowed else "-", note))
            allowed, late, begin = [], [0], now
    print("ms allowed: " + " ".join(out))


if __name__ == "__main__":
    main()
