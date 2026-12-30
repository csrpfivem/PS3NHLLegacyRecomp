/* NHL: native AVX2 decompress + skin + cull + compress for the Sony Edge job (SPU program 0x01DBF980,
 * LOCAL_PATCHES #292). On since #404; NHL_EDGE_NATIVE=0 = the lifted code.
 *
 * Replaces funcs 0xA048 (decompress), 0xA0F8 (skin), 0x7010 (index decode, #413), 0x5C08 (cull) and 0x4C70 (compress), about 95%
 * of the job, through hooks in the lifted code (tools/nhl_hooks.py, EDGE*). Index decode, ring alloc
 * and the command hole stay lifted. Rebuilt from the job's code and checked against the NHL_EDGE_DUMP
 * corpus (_port_work/edge: edge_ref.c = plain C version, bench\harness.c, cullsim.py).
 *
 * Handles the one layout the game uses (k_desc, flavors 2/3, output formats 0/1, no custom cull
 * transform); anything else stays on the lifted code and logs an [EDGE-NATIVE] line. Stage 3 only
 * checks the segment and does the bookkeeping; all the work happens at stage 4, because skinned
 * positions are what the cull needs: it reads them from the first uniform table in LS, which is
 * also where a lifted cull would find them. Normals and tangents are only read by compress, so they
 * stay in a per-thread buffer, already packed.
 *
 * Results differ from the SPU's by rounding only: its square roots are table estimates, so about
 * 5% of the packed normals are 1 LSB off, and its 1/w is an estimate too, so now and then a triangle
 * on the edge of a test goes the other way (5 of 216 captured segments, one triangle each). */
#include <immintrin.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LS_MASK 0x3FFFFu

/* ctx (EdgeGeom context in LS, r3) fields used here */
#define C_TAB      0x10    /* uniform table addresses */
#define C_VTX_IN   0x54    /* compress: output start */
#define C_FREE     0x58    /* lowest free LS address */
#define C_POS      0x5C    /* attribute id 1 -> table */
#define C_NRM      0x60
#define C_TAN      0x64
#define C_DESC     0x6C
#define C_CALLBACK 0x7C
#define C_INDEXES  0x50    /* index list */
#define C_WORLD    0xA0    /* local to world, 3x4 */
#define C_VIEWPORT 0xD0    /* u16 x, y, w, h, then two depth limits */
#define C_VIEWPROJ 0xE0
#define C_SCALE    0x120   /* viewport transform */
#define C_OFFSET   0x130
#define C_AA       0x140   /* RSX antialias mode */
#define C_CUSTOM   0x184   /* custom vertex transform */
#define C_SLOTS    0x160   /* table slot -> attribute id */
#define C_NI       0x190   /* index count, u16 */

#define CULL_MAX_VERTS 65536   /* indexes are u16 */

static const uint8_t k_desc[0x30] = {
    0x03,0x0C,0x04,0x00, 0,0,0,0,
    0x00,0x08,0x03,0x01, 0x06,0x00,0x18,0x00,
    0x06,0x09,0x03,0x02, 0x03,0x02,0x00,0x00,
    0x09,0x09,0x03,0x03, 0x03,0x0E,0x00,0x00,
    0x02,0x0E,0x02,0x0E, 0x02,0x0E,0,0, 0,0,0,0, 0,0,0,0 };

/* the crowd's layout: the position only */
static const uint8_t k_desc_pos[0x18] = {
    0x01,0x06,0x02,0x00, 0,0,0,0,
    0x00,0x08,0x03,0x01, 0x06,0x00,0x08,0x00,
    0x02,0x0E,0x02,0x0E, 0x02,0x0E,0,0 };

typedef struct { __m256 a, b; } Pal;   /* columns: a = c0,c1  b = c2,c3 */

typedef struct {
    Pal palette[256];
    uint32_t* packed;      /* normal, tangent per vertex */
    uint32_t capacity;
    uint32_t fixed_lsa;
    unsigned stride;       /* input bytes per vertex */
    int active;
    uint64_t* sxy;         /* cull: screen position x, y per vertex (two floats) */
    uint64_t* ixy;         /* the same, rounded to the sample grid */
    int32_t* flags;        /* outside x+ x- y+ y- z+ z- <<7..2, w > 0 <<1 */
    float* px, * py, * pz; /* #411: skinned positions as the skin left them, for the cull */
    uint32_t soa_tab, soa_n;   /* the table they stand for (0 = none) and how many */
    uint16_t* idx;         /* #413: index decode buffers */
} State;

