# nhl_ppu_vmx.py <recompiled dir> [more .cpp files...]      LOCAL_PATCHES #407
#
# Turns the vector statements the lifter writes out as C (splats, shifts, merges, logic ...) into the one-line helpers
# of runtime/ppu/ppu_vmx_fast.h, includes that header, and makes the raw guest stores (stvx, stvewx, stvlx, dcbz ...)
# follow the SPU reservation rules like every other store. Safe to run twice. Run it AFTER every script that looks for
# the lifter's own text (nhl_hooks.py, nhl_ppu_flags.py, nhl_t32_lift.py ...).
import sys, re, glob, os, collections
from multiprocessing import Pool

V = r'&ctx->vr\[(\d+)\]'
def lit(s):  # literal text -> regex, blanks optional, vr[N] captured
    s = re.escape(s).replace(r'\ ', r' ?')
    return s
def vr(n): return '&ctx->vr[%s]' % n

R = []
def add(name, rx, fn): R.append((name, re.compile(rx), fn))
def P(s):
    """pattern text: vr# captures a register, n# captures a number, ~ optional blank; the rest is literal"""
    out = ''; i = 0
    while i < len(s):
        if s.startswith('VR', i): out += V; i += 2
        elif s.startswith('NUM', i): out += r'(-?\d+)'; i += 3
        elif s[i] == ' ': out += r' ?'; i += 1
        elif s[i] == '=' : out += r' ?= ?'; i += 1
        else: out += re.escape(s[i]); i += 1
    return out
def two(op):   # d = a op b
    return lambda m: 'pv_%s(%s, %s, %s);' % (op, vr(m[1]), vr(m[2]), vr(m[3]))

add('vspltw', P('{ uint32_t* d=(uint32_t*)VR; uint32_t val=((uint32_t*)VR)[NUM]; d[0]=d[1]=d[2]=d[3]=val; }'),
    lambda m: 'pv_vspltw(%s, %s, %s);' % (vr(m[1]), vr(m[2]), m[3]))
add('vsldoi', P('{ uint8_t tmp[32]; memcpy(tmp, VR, 16); memcpy(tmp+16, VR, 16); memcpy(VR, tmp + NUM, 16); }'),
    lambda m: 'pv_vsldoi(%s, %s, %s, %s);' % (vr(m[3]), vr(m[1]), vr(m[2]), m[4]))
add('vspltisw', P('{ uint32_t v[4]; for(int i=0;i<4;i++) v[i]=(uint32_t)(int32_t)NUM; ppu_vstu4(VR,v); }').replace(r'\ \?', ''),
    lambda m: 'pv_vspltisw(%s, %s);' % (vr(m[2]), m[1]))
add('vsel', P('{ uint64_t* d=(uint64_t*)VR; uint64_t* a=(uint64_t*)VR; uint64_t* b=(uint64_t*)VR; uint64_t* c=(uint64_t*)VR; d[0]=(a[0]&~c[0])|(b[0]&c[0]); d[1]=(a[1]&~c[1])|(b[1]&c[1]); }'),
    lambda m: 'pv_vsel(%s, %s, %s, %s);' % (vr(m[1]), vr(m[2]), vr(m[3]), vr(m[4])))
H64 = '{ uint64_t* d=(uint64_t*)VR; uint64_t* a=(uint64_t*)VR; uint64_t* b=(uint64_t*)VR; '
add('vxor', P(H64 + 'd[0]=a[0] ^ b[0]; d[1]=a[1] ^ b[1]; }'), two('vxor'))
add('vor',  P(H64 + 'd[0]=a[0] | b[0]; d[1]=a[1] | b[1]; }'), two('vor'))
add('vandc', P(H64 + 'd[0]=a[0]&~b[0]; d[1]=a[1]&~b[1]; }'), two('vandc'))
add('vand', P(H64 + 'for(int i=0;i<2;i++) d[i]=a[i]&b[i]; }'), two('vand'))
add('vnor', P(H64 + 'd[0]=~(a[0]|b[0]); d[1]=~(a[1]|b[1]); }'), two('vnor'))
H32 = '{ uint32_t* d=(uint32_t*)VR; uint32_t* a=(uint32_t*)VR; uint32_t* b=(uint32_t*)VR; uint32_t t[4]; '
add('vmrghw', P(H32 + 't[0]=a[0]; t[1]=b[0]; t[2]=a[1]; t[3]=b[1]; memcpy(d, t, 16); }'), two('vmrghw'))
add('vmrglw', P(H32 + 't[0]=a[2]; t[1]=b[2]; t[2]=a[3]; t[3]=b[3]; memcpy(d, t, 16); }'), two('vmrglw'))
H16 = '{ uint16_t* d=(uint16_t*)VR; uint16_t* a=(uint16_t*)VR; uint16_t* b=(uint16_t*)VR; uint16_t t[8]; '
add('vmrghh', P(H16 + 't[0]=a[0]; t[1]=b[0]; t[2]=a[1]; t[3]=b[1]; t[4]=a[2]; t[5]=b[2]; t[6]=a[3]; t[7]=b[3]; memcpy(d, t, 16); }'), two('vmrghh'))
add('vmrglh', P(H16 + 't[0]=a[4]; t[1]=b[4]; t[2]=a[5]; t[3]=b[5]; t[4]=a[6]; t[5]=b[6]; t[6]=a[7]; t[7]=b[7]; memcpy(d, t, 16); }'), two('vmrglh'))
add('vspltb', P('{ uint8_t* d=(uint8_t*)VR; uint8_t* b=(uint8_t*)VR; uint8_t v=b[NUM]; for(int i=0;i<16;i++) d[i]=v; }'),
    lambda m: 'pv_vspltb(%s, %s, %s);' % (vr(m[1]), vr(m[2]), m[3]))
