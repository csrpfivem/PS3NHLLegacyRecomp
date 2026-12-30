# nhl_ppu_vmx_test.py <original recompiled dir> <out dir>     LOCAL_PATCHES #407
# Takes real vector statements from the lifter's output, writes ref.cpp (as lifted, ppu_vmx.h) and new.cpp (through
# nhl_ppu_vmx.py + ppu_vmx_fast.h) and a driver that compares registers, CR, VSCR and memory on random inputs.
import sys, re, glob, os, collections, shutil, subprocess
src, out = sys.argv[1:3]; here = os.path.dirname(os.path.abspath(__file__))
os.makedirs(out, exist_ok=True)
per = collections.defaultdict(dict)
for f in sorted(glob.glob(os.path.join(src, 'ppu_recomp_*.cpp')))[::3]:
    for l in open(f, encoding='utf-8', errors='replace'):
        s = l.strip()
        if ('vr[' not in s and 'memset(vm_base' not in s) or not s.endswith((';', '}')) or 'goto' in s or 'return' in s or 'inline' in s: continue
        if s.count('{') != s.count('}') or 'func_' in s or 'loc_' in s or '_cs_' in s: continue
        regs = []
        def sub(m):
            if m[1] not in regs: regs.append(m[1])
            return 'vr[%d]' % regs.index(m[1])
        k = re.sub(r'vr\[(\d+)\]', sub, s)                      # aliasing pattern kept
        k = re.sub(r'gpr\[\d+\]', 'gpr', k)
        b = re.sub(r'\d+', '#', k)
        d = per[b]
        if k not in d and len(d) < 40: d[k] = s
st = [s for d in per.values() for s in d.values()]
print(len(st), 'statements of', len(per), 'kinds')
hdr = open(glob.glob(os.path.join(src, 'ppu_recomp_0*.cpp'))[0], encoding='utf-8', errors='replace').read()
i = hdr.index('#include "ppu_vmx.h"'); hdr = hdr[:hdr.index('\n', i) + 1]
for w in ('ref', 'new'):
    d = os.path.join(out, w); os.makedirs(d, exist_ok=True)
    shutil.copy(os.path.join(src, 'ppu_recomp.h'), d)
    with open(os.path.join(d, 'ppu_recomp_000.cpp'), 'w', encoding='utf-8') as o:
        o.write(hdr + '\n')
        for n, s in enumerate(st): o.write('static void f%d(ppu_context* ctx) {\n        %s\n}\n' % (n, s))
        o.write('extern void (*const tab_%s[])(ppu_context*) = {%s};\n' % (w, ','.join('f%d' % n for n in range(len(st)))))
subprocess.check_call([sys.executable, os.path.join(here, 'nhl_ppu_vmx.py'), os.path.join(out, 'new')])
with open(os.path.join(out, 'names.inc'), 'w', encoding='utf-8') as o:
    for s in st: o.write('"%s",\n' % s.replace('\\', '\\\\').replace('"', '\\"'))
