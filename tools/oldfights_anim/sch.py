# schema-driven reader: block -> dict of fields, for either game
import struct,re,collections
from anims import Q
SZ={}
class R(Q):
    def __init__(s,k):
        super().__init__(k); s.tn={t['id']:t for t in s.T}
        s.by={t['name']:t for t in s.T}
    def raw(s,i): a,n,h=s.B[i]; return s.d[a:a+n]
if __name__=='__main__':
    for k in('13','15'):
        X=R(k)
        t=X.by['ClipControllerAsset']; print(k,t['hash'],t['base'],t['size'],t['id'])
        a=X.T[0]; print([ (t['name'],t['id'],t['hash'],t['base'],t['size'],t['f'][:2]) for t in X.T[:30]])
        # full REFL region raw of ClipControllerAsset
        i=X.d.index(b'\0ClipControllerAsset\0'); print(X.d[i-500:i+300].hex(' ',4))
