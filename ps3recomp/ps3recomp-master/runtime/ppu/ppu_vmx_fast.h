/* ppu_vmx_fast.h -- [NHL local patch #407] the VMX helpers of ppu_vmx.h as x86 vector code.
 *
 * ppu_vmx.h computes lane by lane; clang compiled its helpers out of line (a call plus 30-200
 * instructions per vector op, 230,000 sites). Here every op is a few always-inlined instructions.
 * The results are bit-identical: a NaN in a two-operand float op (the one case where the x86 rule
 * differs) is rare and takes the original helper (cold, out of line). VSCR[NJ] is never set by the
 * lifted code (no mtvscr in it, the context starts zeroed), so the denormal flush is not repeated.
 * Checked against ppu_vmx.h with random and special inputs: tests/ppu/test_vmx_fast.cpp.
 *
 * Register layout: vr[] holds the guest's big-endian bytes, so moves and logic work as they are and
 * arithmetic swaps each lane on the way in and out. */
#ifndef PPU_VMX_FAST_H
#define PPU_VMX_FAST_H
#include "ppu_vmx.h"
#if defined(__AVX2__) && defined(__FMA__) && !defined(PPU_VMX_REFERENCE)

#define PVI static inline __attribute__((always_inline))
#define PVC static __attribute__((noinline, cold))   /* [#414] by value: a pointer handed out would pin the caller's vector locals in memory */
#define PV_D void* d_
#define PV_A const void* a_
#define PV_B const void* b_
#define PV_C const void* c_

PVI __m128i pv_l(const void* p) { return _mm_loadu_si128((const __m128i*)p); }
PVI void    pv_s(void* p, __m128i v) { _mm_storeu_si128((__m128i*)p, v); }
PVI __m128i pv_bsw(__m128i v) { return _mm_shuffle_epi8(v, _mm_setr_epi8(3,2,1,0,7,6,5,4,11,10,9,8,15,14,13,12)); }
PVI __m128i pv_bsh(__m128i v) { return _mm_shuffle_epi8(v, _mm_setr_epi8(1,0,3,2,5,4,7,6,9,8,11,10,13,12,15,14)); }
PVI __m128i pv_lw(const void* p) { return pv_bsw(pv_l(p)); }
PVI __m128i pv_lh(const void* p) { return pv_bsh(pv_l(p)); }
PVI __m128  pv_lf(const void* p) { return _mm_castsi128_ps(pv_lw(p)); }
PVI void    pv_sw(void* p, __m128i v) { pv_s(p, pv_bsw(v)); }
PVI void    pv_sh(void* p, __m128i v) { pv_s(p, pv_bsh(v)); }
PVI void    pv_sf(void* p, __m128 v) { pv_s(p, pv_bsw(_mm_castps_si128(v))); }
PVI int     pv_nan(__m128 a, __m128 b) { return __builtin_expect(!_mm_testz_ps(_mm_cmpunord_ps(a, b), _mm_cmpunord_ps(a, b)), 0); }

/* ---- float ---- */
PVC __m128i pv_vaddfp_x(__m128i a, __m128i b) { __m128i d; vmx_vaddfp(&d, &a, &b, 0); return d; }
PVC __m128i pv_vsubfp_x(__m128i a, __m128i b) { __m128i d; vmx_vsubfp(&d, &a, &b, 0); return d; }
PVC __m128i pv_vmaxfp_x(__m128i a, __m128i b) { __m128i d; vmx_vmaxfp(&d, &a, &b, 0); return d; }
PVC __m128i pv_vminfp_x(__m128i a, __m128i b) { __m128i d; vmx_vminfp(&d, &a, &b, 0); return d; }
PVC __m128i pv_vrsqrtefp_x(__m128i b) { __m128i d; vmx_vrsqrtefp(&d, &b, 0); return d; }
PVC __m128i pv_vrefp_x(__m128i b) { __m128i d; vmx_vrefp(&d, &b, 0); return d; }
PVI void pv_vaddfp(PV_D, PV_A, PV_B) { __m128 r = _mm_add_ps(pv_lf(a_), pv_lf(b_));
    if (pv_nan(r, r)) { pv_s(d_, pv_vaddfp_x(pv_l(a_), pv_l(b_))); return; } pv_sf(d_, r); }
PVI void pv_vsubfp(PV_D, PV_A, PV_B) { __m128 r = _mm_sub_ps(pv_lf(a_), pv_lf(b_));
    if (pv_nan(r, r)) { pv_s(d_, pv_vsubfp_x(pv_l(a_), pv_l(b_))); return; } pv_sf(d_, r); }
