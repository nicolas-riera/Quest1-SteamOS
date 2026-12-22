#!/usr/bin/python3
# wakerec.py DIR [HOURS] [MAX]: the head pose q1trackd shares, for 25 s after each end of standby, one file a wake: every new sample
# (polled at 1 kHz) with our time, the sample's, its status, position, orientation and velocities. For what someone feels after a
# wake. It records a head's motion: only with the wearer's explicit go, the files (root only) are deleted after use, never
# committed. Stops by itself after HOURS (3) or MAX wakes (12). Read with wakean.py. As a service, so that it outlives the USB cable:
#   systemd-run --unit=q1-wakerec --collect python3 -u /root/wakerec.py /userdata/wakerec
import mmap,os,struct,sys,time
S='/run/quest1-standby'; P='/run/q1track/poses'; H=struct.Struct('<II qq 4f 3f 3f 3f 6f')
D=sys.argv[1]; boot=lambda: time.clock_gettime(time.CLOCK_BOOTTIME)
end=boot()+3600*float(sys.argv[2] if len(sys.argv)>2 else 3); most=int(sys.argv[3]) if len(sys.argv)>3 else 12
os.makedirs(D,mode=0o700,exist_ok=True)
def say(s): print(time.strftime('%H:%M:%S'),s,flush=True)
def wait(there,step):
    while os.path.exists(S)!=there:
        if boot()>end: say('time is up'); sys.exit(0)
        time.sleep(step)
def record(path):
    t0=time.monotonic(); last=0; out=[]; f=None; ino=0
    while time.monotonic()-t0<25 and not (time.monotonic()-t0>2 and os.path.exists(S)):
        try:
            st=os.stat(P)
            if st.st_ino!=ino:
                fd=os.open(P,os.O_RDONLY); f=mmap.mmap(fd,512,mmap.MAP_SHARED,mmap.PROT_READ); os.close(fd); ino=st.st_ino
            a=struct.unpack_from('<I',f,8)[0]; b=f[:512]
            if not a&1 and struct.unpack_from('<I',f,8)[0]==a:
                v=H.unpack_from(b,40)
                if v[2]!=last: last=v[2]; out.append((time.clock_gettime_ns(time.CLOCK_MONOTONIC),)+v[:3]+v[4:20])
        except FileNotFoundError: f=None; ino=0
        time.sleep(0.001)
    fd=os.open(path,os.O_WRONLY|os.O_CREAT|os.O_TRUNC,0o600)
    with os.fdopen(fd,'w') as o: o.write('\n'.join(' '.join('%.7f'%x if isinstance(x,float) else str(x) for x in r) for r in out)+'\n')
    say('%s: %d samples'%(path,len(out)))
for n in range(1,most+1):
    say('waiting for a standby'); wait(True,0.2)
    b0,m0=boot(),time.monotonic(); say('standby: waiting for the wake'); wait(False,0.02)
    say('wake %d after %.0f s of standby, %.0f s of them suspended'%(n,boot()-b0,(boot()-b0)-(time.monotonic()-m0)))
    record('%s/wake%02d.txt'%(D,n))
say('%d wakes, done'%most)