static _Thread_local State* t_state;
static float s_weight[256];   /* byte -> float */
static int s_on = -1;
static long s_fallbacks;

static void init_index_tables(void);
static void init_tables(void)
{
    init_index_tables();
    for (int i = 0; i < 256; i++) s_weight[i] = (float)i * 0.0039215689f;
}

static int enabled(void)
{
    if (s_on < 0) {
        const char* e = getenv("NHL_EDGE_NATIVE");
        s_on = (e && *e == '0') ? 0 : 1;   /* #404: always on, "0" = the lifted code */
        if (s_on) init_tables();
        if (s_on) fprintf(stderr, "[EDGE-NATIVE] on\n");
    }
    return s_on;
}

static State* state(void)
{
    if (!t_state) {
        t_state = (State*)_aligned_malloc(sizeof(State), 64);
        memset(t_state, 0, sizeof(State));
    }
    return t_state;
}

static inline uint32_t rd32(const uint8_t* p) { return __builtin_bswap32(*(const uint32_t*)p); }
static inline void wr32(uint8_t* p, uint32_t v) { *(uint32_t*)p = __builtin_bswap32(v); }
static inline uint32_t reg(const void* c, unsigned n) { return ((const uint32_t*)c)[n * 4]; }

static int fall_back(const uint8_t* cfg, const char* why)
{
    if (__atomic_fetch_add(&s_fallbacks, 1, __ATOMIC_RELAXED) < 16)
        fprintf(stderr, "[EDGE-NATIVE] lifted: %s, cfg %02X%02X%02X%02X %02X%02X%02X%02X\n", why,
                cfg[0], cfg[1], cfg[2], cfg[3], cfg[4], cfg[5], cfg[6], cfg[7]);
    return 0;
}

/* func 0xA048: r3 ctx, r4 vertexes, r5 fixed offsets, r6/r7 secondary stream. r82 = record (caller). */
static int stage_decompress(const void* c, uint8_t* ls, int crowd)
{
    State* s = state();
    const uint32_t ctx = reg(c, 3) & LS_MASK, rec = reg(c, 82) & LS_MASK;
    const uint8_t* cfg = ls + ctx;
    s->active = 0; s->soa_n = 0;
    if (cfg[0] != (crowd ? 0x81 : 0x83) || cfg[2] != 0xFF || cfg[3] != 0 || cfg[4] > (crowd ? 0 : 1) || cfg[5] != 0xFF || cfg[7] != 0)
        return fall_back(cfg, "config");
    if ((cfg[6] & 15) != 2 && (cfg[6] & 15) != 3) return fall_back(cfg, "skin flavor");
    if (reg(c, 6) || reg(c, 7) || rd32(ls + ctx + C_CALLBACK)) return fall_back(cfg, "secondary stream");
    if (memcmp(ls + (rd32(ls + ctx + C_DESC) & LS_MASK), crowd ? k_desc_pos : k_desc, crowd ? sizeof k_desc_pos : sizeof k_desc)) return fall_back(cfg, "stream layout");
    if (crowd ? !(reg(c, 85) & 0xFF) : !rd32(ls + rec + 0x11C)) return fall_back(cfg, "no skinning");
    if (rd32(ls + ctx + C_SLOTS)) return fall_back(cfg, "tables in use");
    const uint32_t vtx = reg(c, 4) & LS_MASK;
    s->fixed_lsa = reg(c, 5) & LS_MASK;
    s->stride = crowd ? 6 : 12;
    s->active = 1;
    /* what the lifted decode leaves behind for the later stages */
    for (int i = 0; i < (crowd ? 1 : 3); i++) wr32(ls + ctx + C_POS + i * 4, rd32(ls + ctx + C_TAB + i * 4));
    wr32(ls + ctx + C_SLOTS, crowd ? 0x01000000u : 0x01020300u);
    wr32(ls + ctx + C_VTX_IN, vtx);
    wr32(ls + ctx + C_FREE, vtx);
    return 1;
}