/* equal lanes are identical except -0/+0: and gives max(-0,+0) = +0, or gives min(-0,+0) = -0 */
PVI void pv_vmaxfp(PV_D, PV_A, PV_B) { __m128 a = pv_lf(a_), b = pv_lf(b_);
    if (pv_nan(a, b)) { pv_s(d_, pv_vmaxfp_x(pv_l(a_), pv_l(b_))); return; } pv_sf(d_, _mm_and_ps(_mm_max_ps(a, b), _mm_max_ps(b, a))); }
PVI void pv_vminfp(PV_D, PV_A, PV_B) { __m128 a = pv_lf(a_), b = pv_lf(b_);
    if (pv_nan(a, b)) { pv_s(d_, pv_vminfp_x(pv_l(a_), pv_l(b_))); return; } pv_sf(d_, _mm_or_ps(_mm_min_ps(a, b), _mm_min_ps(b, a))); }
/* any NaN result is the default one */
PVI __m128 pv_fix(__m128 r) { return _mm_blendv_ps(r, _mm_castsi128_ps(_mm_set1_epi32(0x7FC00000)), _mm_cmpunord_ps(r, r)); }
PVI void pv_vmaddfp(PV_D, PV_A, PV_B, PV_C) { pv_sf(d_, pv_fix(_mm_fmadd_ps(pv_lf(a_), pv_lf(c_), pv_lf(b_)))); }
/* -(a*c - b) with the negation after the rounding, so an exact zero comes out as -0 like the original */
PVI void pv_vnmsubfp(PV_D, PV_A, PV_B, PV_C) { pv_sf(d_, pv_fix(_mm_xor_ps(_mm_fmsub_ps(pv_lf(a_), pv_lf(c_), pv_lf(b_)), _mm_set1_ps(-0.0f)))); }
PVI void pv_vrefp(PV_D, PV_B) { __m128 r = _mm_div_ps(_mm_set1_ps(1.0f), pv_lf(b_));
    if (pv_nan(r, r)) { pv_s(d_, pv_vrefp_x(pv_l(b_))); return; } pv_sf(d_, r); }
PVI void pv_vrsqrtefp(PV_D, PV_B) { __m128 r = _mm_div_ps(_mm_set1_ps(1.0f), _mm_sqrt_ps(pv_lf(b_)));
    if (pv_nan(r, r)) { pv_s(d_, pv_vrsqrtefp_x(pv_l(b_))); return; } pv_sf(d_, r); }
PVI void pv_vrfim(PV_D, PV_B) { pv_sf(d_, _mm_round_ps(pv_lf(b_), _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC)); }
PVI void pv_vrfip(PV_D, PV_B) { pv_sf(d_, _mm_round_ps(pv_lf(b_), _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC)); }
PVI void pv_vrfiz(PV_D, PV_B) { pv_sf(d_, _mm_round_ps(pv_lf(b_), _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC)); }
PVI void pv_vrfin(PV_D, PV_B) { pv_sf(d_, _mm_round_ps(pv_lf(b_), _MM_FROUND_CUR_DIRECTION)); }
PVI __m128 pv_pow2(int e) { return _mm_castsi128_ps(_mm_set1_epi32((127 + e) << 23)); }
PVI void pv_vcfsx(PV_D, PV_B, unsigned u) { pv_sf(d_, _mm_mul_ps(_mm_cvtepi32_ps(pv_lw(b_)), pv_pow2(-(int)u))); }
PVI void pv_vcfux(PV_D, PV_B, unsigned u) { __m128i v = pv_lw(b_);   /* high half exact, one rounding in the add */
    __m128 h = _mm_mul_ps(_mm_cvtepi32_ps(_mm_srli_epi32(v, 16)), _mm_set1_ps(65536.0f)),
           l = _mm_cvtepi32_ps(_mm_and_si128(v, _mm_set1_epi32(0xFFFF)));
    pv_sf(d_, _mm_mul_ps(_mm_add_ps(h, l), pv_pow2(-(int)u))); }
