"""#396: the start-up code of every SPU program clears its .bss with a computed jump into the middle of 16 stqd
instructions (Duff's device). Those addresses are no lifted entries, so each program start went to the interpreter
(about 8,000 a second in a match). This puts the stores in place of the jump. Run after nhl_spu_opt.py; safe to repeat.
usage: nhl_spu_bss.py <port>/spu"""
import re,sys,glob,os
n=skip=0
for f in sorted(glob.glob(sys.argv[1]+'/nhl_*/spu_recomp.c')):
    t=open(f,encoding='utf-8',newline='').read()
    m=re.search(r'        _r14 = spu_roti\(_r12, -2\);\r?\n        _r13 = spu_sf\(_r14, _r13\);\r?\n        if \(_r12\._u32\[0\] != 0\) \{ /\*FL\*/ (?:ctx->gpr\[\d+\] = _r\d+; )+(ctx->pc = _r13\._u32\[0\]; g_spu_trampoline_fn = spu_indirect_branch; return; \})\r?\n[^\n]*?ctx->pc = 0x([0-9A-F]+);[^\n]*?SPU_TAILCALL\((nhl_prog_\w+_spu_func_)[0-9A-F]{8}\(ctx\)\)',t)
    if not m:
        if '_r13 = spu_sf(_r14, _r13);' in t and 'nhl_bss_tail' not in t: skip+=1; print('pattern differs:',f)
        continue
    a=int(m[2],16); p=m[3]
    st=[]; e=a   # follow the fall-through chunks until the 16 stores are done
    for _ in range(24):
        b=(re.search(r'\nstatic void %s%08X_chunk\(spu_context\* ctx\) \{(.*?)\n\}'%(p,e),t,re.S) or re.search(r'\nvoid %s%08X\(spu_context\* ctx\) \{(.*?)\n\}'%(p,e),t,re.S))[1]
        st+=re.findall(r'SPU_LS_WR\(ctx, _ls, _r8\._u32\[0\] \+ 0x([0-9A-F]+), _r2\);',b)
        x=re.findall(r'ctx->pc = 0x([0-9A-F]+);[^\n]*SPU_TAILCALL\(%s([0-9A-F]{8})\(ctx\)\)'%p,b)
        assert len(x)==1 and int(x[0][0],16)==int(x[0][1],16),(f,hex(e),x); e=int(x[0][0],16)
        if len(st)>=16: break
    assert [int(x,16) for x in st]==list(range(0xF0,-1,-16)) and 0<e-a-64<=16,(f,st,hex(a),hex(e))
    fn=p+'%08X'%e
    new='if (nhl_bss_tail(ctx, _r14._u32[0], _r13._u32[0], 0x%Xu)) { ctx->pc = 0x%X; if (SPU_DIRECT_TAIL_OK(ctx)) { ctx->steps++; SPU_TAILCALL(%s(ctx)); } g_spu_trampoline_fn = %s; return; } '%(e,e,fn,fn)
    t=t[:m.start(1)]+new+t[m.start(1):]
    open(f,'w',encoding='utf-8',newline='').write(t); n+=1
print('programs changed',n,'left',skip)