static inline __m128i bswap32x4(__m128i v)
{
    return _mm_shuffle_epi8(v, _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
}

static void load_palette(State* s, const uint8_t* src, uint32_t count)
{
    if (!count)   /* the lifted skin returns without touching anything; identity gives the same */
        for (int i = 0; i < 256; i++) {
            s->palette[i].a = _mm256_setr_ps(1, 0, 0, 0, 0, 1, 0, 0);
            s->palette[i].b = _mm256_setr_ps(0, 0, 1, 0, 0, 0, 0, 0);
        }
    for (uint32_t i = 0; i < count && i < 256; i++, src += 0x30) {
        __m128 r0 = _mm_castsi128_ps(bswap32x4(_mm_loadu_si128((const __m128i*)src)));
        __m128 r1 = _mm_castsi128_ps(bswap32x4(_mm_loadu_si128((const __m128i*)(src + 16))));
        __m128 r2 = _mm_castsi128_ps(bswap32x4(_mm_loadu_si128((const __m128i*)(src + 32))));
        __m128 r3 = _mm_setzero_ps();
        _MM_TRANSPOSE4_PS(r0, r1, r2, r3);
        s->palette[i].a = _mm256_set_m128(r1, r0);
        s->palette[i].b = _mm256_set_m128(r3, r2);
    }
}

static void alloc_verts(State* s)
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

/* Format 9: 10 + 10 bits for two axes, then the axis the third goes on, its sign.
 * The SPU builds 1.0 + k*2^-23 and does a fused mul-add with 0x46352E7C / 0xC6353150; k * k1 + k0 is the same value. */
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

/* func 0xA0F8: r3 ctx, r4 palette, r5 palette count, r6 weights (w0 i0 w1 i1 w2 i2 w3 i3). */
static int stage_skin(const void* c, uint8_t* ls)
{
    State* s = state();
    if (!s->active) return 0;
    const uint32_t ctx = reg(c, 3) & LS_MASK, pal = reg(c, 4) & LS_MASK, wgt = reg(c, 6) & LS_MASK;
    const uint8_t* cfg = ls + ctx;
    const unsigned nv = (unsigned)cfg[8] << 8 | cfg[9], flavor = cfg[6] & 15, outfmt = cfg[4];
    const uint32_t count = reg(c, 5);
    const uint8_t* in = ls + (rd32(ls + ctx + C_VTX_IN) & LS_MASK);
    const uint8_t* w = ls + wgt;
    uint8_t* tab = ls + (rd32(ls + ctx + C_POS) & LS_MASK);
    const __m128i off = bswap32x4(_mm_blend_epi32(_mm_loadu_si128((const __m128i*)(ls + s->fixed_lsa)), _mm_setzero_si128(), 8));
    const unsigned stride = s->stride;
    uint32_t* packed = s->packed;
    if (outfmt && s->capacity < nv) {
        free(s->packed);
        s->capacity = (nv + 1023) & ~1023u;
        s->packed = packed = (uint32_t*)malloc(s->capacity * 8);
    }
    load_palette(s, ls + pal, count);
    unsigned v = 0;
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
    const uint32_t r4 = reg(c, 4), r6 = reg(c, 6);
    wr32(ls + ctx + C_FREE, r4 > r6 ? r6 : r4);
    return 1;
}

/* func 0x4C70: r3 ctx. Output goes at the free pointer; pos, then packed normal + tangent. */
static int stage_compress(const void* c, uint8_t* ls)
{
    State* s = state();
    if (!s->active) return 0;
    const uint32_t ctx = reg(c, 3) & LS_MASK;
    const uint8_t* cfg = ls + ctx;
    const unsigned nv = (unsigned)cfg[8] << 8 | cfg[9], outfmt = cfg[4];
    const unsigned stride = outfmt ? 20 : 12;
    const uint32_t out = rd32(ls + ctx + C_FREE);
    const uint8_t* tab = ls + (rd32(ls + ctx + C_POS) & LS_MASK);
    uint8_t* o = ls + (out & LS_MASK);
    if (outfmt) {
        const uint32_t* packed = s->packed;
        for (unsigned v = 0; v < nv; v++, o += 20, tab += 16, packed += 2) {
            _mm_storeu_si128((__m128i*)o, _mm_loadu_si128((const __m128i*)tab));
            memcpy(o + 12, packed, 8);
        }
    } else {
        for (unsigned v = 0; v < nv; v++, o += 12, tab += 16) memcpy(o, tab, 12);
    }
    wr32(ls + ctx + C_VTX_IN, out);
    wr32(ls + ctx + C_FREE, out + ((nv * stride + 15) & ~15u));
    return 1;
}

/* First half of the cull, func 0x5850: world * view-proj, viewport, outside flags for all vertexes. */
static void cull_vertices(State* s, const uint8_t* ls, uint32_t ctx, unsigned nv, float step)
{
    const uint8_t* c = ls + ctx;
    float m[4][4];
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            float v = 0.0f;
            for (int k = 0; k < 3; k++) {
                const uint32_t pu = rd32(c + C_VIEWPROJ + i * 16 + k * 4), wu = rd32(c + C_WORLD + k * 16 + j * 4);
                v += *(const float*)&pu * *(const float*)&wu;
            }
            if (j == 3) { const uint32_t pu = rd32(c + C_VIEWPROJ + i * 16 + 12); v += *(const float*)&pu; }
            m[i][j] = v;
        }
    }
    float scale[3], offset[3];
    for (int i = 0; i < 3; i++) {
        const uint32_t a = rd32(c + C_SCALE + i * 4), b = rd32(c + C_OFFSET + i * 4);
        scale[i] = *(const float*)&a; offset[i] = *(const float*)&b;
    }
    const float x0 = (float)(c[C_VIEWPORT] << 8 | c[C_VIEWPORT + 1]), y0 = (float)(c[C_VIEWPORT + 2] << 8 | c[C_VIEWPORT + 3]);
    const float x1 = x0 + (float)(c[C_VIEWPORT + 4] << 8 | c[C_VIEWPORT + 5]), y1 = y0 + (float)(c[C_VIEWPORT + 6] << 8 | c[C_VIEWPORT + 7]);
    const uint32_t za = rd32(c + C_VIEWPORT + 8), zb = rd32(c + C_VIEWPORT + 12);
    const float z0 = *(const float*)&za, z1 = *(const float*)&zb;