PVI void pv_vctsxs(PV_D, PV_B, unsigned u, uint32_t* vscr) {
    __m128 f = _mm_mul_ps(pv_lf(b_), pv_pow2((int)u));
    __m128 hi = _mm_cmpge_ps(f, _mm_set1_ps(2147483648.0f)), lo = _mm_cmplt_ps(f, _mm_set1_ps(-2147483648.0f));
    __m128i v = _mm_xor_si128(_mm_cvttps_epi32(f), _mm_castps_si128(hi));
    v = _mm_and_si128(v, _mm_castps_si128(_mm_cmpord_ps(f, f)));
    if (__builtin_expect(_mm_movemask_ps(_mm_or_ps(hi, lo)), 0)) *vscr |= VMX_SAT;
    pv_sw(d_, v); }
PVC __m128i pv_vctuxs_x(__m128i b, unsigned u, uint32_t* vscr) { __m128i d; vmx_vctuxs(&d, &b, u, vscr); return d; }
PVI void pv_vctuxs(PV_D, PV_B, unsigned u, uint32_t* vscr) {
    __m128 f = _mm_mul_ps(pv_lf(b_), pv_pow2((int)u));
    __m128 ok = _mm_and_ps(_mm_cmpge_ps(f, _mm_setzero_ps()), _mm_cmplt_ps(f, _mm_set1_ps(2147483648.0f)));
    if (__builtin_expect(_mm_movemask_ps(ok) != 15, 0)) { pv_s(d_, pv_vctuxs_x(pv_l(b_), u, vscr)); return; }
    pv_sw(d_, _mm_cvttps_epi32(f)); }
PVI uint32_t pv_vcmpeqfp(PV_D, PV_A, PV_B) { return vmx_cmp_out(d_, _mm_castps_si128(_mm_cmpeq_ps(pv_lf(a_), pv_lf(b_)))); }
PVI uint32_t pv_vcmpgefp(PV_D, PV_A, PV_B) { return vmx_cmp_out(d_, _mm_castps_si128(_mm_cmpge_ps(pv_lf(a_), pv_lf(b_)))); }
PVI uint32_t pv_vcmpgtfp(PV_D, PV_A, PV_B) { return vmx_cmp_out(d_, _mm_castps_si128(_mm_cmpgt_ps(pv_lf(a_), pv_lf(b_)))); }

/* ---- integer ---- */
PVI __m128i pv_c31(const void* b) { return _mm_and_si128(pv_lw(b), _mm_set1_epi32(31)); }
PVI void pv_vslw(PV_D, PV_A, PV_B) { pv_sw(d_, _mm_sllv_epi32(pv_lw(a_), pv_c31(b_))); }
PVI void pv_vsrw(PV_D, PV_A, PV_B) { pv_sw(d_, _mm_srlv_epi32(pv_lw(a_), pv_c31(b_))); }
PVI void pv_vsraw(PV_D, PV_A, PV_B) { pv_sw(d_, _mm_srav_epi32(pv_lw(a_), pv_c31(b_))); }
PVI void pv_vrlw(PV_D, PV_A, PV_B) { __m128i a = pv_lw(a_), n = pv_c31(b_);
    pv_sw(d_, _mm_or_si128(_mm_sllv_epi32(a, n), _mm_srlv_epi32(a, _mm_sub_epi32(_mm_set1_epi32(32), n)))); }
PVI void pv_vupksh(PV_D, PV_B, int lo) { __m128i v = pv_lh(b_);
    pv_sw(d_, lo ? _mm_cvtepi16_epi32(_mm_srli_si128(v, 8)) : _mm_cvtepi16_epi32(v)); }
PVI void pv_vupksb(PV_D, PV_B, int lo) { __m128i v = pv_l(b_);
    pv_sh(d_, lo ? _mm_cvtepi8_epi16(_mm_srli_si128(v, 8)) : _mm_cvtepi8_epi16(v)); }
/* odd halfword elements are the low halves of the swapped lanes */
PVI void pv_vmulouh(PV_D, PV_A, PV_B) { __m128i a = pv_lw(a_), b = pv_lw(b_);
    pv_sw(d_, _mm_blend_epi16(_mm_mullo_epi16(a, b), _mm_slli_epi32(_mm_mulhi_epu16(a, b), 16), 0xAA)); }
PVI void pv_vmulosh(PV_D, PV_A, PV_B) { __m128i a = pv_lw(a_), b = pv_lw(b_);
    pv_sw(d_, _mm_blend_epi16(_mm_mullo_epi16(a, b), _mm_slli_epi32(_mm_mulhi_epi16(a, b), 16), 0xAA)); }
