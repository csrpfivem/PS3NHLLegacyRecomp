import struct
def parse(X):
    d=X.d; cnt=struct.unpack('<I',d[0x20:0x24])[0]; T=[]
    for k in range(cnt):
        p=struct.unpack('<Q',d[0x28+8*k:0x30+8*k])[0]+0x20
        h=struct.unpack('<IiIIIIII',d[p:p+32]); nf=(h[4]-32)//32; st=p+h[4]
        s=lambda q: d[st+q:d.index(b'\0',st+q)].decode('latin1')
        F=[struct.unpack('<5I2HQ',d[p+32+32*i:p+64+32*i]) for i in range(nf)]
        T.append(dict(hash=d[p:p+4].hex(),base=h[1],size=h[2],id=h[7],name=s(1),f=[(f[0],f[1],f[2],s(f[3]),f[4]) for f in F]))
    return T