#define SPLAT(v) _mm256_set1_ps(v)
#define FLAG(cmp, bit) _mm256_and_ps(cmp, _mm256_castsi256_ps(_mm256_set1_epi32(bit)))
    const __m256i swap = _mm256_broadcastsi128_si256(_mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
    const uint32_t from = rd32(c + C_POS) & LS_MASK;
    const uint8_t* p = ls + from;
    const int kept = s->soa_n == nv && s->soa_tab == from && nv;
    for (unsigned v = 0; v < nv; v += 8, p += 128) {
        __m256 x, y, z;
        if (kept) { x = _mm256_loadu_ps(s->px + v); y = _mm256_loadu_ps(s->py + v); z = _mm256_loadu_ps(s->pz + v); }
        else {
#define ROW(n) _mm256_castsi256_ps(_mm256_shuffle_epi8(_mm256_loadu2_m128i((const __m128i*)(p + 64 + (n) * 16), (const __m128i*)(p + (n) * 16)), swap))
        const __m256 t0 = _mm256_unpacklo_ps(ROW(0), ROW(1)), t1 = _mm256_unpackhi_ps(ROW(0), ROW(1));
        const __m256 t2 = _mm256_unpacklo_ps(ROW(2), ROW(3)), t3 = _mm256_unpackhi_ps(ROW(2), ROW(3));
#undef ROW
        x = _mm256_shuffle_ps(t0, t2, 0x44); y = _mm256_shuffle_ps(t0, t2, 0xEE); z = _mm256_shuffle_ps(t1, t3, 0x44);
        }
#define XFORM(i) _mm256_fmadd_ps(x, SPLAT(m[i][0]), _mm256_fmadd_ps(y, SPLAT(m[i][1]), _mm256_fmadd_ps(z, SPLAT(m[i][2]), SPLAT(m[i][3]))))
        const __m256 w = XFORM(3);
        /* x * |1/w|; the clamp stands in for the SPU saturating on w = 0 */
        const __m256 inv = _mm256_div_ps(SPLAT(1.0f), _mm256_max_ps(_mm256_andnot_ps(SPLAT(-0.0f), w), SPLAT(1.17549435e-38f)));
        const __m256 sx = _mm256_fmadd_ps(_mm256_mul_ps(XFORM(0), inv), SPLAT(scale[0]), SPLAT(offset[0]));
        const __m256 sy = _mm256_fmadd_ps(_mm256_mul_ps(XFORM(1), inv), SPLAT(scale[1]), SPLAT(offset[1]));
        const __m256 sz = _mm256_fmadd_ps(_mm256_mul_ps(XFORM(2), inv), SPLAT(scale[2]), SPLAT(offset[2]));
#undef XFORM
        const __m256 f = _mm256_or_ps(_mm256_or_ps(_mm256_or_ps(
            FLAG(_mm256_cmp_ps(sx, SPLAT(x1), _CMP_GT_OQ), 0x80) , FLAG(_mm256_cmp_ps(sx, SPLAT(x0), _CMP_LT_OQ), 0x40)),
            _mm256_or_ps(FLAG(_mm256_cmp_ps(sy, SPLAT(y1), _CMP_GT_OQ), 0x20), FLAG(_mm256_cmp_ps(sy, SPLAT(y0), _CMP_LT_OQ), 0x10))),
            _mm256_or_ps(_mm256_or_ps(FLAG(_mm256_cmp_ps(sz, SPLAT(z1 > z0 ? z1 : z0), _CMP_GT_OQ), 0x08), FLAG(_mm256_cmp_ps(sz, SPLAT(z1 > z0 ? z0 : z1), _CMP_LT_OQ), 0x04)),
                         FLAG(_mm256_cmp_ps(w, _mm256_setzero_ps(), _CMP_GT_OQ), 0x02)));
        _mm256_storeu_si256((__m256i*)(s->flags + v), _mm256_castps_si256(f));
#define PAIRS(d, a, b) do { const __m256i l_ = _mm256_unpacklo_epi32(a, b), h_ = _mm256_unpackhi_epi32(a, b); \
        _mm256_storeu_si256((__m256i*)(d), _mm256_permute2x128_si256(l_, h_, 0x20)); _mm256_storeu_si256((__m256i*)((d) + 4), _mm256_permute2x128_si256(l_, h_, 0x31)); } while (0)
        PAIRS(s->sxy + v, _mm256_castps_si256(sx), _mm256_castps_si256(sy));
        /* the SPU saturates here, x86 gives INT_MIN for too big */
        const __m256 top = SPLAT(2147483520.0f);
        PAIRS(s->ixy + v, _mm256_cvttps_epi32(_mm256_min_ps(_mm256_fmadd_ps(sx, SPLAT(step), SPLAT(0.5f)), top)),
              _mm256_cvttps_epi32(_mm256_min_ps(_mm256_fmadd_ps(sy, SPLAT(step), SPLAT(0.5f)), top)));
#undef PAIRS
    }
