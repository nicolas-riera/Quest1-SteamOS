#!/usr/bin/env python3
"""udpburst.py: the headset's Wi-Fi receive path under a stream's bursts, without Steam (test tool).

    on the headset:  udpburst.py recv [SECS] [PORT]        counts what arrives, per frame
    on the PC:       udpburst.py send HOST [SECS] [PORT]   frames at 72 Hz, each sent as one burst

Steam Link VR's picture comes as one burst of datagrams per frame, a keyframe of ~500 of them (~700 KB) when vrlink
asks for one; on 2026-12-05 whole keyframes went missing before the headset's socket, and vrlink's resets asked for
more keyframes, which went missing too, for 3-8 s. This sends the same shape: FPS frames a second of FRAME_PKTS
datagrams, a keyframe of KEY_PKTS every second (UB_FPS, UB_FRAME, UB_KEY: other rates and sizes, the same on both
sides; UB_HITCH="S:MS": a pause of MS ms every S seconds on the sender, then the frames due meanwhile at once, as a
PC game's frame-rate hiccup). On 2026-12-06 worn, the stalls came with small hiccups of the PC's game, often while it
ran at ~36 fps with frames of 380-640 KB (UB_FPS=36 UB_FRAME=450). The receiver counts each frame's datagrams, and
per second the frames that lost some or all of theirs; it reports every receive gap over 300 ms (the Wi-Fi delivering
nothing, as in those stalls); at the end it prints the totals and the kernel's UDP counters over the run
(InDatagrams, RcvbufErrors: a loss the kernel counted is the socket's; one it did not is before the kernel, in the
driver or the radio). Run it as vrlink runs (chrt -f 40) to be in the same place in the scheduler.
"""
import os, socket, struct, sys, time

PORT = 47999
SIZE = 1400                 # datagram payload
FPS = int(os.environ.get("UB_FPS", 72))            # 36: a PC game at half rate, each frame twice as big
FRAME_PKTS = int(os.environ.get("UB_FRAME", 100))  # ~140 KB a frame: ~80 Mbit/s
KEY_PKTS = int(os.environ.get("UB_KEY", 500))       # ~700 KB: the keyframe vrlink lost (UB_KEY on both sides)
HDR = struct.Struct("<IHHd")  # frame, index, count, send time
# UB_HITCH="S:MS": every S seconds the sender stops for MS ms (a frame-rate hiccup of the PC's game), then catches up
HITCH_S, HITCH_MS = (float(x) for x in os.environ.get("UB_HITCH", "0:0").split(":"))


def snmp():
    lines = [l.split() for l in open("/proc/net/snmp") if l.startswith("Udp:")]
    return dict(zip(lines[0][1:], map(int, lines[1][1:])))