add('vsplth', P('{ uint16_t* d=(uint16_t*)VR; uint16_t* b=(uint16_t*)VR; uint16_t v=b[NUM]; for(int i=0;i<8;i++) d[i]=v; }'),
    lambda m: 'pv_vsplth(%s, %s, %s);' % (vr(m[1]), vr(m[2]), m[3]))
for w, n, t in ((1, 16, 'uint8_t'), (2, 8, 'uint16_t')):
    for op, nm in (('+', 'vadd'), ('-', 'vsub')):
        add(nm + ('ubm' if w == 1 else 'uhm'),
            P('{ const uint8_t* a=(const uint8_t*)VR; const uint8_t* b=(const uint8_t*)VR; uint8_t d[16]; for(int i=0;i<%d;i++){ %s x=0,y=0; for(int k=0;k<%d;k++){ x=(%s)((x<<8)|a[i*%d+k]); y=(%s)((y<<8)|b[i*%d+k]); } %s r=(%s)(x%sy); for(int k=0;k<%d;k++) d[i*%d+k]=(uint8_t)(r>>(8*(%d-1-k))); } memcpy(VR, d, 16); }'
              % (n, t, w, t, w, t, w, t, t, op, w, w, w)),
            (lambda q: lambda m: 'pv_%s(%s, %s, %s);' % (q, vr(m[3]), vr(m[1]), vr(m[2])))(nm + ('ubm' if w == 1 else 'uhm')))
add('vmaxub', P('{ uint8_t* d=(uint8_t*)VR; uint8_t* a=(uint8_t*)VR; uint8_t* b=(uint8_t*)VR; for(int i=0;i<16;i++) d[i]=a[i]>b[i]?a[i]:b[i]; }'), two('vmaxub'))
add('vminub', P('{ uint8_t* d=(uint8_t*)VR; uint8_t* a=(uint8_t*)VR; uint8_t* b=(uint8_t*)VR; for(int i=0;i<16;i++) d[i]=a[i]<b[i]?a[i]:b[i]; }'), two('vminub'))
add('lvsl', r'\{ uint8_t b = \(uint8_t\)\((.+?) & 0xF\); for \(int i = 0; i < 16; i\+\+\) \(\(uint8_t\*\)' + V + r'\)\[i\] = b \+ i; \}',
    lambda m: 'pv_lvsl(%s, (uint32_t)(%s & 0xF));' % (vr(m[2]), m[1]))
# partial vector stores and dcbz: byte / line stores that skipped the SPU reservation rules
add('stvrx', re.escape('uint8_t* m = vm_base + (uint32_t)(ea & ~0xFULL); const uint8_t* s = (const uint8_t*)') + V +
    re.escape('; for (uint32_t i = 16u - sh; i < 16u; i++) m[i - (16u - sh)] = s[i]; }'),
    lambda m: 'const uint8_t* s = (const uint8_t*)%s; for (uint32_t i = 16u - sh; i < 16u; i++) vm_write8((uint32_t)(ea & ~0xFULL) + i - (16u - sh), s[i]); }' % vr(m[1]))
add('stvlx', re.escape('uint8_t* m = vm_base + (uint32_t)(ea & ~0xFULL); const uint8_t* s = (const uint8_t*)') + V +
    re.escape('; for (uint32_t i = 0; i < 16u - sh; i++) m[sh + i] = s[i]; }'),
    lambda m: 'const uint8_t* s = (const uint8_t*)%s; for (uint32_t i = 0; i < 16u - sh; i++) vm_write8((uint32_t)(ea & ~0xFULL) + sh + i, s[i]); }' % vr(m[1]))
add('dcbz', re.escape('memset(vm_base + (uint32_t)ea, 0, 128);'), lambda m: 'vm_dcbz((uint32_t)ea);')