open(os.path.join(out, 'main.cpp'), 'w').write(r'''
#include "ref/ppu_recomp.h"
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#undef vm_write8
#undef vm_write16
#undef vm_write32
#undef vm_write64
#undef vm_read8
#undef vm_read16
#undef vm_read32
#undef vm_read64
extern void (*const tab_ref[])(ppu_context*); extern void (*const tab_new[])(ppu_context*);
static const char* names[] = {
#include "names.inc"
};
extern "C" { uint8_t* vm_base; int vm_inline_ok = 1; uint32_t ppu_vm_size = 0xF0000000u, ppu_hle_inject_base = 0; uint32_t g_ww_lo, g_ww_hi;
unsigned char g_vm_ld_gate[0x10000], g_vm_st_gate[0x400000]; long g_slow;
void ppu_ww_note_st16(uint32_t, const void*) {}
uint8_t vm_read8(uint64_t a) { return vm_base[(uint32_t)a]; }
uint16_t vm_read16(uint64_t a) { uint16_t v; memcpy(&v, vm_base + (uint32_t)a, 2); return __builtin_bswap16(v); }
uint32_t vm_read32(uint64_t a) { uint32_t v; memcpy(&v, vm_base + (uint32_t)a, 4); return __builtin_bswap32(v); }
uint64_t vm_read64(uint64_t a) { uint64_t v; memcpy(&v, vm_base + (uint32_t)a, 8); return __builtin_bswap64(v); }
void vm_write8(uint64_t a, uint8_t v) { ++g_slow; vm_base[(uint32_t)a] = v; }
void vm_write16(uint64_t a, uint16_t v) { ++g_slow; v = __builtin_bswap16(v); memcpy(vm_base + (uint32_t)a, &v, 2); }
void vm_write32(uint64_t a, uint32_t v) { ++g_slow; v = __builtin_bswap32(v); memcpy(vm_base + (uint32_t)a, &v, 4); }
void vm_write64(uint64_t a, uint64_t v) { ++g_slow; v = __builtin_bswap64(v); memcpy(vm_base + (uint32_t)a, &v, 8); }
}
static uint64_t S = 88172645463325252ull; static uint64_t rnd() { S ^= S << 13; S ^= S >> 7; S ^= S << 17; return S; }
static uint32_t word(int mode) {
    static const uint32_t sp[] = { 0, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00000u, 0x7F800001u, 0xFF923456u, 1u, 0x80000001u,
        0x007FFFFFu, 0x00800000u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x4F000000u, 0xCF000000u, 0x4EFFFFFFu, 0x4F7FFFFFu, 0x4F800000u, 0xCF000001u, 0x7FFFFFFFu, 0xFFFFFFFFu, 0x01010101u, 0x1F1F1F1Fu, 0x80008000u, 0x7FFF7FFFu };
    uint32_t r = (uint32_t)rnd();
    if (mode == 0) return r;
    if (mode == 1) return sp[r % (sizeof sp / 4)];
    if (mode == 2) return (r & 0x807FFFFFu) | ((100 + (uint32_t)(rnd() % 56)) << 23);      /* ordinary floats */
    return (rnd() & 1) ? sp[r % (sizeof sp / 4)] : (r & 0x80FFFFFFu) | 0x3F000000u; }
int main() {
    vm_base = (uint8_t*)VirtualAlloc(0, 0x100000000ull, MEM_RESERVE, PAGE_READWRITE);
    const uint32_t LO = 0x100000, N = 0x20000; VirtualAlloc(vm_base + LO, N, MEM_COMMIT, PAGE_READWRITE);
    static uint8_t init[0x20000], mref[0x20000]; const int cnt = sizeof names / sizeof *names; int bad = 0;
    for (int n = 0; n < cnt; n++) {
        const int mem = strstr(names[n], "gpr") != 0; int fail = 0; const int rounds = mem ? 400 : 6000;
        for (int k = 0; k < rounds && !fail; k++) {
            alignas(16) ppu_context a, b, z; memset(&z, 0, sizeof z);
            int mode = k & 3; for (int i = 0; i < 32; i++) for (int j = 0; j < 4; j++) z.vr[i].w[j] = __builtin_bswap32(word(mode));
            if (k % 7 == 3) { uint8_t c = (uint8_t)rnd(); for (int i = 0; i < 32; i += 2) memset(&z.vr[i], c, 16); }
            z.cr = (uint32_t)rnd(); z.vscr = (uint32_t)(rnd() & 1);
            uint32_t two = strstr(names[n], "] + ctx->gpr[") != 0;
            for (int i = 0; i < 32; i++) z.gpr[i] = two ? (LO + N / 2) / 2 + rnd() % 0x4000 : LO + 0x4000 + rnd() % 0x8000;
            if (mem) { for (uint32_t i = 0; i < N; i += 8) { uint64_t q = rnd(); memcpy(init + i, &q, 8); } memcpy(vm_base + LO, init, N); memset(g_vm_st_gate, k & 1, sizeof g_vm_st_gate / 16); }
            a = z; b = z; tab_ref[n](&a);
            if (mem) { memcpy(mref, vm_base + LO, N); memcpy(vm_base + LO, init, N); }
            tab_new[n](&b);
            if (memcmp(&a, &b, sizeof a) || (mem && memcmp(mref, vm_base + LO, N))) { fail = 1; bad++;
                printf("DIFFERS mode %d round %d: %s\n", mode, k, names[n]);
                for (int i = 0; i < 32; i++) if (memcmp(&a.vr[i], &b.vr[i], 16)) printf("  vr%d ref %08x %08x %08x %08x new %08x %08x %08x %08x\n", i,
                    __builtin_bswap32(a.vr[i].w[0]), __builtin_bswap32(a.vr[i].w[1]), __builtin_bswap32(a.vr[i].w[2]), __builtin_bswap32(a.vr[i].w[3]),
                    __builtin_bswap32(b.vr[i].w[0]), __builtin_bswap32(b.vr[i].w[1]), __builtin_bswap32(b.vr[i].w[2]), __builtin_bswap32(b.vr[i].w[3])); }
        } }
    printf("%d statements, %d differ, %ld gated stores\n", cnt, bad, g_slow); return bad != 0; }
''')
