# panelsnap.py OUT.png: the middle of the left eye as Monado gives it to the panels, upright (they are scanned upside down), 1 pixel of 4. As root, Monado started
# with QUEST1_WARP_USAGE=0. It may show the room: only with a game that fills the view.
# /tmp/quest1-snap is vrcompositor's own picture: over a Quest game or a stream, which Monado draws itself, it holds whatever vrcompositor drew last (2026-12-27:
# a "Waiting..." panel for minutes over a game that was there all the time).
import os
import struct
import sys
import time
import zlib

SNAP = "/tmp/quest1-snap-monado"
X0, X1, Y0, Y1, STEP = 300, 1100, 300, 1100, 2


def middle(ppm):
    """The rows of the middle, turned by half a turn."""
    head = ppm.split(b"\n", 3)
    w, h = map(int, head[1].split())
    px = ppm[len(ppm) - w * h * 3:]
    return [b"".join(px[(y * w + x) * 3:(y * w + x) * 3 + 3] for x in range(X1 - STEP, X0 - 1, -STEP)) for y in range(Y1 - STEP, Y0 - 1, -STEP)]


def png(rows):
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    size = struct.pack(">IIBBBBB", len(rows[0]) // 3, len(rows), 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", size) + chunk(b"IDAT", zlib.compress(b"".join(b"\0" + r for r in rows))) + chunk(b"IEND", b"")


def main():
    if os.path.exists(SNAP + ".ppm"):
        os.remove(SNAP + ".ppm")
    open(SNAP, "w").close()
    for _ in range(24):
        if os.path.exists(SNAP + ".ppm"):
            break
        time.sleep(0.5)
    else:
        sys.exit("no picture: is Monado warping, with QUEST1_WARP_USAGE=0?")
    with open(SNAP + ".ppm", "rb") as f:
        ppm = f.read()
    os.remove(SNAP + ".ppm")
    with open(sys.argv[1], "wb") as f:
        f.write(png(middle(ppm)))


if __name__ == "__main__":
    main()
