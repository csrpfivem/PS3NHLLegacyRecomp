"""play_fps.py <err.log>: speed per kind of moment, from [PLAY] (#420), [HZ], [PACE], [SCSUM]"""
import re,sys
t=open(sys.argv[1],errors='replace').read()
PL={int(a):(int(s),int(w.split()[4],16)) for a,s,w in re.findall(r'\[PLAY\] t=(\d+)s state (-?\d+) \|(.*)',t)}
PC={int(a):sum(map(int,b)) for a,*b in re.findall(r'\[PACE\] t=(\d+)s .*?x1 (\d+), x2 (\d+), x3 (\d+), x4 (\d+), x5\+ (\d+)',t)}
H={int(a):(int(p),int(m),int(s)) for a,p,m,s in re.findall(r'\[HZ\] t=(\d+)s pres=(\d+) maxframe=(\d+)ms.*?steps (\d+)',t)}
J={int(a) for a in re.findall(r'\[SCSUM\] t=(\d+)s tid=1 .*?sc107@00C78544',t)}
N={3:'faceoff',5:'cutscene after whistle',10:'intro / transition',0:'menus, lineups'}; G={}
for x in sorted(PL):
    if x not in PC or x not in H or x-1 not in PL: continue
    s,c=PL[x]; k=N.get(s,f'state {s}')
    if s==4: k='LIVE PLAY' if c!=PL[x-1][1] else 'paused (clock stopped)'
    G.setdefault(k,[]).append(x)
for k,v in sorted(G.items()):
    u=sorted(PC[x] for x in v); n=len(v)
    print(f'{k:24} {n:4} s | loop updates/s (not fps) avg {sum(u)/n:5.1f} median {u[n//2]} low {u[0]} | secs >=55: {sum(x>=55 for x in u)} | shown/s {sum(H[x][0] for x in v)/n:5.1f} | steps {sum(H[x][2] for x in v)/n:5.1f} | worst gap {max(H[x][1] for x in v)} ms | job-wait secs {sum(x in J for x in v)}')
