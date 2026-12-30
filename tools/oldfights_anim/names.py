import pickle,os,sys
from codec import *
# asset db: guid->(i,type,name)
def load(k):
    c=Codec(k); c.g={}; c.o=[None]*len(c.x.B); c.err=0
    for i in range(len(c.x.B)):
        try: ob=c.dec(i)
        except Exception: c.err+=1; continue
        c.o[i]=ob; c.g[ob[1].get('__guid')]=i
    c.nm=lambda g: (c.o[c.g[g]][0]+':'+c.o[c.g[g]][1]['__name'][1].decode('latin1')) if g in c.g else ('-' if g==bytes(16) else '?'+g.hex()[:8])
    c.find=lambda s,ty=None: [i for i,o in enumerate(c.o) if o and s in o[1].get('__name',('',b''))[1].decode('latin1') and (ty is None or o[0]==ty)]
    return c
def show(c,i,ind=''):
    def f(v):
        if isinstance(v,bytes) and len(v)==16: return c.nm(v)
        if isinstance(v,bytes) and len(v)==4: return '%g'%struct.unpack('<f',v)
        if isinstance(v,tuple) and v[0]=='S': return repr(v[1].decode('latin1'))
        if isinstance(v,tuple) and v[0] in 'AF': return '['+', '.join(f(x) for x in v[1])+']'
        if isinstance(v,tuple) and v[0]=='D': return 'base'+(f(v[1][1]) if v[1] else '')
        if isinstance(v,dict): return '{'+', '.join('%s=%s'%(k,f(x)) for k,x in v.items())+'}'
        return str(v)
    o=c.o[i]; print(ind+'#%d %s'%(i,o[0])); 
    for k,v in o[1].items():
        q=f(v)
        if q not in('[]','0','-','0.0'): print(ind+'   ',k,'=',q[:1500])
