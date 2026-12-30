# e407.py <port dir> <leg|n15|n14>   LOCAL_PATCHES #407: runtime side + guest memmove hooks
import sys,re,glob,os,shutil
P,game=sys.argv[1:3]; R=P+r'\ps3recomp\ps3recomp-master\runtime'; B=P+r'\runs\before_407'; os.makedirs(B,exist_ok=True)
def rd(p): return open(p,'rb').read().decode('utf-8','surrogateescape')
def wr(p,t):
    b=B+'\\'+os.path.basename(p)
    if not os.path.exists(b): shutil.copy(p,b)
    open(p,'wb').write(t.encode('utf-8','surrogateescape'))
def rep(t,a,b,n=1):
    crlf='\r\n' in t
    if crlf: a=a.replace('\n','\r\n'); b=b.replace('\n','\r\n')
    if t.count(a)!=n: sys.exit('count %d for: %s'%(t.count(a),a[:90]))
    return t.replace(a,b)
# ---- loader
p=R+r'\ppu\ppu_loader.cpp'; t=rd(p)
if '#407' not in t:
    t=rep(t,'''    uint64_t o = 0, v = 0; memcpy(&o, vm_base + a, n); memcpy(&v, src, n);
''','''    if (n > 8) {   /* #407 block stores */
        for (uint32_t i = 0; i < n; i += 8) jq_store(kind, a + i, (const char*)src + i, n - i < 8 ? n - i : 8);
        return; }
    uint64_t o = 0, v = 0; memcpy(&o, vm_base + a, n); memcpy(&v, src, n);
''')
    a='''/* ---- malloc allocation tracker (PS3_ALLOCTAG)'''
    t=rep(t,a,'''/* [NHL local patch #407] Block stores: one reservation announcement per 128-byte line instead of one per
 * 8 bytes. vm_write_raw: up to 16 bytes inside one line, guest byte order (stvx on a gated page).
 * nhl_guest_memmove: the game's own memmove (called at the head of the lifted one); 0 = let that run. */
extern "C" unsigned char g_vm_ld_gate[], g_vm_st_gate[];
extern "C" void vm_write_raw(uint32_t a, const void* src, uint32_t n)
{
    if (g_ww_hi || a < 0x10000u || vm_oob(a, n) || g_pt_val >= 0) {      /* diagnostics, null page: the exact stores */
        for (uint32_t i = 0; i < n; i += 8) { uint64_t v; memcpy(&v, (const char*)src + i, 8); vm_write64(a + i, __builtin_bswap64(v)); }
        return;
    }
    VM_WRITE_COH(a, src, n);
}
extern "C" int nhl_guest_memmove(uint64_t dst64, uint64_t src64, uint64_t len)
{
    const uint32_t dst = (uint32_t)dst64, src = (uint32_t)src64;
    if (len - 1u >= 0x08000000u || dst < 0x10000u || src < 0x10000u) return 0;
    const uint32_t n = (uint32_t)len, de = dst + n - 1u, se = src + n - 1u;
    if (de < dst || se < src || g_ww_hi) return 0;
    for (uint32_t p = src >> 16; p <= se >> 16; p++) if (g_vm_ld_gate[p]) return 0;
    uint32_t gated = 0;
    for (uint32_t p = dst >> 10; p <= de >> 10; p++) gated |= g_vm_st_gate[p];
    if (!gated) { memmove(vm_base + dst, vm_base + src, n); return 1; }
    if (vm_oob(dst, n) || (dst < src + n && src < dst + n)) return 0;    /* overlapping on a gated page: rare */
    for (uint32_t o = 0; o < n; ) {
        uint32_t c = 128u - ((dst + o) & 127u); if (c > n - o) c = n - o;
        if (g_vm_st_gate[(dst + o) >> 10]) { VM_WRITE_COH(dst + o, vm_base + src + o, c); }
        else memcpy(vm_base + dst + o, vm_base + src + o, c);
        o += c;
    }
    return 1;
}

'''+a)
    # indirect calls
    m=re.search(r'static ppu_fn ppu_lookup\(uint32_t a\)\r?\n\{',t); nl='\r\n' if '\r\n' in t else '\n'
    t=t[:m.start()]+'''/* [NHL local patch #407] ps3_indirect_call's inline cache: guest address and host function (as an
 * offset into the exe) in one 8-byte entry, so a hit is one load. Emptied when a function is registered. */
#define ICC_N 8192u
static uint64_t g_icc[ICC_N]; static int g_icc_on;
extern "C" char __ImageBase;
static inline uint32_t icc_ix(uint32_t a) { return (a >> 2 ^ a >> 15) & (ICC_N - 1u); }
'''.replace('\n',nl)+t[m.start():]
    t=rep(t,'''extern "C" void ps3_indirect_call(ppu_context* ctx)
{
''','''static void ps3_indirect_call_slow(ppu_context* ctx);
extern "C" void ps3_indirect_call(ppu_context* ctx)
{
    const uint32_t a = (uint32_t)ctx->ctr;
    const uint64_t e = __atomic_load_n(&g_icc[icc_ix(a)], __ATOMIC_RELAXED);
    if (__builtin_expect((uint32_t)e == a && a, 1)) {
        int& d = g_dispatch_depth;
        if (__builtin_expect(d <= 4000, 1)) {
            g_active_ctx = ctx;
            d++;
            ((ppu_fn)(&__ImageBase + (uint32_t)(e >> 32)))(ctx);
            while (__builtin_expect(g_trampoline_fn != 0, 0)) { void (*tf)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf(ctx); }
            d--;
            return;
        }
    }
    ps3_indirect_call_slow(ctx);
}
static void icc_init(void)
{
    static const char* const diag[] = { "PPU_CSCHECK", "PS3_ICALL_GATE", "BCTRL_RING", "PS3_BREADCRUMB", "PPU_TOCWATCH", "PS3_CALLTRACE", "SPURS_TRACE",
        "PS3_PRX_CALLTRACE", "PPU_TOCFIX", "PPU_RETWATCH", "FLOW_FORCE_RTCFG", "NHL_NO_ICC" };
    int on = 1;
    for (const char* n : diag) if (getenv(n)) on = 0;
    g_icc_on = on ? 1 : -1;
}
static void ps3_indirect_call_slow(ppu_context* ctx)
{
''')
    t=rep(t,'''    g_icall_target_set = 1;
    ps3_indirect_call(ctx);
''','''    g_icall_target_set = 1;
    ps3_indirect_call_slow(ctx);   /* #407: not through the cache, CTR is another address */
''')
    t=rep(t,'static PPU_THREAD_LOCAL int      g_icall_target_set;\n','static PPU_THREAD_LOCAL int      g_icall_target_set;\nstatic void ps3_indirect_call_slow(ppu_context* ctx);\n')
    t=rep(t,'''        int& s_depth = g_dispatch_depth;
        if (s_depth > 4000) {''','''        int& s_depth = g_dispatch_depth;
        if (!g_icc_on) icc_init();
        if (g_icc_on > 0) {   /* #407 */
            const uint64_t rva = (uint64_t)((char*)fn - &__ImageBase);
            if (addr && rva < 0x100000000ull) __atomic_store_n(&g_icc[icc_ix(addr)], rva << 32 | addr, __ATOMIC_RELAXED);
        }
        if (s_depth > 4000) {''')
    m=re.search(r'g_fn_count\+\+|\+\+g_fn_count',t)
    if not m: sys.exit('register not found')
    print('register line:',t[t.rfind('\n',0,m.start())+1:t.index('\n',m.end())].strip())
    ls=t.rfind('\n',0,m.start())+1
    t=t[:ls]+'    if (*g_icc_live) memset(g_icc_p, 0, 8192 * 8);   /* #407 */'+nl+t[ls:]
    # g_icc is defined further down: reach it through a pointer declared before the register function
    k=t.index('static ppu_fn   g_fn[PPU_HASH_SIZE];'); t=t[:k]+'extern uint64_t* const g_icc_p; extern int* const g_icc_live;'+nl+t[k:]
    t=t.replace('static uint64_t g_icc[ICC_N]; static int g_icc_on;','static uint64_t g_icc[ICC_N]; static int g_icc_on; uint64_t* const g_icc_p = g_icc; int* const g_icc_live = &g_icc_on;')
    wr(p,t)
