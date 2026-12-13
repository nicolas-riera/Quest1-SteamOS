# TEST ONLY: the room view's record states (VR_CameraPassthroughState block 0: 0 free, 1 ready, 2 taken) every 20 ms,
# printed when they change, with the wall time. usage: recstate.py STATEFILE SECONDS
import sys, time, mmap, os, struct
f = open(sys.argv[1], 'rb'); m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
b = 0x14; end = time.time() + float(sys.argv[2]); last = None
while time.time() < end:
    st = []
    for c in range(2):
        st.append(''.join(str(struct.unpack_from('<I', m, b + c*0x1040 + k*0x104 + 0x44)[0]) for k in range(4)))
    s = ' '.join(st) + ' en%d' % m[b+4]
    if s != last:
        t = time.time(); print('%s.%03d %s' % (time.strftime('%H:%M:%S', time.localtime(t)), int(t*1000) % 1000, s), flush=True); last = s
    time.sleep(0.02)
