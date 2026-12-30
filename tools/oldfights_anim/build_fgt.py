# NHL 13 old-fight graph -> NHL Legacy anim.cba
from plan import *
import flat,sys,copy
OUT=sys.argv[1]
A,L=load('13'),load('15'); c=L
an=lambda q:{o[1]['__name'][1]:o[1] for o in q.o if o and o[0] in('DctAnimationAsset','VbrAnimationAsset','FrameAnimationAsset')}
aa,al=an(A),an(L); ch=lambda a:a['__base'][1][1]['ChannelToDofAsset']
# channel index -> dof id, learnt from same-named motions with equal channel counts
D={}; conf=0; cmap=collections.defaultdict(C)
for n in aa:
    if n in al and ch(aa[n]) in A.g and ch(al[n]) in L.g:
        p,q=ch(aa[n]),ch(al[n]); x=A.o[A.g[p]][1]['IndexData'][1]; y=L.o[L.g[q]][1]['DofIds'][1]
        if len(x)==len(y) and A.o[A.g[p]][1]['StorageType']==1:
            cmap[p][q]+=1
pairs=[(p,m.most_common(1)[0][0]) for p,m in cmap.items()]
ctx=collections.defaultdict(C)
for p,q in pairs:
    x=A.o[A.g[p]][1]['IndexData'][1]; y=L.o[L.g[q]][1]['DofIds'][1]
    if len(x)>40 and len(x)!=79:
        for i,j in zip(x,y): ctx[i][j]+=1
D={i:m.most_common(1)[0][0] for i,m in ctx.items()}; print('channel->joint ids learnt',len(D),'conflicting',{i:dict(m) for i,m in ctx.items() if len(m)>1})
red={}; newch={}
face=L.find('FC_NHL10_EyeBlink','VbrAnimationAsset')
root=A.o[A.find('Layers Controller_FGT10')[0]][1]['__guid']
_,_,_=0,0,0
# v8: while the fight waits for the home/away flag (about 0.8 s, until the helper can set it), NHL 13's FGT10_Intro node loops the
# fighting stance (SEQ_FGT10_LOOP_MIDDLE) and the held stick swings around. Wait in NHL 13's own pre-fight idle instead.
_N=lambda o:o[1]['__name'][1].rstrip(b'\0').decode('latin1') if isinstance(o[1].get('__name'),tuple) else ''
_wi=[i for i,o in enumerate(A.o) if o and o[0]=='StateFlowNodeControllerAsset' and _N(o)=='FGT10_Intro']; assert len(_wi)==1
_pi=[o[1]['__guid'] for o in A.o if o and o[0]=='ClipControllerAsset' and _N(o)=='FGT10_PREFIGHT_IDLE_A']; assert len(_pi)==1
assert A.nm(A.o[_wi[0]][1]['SubjectController']).endswith('SEQ_FGT10_LOOP_MIDDLE (Looping)\0') or print(A.nm(A.o[_wi[0]][1]['SubjectController']))
A.o[_wi[0]][1]['SubjectController']=_pi[0]; print('waiting pose: FGT10_Intro -> FGT10_PREFIGHT_IDLE_A')
need,dang,_=closure(A,L,[root]); assert not dang
for i in need:
    o=A.o[i]
    if o[0]!='ChannelToDofAsset': continue
    p=o[1]['__guid']; x=o[1]['IndexData'][1]
    want=None
    for q in L.o:
        if q and q[0]=='ChannelToDofAsset' and len(x)>40 and len(x)!=79 and q[1]['DofIds'][1]==[D.get(k) for k in x]: want=q[1]['__guid']
    if want is None and cmap[p] and len(x)==79: want=cmap[p].most_common(1)[0][0]
    if want: red[p]=want
    elif len(x)==0: pass
    else: newch[p]=[D[k] for k in x]
    print('channels',i,len(x),'->',('existing #%d'%L.g[want]) if want else ('new' if p in newch else 'none'))
# two facial FrameAnimations have no channels: use a Legacy facial motion instead
fa=[o[1]['__guid'] for o in (A.o[i] for i in need) if o[0]=='FrameAnimationAsset']
users=[A.o[i][1]['__name'][1] for i in need if any(g in A.x.raw(i) for g in fa)]; print('frame anims used by',users[:6])
sub=next(o[1] for o in L.o if o and o[0]=='VbrAnimationAsset' and b'FC_' in o[1]['__name'][1]); print('stand-in',sub['__name'][1])
for g in fa: red[g]=sub['__guid']
need,dang,_=closure(A,L,[root],red); assert not dang; print('import',len(need),C(A.o[i][0] for i in need).most_common(4))
# ---- convert
warn=C()
def dflt(q,t):
    r=collections.OrderedDict()
    for ty,sz,of,nm,cn in t['f']: r[nm]=('A',[],0) if cn>>16 else ('F',[dz(q,ty)]*cn) if cn>1 else dz(q,ty)
    return r
def dz(q,ty):
    if ty==10: return bytes(4)
    if ty in PR: return 0
    if ty==16: return Z
    if ty==17: return ('S',b'',0)
    if ty==18: return ('D',None)
    return dflt(q,q.tn[ty])