#undef FLAG
#undef SPLAT
}

/* func 0x7010: r3 ctx, r4 packed index list, unpacked in place (#413). Edge's format, big-endian:
 *   u16 number of values in the delta stream, u16 delta base, u16 bytes in the 1-bit stream, u8 delta width, u8 0
 *   1 bit per new index: 0 = the next number not used yet, 1 = the next value of the delta stream
 *   2 bits per triangle: which edge of the previous one it shares (0: 0 2, 1: 2 1, 2: 1 0), 3 = three new indexes
 *   deltas: each minus the base, added to the value 8 places before. */
static uint8_t s_ones[256][16];                    /* 1 bits of a byte -> places for the next deltas, else zero */
static _Alignas(32) uint8_t s_unpack[17][32];      /* delta width -> bytes of the eight values */
static _Alignas(32) uint32_t s_shift[17][8];
static void init_index_tables(void)
{
    for (int b = 0; b < 256; b++)
        for (int i = 0, n = 0; i < 8; i++) {
            const int on = b >> (7 - i) & 1;
            s_ones[b][i * 2] = on ? (uint8_t)(n * 2) : 0x80; s_ones[b][i * 2 + 1] = on ? (uint8_t)(n * 2 + 1) : 0x80;
            n += on;
        }
    for (int w = 1; w <= 16; w++)
        for (int i = 0; i < 8; i++) {
            const int bit = (i & 3) * w + (i >= 4 ? (4 * w & 7) : 0);   /* upper half: loaded from byte 4w / 8 */
            for (int k = 0; k < 4; k++) s_unpack[w][i * 4 + 3 - k] = (uint8_t)((bit >> 3) + k);
            s_shift[w][i] = (uint32_t)(bit & 7);
        }
}

