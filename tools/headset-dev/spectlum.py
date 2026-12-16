#!/usr/bin/python3
# spectlum.py SECONDS OUT: test only. Reads Monado's spectator frames (/dev/shm/quest1-spectator, "QPS2" NV12) as they
# complete and logs "<time of day> <seq/index> <mean luma> <dark share>" of a 48x27 grid of the Y plane. No image kept.
import mmap, struct, sys, time
end = time.time() + float(sys.argv[1])
out = open(sys.argv[2], 'w')
f = open('/dev/shm/quest1-spectator', 'rb')
m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
magic, w, h, stride, fb, idx = struct.unpack_from('<6I', m, 0)
out.write(f'# {magic:#x} {w}x{h} stride {stride} frame {fb}\n')
last = None
while time.time() < end:
    idx = struct.unpack_from('<I', m, 20)[0]
    hdr = bytes(m[0:32])
    if hdr != last:
        last = hdr
        base = 4096 + (idx & 1) * fb
        s = d = 0
        for y in range(27):
            row = base + int((y + 0.5) * h / 27) * stride
            for x in range(48):
                v = m[row + int((x + 0.5) * w / 48)]
                s += v; d += v < 20
        t = time.time()
        out.write(f'{time.strftime("%H:%M:%S", time.localtime(t))}.{int(t * 1000) % 1000:03d} {idx} {s / 1296:.1f} {d / 1296:.2f}\n')
    time.sleep(0.005)
