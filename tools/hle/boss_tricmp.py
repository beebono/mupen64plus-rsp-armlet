#!/usr/bin/env python3
"""boss_tricmp.py snapshot...: the triangles of Boss Game tasks (hle_boss.c, docs/ucode-boss.md) as the native front-end makes them against the microcode's own
(the same snapshot replayed with ARMLET_HLE_EXACT=1), coefficient by coefficient: how many differ and by how much (16.16 units). SHOW=n prints the first n differing
triangles in full. Needs out/native-tools/armlet-native-replay (scripts/build.sh native --tools)."""
import sys,struct,subprocess,os,collections,tempfile
R=os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','..','out','native-tools','armlet-native-replay')
T=tempfile.mkdtemp()
def cmds(b):
    o=0; out=[]
    while o+8<=len(b):
        op=b[o]&0x3f; n=8
        if 8<=op<=15: n=32+(64 if op&4 else 0)+(64 if op&2 else 0)+(16 if op&1 else 0)
        elif op in (0x24,0x25): n=16
        out.append(b[o:o+n]); o+=n
    return out
names=['w0','w1','XL','DxL','XH','DxH','XM','DxM']
def fields(c):
    w=struct.unpack('>%dI'%(len(c)//4),c)
    f={}
    for i,n in enumerate(names): f[n]=w[i] if i<2 else struct.unpack('>i',struct.pack('>I',w[i]))[0]
    def blk(base,lab):
        h=struct.unpack('>32h',c[base:base+64]); H=struct.unpack('>32H',c[base:base+64])
        for i,l in enumerate(lab):
            f[l]=(h[i]<<16)|H[8+i]; f['d'+l+'dx']=(h[4+i]<<16)|H[12+i]
            f['d'+l+'de']=(h[16+i]<<16)|H[24+i]; f['d'+l+'dy']=(h[20+i]<<16)|H[28+i]
    blk(32,'RGBA'); blk(96,'STW')
    return f
stat=collections.defaultdict(list); ntri=0; nsame=0; shown=0
for snap in sys.argv[1:]:
    subprocess.run([R,'--quiet',snap],env=dict(os.environ,HLE_DUMP_STREAM=T+'/n'),capture_output=True)
    subprocess.run([R,'--quiet',snap],env=dict(os.environ,HLE_DUMP_STREAM=T+'/j',ARMLET_HLE_EXACT='1'),capture_output=True)
    a=cmds(open(T+'/n','rb').read()); b=cmds(open(T+'/j','rb').read())
    if len(a)!=len(b): print(snap,'command counts differ',len(a),len(b)); continue
    for x,y in zip(a,b):
        if len(x)!=len(y): print('size differs'); break
        if len(x)==160:
            ntri+=1
            if x==y: nsame+=1; continue
            fx,fy=fields(x),fields(y)
            for k in fx:
                d=fx[k]-fy[k]
                if k in('w0','w1'):
                    if d: stat[k].append(d)
                else:
                    stat[k].append(d)
            if shown<int(os.environ.get('SHOW','0')):
                shown+=1
                for k in fx: print('%-6s nat %10d jit %10d  d %d'%(k,fx[k] if k not in('w0','w1') else fx[k],fy[k],fx[k]-fy[k]))
                print()
        elif x!=y: print('non-triangle differs',x.hex(),y.hex())
print('triangles',ntri,'identical',nsame)
for k,v in stat.items():
    s=sorted(abs(d) for d in v); nz=sum(1 for d in v if d)
    print('%-6s n %6d nonzero %6d  median|d| %d  p95 %d  max %d  mean %.1f'%(k,len(v),nz,s[len(s)//2],s[int(len(s)*.95)],s[-1],sum(v)/len(v)))