static int stage_indexes(void* c, uint8_t* ls)
{
    State* s = state();
    const uint32_t ctx = reg(c, 3) & LS_MASK, src = reg(c, 4) & LS_MASK;
    const uint8_t* cfg = ls + ctx, * p = ls + src;
    const unsigned ni = (unsigned)cfg[C_NI] << 8 | cfg[C_NI + 1], tris = ni / 3, format = cfg[6] >> 4;
    if (!ni || (format != 2 && format != 3)) return 0;   /* lifted: nothing to unpack */
    const unsigned n = (unsigned)p[0] << 8 | p[1], ones = (unsigned)p[4] << 8 | p[5], w = p[6];
    const uint16_t base = (uint16_t)(p[2] << 8 | p[3]);
    if (w > 16 || n > ni || ni % 3 || src + 8 + ones + (tris + 3) / 4 + n * w / 8 + 64 > 0x40000u) return fall_back(cfg, "index list");
    if (!s->idx) s->idx = (uint16_t*)_aligned_malloc((65536 + 64) * 2 * 2 + 16384 + 64, 64);
    uint16_t* d = s->idx, * fresh = d + 65536 + 64;
    uint8_t* code = (uint8_t*)(fresh + 65536 + 64);
    const uint8_t* bits1 = p + 8, * bits2 = bits1 + ones, * bits3 = bits2 + (tris * 2 + 7) / 8;

    /* the delta stream */
    if (w) {
        const __m256i sh = _mm256_load_si256((const __m256i*)s_unpack[w]), sl = _mm256_load_si256((const __m256i*)s_shift[w]);
        const __m128i down = _mm_cvtsi32_si128((int)(32 - w)), bias = _mm_set1_epi16((short)base);
        __m128i last = _mm_setzero_si128();
        for (unsigned i = 0; i < n; i += 8, bits3 += w) {
            __m256i v = _mm256_loadu2_m128i((const __m128i*)(bits3 + w / 2), (const __m128i*)bits3);
            v = _mm256_srl_epi32(_mm256_sllv_epi32(_mm256_shuffle_epi8(v, sh), sl), down);
            const __m128i u = _mm_packus_epi32(_mm256_castsi256_si128(v), _mm256_extracti128_si256(v, 1));
            last = _mm_add_epi16(last, _mm_sub_epi16(u, bias));
            _mm_storeu_si128((__m128i*)(d + i), last);
        }
    } else {
        const __m128i bias = _mm_set1_epi16((short)base); __m128i last = _mm_setzero_si128();
        for (unsigned i = 0; i < n; i += 8) { last = _mm_sub_epi16(last, bias); _mm_storeu_si128((__m128i*)(d + i), last); }
    }
    /* how many new indexes the triangles take */
    memcpy(code, bits2, (tris + 3) / 4);
    unsigned count = tris;
    {
        unsigned i = 0, threes = 0; const unsigned whole = tris / 32;
        for (; i < whole; i++) { uint64_t q; memcpy(&q, code + i * 8, 8); threes += (unsigned)__builtin_popcountll(q & (q >> 1) & 0x5555555555555555ull); }
        for (unsigned k = whole * 32; k < tris; k++) threes += (code[k >> 2] >> (6 - (k & 3) * 2) & 3) == 3;
        count += 2 * threes;
    }
    if (count > ni) return fall_back(cfg, "index list");
    /* new indexes in order, big-endian */
    {
        const __m128i iota = _mm_setr_epi16(0, 1, 2, 3, 4, 5, 6, 7);
        const __m128i be = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
        const uint16_t* dp = d; unsigned next = 0;
        for (unsigned i = 0; i < count; i += 8) {
            const unsigned b = i / 8 < ones ? bits1[i / 8] : 0;
            const __m128i m1 = _mm_loadu_si128((const __m128i*)s_ones[b]), m0 = _mm_loadu_si128((const __m128i*)s_ones[b ^ 255]);
            const __m128i a = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)dp), m1);
            const __m128i z = _mm_shuffle_epi8(_mm_add_epi16(iota, _mm_set1_epi16((short)next)), m0);
            _mm_storeu_si128((__m128i*)(fresh + i), _mm_shuffle_epi8(_mm_or_si128(a, z), be));
            const unsigned k = (unsigned)__builtin_popcount(b);
            dp += k; next += 8 - k;
        }
    }
    /* triangles; t = the last one, 16 bits per corner in memory order */
    {
        static const uint8_t first[4] = { 0, 32, 16, 0 }, second[4] = { 32, 16, 0, 0 };
        const uint16_t* q = fresh; uint8_t* out = ls + src; uint64_t t = 0;
        for (unsigned i = 0; i < tris; i++, out += 6) {
            const unsigned k = code[i >> 2] >> (6 - (i & 3) * 2) & 3;
            uint64_t three; memcpy(&three, q, 8);
            const uint64_t one = (t >> first[k] & 0xFFFF) | (t >> second[k] & 0xFFFF) << 16 | three << 32;
            t = k == 3 ? three : one;
            q += k == 3 ? 3 : 1;
            memcpy(out, &t, 4);
            const uint16_t hi = (uint16_t)(t >> 32); memcpy(out + 4, &hi, 2);
        }
    }
    wr32(ls + ctx + C_INDEXES, reg(c, 4));
    wr32(ls + ctx + 0x58, src + (tris + 7) / 8 * 48);   /* end of the memory in use: blocks of 8 triangles */
    return 1;
}

