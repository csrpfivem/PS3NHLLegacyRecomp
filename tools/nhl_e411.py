"""#411: (a) nhl_edge_native.c works on 8 vertexes at a time (skin, normals, packing) and the cull reads
compact per-vertex pairs; (b) the "ring full" delay loops (2400 reads of the decrementer) sleep instead of spinning.
usage: nhl_e411.py <port dir>"""
import sys, os, re, shutil, glob
P = sys.argv[1].rstrip('\\/')
B = P + r'\runs\before_411'
os.makedirs(B, exist_ok=True)
def rd(f): return open(f, encoding='latin-1', newline='').read()
def wr(f, t): open(f, 'w', encoding='latin-1', newline='').write(t)
def bak(f, name=None):
    b = os.path.join(B, name or os.path.basename(f))
    if not os.path.exists(b): shutil.copy2(f, b)

# ---- (a) geometry
f = P + r'\nhl\port\nhl_edge_native.c'
t = rd(f)
if 'skin8' in t: print('edge: present')
else:
    bak(f)
    crlf = '\r\n' in t[:3000]
    t = t.replace('\r\n', '\n')
    def sub(a, b, n=1):
        global t
        assert t.count(a) == n, (t.count(a), a[:80])
        t = t.replace(a, b)
    sub("""    float* sx, * sy;       /* cull: screen position per vertex */
    int32_t* ix, * iy;     /* rounded to the sample grid */
    int32_t* flags;        /* outside x+ x- y+ y- z+ z- <<7..2, w > 0 <<1 */
""", """    uint64_t* sxy;         /* cull: screen position x, y per vertex (two floats) */
    uint64_t* ixy;         /* the same, rounded to the sample grid */
    int32_t* flags;        /* outside x+ x- y+ y- z+ z- <<7..2, w > 0 <<1 */
    float* px, * py, * pz; /* #411: skinned positions as the skin left them, for the cull */
    uint32_t soa_tab, soa_n;   /* the table they stand for (0 = none) and how many */
""")
    # skin
    a = t.index('    for (unsigned v = 0; v < nv; v++, in += stride, w += 8) {\n        __m256 f = _mm256_broadcast_ss')
    b = t.index('    const uint32_t r4 = reg(c, 4), r6 = reg(c, 6);\n    wr32(ls + ctx + C_FREE, r4 > r6 ? r6 : r4);')
    t = t[:a] + """    unsigned v = 0;
    if (!outfmt) {   /* positions only: one at a time is quicker */
        const __m128i expand = _mm_setr_epi8(1, 0, -1, -1, 3, 2, -1, -1, 5, 4, -1, -1, -1, -1, -1, -1);
        const __m128 fix = _mm_set1_ps(1.0f / 16384.0f), one = _mm_set1_ps(1.0f);
        const Pal* P = s->palette;
        for (; v < nv; v++, in += stride, w += 8) {
            __m256 f = _mm256_broadcast_ss(&s_weight[w[0]]);
            __m256 a = _mm256_mul_ps(f, P[w[1]].a), b = _mm256_mul_ps(f, P[w[1]].b);
            for (int k = 1; k < 4; k++) {
                f = _mm256_broadcast_ss(&s_weight[w[k * 2]]);
                a = _mm256_fmadd_ps(f, P[w[k * 2 + 1]].a, a);
                b = _mm256_fmadd_ps(f, P[w[k * 2 + 1]].b, b);
            }
            const __m128 p = _mm_mul_ps(_mm_cvtepi32_ps(_mm_add_epi32(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)in), expand), off)), fix);
            const __m128 r = _mm_fmadd_ps(_mm_shuffle_ps(p, p, 0x00), _mm256_castps256_ps128(a), _mm_fmadd_ps(_mm_shuffle_ps(p, p, 0x55), _mm256_extractf128_ps(a, 1),
                             _mm_mul_ps(_mm_shuffle_ps(p, p, 0xAA), _mm256_castps256_ps128(b))));
            _mm_storeu_si128((__m128i*)(tab + (size_t)v * 16), bswap32x4(_mm_castps_si128(_mm_blend_ps(_mm_add_ps(r, _mm256_extractf128_ps(b, 1)), one, 8))));
        }
    } else alloc_verts(s);
    for (; v + 8 <= nv; v += 8, in += stride * 8, w += 64)
        skin8(s, in, w, stride, off, flavor, outfmt, tab + (size_t)v * 16, outfmt ? packed + v * 2 : NULL, v);
    if (v < nv) {   /* the last ones through buffers, so nothing past the end is read or written */
        uint8_t bin[8 * 12 + 16] = { 0 }, bw[64] = { 0 };
        _Alignas(32) uint8_t bt[128]; uint32_t bp[16];
        const unsigned n = nv - v;
        memcpy(bin, in, n * stride); memcpy(bw, w, n * 8);
        skin8(s, bin, bw, stride, off, flavor, outfmt, bt, bp, v);
        memcpy(tab + (size_t)v * 16, bt, n * 16);
        if (outfmt) memcpy(packed + v * 2, bp, n * 8);
    }
    s->soa_tab = rd32(ls + ctx + C_POS) & LS_MASK; s->soa_n = outfmt ? nv : 0;
""" + t[b:]
    sub("""    const __m128i expand = _mm_setr_epi8(1, 0, -1, -1, 3, 2, -1, -1, 5, 4, -1, -1, -1, -1, -1, -1);
    const __m128 one = _mm_set1_ps(1.0f), fix = _mm_set1_ps(1.0f / 16384.0f);
    const Pal* P = s->palette;
""", "")
    # helpers: drop the one-vertex versions, add the wide ones
    a = t.index('/* Format 9: 10 + 10 bits for two axes')
    b = t.index('/* func 0xA0F8: r3 ctx, r4 palette')
    t = t[:a] + r"""static void alloc_verts(State* s)
{
    if (s->sxy) return;
    const size_t n = CULL_MAX_VERTS + 8;
    uint8_t* b = (uint8_t*)_aligned_malloc(n * 32, 64);
    s->sxy = (uint64_t*)b; s->ixy = (uint64_t*)(b + n * 8); s->flags = (int32_t*)(b + n * 16);
    s->px = (float*)(b + n * 20); s->py = (float*)(b + n * 24); s->pz = (float*)(b + n * 28);
}

/* #411: eight vertexes at a time, one register per component. */
typedef struct { __m256 x, y, z; } V3;

static inline __m256 two(const void* lo, const void* hi)
{
    return _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps((const float*)lo)), _mm_loadu_ps((const float*)hi), 1);
}

/* column at byte offset o of eight blended matrixes, 32 bytes apart */
static inline V3 column(const uint8_t* m)
{
    const __m256 r0 = two(m, m + 128), r1 = two(m + 32, m + 160), r2 = two(m + 64, m + 192), r3 = two(m + 96, m + 224);
    const __m256 a = _mm256_unpacklo_ps(r0, r1), b = _mm256_unpacklo_ps(r2, r3);
    const __m256 c = _mm256_unpackhi_ps(r0, r1), d = _mm256_unpackhi_ps(r2, r3);
    return (V3){ _mm256_shuffle_ps(a, b, 0x44), _mm256_shuffle_ps(a, b, 0xEE), _mm256_shuffle_ps(c, d, 0x44) };
}

static inline V3 mul33(V3 v, V3 c0, V3 c1, V3 c2)
{
    return (V3){ _mm256_fmadd_ps(v.x, c0.x, _mm256_fmadd_ps(v.y, c1.x, _mm256_mul_ps(v.z, c2.x))),
                 _mm256_fmadd_ps(v.x, c0.y, _mm256_fmadd_ps(v.y, c1.y, _mm256_mul_ps(v.z, c2.y))),
                 _mm256_fmadd_ps(v.x, c0.z, _mm256_fmadd_ps(v.y, c1.z, _mm256_mul_ps(v.z, c2.z))) };
}

static inline V3 cross8(V3 a, V3 b)
{
    return (V3){ _mm256_fmsub_ps(a.y, b.z, _mm256_mul_ps(a.z, b.y)), _mm256_fmsub_ps(a.z, b.x, _mm256_mul_ps(a.x, b.z)),
                 _mm256_fmsub_ps(a.x, b.y, _mm256_mul_ps(a.y, b.x)) };
}

/* 1 / sqrt(max(v, 1e-20)), one Newton step */
static inline __m256 rsqrt8(__m256 v)
{
    const __m256 e = _mm256_rsqrt_ps(v);
    return _mm256_mul_ps(e, _mm256_sub_ps(_mm256_set1_ps(1.5f), _mm256_mul_ps(_mm256_mul_ps(_mm256_set1_ps(0.5f), v), _mm256_mul_ps(e, e))));
}

/* Format 9: 10 + 10 bits for two axes, then the axis the third goes on, its sign. */
static inline V3 unit8(__m256i a)
{
    const __m256i ten = _mm256_set1_epi32(0x3FF);
    const __m256 k1 = _mm256_set1_ps(11595.62109375f / 8388608.0f), k0 = _mm256_set1_ps(11595.62109375f - 11596.328125f);
    const __m256 x = _mm256_fmadd_ps(_mm256_cvtepi32_ps(_mm256_and_si256(_mm256_srli_epi32(a, 14), ten)), k1, k0);
    const __m256 y = _mm256_fmadd_ps(_mm256_cvtepi32_ps(_mm256_and_si256(_mm256_srli_epi32(a, 4), ten)), k1, k0);
    const __m256 r = _mm256_max_ps(_mm256_fnmadd_ps(y, y, _mm256_fnmadd_ps(x, x, _mm256_set1_ps(1.0f))), _mm256_set1_ps(1e-20f));
    /* bit 0 clear: negative */
    const __m256 sign = _mm256_castsi256_ps(_mm256_slli_epi32(_mm256_andnot_si256(a, _mm256_set1_epi32(1)), 31));
    const __m256 z = _mm256_xor_ps(_mm256_mul_ps(r, rsqrt8(r)), sign);
    /* bits 2-3: 0 the third axis is x, 1 it is y, else z */
    const __m256 hi = _mm256_castsi256_ps(_mm256_slli_epi32(a, 28));   /* sign = bit 3 */
    const __m256 any = _mm256_castsi256_ps(_mm256_cmpgt_epi32(_mm256_and_si256(a, _mm256_set1_epi32(12)), _mm256_setzero_si256()));
    return (V3){ _mm256_blendv_ps(z, x, any), _mm256_blendv_ps(_mm256_blendv_ps(x, z, any), y, hi), _mm256_blendv_ps(y, z, hi) };
}

/* unit length, then X11Y11Z10N: floor of the scaled value; big-endian */
static inline __m256i norm_pack8(V3 v)
{
    const __m256 l = _mm256_max_ps(_mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(v.x, v.x), _mm256_mul_ps(v.y, v.y)), _mm256_mul_ps(v.z, v.z)), _mm256_set1_ps(1e-20f));
    const __m256 e = rsqrt8(l);
#define Q(c, scale, bias, steps) _mm256_cvttps_epi32(_mm256_floor_ps(_mm256_mul_ps(_mm256_fmadd_ps(_mm256_mul_ps(c, e), _mm256_set1_ps(scale), _mm256_set1_ps(bias)), _mm256_set1_ps(steps))))
    const __m256i x = _mm256_and_si256(Q(v.x, 0.99951172f, -0.00048828125f, 1024.0f), _mm256_set1_epi32(0x7FF));
    const __m256i y = _mm256_and_si256(Q(v.y, 0.99951172f, -0.00048828125f, 1024.0f), _mm256_set1_epi32(0x7FF));
    const __m256i z = Q(v.z, 0.99902344f, -0.0009765625f, 512.0f);
#undef Q
    return _mm256_or_si256(_mm256_or_si256(x, _mm256_slli_epi32(y, 11)), _mm256_slli_epi32(z, 22));
}

static inline __m256i swap8(void)
{
    return _mm256_broadcastsi128_si256(_mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
}

/* tab: 16 bytes per vertex, packed: normal and tangent words (big-endian), v: number of the first vertex */
static void skin8(State* s, const uint8_t* in, const uint8_t* w, unsigned stride, __m128i off, unsigned flavor, unsigned outfmt,
                  uint8_t* tab, uint32_t* packed, unsigned v)
{
    const Pal* P = s->palette;
    _Alignas(32) __m256 A[8], B[8];
    for (int i = 0; i < 8; i++, w += 8) {
        __m256 f = _mm256_broadcast_ss(&s_weight[w[0]]);
        __m256 a = _mm256_mul_ps(f, P[w[1]].a), b = _mm256_mul_ps(f, P[w[1]].b);
        for (int k = 1; k < 4; k++) {
            f = _mm256_broadcast_ss(&s_weight[w[k * 2]]);
            a = _mm256_fmadd_ps(f, P[w[k * 2 + 1]].a, a);
            b = _mm256_fmadd_ps(f, P[w[k * 2 + 1]].b, b);
        }
        A[i] = a; B[i] = b;
    }
    const V3 c0 = column((const uint8_t*)A), c1 = column((const uint8_t*)A + 16), c2 = column((const uint8_t*)B), c3 = column((const uint8_t*)B + 16);
    /* x | y << 16, z, normal, tangent */
    const __m256i order = _mm256_broadcastsi128_si256(_mm_setr_epi8(1, 0, 3, 2, 5, 4, -1, -1, 8, 7, 6, -1, 11, 10, 9, -1));
#define IN(i) _mm256_shuffle_epi8(_mm256_castps_si256(two(in + (i) * stride, in + ((i) + 4) * stride)), order)
    const __m256i i0 = IN(0), i1 = IN(1), i2 = IN(2), i3 = IN(3);
#undef IN
    const __m256i u0 = _mm256_unpacklo_epi32(i0, i1), u1 = _mm256_unpacklo_epi32(i2, i3);
    const __m256i xy = _mm256_unpacklo_epi64(u0, u1), zz = _mm256_unpackhi_epi64(u0, u1);
    const __m256 fix = _mm256_set1_ps(1.0f / 16384.0f);
    const __m256i ox = _mm256_broadcastd_epi32(off), oy = _mm256_broadcastd_epi32(_mm_shuffle_epi32(off, 0x55)), oz = _mm256_broadcastd_epi32(_mm_shuffle_epi32(off, 0xAA));
    const V3 p = { _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_add_epi32(_mm256_and_si256(xy, _mm256_set1_epi32(0xFFFF)), ox)), fix),
                   _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_add_epi32(_mm256_srli_epi32(xy, 16), oy)), fix),
                   _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_add_epi32(zz, oz)), fix) };
    V3 q = mul33(p, c0, c1, c2);
    q.x = _mm256_add_ps(q.x, c3.x); q.y = _mm256_add_ps(q.y, c3.y); q.z = _mm256_add_ps(q.z, c3.z);
    _mm256_storeu_ps(s->px + v, q.x); _mm256_storeu_ps(s->py + v, q.y); _mm256_storeu_ps(s->pz + v, q.z);
    const __m256i swap = swap8();
    {   /* back to x y z 1 per vertex */
        const __m256i a = _mm256_castps_si256(_mm256_unpacklo_ps(q.x, q.y)), b = _mm256_castps_si256(_mm256_unpackhi_ps(q.x, q.y));
        const __m256 one = _mm256_set1_ps(1.0f);
        const __m256i c = _mm256_castps_si256(_mm256_unpacklo_ps(q.z, one)), d = _mm256_castps_si256(_mm256_unpackhi_ps(q.z, one));
#define OUT(i, r) do { const __m256i o = _mm256_shuffle_epi8(r, swap); _mm_storeu_si128((__m128i*)(tab + (i) * 16), _mm256_castsi256_si128(o)); \
                       _mm_storeu_si128((__m128i*)(tab + (i) * 16 + 64), _mm256_extracti128_si256(o, 1)); } while (0)
        OUT(0, _mm256_unpacklo_epi64(a, c)); OUT(1, _mm256_unpackhi_epi64(a, c));
        OUT(2, _mm256_unpacklo_epi64(b, d)); OUT(3, _mm256_unpackhi_epi64(b, d));
#undef OUT
    }
    if (!outfmt) return;
    const __m256i u2 = _mm256_unpackhi_epi32(i0, i1), u3 = _mm256_unpackhi_epi32(i2, i3);
    const V3 n = unit8(_mm256_unpacklo_epi64(u2, u3)), t = unit8(_mm256_unpackhi_epi64(u2, u3));
    const V3 nn = flavor == 3 ? mul33(n, cross8(c1, c2), cross8(c2, c0), cross8(c0, c1)) : mul33(n, c0, c1, c2);
    const __m256i np = _mm256_shuffle_epi8(norm_pack8(nn), swap), tp = _mm256_shuffle_epi8(norm_pack8(mul33(t, c0, c1, c2)), swap);
    const __m256i lo = _mm256_unpacklo_epi32(np, tp), hi = _mm256_unpackhi_epi32(np, tp);
    _mm256_storeu_si256((__m256i*)packed, _mm256_permute2x128_si256(lo, hi, 0x20));
    _mm256_storeu_si256((__m256i*)(packed + 8), _mm256_permute2x128_si256(lo, hi, 0x31));
}

""" + t[b:]
    sub('static float s_unit[1024];    /* format 9 component -> float */\n', '')
    sub('/* The SPU builds 1.0 + k*2^-23 and does a fused mul-add with 0x46352E7C / 0xC6353150;\n * k * c1 + c0 is the same value. */\n', '')
    sub('    for (int i = 0; i < 1024; i++) s_unit[i] = (float)((double)i * (11595.62109375 / 8388608.0) + (11595.62109375 - 11596.328125));\n', '')
    sub('/* Format 9: 10 + 10 bits for two axes, then the axis the third goes on, its sign. */',
        '/* Format 9: 10 + 10 bits for two axes, then the axis the third goes on, its sign.\n'
        ' * The SPU builds 1.0 + k*2^-23 and does a fused mul-add with 0x46352E7C / 0xC6353150; k * k1 + k0 is the same value. */')
    # compress: whole-register copies
    sub("""            memcpy(o, tab, 12);
            wr32(o + 12, packed[0]);
            wr32(o + 16, packed[1]);
""", """            _mm_storeu_si128((__m128i*)o, _mm_loadu_si128((const __m128i*)tab));
            memcpy(o + 12, packed, 8);
""")
    # cull, vertex half
    sub('    const uint8_t* p = ls + (rd32(c + C_POS) & LS_MASK);\n    for (unsigned v = 0; v < nv; v += 8, p += 128) {\n',
        '    const uint32_t from = rd32(c + C_POS) & LS_MASK;\n    const uint8_t* p = ls + from;\n    const int kept = s->soa_n == nv && s->soa_tab == from && nv;\n'
        '    for (unsigned v = 0; v < nv; v += 8, p += 128) {\n        __m256 x, y, z;\n        if (kept) { x = _mm256_loadu_ps(s->px + v); y = _mm256_loadu_ps(s->py + v); z = _mm256_loadu_ps(s->pz + v); }\n        else {\n')
    sub('        const __m256 x = _mm256_shuffle_ps(t0, t2, 0x44), y = _mm256_shuffle_ps(t0, t2, 0xEE), z = _mm256_shuffle_ps(t1, t3, 0x44);\n',
        '        x = _mm256_shuffle_ps(t0, t2, 0x44); y = _mm256_shuffle_ps(t0, t2, 0xEE); z = _mm256_shuffle_ps(t1, t3, 0x44);\n        }\n')
    sub("""        _mm256_storeu_ps(s->sx + v, sx);
        _mm256_storeu_ps(s->sy + v, sy);
        _mm256_storeu_si256((__m256i*)(s->flags + v), _mm256_castps_si256(f));
""", """        _mm256_storeu_si256((__m256i*)(s->flags + v), _mm256_castps_si256(f));
#define PAIRS(d, a, b) do { const __m256i l_ = _mm256_unpacklo_epi32(a, b), h_ = _mm256_unpackhi_epi32(a, b); \\
        _mm256_storeu_si256((__m256i*)(d), _mm256_permute2x128_si256(l_, h_, 0x20)); _mm256_storeu_si256((__m256i*)((d) + 4), _mm256_permute2x128_si256(l_, h_, 0x31)); } while (0)
        PAIRS(s->sxy + v, _mm256_castps_si256(sx), _mm256_castps_si256(sy));
""")
    sub("""        _mm256_storeu_si256((__m256i*)(s->ix + v), _mm256_cvttps_epi32(_mm256_min_ps(_mm256_fmadd_ps(sx, SPLAT(step), SPLAT(0.5f)), top)));
        _mm256_storeu_si256((__m256i*)(s->iy + v), _mm256_cvttps_epi32(_mm256_min_ps(_mm256_fmadd_ps(sy, SPLAT(step), SPLAT(0.5f)), top)));
""", """        PAIRS(s->ixy + v, _mm256_cvttps_epi32(_mm256_min_ps(_mm256_fmadd_ps(sx, SPLAT(step), SPLAT(0.5f)), top)),
              _mm256_cvttps_epi32(_mm256_min_ps(_mm256_fmadd_ps(sy, SPLAT(step), SPLAT(0.5f)), top)));
#undef PAIRS
""")
    a = t.index('    if (!s->sx) {'); b = t.index('    cull_vertices(s, ls, ctx,')
    t = t[:a] + '    alloc_verts(s);\n' + t[b:]
    sub('    const float* sx = s->sx, * sy = s->sy;\n    const int32_t* ix = s->ix, * iy = s->iy, * fl = s->flags;\n',
        '    const uint64_t* sxy = s->sxy, * ixy = s->ixy;\n    const int32_t* fl = s->flags;\n    const __m128 flips = _mm_castsi128_ps(_mm_cvtsi32_si128((int)flip)), zero = _mm_setzero_ps();\n')
    a = t.index('            const float ax = sx[i0], ay = sy[i0];'); b = t.index('        }\n        memcpy(out, in, 4);')
    t = t[:a] + """#define XY(i) _mm_castsi128_ps(_mm_loadl_epi64((const __m128i*)(sxy + (i))))
            const __m128 o = XY(i0), d1 = _mm_sub_ps(XY(i1), o), d2 = _mm_sub_ps(XY(i2), o);
#undef XY
            const __m128 yx = _mm_mul_ss(_mm_movehdup_ps(d1), d2);
            const __m128 area = _mm_xor_ps(_mm_fmsub_ss(d1, _mm_movehdup_ps(d2), yx), flips);
            const uint64_t q0 = ixy[i0], same = (q0 ^ ixy[i1]) | (q0 ^ ixy[i2]);
            drop |= ((uint32_t)same == 0) | ((same >> 32) == 0);
            drop |= backface & _mm_comigt_ss(area, zero);
""" + t[b:]
    # the crowd moves its positions after the skin
    sub('    if (!state()->active) return 0;\n    const unsigned n = (reg(c, 3) + 7) & ~7u;', '    if (!state()->active) return 0;\n    state()->soa_n = 0;\n    const unsigned n = (reg(c, 3) + 7) & ~7u;')
    sub('    s->active = 0;\n', '    s->active = 0; s->soa_n = 0;\n')
    if crlf: t = t.replace('\n', '\r\n')
    wr(f, t); print('edge: done')

