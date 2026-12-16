#!/usr/bin/python3
# spectgreen.py SECONDS: the spectator's pictures (/dev/shm/quest1-spectator, Monado) that show the PC's key colour: the
# stream's green left in, where the room view should be (user, 2026-12-16: green flashes in the spectator view). Reads
# only a grid of the chroma, keeps no picture. Prints each run of pictures more than 20 % green with its time.
import mmap, struct, sys, time

f = open('/dev/shm/quest1-spectator', 'rb')
m = mmap.mmap(f.fileno(), 0, prot=mmap.PROT_READ)
_, w, h, stride, size = struct.unpack('<5I', m[:20])
end = time.time() + float(sys.argv[1])
last = None
seen = green = 0
run = None  # time of the first, pictures, most green


def flush():
    if run:
        print(f'{time.strftime("%T", time.localtime(run[0]))}.{int(run[0] * 1000) % 1000:03d} {run[1]} pictures, up to {run[2]:.0%} green', flush=True)


while time.time() < end:
    index, seq = struct.unpack('<2I', m[20:28])
    if seq == last:
        time.sleep(0.003)
        continue
    last = seq
    base = 4096 + index * size + stride * h
    n = k = 0
    for y in range(8, h // 2, 16):
        row = m[base + y * stride: base + y * stride + w]
        for x in range(8, w // 2, 16):
            n += 1
            k += row[2 * x] < 85 and row[2 * x + 1] < 70  # green as the PC's key has it: U 29, V 11
    seen += 1
    if k > 0.2 * n:
        green += 1
        run = (run[0], run[1] + 1, max(run[2], k / n)) if run else (time.time(), 1, k / n)
    else:
        flush()
        run = None
flush()
print(f'{green} of {seen} pictures green')