/* func 0x5C08: r3 ctx, r4 mode (1 outside only, 2/3 + one winding), r5 index bias. The index list is
 * compacted in place. Returns the index count in r3. A triangle goes if all its vertexes are outside
 * one plane; if all of them are safely in front of the camera it also goes if it faces away, or if
 * it fits between two sample rows or columns. */
static int stage_cull(void* c, uint8_t* ls)
{
    State* s = state();
    if (!s->active) return 0;
    const uint32_t ctx = reg(c, 3) & LS_MASK, mode = reg(c, 4);
    const uint8_t* cfg = ls + ctx;
    if (mode < 1 || mode > 3) { if (mode) return fall_back(cfg, "cull mode"); return 0; }   /* 0: lifted, no work */
    if (reg(c, 5)) return fall_back(cfg, "index bias");
    if (rd32(ls + ctx + C_CUSTOM)) return fall_back(cfg, "custom transform");
    const unsigned aa = cfg[C_AA];
    if (aa == 5) return fall_back(cfg, "rotated grid");
    alloc_verts(s);
    cull_vertices(s, ls, ctx, (unsigned)cfg[8] << 8 | cfg[9], aa == 3 || aa == 4 ? 2.0f : 1.0f);

    const unsigned format = cfg[6] >> 4;
    const uint32_t list = rd32(ls + ctx + C_INDEXES);
    const unsigned tris = ((unsigned)cfg[C_NI] << 8 | cfg[C_NI + 1]) / 3;
    const int backface = mode != 1;
    const uint32_t flip = (mode == 2 ? 0u : 0x80000000u) ^ (format == 0 || format == 2 ? 0x80000000u : 0u);
    const uint64_t* sxy = s->sxy, * ixy = s->ixy;
    const int32_t* fl = s->flags;
    const __m128 flips = _mm_castsi128_ps(_mm_cvtsi32_si128((int)flip)), zero = _mm_setzero_ps();
    const uint8_t* in = ls + (list & LS_MASK);
    uint8_t* out = ls + (list & LS_MASK);
    for (unsigned t = 0; t < tris; t++, in += 6) {
        const uint32_t i0 = (uint32_t)in[0] << 8 | in[1], i1 = (uint32_t)in[2] << 8 | in[3], i2 = (uint32_t)in[4] << 8 | in[5];
        const int32_t all = fl[i0] & fl[i1] & fl[i2], any = fl[i0] | fl[i1] | fl[i2];
        int drop = (all & 0xFC) != 0;
        if ((all & 2) && !(any & 4)) {
#define XY(i) _mm_castsi128_ps(_mm_loadl_epi64((const __m128i*)(sxy + (i))))
            const __m128 o = XY(i0), d1 = _mm_sub_ps(XY(i1), o), d2 = _mm_sub_ps(XY(i2), o);
#undef XY
            const __m128 yx = _mm_mul_ss(_mm_movehdup_ps(d1), d2);
            const __m128 area = _mm_xor_ps(_mm_fmsub_ss(d1, _mm_movehdup_ps(d2), yx), flips);
            const uint64_t q0 = ixy[i0], same = (q0 ^ ixy[i1]) | (q0 ^ ixy[i2]);
            drop |= ((uint32_t)same == 0) | ((same >> 32) == 0);
            drop |= backface & _mm_comigt_ss(area, zero);
        }
        memcpy(out, in, 4);
        memcpy(out + 4, in + 4, 2);
        out += 6 * !drop;
    }
    const uint32_t count = (uint32_t)((out - (ls + (list & LS_MASK))) / 2);
    ls[ctx + C_NI] = (uint8_t)(count >> 8);
    ls[ctx + C_NI + 1] = (uint8_t)count;
    wr32(ls + ctx + C_FREE, (list + count * 2 + 15) & ~15u);
    ((uint32_t*)c)[3 * 4] = count;
    return 1;
}

