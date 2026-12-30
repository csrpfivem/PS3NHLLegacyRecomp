/* [NHL local patch #412] Waiting for a spin lock whose holder may not be running.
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