def cv(v,ty,want):
    if ty==16: return red.get(v,v)
    if ty==18: return ('D',cobj(v[1]) if v[1] else None)
    if isinstance(v,dict): return cst(v,A.tn[ty],L.tn[want])
    return v
def cst(v,ta,tb):
    r=dflt(L,tb); fa_={f[3]:f for f in ta['f']}
    for ty,sz,of,nm,cn in tb['f']:
        if nm not in fa_: continue
        f=fa_[nm]; assert f[4]==cn and (A.tn[f[0]]['name']==L.tn[ty]['name'] or f[0] in(2,3,4,5,6,7) and ty in(2,3,4,5,6,7)),(ta['name'],nm)
        x=v[nm]; r[nm]=(x[0],[cv(e,f[0],ty) for e in x[1]])+tuple(x[2:]) if isinstance(x,tuple) and x[0] in'AF' else cv(x,f[0],ty)
    if ta['name']=='ClipControllerAsset': r['Modes']={(3,0):3,(0,0):2}[(v['DeltaTrajectory'],v['Additive'])]
    if ta['name']=='StateFlowNodeControllerAsset': r['NodeType']=1 if v['IsConduit'] else 2 if v['IsTransparent'] else 0
    if ta['name']=='BranchOutPointTag' and v['Buffered']: warn['buffered branch tag']+=1
    if ta['name']=='ChannelToDofAsset': r['DofIds']=('A',newch[v['__guid']],0)
    return r
def cobj(o): return (o[0],cst(o[1],A.names[o[0]],L.names[o[0]]))
new=[cobj(A.o[i]) for i in need]; print('warnings',warn)
M={g:L.o[i] for g,i in L.g.items()}
for o in new: assert o[1]['__guid'] not in M; M[o[1]['__guid']]=o
home=copy.deepcopy(L.o[2004]); assert home[1]['__guid']==A.o[1979][1]['__guid']
home[1]['SubjectController']=root; home[1]['SubjectControllerInitParams']=A.o[1979][1]['SubjectControllerInitParams']; assert home[1]['SubjectControllerInitParams'] in M or not print('init param missing',A.o[1979][1]['SubjectControllerInitParams'].hex())
M[home[1]['__guid']]=home
# ---- Legacy never sends FGT10_IsHome/IsAway. Body: the intro (glove drop) plays on two flags the helper sets (see sw below).
# ---- Trajectory and face still go straight to the fighting stance, so the players stay where Legacy put them.
N=lambda o:o[1]['__name'][1].rstrip(b'\0').decode('latin1')
def one(n,t): r=[o for o in new if o[0]==t and N(o)==n]; assert len(r)==1,(n,len(r)); return r[0][1]
for frm,to in (('FGT10_Trajectory_Default','FGT10_Trajectory_Loop'),('FGT10_FacePoser_IntroIdle','FGT10_FacePoser_DodgeIdle')):
    nd=one(frm,'StateFlowNodeControllerAsset'); tg=one(to,'StateFlowNodeControllerAsset'); ts=nd['Transitions'][1]; assert len(ts)==2
    tr=M[ts[0]][1]; assert tr['From']==nd['__guid']; tr['To']=tg['__guid']; tr['ConditionsRequiredTrue']=('A',[],0)
    nd['Transitions']=('A',[ts[0]],0); nd['TransitionLinks']=('A',[nd['TransitionLinks'][1][0]],0); print('skip intro:',frm,'->',to)
# v8: at the knockout the trajectory layer went on to the KO / winner trajectory clips and the players slid metres apart
# (loser sliding while lying flat). NHL 11 keeps both in place: stay on the in-place loop, the body still plays the fall / winner clips.
nd=one('FGT10_Trajectory_Loop','StateFlowNodeControllerAsset'); ts=nd['Transitions'][1]; tl=nd['TransitionLinks'][1]; assert len(ts)==len(tl),(len(ts),len(tl))
gone={one(n,'StateFlowNodeControllerAsset')['__guid'] for n in ('FGT10_Trajectory_KnockoutChooser','FGT10_End_Winner_Chooser_Trajectory')}
keep=[k for k,t in enumerate(ts) if M[t][1]['To'] not in gone]; assert len(keep)==len(ts)-2,(len(keep),len(ts))
nd['Transitions']=('A',[ts[k] for k in keep],0); nd['TransitionLinks']=('A',[tl[k] for k in keep],0); print('KO / winner trajectory kept in place')
# ---- tug signals the exe has no names for: use ones it has (the old stick tug itself, and unused new-style flags the helper can set)
def sid(n):
    r=[o[1]['__guid'] for o in L.o if o and o[0] in('BoolAsset','SignalAsset') and N(o)==n]; assert len(r)==1,(n,len(r)); return r[0]