/* From the lifted stage functions. c = spu_context (GPRs first). Nonzero: stage done, return. */
int nhl_edge_native(void* c, uint8_t* ls, unsigned stage)
{
    if (!enabled()) return 0;
    switch (stage) {
    case 3: return stage_decompress(c, ls, 0);
    case 4: return stage_skin(c, ls);
    case 5: return stage_indexes(c, ls);
    case 6: return stage_cull(c, ls);
    case 9: return stage_compress(c, ls);
    default: return 0;
    }
}

/* Crowd program 0x01EA4600 (LOCAL_PATCHES #404): the same Edge library, linked 0xEA0 further on. Its
 * one extra step, func 0xBF98, moves the skinned positions to the person's place: r3 count, r4 source,
 * r5 destination, r6 row-major 4x4. Whole groups of 8 vertexes, as the SPU does. */
static int stage_place(const void* c, uint8_t* ls)
{
    if (!state()->active) return 0;
    state()->soa_n = 0;
    const unsigned n = (reg(c, 3) + 7) & ~7u;
    const uint8_t* in = ls + (reg(c, 4) & LS_MASK), * m = ls + (reg(c, 6) & LS_MASK);
    uint8_t* out = ls + (reg(c, 5) & LS_MASK);
    __m128 r0 = _mm_castsi128_ps(bswap32x4(_mm_loadu_si128((const __m128i*)m)));
    __m128 r1 = _mm_castsi128_ps(bswap32x4(_mm_loadu_si128((const __m128i*)(m + 16))));
    __m128 r2 = _mm_castsi128_ps(bswap32x4(_mm_loadu_si128((const __m128i*)(m + 32))));
    __m128 r3 = _mm_castsi128_ps(bswap32x4(_mm_loadu_si128((const __m128i*)(m + 48))));
    _MM_TRANSPOSE4_PS(r0, r1, r2, r3);
    const __m256 c0 = _mm256_broadcast_ps(&r0), c1 = _mm256_broadcast_ps(&r1), c2 = _mm256_broadcast_ps(&r2), c3 = _mm256_broadcast_ps(&r3);
    const __m256i swap = _mm256_broadcastsi128_si256(_mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
    for (unsigned v = 0; v < n; v += 2, in += 32, out += 32) {
        const __m256 p = _mm256_castsi256_ps(_mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i*)in), swap));
        const __m256 q = _mm256_fmadd_ps(_mm256_permute_ps(p, 0x00), c0, _mm256_fmadd_ps(_mm256_permute_ps(p, 0x55), c1,
                         _mm256_fmadd_ps(_mm256_permute_ps(p, 0xAA), c2, _mm256_mul_ps(_mm256_permute_ps(p, 0xFF), c3))));
        _mm256_storeu_si256((__m256i*)out, _mm256_shuffle_epi8(_mm256_castps_si256(q), swap));
    }
    return 1;
}

extern void nhl_edge_seg(const uint8_t* ls, uint32_t lsa);
extern void nhl_edge_snap(const void* regs, const uint8_t* ls, unsigned stage);

/* From the lifted crowd program (tools/nhl_crowd_hooks.py). NHL_CROWD_NATIVE=0 keeps it lifted,
 * NHL_CROWD_DUMP=1 with NHL_EDGE_DUMP=<dir> captures its segments for the bench. */
int nhl_crowd_stage(void* c, uint8_t* ls, unsigned stage)
{
    static int s_mode = -1;
    if (__builtin_expect(s_mode < 0, 0)) {
        const char* n = getenv("NHL_CROWD_NATIVE"), * d = getenv("NHL_CROWD_DUMP");
        s_mode = (enabled() && !(n && *n == '0') ? 1 : 0) | (d && *d == '1' ? 2 : 0);
    }
    if (!s_mode) return 0;
    if (s_mode & 2) {
        if (stage == 2) nhl_edge_seg(ls, reg(c, 4));
        nhl_edge_snap(c, ls, stage);
    }
    if (!(s_mode & 1)) return 0;
    switch (stage) {
    case 3: return stage_decompress(c, ls, 1);
    case 4: return stage_skin(c, ls);
    case 1: return stage_place(c, ls);
    case 5: return stage_indexes(c, ls);
    case 6: return stage_cull(c, ls);
    case 9: return stage_compress(c, ls);
    default: return 0;
    }
}