def recv(secs, port):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 8 << 20)
    s.bind(("0.0.0.0", port))
    s.settimeout(0.5)
    frames = {}  # frame -> [count expected, received, first arrival, last arrival]
    spreads = []  # whole frames: first to last datagram, s
    k0, t0, end = snmp(), None, None
    last_report, done_frames = time.time(), 0
    tot = {"frames": 0, "partial": 0, "whole": 0, "keys": 0, "keys_hit": 0, "pkts": 0, "lost": 0}
    seen_max = -1
    last_rx, gaps = None, []

    def close_upto(limit):
        nonlocal done_frames
        sec = {"partial": 0, "whole": 0}
        for f in sorted(k for k in frames if k <= limit):
            cnt, got, first, last = frames.pop(f)
            if got == cnt and cnt > 1:
                spreads.append((cnt, last - first))
            tot["frames"] += 1
            tot["pkts"] += cnt
            tot["lost"] += cnt - got
            if cnt == KEY_PKTS:
                tot["keys"] += 1
            if got < cnt:
                tot["partial"] += 1
                sec["partial"] += 1
                if cnt == KEY_PKTS:
                    tot["keys_hit"] += 1
        return sec

    give_up = time.time() + 60  # no sender: `end` is only set by its first packet
    while True:
        now = time.time()
        if end and now > end:
            break
        if not end and now > give_up:
            sys.exit("no packet in 60 s")
        try:
            d = s.recv(65536)
        except socket.timeout:
            if t0 and time.time() - t0 > 2 and not frames:
                pass
            if seen_max >= 0 and end is None:
                continue
            continue
        if len(d) < HDR.size:
            continue
        t_rx = time.time()
        if last_rx and t_rx - last_rx > 0.3 and end:
            gaps.append(t_rx - last_rx)
            print("%s nothing received for %.0f ms" % (time.strftime("%H:%M:%S"), 1000 * (t_rx - last_rx)), flush=True)
        last_rx = t_rx
        f, i, cnt, ts = HDR.unpack_from(d)
        if t0 is None:
            t0, end = time.time(), time.time() + secs
        if f < seen_max - 8:  # a new run of the sender
            continue
        seen_max = max(seen_max, f)
        e = frames.setdefault(f, [cnt, 0, t_rx, t_rx])
        e[1] += 1
        e[3] = t_rx
        if now - last_report >= 1.0:
            # frames older than 8 frames back are complete or lost
            missing = [(fr, e[0] - e[1]) for fr, e in sorted(frames.items()) if fr <= seen_max - 8 and e[1] < e[0]]
            sec = close_upto(seen_max - 8)
            if sec["partial"]:
                print("%s %d frames short: %s" % (time.strftime("%H:%M:%S"), sec["partial"],
                                                   " ".join("%d-%d" % m for m in missing[:8])), flush=True)
            last_report = now
    close_upto(1 << 62)
    k1 = snmp()
    print("frames %d (keyframes %d), short %d (keyframes %d), datagrams %d, lost %d (%.3f %%)" % (
        tot["frames"], tot["keys"], tot["partial"], tot["keys_hit"], tot["pkts"], tot["lost"],
        100.0 * tot["lost"] / max(tot["pkts"], 1)))
    # how long a whole frame took to come in, first to last datagram: the radio's (and the receive path's) rate for
    # one burst, what vrlink's "bad link" delay measure sees grow with the frame's size
    for kind, sel in (("frames", lambda c: c != KEY_PKTS), ("keyframes", lambda c: c == KEY_PKTS)):
        v = sorted(t for c, t in spreads if sel(c))
        if v:
            c = next(c for c, t in spreads if sel(c))
            p = lambda q: 1000 * v[min(len(v) - 1, int(q * len(v)))]
            print("whole %s of %d datagrams: in %.1f ms p50, %.1f p90, %.1f max (%.0f Mbit/s at p50)" % (
                kind, c, p(0.5), p(0.9), 1000 * v[-1], c * SIZE * 8 / max(v[len(v) // 2], 1e-6) / 1e6))
    longest = (", longest %.0f ms" % (1000 * max(gaps))) if gaps else ""
    print("receive gaps over 300 ms: %d%s" % (len(gaps), longest))
    print("kernel UDP over the run: InDatagrams +%d, RcvbufErrors +%d, InErrors +%d" % (
        k1["InDatagrams"] - k0["InDatagrams"], k1["RcvbufErrors"] - k0["RcvbufErrors"], k1["InErrors"] - k0["InErrors"]))


def send(host, secs, port):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 8 << 20)
    pad = bytes(SIZE - HDR.size)
    t0 = time.perf_counter()
    f = sent = 0
    while True:
        due = t0 + f / FPS
        now = time.perf_counter()
        if now - t0 > secs:
            break
        # a hitch (the PC's game missing frames): nothing for HITCH_MS every HITCH_S seconds, then the frames due
        # meanwhile back to back
        if HITCH_S > 0 and (now - t0) % HITCH_S < HITCH_MS / 1000.0:
            time.sleep(HITCH_MS / 1000.0 - (now - t0) % HITCH_S)
            now = time.perf_counter()
        if due > now:
            time.sleep(max(0.0, due - now - 0.0005))
            while time.perf_counter() < due:
                pass
        cnt = KEY_PKTS if f % FPS == 0 else FRAME_PKTS
        ts = time.time()
        for i in range(cnt):
            while True:
                try:
                    s.sendto(HDR.pack(f, i, cnt, ts) + pad, (host, port))
                    break
                except (BlockingIOError, OSError):
                    time.sleep(0.0001)
        sent += cnt
        f += 1
    # a few empty frames so the receiver closes the last ones
    for _ in range(12):
        s.sendto(HDR.pack(f, 0, 1, time.time()) + pad, (host, port))
        f += 1
        time.sleep(1 / FPS)
    print("sent %d frames, %d datagrams in %.1f s" % (f, sent, time.perf_counter() - t0))


if __name__ == "__main__":
    a = sys.argv[1:]
    if not a:
        sys.exit(__doc__)
    if a[0] == "recv":
        recv(float(a[1]) if len(a) > 1 else 30, int(a[2]) if len(a) > 2 else PORT)
    elif a[0] == "send":
        send(a[1], float(a[2]) if len(a) > 2 else 30, int(a[3]) if len(a) > 3 else PORT)
    else:
        sys.exit(__doc__)
