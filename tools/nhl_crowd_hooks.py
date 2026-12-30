import re,sys,os,shutil
import sys
W=sys.argv[1]   # the repo folder
f=W+r'\nhl\port\spu\nhl_prog_01EA4600\spu_recomp.c'
b=W+r'\runs\before_404\nhl_prog_01EA4600.spu_recomp.c'
if not os.path.exists(b): shutil.copy2(f,b)
t=open(f,encoding='utf-8',errors='surrogateescape',newline='').read()
nl='\r\n' if '\r\n' in t[:3000] else '\n'
H={0x3190:2,0xAEE8:3,0xAF98:4,0xBF98:1,0x7EB0:5,0x6AA8:6,0x3C50:7,0x38A0:8,0x5B10:9,0x3A60:10}
MK='/* [NHL-CROWD] */'
if MK in t: print('present'); sys.exit()
for a,st in H.items():
    n='void nhl_prog_01EA4600_spu_func_%08X(spu_context* ctx) {'%a
    assert t.count(n)==1,hex(a)
    i=t.index(n); e=t.index('\n',i)+1
    t=t[:e]+'    if (nhl_crowd_stage((void*)ctx, ctx->ls, %d)) SPU_RET(ctx);   %s%s'%(st,MK,nl)+t[e:]
i=t.index('#include "spu_recomp.h"'); e=t.index('\n',i)+1
t=t[:e]+'int nhl_crowd_stage(void* c, uint8_t* ls, unsigned stage);   '+MK+nl+t[e:]
open(f,'w',encoding='utf-8',errors='surrogateescape',newline='').write(t); print('hooked')
