import struct,collections
from sch import R
MAG=0x030e6205
PR={1:('B',1),2:('b',1),3:('B',1),4:('<h',2),5:('<H',2),6:('<i',4),7:('<I',4),10:('4s',4)}
al=lambda x,a:(x+a-1)//a*a
class Codec:
    def __init__(s,k):
        s.x=R(k); s.tn=s.x.tn; s.names={t['name']:t for t in s.x.T}
        for q in s.x.T: q['f']=[f for f in q['f'] if f[0]]
        # alignment from raw reflection: store
        d=s.x.d; n=struct.unpack('<I',d[0x20:0x24])[0]; s.algn={}
        for j in range(n):
            p=struct.unpack('<Q',d[0x28+8*j:0x30+8*j])[0]+0x20; h=struct.unpack('<IiIIIIII',d[p:p+32]); s.algn[h[7]]=h[3]
    def stride(s,ty): return al(s.tn[ty]['size'],s.algn.get(ty,1))
    # ---- decode. b = object bytes, offsets relative to o (object start)
    def val(s,b,o,p,ty):
        if ty in PR: return struct.unpack(PR[ty][0],b[p:p+PR[ty][1]])[0]
        if ty==17:
            n,c,q,z=struct.unpack('<4I',b[p:p+16]); assert n==c and z==0,(n,c,z); return ('S',b[o+q:o+q+n] if n else b'',q if not n else None)
        if ty==18:
            q,z=struct.unpack('<2I',b[p:p+8]); return ('D',s.obj(b,o+q,o) if q else None)
        if ty==16: return b[p:p+16]
        return s.st(b,o,p,s.tn[ty])
    def st(s,b,o,p,t):
        r=collections.OrderedDict()
        for ty,sz,of,nm,c in t['f']:
            if c>>16:
                n,c2,q,z=struct.unpack('<4I',b[p+of:p+of+16]); assert n==c2 and z==0
                r[nm]=('A',[s.val(b,o,o+q+i*s.stride(ty),ty) for i in range(n)],q if not n else None)
            elif c>1: r[nm]=('F',[s.val(b,o,p+of+i*s.stride(ty),ty) for i in range(c)])
            else: r[nm]=s.val(b,o,p+of,ty)
        return r
    def obj(s,b,o,root=None):
        root=o if root is None else root
        h=struct.unpack('<8I',b[o:o+32]); assert h[0]==MAG and h[7] in(0x20,0x28,0x30),[hex(x) for x in h]
        return (s.tn[h[4]]['name'],s.st(b,root,o+h[7],s.tn[h[4]]))
    def dec(s,i): return s.obj(s.x.raw(i),0x10)
    # ---- encode
    def put(s,B,o,p,ty,v,fix,q):
        if ty in PR: struct.pack_into(PR[ty][0],B,p,v); return
        if ty==16: B[p:p+16]=v; return
        q.append((p,ty,v)) if ty in(17,18) else s.pst(B,o,p,s.tn[ty],v,fix,q)
    def pst(s,B,o,p,t,r,fix,q):
        for ty,sz,of,nm,c in sorted(t['f'],key=lambda f:f[2]):
            v=r[nm]
            if c>>16: q.append((p+of,('A',ty,sz),v))
            elif c>1:
                for i,e in enumerate(v[1]): s.put(B,o,p+of+i*s.stride(ty),ty,e,fix,q)
            else: s.put(B,o,p+of,ty,v,fix,q)
    def flush(s,B,o,q,fix):
        for p,ty,v in q:
            if ty==17:
                n=len(v[1])
                if n: off=len(B)-o; B+=v[1]; struct.pack_into('<4I',B,p,n,n,off,0); fix.append(p+8)
                else: struct.pack_into('<4I',B,p,0,0,v[2] or 0,0)
            elif ty==18:
                if v[1] is None: continue
                B+=bytes(al(len(B),8)-len(B)); struct.pack_into('<2I',B,p,len(B)-o,0); fix.append(p); s.eobj(B,v[1],fix,o)
            else:
                _,et,sz=ty; n=len(v[1])
                if not n: struct.pack_into('<4I',B,p,0,0,v[2] or 0,0); continue
                a=s.algn.get(et,1); B+=bytes(al(len(B),a)-len(B)); st=len(B); sz=s.tn[et]['size']; stp=s.stride(et); B+=bytes(stp*(n-1)+sz)
                struct.pack_into('<4I',B,p,n,n,st-o,0); fix.append(p+8); q2=[]
                for i,e in enumerate(v[1]): s.put(B,o,st+i*stp,et,e,fix,q2)
                s.flush(B,o,q2,fix)
    def eobj(s,B,ob,fix,root=None):
        o=len(B); root=o if root is None else root; hd=0x20; t=s.names[ob[0]]
        if s.algn[t['id']]==16 and (o+0x20)%16: hd=0x20+16-(o+0x20)%16
        B+=struct.pack('<8I',MAG,0,0,0,t['id'],0,0,hd)+bytes(hd-0x20)+bytes(t['size']); q=[]
        s.pst(B,root,o+hd,t,ob[1],fix,q); s.flush(B,root,q,fix)
    def enc(s,ob):
        B=bytearray(b'GD.DATAl'+bytes(8)); fix=[]; s.eobj(B,ob,fix); B+=bytes(al(len(B),4)-len(B)); t=len(B)
        fix=[f-0x10 for f in fix]; B+=struct.pack('<%dI'%(len(fix)+1),len(fix),*fix); struct.pack_into('<2I',B,8,len(B),t); return bytes(B)
if __name__=='__main__':
    import sys
    for k in('15','13'):
        c=Codec(k); ok=0; bad=collections.OrderedDict(); ex=collections.Counter(); eg={}
        for i,(a,n,h) in enumerate(c.x.B):
            nm=c.tn[struct.unpack('<I',bytes.fromhex(h))[0]]['name']
            try:
                e=c.enc(c.dec(i)); r=c.x.raw(i)
                if e==r: ok+=1
                else: ex[(nm,'diff len' if len(e)!=len(r) else 'diff')]+=1; eg.setdefault(nm,(i,r,e))
            except Exception as E: ex[(nm,repr(E)[:60])]+=1; eg.setdefault(nm,(i,c.x.raw(i),None))
        print(k,'exact',ok,'of',len(c.x.B)); print(ex.most_common(25))
        for nm,(i,r,e) in list(eg.items())[:4]:
            print(nm,i,len(r),e and len(e)); 
            if e:
                f=next((j for j in range(min(len(r),len(e))) if r[j]!=e[j]),0)&~15; print(hex(f),r[f:f+64].hex(' ',4)); print('   ',e[f:f+64].hex(' ',4)); print(r[-64:].hex(' ',4)); print(e[-64:].hex(' ',4))
