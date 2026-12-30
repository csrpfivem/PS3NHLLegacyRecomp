"""#415: guest atomics (lwarx/ldarx + stwcx./stdcx.) by a counter per 16-byte block instead of a scan of every thread.

Every successful store-conditional walked the contexts of all guest threads (~60, each on a cache line its owner
writes all the time) to cancel reservations on that word. Now the load notes the block's counter in
ctx->reserve_valid (unused until now) and the store takes the block's lock with a compare-exchange on that same
counter: it fails if any store-conditional has landed in between, which is the ABA protection the scan gave.
Failing for a neighbour in the block is allowed (a real reservation covers 128 bytes).
usage: nhl_e415.py <port dir>   (then nhl_ppu_opt.py)"""
import sys, os, re, shutil, glob
P = sys.argv[1].rstrip('\\/'); B = P + r'\runs\before_415'; os.makedirs(B + r'\recompiled', exist_ok=True)
def rd(f): return open(f, encoding='latin-1', newline='').read()
def wr(f, t): open(f, 'w', encoding='latin-1', newline='').write(t)

# ---- lifted code
LD = re.compile(r'(ctx->gpr\[\d+\] = vm_read(?:32|64)\(ea\); ctx->reserve_addr = \(uint32_t\)ea;)')
n = [0, 0]
for f in sorted(glob.glob(P + r'\nhl\port\recompiled\*.cpp')) + sorted(glob.glob(P + r'\nhl\port\nhl_t32*.cpp')):
    t = rd(f)
    if 'ppu_resv_gen(ea)' in t: continue
    u, a = LD.subn(r'ctx->reserve_valid = ppu_resv_gen(ea); \1', t)
    u, b = re.subn(r'ppu_(stwcx32|stdcx64)\(ea, ', r'ppu_\1(ea, ctx->reserve_valid, ', u)
    if a or b:
        shutil.copy2(f, B + (r'\recompiled' if 'recompiled' in f else '')); wr(f, u); n[0] += a; n[1] += b
        assert u.count('reserve_value = ') == u.count('ppu_resv_gen(ea)'), f
print('loads %d, stores %d' % tuple(n))

# ---- its header
f = P + r'\nhl\port\recompiled\ppu_recomp.h'; t = rd(f)
if 'ppu_resv_gen' not in t:
    shutil.copy2(f, B); nl = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
    t, a = re.subn(r'int +ppu_stwcx32\(uint64_t addr, ', 'int      ppu_stwcx32(uint64_t addr, int gen, ', t)
    t, b = re.subn(r'int +ppu_stdcx64\(uint64_t addr, ', 'int      ppu_stdcx64(uint64_t addr, int gen, ', t); assert a == b == 1
    i = t.index('ppu_stdcx64(uint64_t addr'); i = t.index('\n', i) + 1
    t = t[:i] + '''/* [NHL local patch #415] counter of ea's 16-byte block, bit 0 = a store-conditional is in progress; read before the value */
extern volatile long g_resv_gen[1024];
static inline int ppu_resv_gen(uint64_t ea) { return (int)(g_resv_gen[((uint32_t)ea >> 4) & 1023] & ~1L); }
''' + t[i:]
    wr(f, t.replace('\n', nl))

# ---- runtime
f = P + r'\ps3recomp\ps3recomp-master\runtime\ppu\ppu_loader.cpp'; t = rd(f)
if 'g_resv_gen' in t: print('runtime: present'); sys.exit()
shutil.copy2(f, B); nl = '\r\n' if '\r\n' in t else '\n'; t = t.replace('\r\n', '\n')
def cut(a, b, new):
    global t
    assert t.count(a) == 1, (t.count(a), a); i = t.index(a); j = t.index(b, i); t = t[:i] + new + t[j:]
def sub(a, b):
    global t
    assert t.count(a) == 1, (t.count(a), a); t = t.replace(a, b)
