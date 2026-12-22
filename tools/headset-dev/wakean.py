#!/usr/bin/python3
# wakean.py FILE (from wakerec.py; needs numpy, so on the PC): second by second after the wake, how fast the head moves and what
# trembles on top: the residue of a cubic fitted over 80 ms windows (position mm, rotation deg; a head cannot do much above
# ~8 Hz), the gaps between samples and their age. A sample is valid once the head's position is tracked and in its room
import sys,math,collections
import numpy as np
R=[l.split() for l in open(sys.argv[1])]; A=np.array([[float(x) for x in r] for r in R]); t=(A[:,3]-A[0,3])/1e9; age=(A[:,0]-A[:,3])/1e6
q=A[:,4:8]; p=A[:,8:11]*1000; s=np.sign((q[1:]*q[:-1]).sum(1)); q[1:]*=np.cumprod(np.where(s==0,1,s))[:,None]
def res(x,w=0.08):
    o=np.zeros(len(x))
    for i in range(len(x)):
        a,b=np.searchsorted(t,[t[i]-w/2,t[i]+w/2])
        if b-a<8: o[i]=np.nan; continue
        u=t[a:b]-t[i]; c=np.linalg.lstsq(np.vander(u,4),x[a:b],rcond=None)[0]; o[i]=np.linalg.norm(x[i]-c[3])
    return o
rp=res(p); rq=res(q)*2*180/math.pi
for k in range(int(t[-1])+1):
    m=(t>=k)&(t<k+1); n=m.sum()
    if n<10: print(k,'s: %d samples'%n); continue
    d=np.diff(t[m]); v=np.linalg.norm(np.diff(p[m],axis=0),axis=1)/np.maximum(d,1e-4)/1000; w=2*np.degrees(np.linalg.norm(np.diff(q[m],axis=0),axis=1))/np.maximum(d,1e-4)
    print('%2d s: %3d samples valid %3d | speed %.2f m/s %3.0f deg/s | tremble pos %.3f mm (max %.2f) rot %.4f deg (max %.3f) | gap max %.1f ms age %.1f +- %.2f'%(k,n,(A[m,1]>0).sum(),np.median(v),np.median(w),np.nanmean(rp[m]),np.nanmax(rp[m]),np.nanmean(rq[m]),np.nanmax(rq[m]),d.max()*1e3,age[m].mean(),age[m].std()))
