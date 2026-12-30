"""#412: every host spin lock gives the core away when its holder does not run. usage: nhl_e412.py <port dir>"""
import sys, os, shutil
P = sys.argv[1].rstrip('\\/'); R = P + r'\ps3recomp\ps3recomp-master'; B = P + r'\runs\before_412'
os.makedirs(B, exist_ok=True)
H = R + r'\runtime\nhl_spin.h'
open(H, 'w', newline='\n').write("""/* [NHL local patch #412] Waiting for a spin lock whose holder may not be running.
 *
 * A holder keeps these locks for well under a microsecond, so spinning is right while it runs. When the system
 * has more busy threads than cores, the holder can be switched out with the lock held. Waiters that only spin
 * then keep it out: with all cores taken by waiters of a higher priority nothing moves until Windows boosts the
 * starved thread, about 2.5 seconds later. On one core with two threads a match ran 0-10 steps a second.
 * So: spin for about a microsecond, then yield, then sleep. */
#ifndef NHL_SPIN_H
#define NHL_SPIN_H
#if defined(_WIN32)
#include <windows.h>
#include <immintrin.h>
static __inline void nhl_spin_wait(unsigned* n)
{
    const unsigned k = ++*n;
    if (k < 100) _mm_pause();
    else if (k < 116) SwitchToThread();   /* anything ready on this core, whatever its priority */
    else { Sleep(1); *n = 60; }
}
#else
#include <sched.h>
static inline void nhl_spin_wait(unsigned* n) { if (++*n >= 100) { sched_yield(); *n = 60; } }
#endif
#endif
""")
def edit(rel, subs, base=R):
    f = base + '\\' + rel
    t = open(f, encoding='latin-1', newline='').read()
    if 'nhl_spin_wait' in t: print(rel, 'present'); return
    b = os.path.join(B, os.path.basename(f))
    if not os.path.exists(b): shutil.copy2(f, b)
    nl = '\r\n' if '\r\n' in t[:4000] else '\n'
    for a, c in subs:
        a = a.replace('\n', nl); c = c.replace('\n', nl)
        assert t.count(a) >= 1, (rel, a[:70])
        t = t.replace(a, c)
    open(f, 'w', encoding='latin-1', newline='').write(t); print(rel, 'done')
INC = '#include "../nhl_spin.h"   /* #412 */\n'
edit(r'runtime\ppu\ppu_loader.cpp', [
    ('static inline void resv_lock(volatile LONG* L)   { while (_InterlockedExchange(L, 1)) { while (*L) YieldProcessor(); } }',
     'static inline void resv_lock(volatile LONG* L)   { unsigned n = 0; while (_InterlockedExchange(L, 1)) { while (*L) nhl_spin_wait(&n); } }   /* #412 */'),
    ('static inline volatile LONG* resv_slot(uint64_t ea)', INC + 'static inline volatile LONG* resv_slot(uint64_t ea)')])
edit(r'runtime\ppu\ppu_sysprx.cpp', [
    ('static HANDLE lwm_sem(uint32_t addr)\n', INC + 'static HANDLE lwm_sem(uint32_t addr)\n'),
    ('while (_InterlockedExchange(&g_lwm_tab_lock, 1)) YieldProcessor();', '{ unsigned sn = 0; while (_InterlockedExchange(&g_lwm_tab_lock, 1)) nhl_spin_wait(&sn); }'),
    ('    for (unsigned n = 0; !spin_try(ea); n++) {\n        if (n < 64) YieldProcessor();\n        else        Sleep(0);\n',
     '    unsigned sn = 0;\n    for (unsigned n = 0; !spin_try(ea); n++) {\n        nhl_spin_wait(&sn);\n')])
edit(r'runtime\spu\spu_coherency.c', [
    ('#include <windows.h>   /* SwitchToThread */\n', '#include <windows.h>   /* SwitchToThread */\n' + INC),
    ('                _mm_pause();\n                if (++spins >= 4096) { spins = 0; SwitchToThread(); }\n', '                nhl_spin_wait(&spins);\n'),
    ('            _mm_pause();\n            if (++spins >= 4096) { spins = 0; SwitchToThread(); }\n', '            nhl_spin_wait(&spins);\n')])
edit(r'runtime\spu\spu_context.h', [
    ('#define SPU_CH_LOCK(ch)   while (_InterlockedExchange(&(ch)->lock, 1)) _mm_pause()',
     '#define SPU_CH_LOCK(ch)   do { unsigned sn_ = 0; while (_InterlockedExchange(&(ch)->lock, 1)) { if (++sn_ < 100) _mm_pause(); else spu_ch_yield(); } } while (0)   /* #412, nhl_spin.h */\n'
     '#ifdef __cplusplus\nextern "C"\n#endif\nvoid spu_ch_yield(void);')])
edit(r'runtime\spu\spu_workload.c', [
    ('static void ts_lock(void)   { while (InterlockedExchange(&s_ts_lock, 1)) Sleep(0); }',
     INC + 'static void ts_lock(void)   { unsigned n = 0; while (InterlockedExchange(&s_ts_lock, 1)) nhl_spin_wait(&n); }')])
f = R + r'\runtime\spu\spu_coherency.c'; t = open(f, encoding='latin-1', newline='').read()
if 'spu_ch_yield' not in t:
    a = 'void spu_lockline_unlock(void) { _InterlockedExchange(&g_lockline, 0); }'
    assert a in t
    t = t.replace(a, 'void spu_ch_yield(void) { if (!SwitchToThread()) Sleep(1); }   /* #412: SPU_CH_LOCK */' + ('\r\n' if '\r\n' in t[:4000] else '\n') + a, 1)
    open(f, 'w', encoding='latin-1', newline='').write(t)
edit(r'nhl\port\nhl_eal3.c', [
    ('while (__atomic_exchange_n(&s_lock, 1, __ATOMIC_ACQUIRE)) _mm_pause();',
     '{ extern void spu_ch_yield(void); unsigned sn = 0; while (__atomic_exchange_n(&s_lock, 1, __ATOMIC_ACQUIRE)) if (++sn < 100) _mm_pause(); else spu_ch_yield(); }   /* #412: as nhl_spin_wait */')], P)