sub('static volatile LONG g_resv_locks[PPU_RESV_LOCKS];', '''/* [NHL local patch #415] counter << 1 | locked, instead of a plain lock: a lwarx notes it, a stwcx. locks the slot only
 * if it still reads the same. That is the reservation; nobody's context is searched or written any more. */
extern "C" { __declspec(align(64)) volatile long g_resv_gen[PPU_RESV_LOCKS]; }''')
cut('extern "C" void ppu_resv_break_store(uint64_t ea)\n{', '#include "../nhl_spin.h"', 'extern "C" void ppu_resv_break_store(uint64_t ea);\n')
cut('static inline volatile LONG* resv_slot(', '/* RESV_DIAG:', '''static inline volatile long* resv_slot(uint64_t ea) { return &g_resv_gen[((uint32_t)ea >> 4) & (PPU_RESV_LOCKS - 1)]; }
/* 1 = the slot is ours and nothing has committed since `gen` was read */
static inline int resv_take(volatile long* L, long gen)
{
    unsigned n = 0;
    for (;;) {
        const long c = _InterlockedCompareExchange(L, gen | 1, gen);
        if (__builtin_expect(c == gen, 1)) return 1;
        if ((c & ~1L) != gen) return 0;
        nhl_spin_wait(&n);   /* the same counter, locked: that store may still fail */
    }
}
static inline void resv_leave(volatile long* L, long gen, int committed)
{
    _ReadWriteBarrier();
    *L = committed ? (long)((unsigned long)gen + 2u) : gen;
}
extern "C" void ppu_resv_break_store(uint64_t ea)
{
    volatile long* L = resv_slot(ea);
    for (;;) { const long g = *L & ~1L; if (resv_take(L, g)) { resv_leave(L, g, 1); return; } }
}
''')
cut('static void resv_check_reg(ppu_context* self)', '/* stwcx./stdcx. store-conditional', '')
sub('static inline int resv_diag() { static int v = -1; if (v < 0) v = getenv("RESV_DIAG") ? 1 : 0; return v; }\n', '')
i = t.index('/* RESV_DIAG:'); j = t.index('*/', i) + 3; t = t[:i] + t[j:]
sub('extern "C" int ppu_stwcx32(uint64_t ea, uint32_t expected, uint32_t val)', '''static int cas_diag_init(void)
{
    static const char* const e[] = { "SPU_PUTLLC_WHY", "PPU_CASWATCH", "PPU_CAS_FAIL" };
    for (const char* n : e) if (getenv(n)) return 1;
    return 0;
}
static const int s_cas_diag = cas_diag_init();   /* one test for the probes below */
extern "C" int ppu_stwcx32(uint64_t ea, int gen, uint32_t expected, uint32_t val)''')
sub('extern "C" int ppu_stdcx64(uint64_t ea, uint64_t expected, uint64_t val)', 'extern "C" int ppu_stdcx64(uint64_t ea, int gen, uint64_t expected, uint64_t val)')
i = t.index('extern "C" int ppu_stwcx32('); j = t.index('extern "C" int ppu_stdcx64('); k = t.index('\n}\n', j)
b = t[i:k]
b, c1 = re.subn(r'    if \(resv_diag\(\) && self\) resv_check_reg\(self\);\n', '', b)
b, c2 = re.subn(r'    volatile LONG\* L = resv_slot\(ea\);([^\n]*)\n    resv_lock\(L\);\n    if \(self && self->reserve_addr != \(uint32_t\)ea\) \{ resv_unlock\(L\); return 0; \}[^\n]*\n',
                r'    volatile long* L = resv_slot(ea);\1\n    if (!resv_take(L, gen)) return 0;   /* reservation lost */\n', b)
b, c3 = re.subn(r'    if \(ok\) [^\n]*ppu_resv_break\(ea\);[^\n]*\n    resv_unlock\(L\);\n', '    resv_leave(L, gen, ok);\n', b)
b, c4 = re.subn(r'    ppu_context\* self = g_active_ctx;\n', '', b)
b = b.replace('    if (coh) { static int s_w = -1;', '    if (coh && s_cas_diag) { static int s_w = -1;', 1)
b = b.replace('    { static int64_t s_cw = -2;', '    if (__builtin_expect(s_cas_diag, 0)) { static int64_t s_cw = -2; ppu_context* self = g_active_ctx;', 1)
b = b.replace('    { static int s_cf = -1;', '    if (__builtin_expect(s_cas_diag, 0)) { static int s_cf = -1;', 1)
print('edits', c1, c2, c3, c4, b.count('s_cas_diag')); assert (c1, c2, c3, c4) == (2, 2, 2, 2) and b.count('s_cas_diag') == 3
t = t[:i] + b + t[k:]
t = t.replace('extern "C" void ppu_resv_break(uint64_t ea);', 'extern "C" void ppu_resv_break_store(uint64_t ea);').replace('ppu_resv_break(ea);   /* a real writer', 'ppu_resv_break_store(ea);   /* a real writer')
for w in ('resv_lock(', 'resv_unlock(', 'resv_check_reg(', 'ppu_resv_break(', 'resv_diag('): print(w, t.count(w))
wr(f, t.replace('\n', nl)); print('done')