# ---- (b) waits in the lifted programs
n = 0
for f in glob.glob(P + r'\nhl\port\spu\nhl_prog_*\spu_recomp.c'):
    t = rd(f)
    if '= spu_il(2400);' not in t or 'nhl_spu_ring_wait' in t: continue
    nl = '\r\n' if '\r\n' in t[:3000] else '\n'
    pat = re.compile(r'(loc_[0-9A-F]{8}:;?\r?\n)(\s+)(_r(\d+)) = spu_ai\(\3, 1\);\r?\n[^\r\n]*= spu_rdch\(ctx, SPU_RdDec\);[^\r\n]*\r?\n\s+(_r\d+) = spu_ceq\(\3, (_r\d+)\);')
    t2, k = pat.subn(lambda m: m.group(1) + m.group(2) + 'if (nhl_spu_ring_wait()) %s = SPU_K(0x95Fu, 0x95Fu, 0x95Fu, 0x95Fu);   /* #411 */' % m.group(3) + nl + m.group(0)[len(m.group(1)):], t)
    want = t.count('= spu_il(2400);')
    print(os.path.basename(os.path.dirname(f)), 'loops', k, 'of', want)
    if not k: continue
    bak(f, os.path.basename(os.path.dirname(f)) + '.spu_recomp.c')
    i = t2.index('#include "spu_recomp.h"'); e = t2.index('\n', i) + 1
    t2 = t2[:e] + 'int nhl_spu_ring_wait(void);   /* #411 */' + nl + t2[e:]
    wr(f, t2); n += k