# ---- channels
p=R+r'\spu\spu_channels.c'; t=rd(p)
if '#407' not in t:
    t=rep(t,'static uint64_t spu_host_ns(void)\n{\n#ifdef _WIN32\n','''#ifdef _WIN32
static uint64_t spu_qpc_ns(void);
/* [NHL local patch #407] The decrementer is read hundreds of thousands of times a second, and every read was a
 * QueryPerformanceCounter with three divisions. With an invariant TSC, measure its rate against QPC once
 * (over the first second) and use it from then on, continuing from the QPC value at that moment. */
static struct { volatile long state; uint64_t t0, n0, base_t, base_n, mul; } s_tsc;   /* state: 0 new, 1 measuring, 2 busy, 3 ready, -1 no */
static uint64_t spu_tsc_setup(void)
{
    const uint64_t n = spu_qpc_ns(), t = __rdtsc();
    const long st = s_tsc.state;
    if (st == 0 && _InterlockedCompareExchange(&s_tsc.state, 2, 0) == 0) {
        int r[4]; __cpuid(r, 0x80000000); int ok = 0;
        if ((unsigned)r[0] >= 0x80000007u) { __cpuid(r, 0x80000007); ok = (r[3] >> 8) & 1; }
        if (getenv("NHL_NO_TSC")) ok = 0;
        s_tsc.t0 = t; s_tsc.n0 = n;
        _InterlockedExchange(&s_tsc.state, ok ? 1 : -1);
    } else if (st == 1 && n - s_tsc.n0 >= 1000000000ull && _InterlockedCompareExchange(&s_tsc.state, 2, 1) == 1) {
        const double r = (double)(n - s_tsc.n0) / (double)(t - s_tsc.t0);          /* ns per tick */
        if (r > 0.05 && r < 5.0) {
            s_tsc.mul = (uint64_t)(r * 4294967296.0 * 16.0 + 0.5);                 /* 28.36 fixed point */
            s_tsc.base_t = t; s_tsc.base_n = n;
            _InterlockedExchange(&s_tsc.state, 3);
            fprintf(stderr, "[SPU] decrementer from the TSC, %.1f MHz\\n", 1000.0 / r);
        } else _InterlockedExchange(&s_tsc.state, -1);
    }
    return n;
}
static uint64_t spu_host_ns(void)
{
    if (__builtin_expect(s_tsc.state == 3, 1)) {
        const int64_t d = (int64_t)(__rdtsc() - s_tsc.base_t);
        if (__builtin_expect(d >= 0, 1)) return s_tsc.base_n + (uint64_t)(((unsigned __int128)(uint64_t)d * s_tsc.mul) >> 36);
        return s_tsc.base_n;
    }
    return s_tsc.state < 0 ? spu_qpc_ns() : spu_tsc_setup();
}
static uint64_t spu_qpc_ns(void)
#else
static uint64_t spu_host_ns(void)
#endif
{
#ifdef _WIN32
''')
    # code page map: whole words instead of bit by bit
    t=rep(t,'            for (uint32_t p = b >> 10; p <= (e >> 10); p++) t_rmap[p >> 6] |= 1ull << (p & 63);\n','''            {   /* #407: whole words instead of a page at a time */
                const uint32_t q0 = b >> 10, q1 = e >> 10;
                for (uint32_t w = q0 >> 6; w <= q1 >> 6; w++) {
                    uint64_t m = ~0ull;
                    if (w == q0 >> 6) m &= ~0ull << (q0 & 63);
                    if (w == q1 >> 6) m &= ~0ull >> (63 - (q1 & 63));
                    t_rmap[w] |= m; } }
''')
    wr(p,t)
