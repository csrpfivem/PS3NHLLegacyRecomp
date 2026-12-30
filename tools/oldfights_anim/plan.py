from names import *
import collections
C=collections.Counter; Z=bytes(16)
def guids(v,out,own=None):
    if isinstance(v,bytes):
        if len(v)==16 and v!=Z and v!=own: out.append(v)
    elif isinstance(v,tuple):
        if v[0] in 'AF': [guids(x,out,own) for x in v[1]]
        elif v[0]=='D' and v[1]: guids(v[1][1],out,own)
    elif isinstance(v,dict): [guids(x,out,own) for x in v.values()]
def closure(A,L,roots,redirect={}):
    need=[];seen=set(roots);st=list(roots);dang=C();parent={}
    while st:
        g=st.pop()
        if g not in A.g: dang[g]+=1; continue
        i=A.g[g]; need.append(i); r=[]; guids(A.o[i][1],r,g)
        for x in r:
            x=redirect.get(x,x)
            if x in seen or x in L.g: continue
            seen.add(x); st.append(x); parent[x]=i
    return need,dang,parent
if __name__=='__main__':
    A,L=load('13'),load('15'); print(type(A.o[0][1]['__guid']))
    # motion channel map learnt from same-named clips
    def an(c): return {o[1]['__name'][1]:o[1] for o in c.o if o and o[0]=='DctAnimationAsset'}
    aa,al=an(A),an(L); m=collections.defaultdict(C)
    print(aa[b'FGT10_CLINCH_TUG_LEFT Anim\0']['__base'])
    for n in aa:
        if n in al:
            x=[];y=[]; guids(aa[n]['__base'],x); guids(al[n]['__base'],y)
            for p,q in zip(x,y): m[p][q]+=1
    red={p:c.most_common(1)[0][0] for p,c in m.items()}
    print('channel maps',[(A.nm(p),[(L.nm(q),k) for q,k in c.most_common(3)]) for p,c in m.items()][:8],len(m))
    root=A.find('Layers Controller_FGT10')[0]; need,dang,par=closure(A,L,[A.o[root][1]['__guid']],red)
    print('need',len(need),'bytes',sum(A.x.B[i][1] for i in need),'dangling',len(dang),[(x.hex(),A.nm(x)) for x in list(dang)[:5]],[A.nm(A.o[par[x]][1]['__guid']) for x in list(dang)[:5] if x in par])
    t=C(A.o[i][0] for i in need)
    for n,k in t.most_common():
        if n not in L.names: print(k,n,'*** NOT IN LEGACY'); continue
        a={f[3]:(A.tn[f[0]]['name'],f[1],f[4]) for f in A.names[n]['f']}; b={f[3]:(L.tn[f[0]]['name'],f[1],f[4]) for f in L.names[n]['f']}
        print(k,n,'' if a==b else 'CHANGED + %s - %s'%({x:b[x] for x in b if a.get(x)!=b[x]},[x for x in a if x not in b]))
    print('names clash',[A.nm(A.o[i][1]['__guid']) for i in need if not 'Transition' in A.o[i][0] and 0][:5])
    # how do shared clips map?
    cl=lambda c:{o[1]['__name'][1]:o[1] for o in c.o if o and o[0]=='ClipControllerAsset'}
    ca,cb=cl(A),cl(L); s=[n for n in ca if n in cb]
    print('clips shared',len(s),'(Delta,Additive)->Modes',C((ca[n]['DeltaTrajectory'],ca[n]['Additive'],cb[n]['Modes']) for n in s),'TickOffset',C(cb[n]['TickOffset'] for n in s).most_common(3),'NumTicks same',C(ca[n]['NumTicks']==cb[n]['NumTicks'] for n in s))
    tr=[o[1] for o in L.o if o and o[0]=='StateFlowTransitionAsset']; print('BranchAtEnd',C((t['BranchAtEnd'],t['BranchAtEndOffset']) for t in tr).most_common(5),C((t['BranchInAny'],t['BranchInPhase']) for t in tr).most_common(5))
    import pickle; pickle.dump((red,need),open('plan.pkl','wb'))
