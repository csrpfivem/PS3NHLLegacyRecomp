"""#413: native Edge index decode (func 0x7010 of the player program, 0x7EB0 of the crowd's). After nhl_e411.py.
usage: nhl_e413.py <port dir>"""
import sys, os, re, shutil, glob
P = sys.argv[1].rstrip('\\/'); B = P + r'\runs\before_413'
os.makedirs(B, exist_ok=True)
f = P + r'\nhl\port\nhl_edge_native.c'
t = open(f, encoding='latin-1', newline='').read()
if 'stage_indexes' in t: print('edge: present')
else:
    shutil.copy2(f, B)
    crlf = '\r\n' in t[:3000]; t = t.replace('\r\n', '\n')
    def sub(a, b):
        global t
        assert t.count(a) == 1, (t.count(a), a[:80]); t = t.replace(a, b)
    sub('/* func 0x5C08: r3 ctx, r4 mode', r"""/* func 0x7010: r3 ctx, r4 packed index list, unpacked in place (#413). Edge's format, big-endian:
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
        const __m128i iota = _mm_setr_epi16(0, 1, 2, 3, 4, 5, 6, 7), all = _mm_set1_epi8(-1);
        const __m128i be = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
        const uint16_t* dp = d; unsigned next = 0;
        for (unsigned i = 0; i < count; i += 8) {
            const unsigned b = i / 8 < ones ? bits1[i / 8] : 0;
            const __m128i m1 = _mm_loadu_si128((const __m128i*)s_ones[b]), m0 = _mm_loadu_si128((const __m128i*)s_ones[b ^ 255]);
            const __m128i a = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)dp), m1);
            const __m128i z = _mm_shuffle_epi8(_mm_add_epi16(iota, _mm_set1_epi16((short)next)), m0);
            (void)all;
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

/* func 0x5C08: r3 ctx, r4 mode""")
    sub('    uint32_t soa_tab, soa_n;   /* the table they stand for (0 = none) and how many */\n',
        '    uint32_t soa_tab, soa_n;   /* the table they stand for (0 = none) and how many */\n    uint16_t* idx;         /* #413: index decode buffers */\n')
    sub('static void init_tables(void)\n{\n', 'static void init_index_tables(void);\nstatic void init_tables(void)\n{\n    init_index_tables();\n')
    sub('    case 4: return stage_skin(c, ls);\n    case 6: return stage_cull(c, ls);\n', '    case 4: return stage_skin(c, ls);\n    case 5: return stage_indexes(c, ls);\n    case 6: return stage_cull(c, ls);\n')
    sub('    case 1: return stage_place(c, ls);\n', '    case 1: return stage_place(c, ls);\n    case 5: return stage_indexes(c, ls);\n')
    t = t.replace('            (void)all;\n', '').replace(', all = _mm_set1_epi8(-1);', ';')
    sub(' * Replaces funcs 0xA048 (decompress), 0xA0F8 (skin), 0x5C08 (cull) and 0x4C70 (compress), about 95%\n', ' * Replaces funcs 0xA048 (decompress), 0xA0F8 (skin), 0x7010 (index decode, #413), 0x5C08 (cull) and 0x4C70 (compress), about 95%\n')
    if crlf: t = t.replace('\n', '\r\n')
    open(f, 'w', encoding='latin-1', newline='').write(t); print('edge: done')

for f in glob.glob(P + r'\nhl\port\spu\nhl_prog_*\spu_recomp.c'):
    t = open(f, encoding='latin-1', newline='').read()
    a = 'nhl_edge_mark(5); if (nhl_edge_skip()) SPU_RET(ctx);   /* [NHL-EDGE] */'
    if a in t:
        shutil.copy2(f, os.path.join(B, os.path.basename(os.path.dirname(f)) + '.spu_recomp.c'))
        t = t.replace(a, 'nhl_edge_mark(5); if (nhl_edge_skip()) SPU_RET(ctx); if (nhl_edge_native((void*)ctx, ctx->ls, 5)) SPU_RET(ctx);   /* [NHL-EDGE] */')
        open(f, 'w', encoding='latin-1', newline='').write(t); print('hook:', os.path.basename(os.path.dirname(f)))
# the generator, so a re-lift keeps it
f = P + r'\tools\nhl_hooks.py'
if os.path.exists(f):
    t = open(f, encoding='latin-1', newline='').read(); i = t.find('nhl_edge_mark(5)')
    print('hooks script:', repr(t[max(0, i - 80):i + 120]) if i >= 0 else 'stage 5 not found as text')
