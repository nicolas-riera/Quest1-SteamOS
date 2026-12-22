#!/usr/bin/python3
# ionc.py: ION buffers by client: size x count (debugfs), biggest clients first; a buffer shared by several clients is in each
import glob,re,collections,os
R=[]
for f in glob.glob('/sys/kernel/debug/ion/clients/*'):
    n=collections.Counter()
    for l in open(f):
        p=l.replace(':',' ').split()
        if len(p)>=5 and re.fullmatch('[0-9a-f]+',p[1]): n[int(p[1],16)]+=1
    t=sum(k*v for k,v in n.items())
    pid=os.path.basename(f).split('-')[0]; c=os.path.basename(f)
    if pid.isdigit():
        try: c+=' '+open('/proc/%s/comm'%pid).read().strip()
        except OSError: pass
    R.append((t,c,n))
for t,c,n in sorted(R,reverse=True)[:9]:
    if t>3e6: print('%7.1f MB %-34s'%(t/1048576,c),', '.join('%dx%.2f'%(v,k/1048576) for k,v in sorted(n.items(),key=lambda x:-x[0]*x[1])[:9]))
