from names import *
import collections
Z=bytes(16); g=lambda v:v[1]
def gen(O,n,starts=()):
    """O(guid)->(type,fields)|None ; returns (conds,branch,rows)"""
    C=[];B=[Z,Z];R=[];M={}
    def ci(l):
        r=[]
        for x in l:
            if x not in C: C.append(x)
            r.append(C.index(x))
        return r
    def start(nd):  # target node -> nested stateflow start node
        c=O(nd['SubjectController'])
        if c and c[0]=='StateFlowControllerAsset': return c[1]['StartNode']
    def trans(nd,stack,ne=0):
        idx=[]
        for x in g(nd['Transitions']):
            t=O(x)
            if not t: continue
            t=t[1]; to=O(t['To'])
            if not to: continue
            to=to[1]; me=len(R); idx.append(me)
            F=list(g(t['ConditionsRequiredFalse']))+list(g(to['EntryConditionsRequiredFalse'])); T=list(g(t['ConditionsRequiredTrue']))+list(g(to['EntryConditionsRequiredTrue']))
            b=t['BranchWindowTypeAsset']
            if b!=Z and b not in B: B.append(b)
            row=dict(TransitionNode=t['To'],Transition=x,IsNested=ne,First=None,Sib=None,Branch=0 if b==Z else B.index(b),T=ci(T),F=ci(F)); R.append(row)
            if to['NodeType']==1:
                if t['To'] in M: k=M[t['To']]
                else: k=M[t['To']]=[len(R)] if any(O(q) for q in g(to['Transitions'])) else []; trans(to,stack,ne)
            else: k=nest(to,stack)
            row['First']=k[0] if k else None
        for a,b in zip(idx,idx[1:]): R[a]['Sib']=b
        return idx
    def nest(to,stack):
        s=start(to)
        if not s or not O(s): return []
        me=len(R); nd=O(s)[1]; row=dict(TransitionNode=s,Transition=Z,IsNested=255,First=None,Sib=None,Branch=0,T=[],F=[]); R.append(row)
        k=trans(nd,stack+[s],255) if nd['NodeType']==1 else nest(nd,stack)
        row['First']=k[0] if k else None
        return [me]
    if n['NodeType']!=1 or n['__guid'] in starts: trans(n,[n['__guid']])
    for r in R:
        for q in('First','Sib'):
            if r[q] is None: r[q]=len(R)
    return C,B,R
def canon(C,B,rows,full=False):
    return [(r['TransitionNode'],r['Transition'],r['IsNested'],r['First'],r['Sib'],B[r['Branch']],tuple(sorted(C[i] for i in r['T'])),tuple(sorted(C[i] for i in r['F']))) for r in rows]
def have(n):
    R=[dict(TransitionNode=f['TransitionNode'],Transition=f['Transition'],IsNested=f['IsNested'],First=f['FirstChildIndex'],Sib=f['SiblingIndex'],Branch=f['BranchTypeIndex'],T=g(f['TrueConditionIndices']),F=g(f['FalseConditionIndices'])) for f in g(n['FlattenedTransitions'])]
    return g(n['AllTransitionConditions']),g(n['AllBranchTypes']),R
if __name__=='__main__':
    L=load('15'); O=lambda x: L.o[L.g[x]] if x in L.g else None
    ST={o[1]['StartNode'] for o in L.o if o and o[0]=='StateFlowControllerAsset'}; K=collections.Counter(); ex=[]
    nn=lambda x: L.nm(x).split(':',1)[-1].strip('\0 ')[-30:]
    for j,o in enumerate(L.o):
        if not o or o[0]!='StateFlowNodeControllerAsset': continue
        a=have(o[1]); b=gen(O,o[1],ST); x=canon(*a); y=canon(*b)
        if x==y: K['same']+=1; K['same order C']+=a[0]==b[0]; K['same B']+=a[1]==b[1]
        else: K['diff']+=1; ex.append((len(x),len(y),j,x,y))
    print(K)
    ex.sort(key=lambda e:max(e[0],e[1]))
    for lx,ly,j,x,y in ex[:4]:
        n=L.o[j][1]; print('\n#',j,nn(n['__guid']),'type',n['NodeType'],lx,ly)
        p=lambda r:(nn(r[0]),nn(r[1]),O(r[0]) and O(r[0])[1]['NodeType'],r[2],r[3],r[4],nn(r[5]),[nn(q) for q in r[6]],[nn(q) for q in r[7]])
        for r in x[:9]: print('  EA ',*p(r))
        for r in y[:9]: print('  ME ',*p(r))