# ---- guest memmove hooks
F={'leg':('016C88D8','016C8E9C'),'n15':('016F8078','016F863C'),'n14':('01716378','0171693C')}[game]
n=0
for p in glob.glob(P+r'\nhl\port\recompiled\ppu_recomp_*.cpp'):
    b=open(p,'rb').read()
    if not any(b'void func_'+f.encode() in b for f in F): continue
    t=b.decode('utf-8','surrogateescape'); o=t
    for f in F:
        for m in reversed(list(re.finditer(r'^void func_%s(_t32)?\(ppu_context\* ctx\) \{\r?\n'%f,t,re.M))):
            if '/* #407 */' in t[m.end():m.end()+200]: n+=1; continue
            t=t[:m.end()]+'        if (nhl_guest_memmove(ctx->gpr[3], ctx->gpr[4], %s)) %s /* #407 */\n'%(('ctx->gpr[5]','{ ctx->gpr[3] = (uint32_t)ctx->gpr[3]; return; }') if f==F[0] else ('(uint32_t)ctx->gpr[5]','return;'))+t[m.end():]; n+=1
    if t!=o:
        if 'int nhl_guest_memmove(' not in t:
            k=re.search(r'^void func_',t,re.M).start(); t=t[:k]+'extern "C" int nhl_guest_memmove(uint64_t, uint64_t, uint64_t);   /* #407 */\n'+t[k:]
        open(p,'wb').write(t.encode('utf-8','surrogateescape'))
print('memmove hooks',n)