PVI void pv_vmsumshm(PV_D, PV_A, PV_B, PV_C) { pv_sw(d_, _mm_add_epi32(_mm_madd_epi16(pv_lh(a_), pv_lh(b_)), pv_lw(c_))); }
PVI void pv_vmsumuhm(PV_D, PV_A, PV_B, PV_C) { __m128i a = pv_lw(a_), b = pv_lw(b_), m = _mm_set1_epi32(0xFFFF);
    __m128i o = _mm_mullo_epi32(_mm_and_si128(a, m), _mm_and_si128(b, m)), e = _mm_mullo_epi32(_mm_srli_epi32(a, 16), _mm_srli_epi32(b, 16));
    pv_sw(d_, _mm_add_epi32(_mm_add_epi32(o, e), pv_lw(c_))); }
/* each byte takes its own count and is filled from its right / left neighbour (see ppu_vmx.h) */
PVI __m128i pv_p2(__m128i b) { return _mm_shuffle_epi8(_mm_setr_epi8(1,2,4,8,16,32,64,(char)128,1,2,4,8,16,32,64,(char)128), _mm_and_si128(b, _mm_set1_epi8(7))); }
PVI void pv_vsl(PV_D, PV_A, PV_B) {
    __m128i a = pv_l(a_), p = pv_p2(pv_l(b_)), n = _mm_srli_si128(a, 1), m = _mm_set1_epi16(0xFF);
    /* 16-bit window (byte, right neighbour) * 2^s >> 8, for the even and the odd bytes */
    __m128i we = _mm_or_si128(_mm_slli_epi16(a, 8), _mm_and_si128(n, m));
    __m128i wo = _mm_or_si128(_mm_andnot_si128(m, a), _mm_srli_epi16(n, 8));
    __m128i re = _mm_srli_epi16(_mm_mullo_epi16(we, _mm_and_si128(p, m)), 8);
    __m128i ro = _mm_andnot_si128(m, _mm_mullo_epi16(wo, _mm_srli_epi16(p, 8)));
    pv_s(d_, _mm_or_si128(re, ro)); }
PVI __m128i pv_iota(void) { return _mm_setr_epi8(0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15); }
PVI void pv_vslo(PV_D, PV_A, PV_B) { __m128i n = _mm_set1_epi8((char)((((const uint8_t*)b_)[15] >> 3) & 15));
    __m128i i = _mm_add_epi8(pv_iota(), n);
    pv_s(d_, _mm_shuffle_epi8(pv_l(a_), _mm_or_si128(i, _mm_cmpgt_epi8(i, _mm_set1_epi8(15))))); }
PVI void pv_vsro(PV_D, PV_A, PV_B) { __m128i n = _mm_set1_epi8((char)((((const uint8_t*)b_)[15] >> 3) & 15));
    pv_s(d_, _mm_shuffle_epi8(pv_l(a_), _mm_sub_epi8(pv_iota(), n))); }   /* negative -> 0 */