def one(p):
    t = open(p, 'rb').read().decode('utf-8', 'surrogateescape'); c = collections.Counter()
    out = []
    for l in t.split('\n'):
        if 'vr[' in l or 'memset(vm_base' in l:
            for name, rx, fn in R:
                l, k = rx.subn(fn, l)
                if k: c[name] += k
        out.append(l)
    n = '\n'.join(out)
    if '#include "ppu_vmx_fast.h"' not in n:
        n, k = re.subn(r'(#include "ppu_vmx\.h"[^\r\n]*)', r'\1\n#include "ppu_vmx_fast.h"   /* #407 */', n, count=1)
        c['include'] += k
    if n != t: open(p, 'wb').write(n.encode('utf-8', 'surrogateescape'))
    left = sum(1 for l in out if re.search(r'uint(8|16|32|64)_t\* ?d ?= ?\(uint|uint8_t tmp\[32\]|ppu_vstu4\(&ctx|m\[sh \+ i\]', l))
    return p, c, left

def header(p):
    t = open(p, 'rb').read().decode('utf-8', 'surrogateescape')
    if '#407' in t: print('header already done'); return
    a = t.index('#define VM_RAW_ST(T, ea, val)'); b = t.index('/* [NHL local patch #261]', a)
    t = t[:a] + '''/* [NHL local patch #407] The raw stores take the store gate too: a stvx / stvewx / stvlx / dcbz into a line an SPU
 * has reserved used to bypass the reservation, so the SPU's write-back of the whole line could undo it. */
extern unsigned char g_vm_st_gate[];
#define VM_RAW_ST(T, ea, val) do { const uint32_t _a = (uint32_t)(ea); T _v = (val); \\
    if (__builtin_expect(g_vm_st_gate[_a >> 10] == 0, 1)) { uint8_t* _p = vm_base + _a; \\
        if (!((uintptr_t)_p & (sizeof(T) - 1))) __atomic_store_n((T*)_p, _v, __ATOMIC_RELAXED); \\
        else memcpy(_p, &_v, sizeof(T)); } \\
    else if (sizeof(T) == 8) (vm_write64)(_a, __builtin_bswap64((uint64_t)_v)); \\
    else if (sizeof(T) == 4) (vm_write32)(_a, __builtin_bswap32((uint32_t)_v)); \\
    else if (sizeof(T) == 2) (vm_write16)(_a, __builtin_bswap16((uint16_t)_v)); \\
    else (vm_write8)(_a, (uint8_t)_v); } while (0)
''' + t[b:]
    a = t.index('PPU_MEM_INLINE void vm_raw_ld16('); b = t.index('/* [NHL local patch #290] SSE forms', a)
    t = t[:a] + '''/* [NHL local patch #407] lvx / stvx as one 16-byte access. Two 8-byte halves could not be forwarded to the
 * 16-byte vector operations that follow (a ~12 cycle stall each time). A write-watch marks the whole gate. */
PPU_MEM_INLINE void vm_raw_ld16(void* dst, uint64_t ea) {   /* quadword-aligned */
    _mm_storeu_si128((__m128i*)dst, *(const volatile __m128i*)(vm_base + (uint32_t)ea)); }
void vm_write_raw(uint32_t ea, const void* src, uint32_t n);   /* ppu_loader.cpp */
PPU_MEM_INLINE void vm_raw_st16(uint64_t ea, const void* src) {
    const uint32_t a = (uint32_t)ea;
    if (__builtin_expect(g_vm_st_gate[a >> 10] == 0, 1)) *(volatile __m128i*)(vm_base + a) = _mm_loadu_si128((const __m128i*)src);
    else vm_write_raw(a, src, 16); }
static __attribute__((noinline, cold)) void vm_dcbz_slow(uint32_t ea) { for (int i = 0; i < 128; i += 8) vm_write64(ea + i, 0); }
PPU_MEM_INLINE void vm_dcbz(uint32_t ea) {   /* line-aligned */
    if (__builtin_expect(g_vm_st_gate[ea >> 10] == 0, 1)) memset(vm_base + ea, 0, 128); else vm_dcbz_slow(ea); }
''' + t[b:]
    open(p, 'wb').write(t.encode('utf-8', 'surrogateescape')); print('header patched')

if __name__ == '__main__':
    d = sys.argv[1]; files = sorted(glob.glob(os.path.join(d, 'ppu_recomp_*.cpp'))) + sys.argv[2:]
    header(os.path.join(d, 'ppu_recomp.h'))
    tot = collections.Counter(); left = 0; noinc = []
    with Pool() as p:
        for f, c, l in p.imap_unordered(one, files, chunksize=4):
            tot += c; left += l
    print(len(files), 'files', dict(tot.most_common())); print('vector statements left as C:', left)