P='ToolSignalAsset_FGT10_'; nb={N(o):o[1]['__guid'] for o in new if o[0]=='SignalAsset'}
sw={}
for old,nw in (('Tug_Big',P+'TugFromGamepad'),('Tug_Small','bgs_fighting_push_input_buffer'),('TugReact_Big',P+'TugUppercutReact'),('TugReact_Small',P+'TugUppercut'),('FGT10_IsHome',P+'TugUppercutReact'),('FGT10_IsAway',P+'TugUppercut')):
    k=[g for n,g in nb.items() if n in(P+old,old,'ToolSignalAsset_'+old)]; assert len(k)==1,(old,[n for n in nb if 'ug' in n]); sw[k[0]]=sid(nw)
def rep(v):
    if isinstance(v,bytes): 
        if v in sw: rep.n+=1
        return sw.get(v,v)
    if isinstance(v,tuple): return tuple(rep(x) for x in v)
    if isinstance(v,list): return [rep(x) for x in v]
    if isinstance(v,dict): return type(v)((k,rep(x)) for k,x in v.items())
    return v
rep.n=0; off={sid(P+'TugUppercutReact'):sid('bgs_fighting_pushpull_connected'),sid(P+'TugUppercut'):sid('bgs_fighting_pushpulled_fail')}; ent=0
for i,o in enumerate(new):
    if o[0] in('SignalAsset',): continue
    if o[0]=='SignalChooserEntryAsset':
        for k in('TrueSignals','FalseSignals'):
            v=o[1][k]; w=[off.get(g,g) for g in v[1]]; ent+=w!=v[1]; o[1][k]=(v[0],w)+tuple(v[2:])
    x=(o[0],rep(o[1])); new[i]=x; M[x[1]['__guid']]=x
edit={}
for i,o in enumerate(L.o):
    if o and o[0]=='SignalChooserEntryAsset' and any(g in off for g in o[1]['TrueSignals'][1]):
        x=copy.deepcopy(o); v=x[1]['TrueSignals']; x[1]['TrueSignals']=(v[0],[off.get(g,g) for g in v[1]])+tuple(v[2:]); edit[i]=x; M[x[1]['__guid']]=x
# v6: Legacy pins both hands (joints 86/117 = LeftHand/RightHand, reach 1.0) in the fight arm step; NHL 13 pins nothing. Old clips + pins = stretched arms.
jt=[i for i,o in enumerate(L.o) if o and o[0]=='JointToEffectorFeatureAsset']; assert len(jt)==1
x=copy.deepcopy(L.o[jt[0]]); v=x[1]['EffectorJoints']; assert v[1][3:5]==[86,117],v
x[1]['EffectorJoints']=(v[0],[-1]*len(v[1]))+tuple(v[2:]); edit[jt[0]]=x; M[x[1]['__guid']]=x; print('hand pins removed in #%d'%jt[0])
print('Legacy chooser entries changed',list(edit))
print('tug signals replaced in',rep.n,'places, chooser entries moved',ent)
# the exe never picks an intro number, so always the first entry: make that intro 3 (6.6 s, least skating, as long as the camera move)
for side,pl in (('Home','P1'),('Away','P2')):
    ch=[o for o in new if o[0]=='ChooserControllerAsset' and N(o)=='FGT10_Intro_%s_Chooser'%side]; assert len(ch)==1
    sq=[o[1]['__guid'] for o in new if o[0]=='SequenceContainerAsset' and N(o)=='SEQ_FGT10_INTRO3_'+pl]; assert len(sq)==1
    e=M[ch[0][1]['EntryAssetList'][1][0]][1]; b=e['__base']; assert b[0]=='D'
    bb=b[1][1]; assert 'ControllerAsset' in bb,bb; bb['ControllerAsset']=sq[0]; print('intro',side,'->',N(M[sq[0]]))
# init param + anything else it needs
O=lambda x:M.get(x); ST={o[1]['StartNode'] for o in M.values() if o[0]=='StateFlowControllerAsset'}
big=0
for o in new+[home]:
    if o[0]!='StateFlowNodeControllerAsset': continue
    cc,bb,rr=flat.gen(O,o[1],ST); big=max(big,len(rr)); assert len(rr)<255,(o[1]['__name'],len(rr))
    n=o[1]; n['AllTransitionConditions']=('A',cc,0); n['AllBranchTypes']=('A',bb,0)
    n['FlattenedTransitions']=('A',[collections.OrderedDict(TransitionNode=r['TransitionNode'],Transition=r['Transition'],IsNested=r['IsNested'],FirstChildIndex=r['First'],SiblingIndex=r['Sib'],BranchTypeIndex=r['Branch'],TrueConditionIndices=('A',r['T'],0),FalseConditionIndices=('A',r['F'],0)) for r in rr],0)
print('largest transition table',big)
d=L.x.d; a0=L.x.S[0]; out=bytearray(d[:a0])
for i in range(len(L.x.B)): out+= L.enc(home) if i==2004 else L.enc(edit[i]) if i in edit else L.x.raw(i)
for o in new: out+=L.enc(o)
struct.pack_into('<I',out,8,len(out)); open(OUT,'wb').write(out); print('written',len(out),'from',len(d))
# check: nothing refers to a missing id that Legacy itself doesn't miss
q=[];[guids(o[1],q,o[1]['__guid']) for o in new]; print('missing refs',sum(x not in M for x in q),{x.hex() for x in q if x not in M})