# ---- the wait itself, and cheap decrementer reads
f = P + r'\ps3recomp\ps3recomp-master\runtime\spu\spu_channels.c'
t = rd(f)
if 'nhl_spu_ring_wait' in t: print('channels: present')
else:
    bak(f)
    crlf = '\r\n' in t[:3000]
    t = t.replace('\r\n', '\n')
    a = 'static void spu_wrch_body(spu_context* ctx, uint32_t channel, u128 value);\n'
    i = t.index(a)
    t = t[:i] + r"""/* [NHL local patch #411] The programs that write drawing commands wait for room in the command ring by reading the
 * decrementer 2400 times (about 8 us on a PS3, 100 us here) and looking again: a core kept busy for nothing.
 * The first few waits in a row are short pauses, after that the thread sleeps. NHL_RING_WAIT=0 = the old loop. */
int nhl_spu_ring_wait(void)
{
    static int s_on = -1;
    static volatile long s_waits, s_sleeps;
    static SPU_THREAD_LOCAL unsigned long long t_last; static SPU_THREAD_LOCAL unsigned t_row;
    if (s_on < 0) { const char* e = getenv("NHL_RING_WAIT"); s_on = e && *e ? atoi(e) : 1; }
    if (!s_on) return 0;
    const unsigned long long t0 = __rdtsc();
    t_row = t0 - t_last < 100000ull ? t_row + 1 : 0;   /* came straight back */
    const long n = _InterlockedIncrement(&s_waits);
#ifdef _WIN32
    static SPU_THREAD_LOCAL HANDLE t_timer;
    if (t_row >= 3) {
        if (!t_timer) {
            t_timer = CreateWaitableTimerExW(NULL, NULL, 0x00000002 /* high resolution */, TIMER_ALL_ACCESS);
            if (!t_timer) t_timer = CreateWaitableTimerW(NULL, TRUE, NULL);
        }
        LARGE_INTEGER due; due.QuadPart = -1000;   /* 100 us */
        if (t_timer && SetWaitableTimer(t_timer, &due, 0, NULL, NULL, FALSE)) WaitForSingleObject(t_timer, INFINITE);
        else Sleep(0);
        _InterlockedIncrement(&s_sleeps);
    } else
#endif
    while (__rdtsc() - t0 < 30000ull) _mm_pause();
    t_last = __rdtsc();
    if (s_on > 1 && n % 10000 == 0) fprintf(stderr, "[SPU] ring waits %ld, slept %ld\n", n, s_sleeps);
    return 1;
}

""" + t[i:]
    a = '    if (__builtin_expect(g_nhl_jobrec == 3, 0) && !channel_is_mfc(channel)) return spu_make_preferred_u32(rp_channel(ctx, 0x10000u | channel));'
    assert t.count(a) == 1
    t = t.replace(a, """#ifdef _WIN32
    if (channel == SPU_RdDec && __builtin_expect(g_nhl_jobrec == 0 && s_tsc.state == 3 && ctx->dec_base_ns, 1)) {   /* #411 */
        const uint64_t e = spu_host_ns() - ctx->dec_base_ns, secs = e / 1000000000ull;
        return spu_make_preferred_u32(ctx->decrementer - (uint32_t)(secs * SPU_DECREMENTER_HZ + ((e % 1000000000ull) * SPU_DECREMENTER_HZ) / 1000000000ull));
    }
#endif
""" + a)
    if crlf: t = t.replace('\n', '\r\n')
    wr(f, t); print('channels: done')
print('wait loops changed:', n)
