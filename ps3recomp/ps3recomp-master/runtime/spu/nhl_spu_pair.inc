/* [NHL local patch #400] Two SPU registers in one ymm (AVX2 SPU copy with fast float only).
 * tools/nhl_spu_pair.py finds the same step done twice on independent values in the lifted hot
 * code and emits it once with these. Every p2_ op is the 128-bit op of spu_helpers.h, lane by
 * lane, bit for bit: keep them in step. */
#ifndef NHL_SPU_PAIR_INC
#define NHL_SPU_PAIR_INC
#if defined(__AVX2__) && defined(SPU__A2_FAST)
#if SPU__A2_FAST
#define NHL_SPU_PAIR_OK 1
typedef __m256i p2;
#define P2F static inline __attribute__((always_inline))
#define P2K(v) _mm256_set1_epi32((int)(v))
P2F p2 p2_set(u128 a, u128 b) { return _mm256_inserti128_si256(_mm256_castsi128_si256(spu__xl(a)), spu__xl(b), 1); }
P2F p2 p2_dup(u128 a) { return _mm256_broadcastsi128_si256(spu__xl(a)); }
P2F u128 p2_lo(p2 v) { return spu__xs(_mm256_castsi256_si128(v)); }
P2F u128 p2_hi(p2 v) { return spu__xs(_mm256_extracti128_si256(v, 1)); }
P2F p2 p2_swap(p2 v) { return _mm256_permute2x128_si256(v, v, 1); }
P2F p2 p2__bs(p2 v) {
    return _mm256_shuffle_epi8(v, _mm256_setr_epi8(3,2,1,0, 7,6,5,4, 11,10,9,8, 15,14,13,12,
                                                   3,2,1,0, 7,6,5,4, 11,10,9,8, 15,14,13,12));
}
P2F p2 p2_ld(const uint8_t* ls, uint32_t a, uint32_t b) {
    const __m128i x = _mm_loadu_si128((const __m128i*)(ls + (a & (SPU_LS_MASK & ~0xFu))));
    const __m128i y = _mm_loadu_si128((const __m128i*)(ls + (b & (SPU_LS_MASK & ~0xFu))));
    return p2__bs(_mm256_inserti128_si256(_mm256_castsi128_si256(x), y, 1));
}
P2F void p2_st(uint8_t* ls, uint32_t a, uint32_t b, p2 v) {
    v = p2__bs(v);
    _mm_storeu_si128((__m128i*)(ls + (a & (SPU_LS_MASK & ~0xFu))), _mm256_castsi256_si128(v));
    _mm_storeu_si128((__m128i*)(ls + (b & (SPU_LS_MASK & ~0xFu))), _mm256_extracti128_si256(v, 1));
}
/* float: #286's rules (clamped factors, raw addend) */
P2F __m256 p2__f(p2 v) { return _mm256_castsi256_ps(v); }
P2F __m256 p2__pin(__m256 v) { __asm__("" : "+x"(v)); return v; }
P2F __m256 p2__c(p2 v) { return p2__f(_mm256_min_epu32(_mm256_min_epi32(v, P2K(0x7F7FFFFF)), P2K(0xFF7FFFFFu))); }
P2F p2 p2_fa(p2 a, p2 b) { return _mm256_castps_si256(_mm256_add_ps(p2__pin(p2__f(a)), p2__f(b))); }
P2F p2 p2_fs(p2 a, p2 b) { return _mm256_castps_si256(_mm256_sub_ps(p2__pin(p2__f(a)), p2__c(b))); }
P2F p2 p2_fm(p2 a, p2 b) { return _mm256_castps_si256(_mm256_mul_ps(p2__pin(p2__c(a)), p2__c(b))); }
P2F p2 p2_fma(p2 a, p2 b, p2 c) { return _mm256_castps_si256(_mm256_fmadd_ps(p2__pin(p2__c(a)), p2__c(b), p2__f(c))); }
P2F p2 p2_fms(p2 a, p2 b, p2 c) { return _mm256_castps_si256(_mm256_fmsub_ps(p2__pin(p2__c(a)), p2__c(b), p2__f(c))); }
P2F p2 p2_fnms(p2 a, p2 b, p2 c) { return _mm256_castps_si256(_mm256_fnmadd_ps(p2__pin(p2__c(a)), p2__c(b), p2__f(c))); }
/* integer */
P2F p2 p2_a(p2 a, p2 b) { return _mm256_add_epi32(a, b); }
P2F p2 p2_sf(p2 a, p2 b) { return _mm256_sub_epi32(b, a); }
P2F p2 p2_and(p2 a, p2 b) { return _mm256_and_si256(a, b); }
P2F p2 p2_or(p2 a, p2 b) { return _mm256_or_si256(a, b); }
P2F p2 p2_xor(p2 a, p2 b) { return _mm256_xor_si256(a, b); }
P2F p2 p2_andc(p2 a, p2 b) { return _mm256_andnot_si256(b, a); }
P2F p2 p2_ceq(p2 a, p2 b) { return _mm256_cmpeq_epi32(a, b); }
P2F p2 p2_cgt(p2 a, p2 b) { return _mm256_cmpgt_epi32(a, b); }
P2F p2 p2_selb(p2 a, p2 b, p2 c) { return _mm256_or_si256(_mm256_andnot_si256(c, a), _mm256_and_si256(b, c)); }
P2F p2 p2_shl(p2 a, p2 b) { return _mm256_sllv_epi32(a, _mm256_and_si256(b, P2K(0x3F))); }
P2F p2 p2_rotm(p2 a, p2 b) { return _mm256_srlv_epi32(a, _mm256_and_si256(_mm256_sub_epi32(_mm256_setzero_si256(), b), P2K(0x3F))); }
P2F p2 p2_rotma(p2 a, p2 b) { return _mm256_srav_epi32(a, _mm256_and_si256(_mm256_sub_epi32(_mm256_setzero_si256(), b), P2K(0x3F))); }
P2F p2 p2_shufb(p2 a, p2 b, p2 c) {
    const __m256i i = _mm256_xor_si256(c, _mm256_set1_epi8(3));
    __m256i r = _mm256_blendv_epi8(_mm256_shuffle_epi8(a, i), _mm256_shuffle_epi8(b, i), _mm256_slli_epi16(c, 3));
    const __m256i lut = _mm256_setr_epi8(0,0,0,0, 0,0,0,0, 0,0,0,0, (char)0xFF,(char)0xFF,(char)0x80,(char)0x80,
                                         0,0,0,0, 0,0,0,0, 0,0,0,0, (char)0xFF,(char)0xFF,(char)0x80,(char)0x80);
    return _mm256_or_si256(r, _mm256_shuffle_epi8(lut, _mm256_and_si256(_mm256_srli_epi16(c, 4), _mm256_set1_epi8(0x0F))));
}
/* immediates */
P2F p2 p2_ai(p2 a, int32_t i) { return _mm256_add_epi32(a, P2K(i)); }
P2F p2 p2_sfi(p2 a, int32_t i) { return _mm256_sub_epi32(P2K(i), a); }
P2F p2 p2_ceqi(p2 a, int32_t i) { return _mm256_cmpeq_epi32(a, P2K(i)); }
P2F p2 p2_cgti(p2 a, int32_t i) { return _mm256_cmpgt_epi32(a, P2K(i)); }
P2F p2 p2_andhi(p2 a, int32_t i) { return _mm256_and_si256(a, _mm256_set1_epi16((short)i)); }
P2F p2 p2_shli(p2 a, int i) { i &= 0x3F; return i > 31 ? _mm256_setzero_si256() : _mm256_slli_epi32(a, i); }
P2F p2 p2_rotmi(p2 a, int i) { i = (0 - i) & 0x3F; return i > 31 ? _mm256_setzero_si256() : _mm256_srli_epi32(a, i); }
P2F p2 p2_rotmai(p2 a, int i) { i = (0 - i) & 0x3F; return _mm256_srai_epi32(a, i > 31 ? 31 : i); }
P2F p2 p2_roti(p2 a, int i) { i &= 31; return i ? _mm256_or_si256(_mm256_slli_epi32(a, i), _mm256_srli_epi32(a, 32 - i)) : a; }
/* whole-quadword byte and bit moves; the count is one value for both */
P2F p2 p2__pos(void) { return _mm256_broadcastsi128_si256(spu__xpos()); }
P2F p2 p2_shlqbyi(p2 a, int i) {
    const __m256i t = _mm256_add_epi8(p2__pos(), _mm256_set1_epi8((char)(i & 0x1F)));
    return _mm256_shuffle_epi8(a, _mm256_or_si256(_mm256_xor_si256(t, _mm256_set1_epi8(3)), _mm256_cmpgt_epi8(t, _mm256_set1_epi8(15))));
}
P2F p2 p2_rotqbyi(p2 a, int i) {
    const __m256i t = _mm256_and_si256(_mm256_add_epi8(p2__pos(), _mm256_set1_epi8((char)(i & 0x0F))), _mm256_set1_epi8(15));
    return _mm256_shuffle_epi8(a, _mm256_xor_si256(t, _mm256_set1_epi8(3)));
}
P2F p2 p2__shrby(p2 a, uint32_t n) {
    const __m256i t = _mm256_sub_epi8(p2__pos(), _mm256_set1_epi8((char)n));
    return _mm256_shuffle_epi8(a, _mm256_xor_si256(t, _mm256_set1_epi8(3)));
}
P2F p2 p2_rotqmby(p2 a, u128 b) { return p2__shrby(a, (0u - b._u32[0]) & 0x1F); }
P2F p2 p2_rotqmbybi(p2 a, u128 b) { return p2__shrby(a, (uint32_t)(0 - ((int)b._u32[0] >> 3)) & 0x1F); }
P2F p2 p2_rotqmbi(p2 a, u128 b) {
    const uint32_t n = (0u - b._u32[0]) & 7;
    return _mm256_or_si256(_mm256_srl_epi32(a, _mm_cvtsi32_si128((int)n)),
                           _mm256_sll_epi32(_mm256_slli_si256(a, 4), _mm_cvtsi32_si128((int)(32 - n))));
}
/* conversions (spu__x_sfpack / spu__x_cfl) */
P2F p2 p2__sfpack(p2 sign, p2 mag, int e2) {
    const __m256i hi = _mm256_srai_epi32(mag, 31);
    const __m256 f = _mm256_cvtepi32_ps(_mm256_andnot_si256(_mm256_srli_epi32(mag, 1), mag));
    const __m256i tp = _mm256_sub_epi32(_mm256_and_si256(_mm256_srli_epi32(_mm256_castps_si256(f), 23), P2K(0xFF)), P2K(127));
    const __m256i top = _mm256_blendv_epi8(tp, P2K(31), hi);
    const __m256i biased = _mm256_add_epi32(top, P2K(e2 + 127));
    const __m256i d = _mm256_sub_epi32(top, P2K(23));
    const __m256i m24 = _mm256_or_si256(_mm256_srlv_epi32(mag, d), _mm256_sllv_epi32(mag, _mm256_sub_epi32(_mm256_setzero_si256(), d)));
    __m256i r = _mm256_or_si256(sign, _mm256_or_si256(_mm256_slli_epi32(biased, 23), _mm256_and_si256(m24, P2K(0x7FFFFF))));
    r = _mm256_blendv_epi8(r, _mm256_or_si256(sign, P2K(0x7FFFFFFF)), _mm256_cmpgt_epi32(biased, P2K(255)));
    const __m256i none = _mm256_or_si256(_mm256_cmpgt_epi32(P2K(1), biased), _mm256_cmpeq_epi32(mag, _mm256_setzero_si256()));
    return _mm256_andnot_si256(none, r);
}
P2F p2 p2_csflt(p2 a, int i) { return p2__sfpack(_mm256_and_si256(a, P2K(0x80000000u)), _mm256_abs_epi32(a), (i & 0xFF) - 155); }
P2F p2 p2_cuflt(p2 a, int i) { return p2__sfpack(_mm256_setzero_si256(), a, (i & 0xFF) - 155); }
P2F p2 p2_cflts(p2 x, int i) {
    const __m256i be = _mm256_and_si256(_mm256_srli_epi32(x, 23), P2K(0xFF));
    const __m256i m = _mm256_or_si256(_mm256_and_si256(x, P2K(0x7FFFFF)), P2K(0x800000));
    const __m256i sh = _mm256_add_epi32(be, P2K(173 - (i & 0xFF) - 150));
    __m256i v = _mm256_or_si256(_mm256_sllv_epi32(m, sh), _mm256_srlv_epi32(m, _mm256_sub_epi32(_mm256_setzero_si256(), sh)));
    const __m256i neg = _mm256_srai_epi32(x, 31), zero = _mm256_cmpeq_epi32(be, _mm256_setzero_si256());
    v = _mm256_sub_epi32(_mm256_xor_si256(v, neg), neg);
    v = _mm256_blendv_epi8(v, _mm256_xor_si256(P2K(0x7FFFFFFF), neg), _mm256_cmpgt_epi32(sh, P2K(7)));
    return _mm256_andnot_si256(zero, v);
}
#endif
#endif
#endif