/* ---- the ops the lifter writes out as C statements (tools/nhl_ppu_vmx.py names them) ---- */
#define pv_vspltw(d, a, n)     pv_s((d), _mm_shuffle_epi32(pv_l(a), (n) * 0x55))
#define pv_vsldoi(d, a, b, n)  pv_s((d), _mm_alignr_epi8(pv_l(b), pv_l(a), (n)))
#define pv_vspltisw(d, i)      pv_s((d), _mm_set1_epi32((int)__builtin_bswap32((uint32_t)(int32_t)(i))))
#define pv_vspltb(d, a, n)     pv_s((d), _mm_shuffle_epi8(pv_l(a), _mm_set1_epi8(n)))
#define pv_vsplth(d, a, n)     pv_s((d), _mm_shuffle_epi8(pv_l(a), _mm_set1_epi16((short)((2 * (n)) | (2 * (n) + 1) << 8))))
PVI void pv_vsel(PV_D, PV_A, PV_B, PV_C) { __m128i c = pv_l(c_); pv_s(d_, _mm_or_si128(_mm_andnot_si128(c, pv_l(a_)), _mm_and_si128(pv_l(b_), c))); }
PVI void pv_vxor(PV_D, PV_A, PV_B)  { pv_s(d_, _mm_xor_si128(pv_l(a_), pv_l(b_))); }
PVI void pv_vand(PV_D, PV_A, PV_B)  { pv_s(d_, _mm_and_si128(pv_l(a_), pv_l(b_))); }
PVI void pv_vandc(PV_D, PV_A, PV_B) { pv_s(d_, _mm_andnot_si128(pv_l(b_), pv_l(a_))); }
PVI void pv_vor(PV_D, PV_A, PV_B)   { pv_s(d_, _mm_or_si128(pv_l(a_), pv_l(b_))); }
PVI void pv_vnor(PV_D, PV_A, PV_B)  { pv_s(d_, _mm_xor_si128(_mm_or_si128(pv_l(a_), pv_l(b_)), _mm_set1_epi32(-1))); }
PVI void pv_vmrghw(PV_D, PV_A, PV_B) { pv_s(d_, _mm_unpacklo_epi32(pv_l(a_), pv_l(b_))); }
PVI void pv_vmrglw(PV_D, PV_A, PV_B) { pv_s(d_, _mm_unpackhi_epi32(pv_l(a_), pv_l(b_))); }
PVI void pv_vmrghh(PV_D, PV_A, PV_B) { pv_s(d_, _mm_unpacklo_epi16(pv_l(a_), pv_l(b_))); }
PVI void pv_vmrglh(PV_D, PV_A, PV_B) { pv_s(d_, _mm_unpackhi_epi16(pv_l(a_), pv_l(b_))); }
PVI void pv_vaddubm(PV_D, PV_A, PV_B) { pv_s(d_, _mm_add_epi8(pv_l(a_), pv_l(b_))); }
PVI void pv_vsububm(PV_D, PV_A, PV_B) { pv_s(d_, _mm_sub_epi8(pv_l(a_), pv_l(b_))); }
PVI void pv_vadduhm(PV_D, PV_A, PV_B) { pv_sh(d_, _mm_add_epi16(pv_lh(a_), pv_lh(b_))); }
PVI void pv_vsubuhm(PV_D, PV_A, PV_B) { pv_sh(d_, _mm_sub_epi16(pv_lh(a_), pv_lh(b_))); }
PVI void pv_vmaxub(PV_D, PV_A, PV_B) { pv_s(d_, _mm_max_epu8(pv_l(a_), pv_l(b_))); }
PVI void pv_vminub(PV_D, PV_A, PV_B) { pv_s(d_, _mm_min_epu8(pv_l(a_), pv_l(b_))); }
PVI void pv_lvsl(PV_D, uint32_t sh)  { pv_s(d_, _mm_add_epi8(pv_iota(), _mm_set1_epi8((char)sh))); }

/* the generated code keeps calling the names of ppu_vmx.h */
#ifndef PPU_VMX_FAST_NO_RENAME
#define vmx_vaddfp(d, a, b, v)      pv_vaddfp(d, a, b)
#define vmx_vsubfp(d, a, b, v)      pv_vsubfp(d, a, b)
#define vmx_vmaxfp(d, a, b, v)      pv_vmaxfp(d, a, b)
#define vmx_vminfp(d, a, b, v)      pv_vminfp(d, a, b)
#define vmx_vmaddfp(d, a, b, c, v)  pv_vmaddfp(d, a, b, c)
#define vmx_vnmsubfp(d, a, b, c, v) pv_vnmsubfp(d, a, b, c)
#define vmx_vrefp(d, b, v)          pv_vrefp(d, b)
#define vmx_vrsqrtefp(d, b, v)      pv_vrsqrtefp(d, b)
#define vmx_vrfim(d, b, v)          pv_vrfim(d, b)
#define vmx_vrfip(d, b, v)          pv_vrfip(d, b)
#define vmx_vrfiz(d, b, v)          pv_vrfiz(d, b)
#define vmx_vrfin(d, b, v)          pv_vrfin(d, b)
#define vmx_vcfsx  pv_vcfsx
#define vmx_vcfux  pv_vcfux
#define vmx_vctsxs pv_vctsxs
#define vmx_vctuxs pv_vctuxs
#define vmx_vcmpeqfp pv_vcmpeqfp
#define vmx_vcmpgefp pv_vcmpgefp
#define vmx_vcmpgtfp pv_vcmpgtfp
#define vmx_vslw   pv_vslw
#define vmx_vsrw   pv_vsrw
#define vmx_vsraw  pv_vsraw
#define vmx_vrlw   pv_vrlw
#define vmx_vupksh pv_vupksh
#define vmx_vupksb pv_vupksb
#define vmx_vmulouh pv_vmulouh
#define vmx_vmulosh pv_vmulosh
#define vmx_vmsumshm pv_vmsumshm
#define vmx_vmsumuhm pv_vmsumuhm
#define vmx_vsl    pv_vsl
#define vmx_vslo   pv_vslo
#define vmx_vsro   pv_vsro
#endif
#endif
#endif
