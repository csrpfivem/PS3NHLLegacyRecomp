import struct,re,collections,bisect
from cmpanim import G
import refl2
C=collections.Counter
class Q:
    def __init__(s,k):
        s.d=d=open(G[k],'rb').read(); a=d.index(b'GD.DATAl'); s.B=[]
        while d[a:a+7]==b'GD.DATA':
            n=struct.unpack('<I',d[a+8:a+12])[0]; s.B.append((a,n,d[a+0x20:a+0x24].hex())); a+=n
        s.S=[b[0] for b in s.B]; s.T=refl2.parse(s)
    def at(s,o): return bisect.bisect_right(s.S,o)-1
    def anims(s):
        r={}
        for m in re.finditer(rb'([\x21-\x7e]+) Anim\0',s.d):
            i=s.at(m.start()); a,n,h=s.B[i]; r[m.group(1).decode()]=(i,h,n)
        return r
if __name__=='__main__':
    X,Y=Q('13'),Q('15'); ax,ay=X.anims(),Y.anims()
    print('anim assets',len(ax),len(ay)); print('types 13',C(v[1] for v in ax.values())); print('types 15',C(v[1] for v in ay.values()))
    f=[k for k in ax if re.match('FGT(09|10)_',k)]; m=[k for k in f if k not in ay]
    print('fight 13',len(f),C(ax[k][1] for k in f),'missing',len(m),C(ax[k][1] for k in m),'bytes',sum(ax[k][2] for k in m))
    same=[k for k in f if k in ay]; eq=0
    for k in same:
        a=X.B[ax[k][0]]; b=Y.B[ay[k][0]]; p=X.d[a[0]:a[0]+a[1]]; q=Y.d[b[0]:b[0]+b[1]]; eq+=p==q
    print('fight anims in both',len(same),'byte-identical',eq)
    al=[k for k in ax if k in ay]; e2=sum(X.d[X.B[ax[k][0]][0]:][:0]==b'' and X.d[X.B[ax[k][0]][0]:X.B[ax[k][0]][0]+ax[k][2]]==Y.d[Y.B[ay[k][0]][0]:Y.B[ay[k][0]][0]+ay[k][2]] for k in al); print('all anims in both',len(al),'identical',e2)
    for k in same[:1]:
        for Z,z in((X,ax),(Y,ay)):
            a,n,h=Z.B[z[k][0]]; print(k,h,n,Z.d[a:a+320].hex(' ',4))
    for g in('de14183da8addf0365b1be9470069def','fa14a2fe72905e43aacaf3c34f9d2b23'):
        for mm in re.finditer(re.escape(bytes.fromhex(g)),X.d):
            i=X.at(mm.start()); print(g[:8],'block',i,X.B[i][1:],'at +',hex(mm.start()-X.B[i][0]))
    for Z in(X,Y):
        t={t['name']:t for t in Z.T}
        print([n for n in t if 'nimationAsset' in n or 'Codec' in n or 'Dct' in n or 'Vbr' in n])
        for n in('ClipControllerAsset','SequenceAnimTrack','StateFlowNodeControllerAsset','StateFlowTransitionAsset','ScaledPoint'): print(n,[(f[2],f[3],f[4]) for f in t[n]['f']])
