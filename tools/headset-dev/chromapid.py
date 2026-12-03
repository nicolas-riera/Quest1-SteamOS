# chromapid.py: log changes of the chroma passthrough client pid word (vrclient shared state +0xc41c) and vrlink's
# pid, with the time, to stdout; read-only. Runs until killed (start it under timeout).
import glob, os, struct, subprocess, time
last = None
while True:
    f = None
    for g in glob.glob("/dev/shm/u1000-Shm_*"):
        try:
            if os.path.getsize(g) == 0xef3dc: f = g; break
        except OSError: pass
    w = rv = -1
    if f:
        try:
            with open(f, "rb") as h:
                d = h.read(0x44000)
            w = struct.unpack_from("<I", d, 0xc41c)[0]
            rv = d[0x43f45]
        except OSError:
            pass
    p = subprocess.run(["pgrep", "-x", "vrlinkrunthread"], capture_output=True, text=True).stdout.split()
    cur = (f and os.path.basename(f), w, rv, tuple(p))
    if cur != last:
        print(time.strftime("%H:%M:%S"), "shm", cur[0], "pid word", w, "byte43f45", rv, "vrlink", ",".join(p), flush=True)
        last = cur
    time.sleep(0.5)
