# [#409] Cheaper draw recording: python -I nhl_e409.py <port dir>
#  a) pixel programs interned once (FpLay): per draw only the code is compared, constants read by list
#  b) the pipeline found in the pre-pass is reused at execution
#  c) vector copies into upload memory instead of the C runtime's memcpy
#  d) pipeline / viewport / texture table calls that would set the same value are skipped
import sys, os, re, shutil
port = sys.argv[1]
f = os.path.join(port, 'ps3recomp', 'ps3recomp-master', 'libs', 'video', 'rsx_d3d12_backend.c')
raw = open(f, 'rb').read().decode('latin-1')
crlf = '\r\n' in raw
s = raw.replace('\r\n', '\n')
if '[#409]' in s:
    sys.exit('already done')
bak = os.path.join(port, 'runs', 'before_409'); os.makedirs(bak, exist_ok=True)
shutil.copy2(f, os.path.join(bak, 'rsx_d3d12_backend.c'))

def rep(old, new, n=1):
    global s
    c = s.count(old)
    if c != n:
        sys.exit('expected %d, found %d: %s' % (n, c, old[:120]))
    s = s.replace(old, new)

# ---- record fields
rep("    u32 fp_snap_len;\n", """    u32 fp_snap_len;
    const struct FpLay* fp_lay;         /* [#409] the interned program, NULL = fp_snap is a copy of its own */
    ID3D12PipelineState* pso_pre;       /* [#409] pipeline found by the pre-pass (NULL = look again) */
    u32 pso_pre_key; int pso_pre_exp;
""")

# ---- a) interned programs
rep("static void fp_snapshot(D3D12DrawRecord* dr)\n{\n    dr->fp_snap = NULL; dr->fp_snap_len = 0;\n", r"""/* [#409] A game has a few hundred pixel programs, but it streams them through VRAM and patches
 * constants into them, so every draw walked its program up to four times (size, code hash,
 * constant count, constants). Each distinct program is now kept once with its size, hash and
 * constant positions; a draw compares the code words only (constants cannot move them) and reads
 * its constants through the list. Entries are never changed or freed. NHL_FP_LAY=0 = old path. */
#include <tmmintrin.h>
typedef struct FpLay {
    struct FpLay* next;
    u8* code;                 /* the program as first seen, with the 256-byte tail */
    u32 size, len, hash;      /* bytes to END, bytes stored, rsx_fp_code_hash_size's value */
    int nk;                   /* constants (<= 256) */
    u32 nrun;
    u16 (*run)[2];            /* code between constants: offset, length in 16-byte blocks */
    u16 koff[256];            /* constant i's block */
} FpLay;
static const FpLay* s_fp_lay_cur;   /* set with s_fp_snap_cur */
static u32 s_fplay_n;
static inline int fp_lay_same(const FpLay* L, const u8* src)
{
    const u8* c = L->code;
    for (u32 r = 0; r < L->nrun; r++) {
        const u32 a = L->run[r][0], e = a + L->run[r][1];
        __m128i d = _mm_setzero_si128();
        for (u32 b = a; b < e; b++)
            d = _mm_or_si128(d, _mm_xor_si128(_mm_loadu_si128((const __m128i*)(c + b * 16u)),
                                              _mm_loadu_si128((const __m128i*)(src + b * 16u))));
        if (_mm_movemask_epi8(_mm_cmpeq_epi8(d, _mm_setzero_si128())) != 0xFFFF) return 0;
    }
    return 1;
}
/* rsx_fp_extract_consts through the list: half-word swapped floats, a non-finite one reads 0 */
__attribute__((target("ssse3"))) static void fp_lay_consts(const FpLay* L, const u8* src, float* out)
{
    extern unsigned long long g_rsx_fp_nonfinite_constants;
    const __m128i sw = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
    const __m128 lim = _mm_set1_ps(3.0e38f), nosign = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
    for (int i = 0; i < L->nk; i++) {
        const __m128 v = _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(src + L->koff[i] * 16u)), sw));
        const __m128 ok = _mm_cmple_ps(_mm_and_ps(v, nosign), lim);
        const int m = _mm_movemask_ps(ok);
        if (m != 15) g_rsx_fp_nonfinite_constants += 4u - (unsigned)__builtin_popcount((unsigned)m);
        _mm_storeu_ps(out + i * 4, _mm_and_ps(v, ok));
    }
}
static const FpLay* fp_lay_find(const u8* src)
{
    static FpLay* heads[1024];
    static struct { const u8* src; const FpLay* lay; } at[8192];
    static int on = -1;
    if (on < 0) { const char* e = getenv("NHL_FP_LAY"); on = (e && *e == '0') ? 0 : 1; }
    if (!on) return NULL;
    const u32 h = (u32)(((u64)(uintptr_t)src >> 4) * 0x9E3779B97F4A7C15ull >> 51);
    const FpLay* L = at[h].lay;
    if (!(L && at[h].src == src && fp_lay_same(L, src))) {
        /* by the first instruction: a program whose code matches a known one is that one */
        u64 w0, w1; memcpy(&w0, src, 8); memcpy(&w1, src + 8, 8);
        const u32 hh = (u32)(((w0 ^ (w1 * 0xBF58476D1CE4E5B9ull)) * 0x9E3779B97F4A7C15ull) >> 54);
        FpLay* prev = NULL; L = NULL;
        for (FpLay* p = heads[hh]; p; prev = p, p = p->next)
            if (fp_lay_same(p, src)) {
                if (prev) { prev->next = p->next; p->next = heads[hh]; heads[hh] = p; }   /* used now: first next time */
                L = p; break; }
        if (!L) {
            u32 size = 0;
            const u32 hash = rsx_fp_code_hash_size(src, FP_MAX_BYTES, &size);
            if (!size) return NULL;
            if (s_fplay_n >= 4096u) return NULL;
            u32 len = size + 256u; if (len > FP_MAX_BYTES) len = FP_MAX_BYTES;   /* tail: see fp_snapshot */
            FpLay* n = (FpLay*)calloc(1, sizeof *n);
            u8* code = (u8*)malloc(len);
            u16 (*run)[2] = (u16 (*)[2])malloc(257u * 4u);
            if (!n || !code || !run) { free(n); free(code); free(run); return NULL; }
            memcpy(code, src, len);
            n->code = code; n->run = run; n->size = size; n->len = len; n->hash = hash;
            u32 b = 0, start = 0; int k = 0;
            while (b * 16u < size) {   /* the same walk as rsx_fp_code_hash_size */
                const u8* w = code + b * 16u; int has = 0;
                for (int q = 1; q < 4; q++)
                    if ((rsx_fp_read_word(w + q * 4) & 3u) == 2u) has = 1;   /* FP_REG_TYPE_CONST */
                b++;
                if (has && b * 16u < size) {
                    if (k == 256) { k = 257; break; }
                    run[k][0] = (u16)start; run[k][1] = (u16)(b - start);
                    n->koff[k++] = (u16)b++;
                    start = b;
                }
            }
            static float chk[4 * 300];
            if (k > 256 || k != rsx_fp_extract_consts(code, len, chk, 300)) {   /* too many (baked mode), or an odd end */
                free(n); free(code); free(run); return NULL; }
            n->nrun = (u32)k;
            if (b > start) { run[k][0] = (u16)start; run[k][1] = (u16)(b - start); n->nrun++; }
            n->nk = k;
            n->next = heads[hh]; heads[hh] = n; s_fplay_n++;
            L = n;
        }
        at[h].src = src; at[h].lay = L;
    }
    /* a program that needs its constants baked in keeps a copy of its own per draw */
    for (int i = 0; i < s_fp_force_baked_n; i++) if (s_fp_force_baked[i] == (L->hash ^ 0x9E3779B9u)) return NULL;
    return L;
}
/* [#409] Copy into upload memory. The runtime's memcpy picks string moves for these sizes, which
 * are slow into write-combined memory; both sides here are plain 32-byte moves. */
#include <immintrin.h>
__attribute__((target("avx"))) static void up_copy(void* dst, const void* src, size_t n)
{
    u8* d = (u8*)dst; const u8* s = (const u8*)src;
    if (n < 32) { memcpy(d, s, n); return; }
    const __m256i head = _mm256_loadu_si256((const __m256i*)s);
    const __m256i tail = _mm256_loadu_si256((const __m256i*)(s + n - 32));
    u8* const end = d + n;
    _mm256_storeu_si256((__m256i*)d, head);
    const size_t a = 32u - ((uintptr_t)d & 31u); d += a; s += a;
    for (; d + 128 <= end; d += 128, s += 128) {
        const __m256i x0 = _mm256_loadu_si256((const __m256i*)s), x1 = _mm256_loadu_si256((const __m256i*)(s + 32));
        const __m256i x2 = _mm256_loadu_si256((const __m256i*)(s + 64)), x3 = _mm256_loadu_si256((const __m256i*)(s + 96));
        _mm256_store_si256((__m256i*)d, x0); _mm256_store_si256((__m256i*)(d + 32), x1);
        _mm256_store_si256((__m256i*)(d + 64), x2); _mm256_store_si256((__m256i*)(d + 96), x3);
    }
    for (; d + 32 <= end; d += 32, s += 32) _mm256_store_si256((__m256i*)d, _mm256_loadu_si256((const __m256i*)s));
    _mm256_storeu_si256((__m256i*)(end - 32), tail);
}
static void fp_snapshot(D3D12DrawRecord* dr)
{
    dr->fp_snap = NULL; dr->fp_snap_len = 0; dr->fp_lay = NULL; dr->pso_pre = NULL;
""")
rep("""    const u8* src = vm_base + off;
    static struct { const u8* src; const u8* copy;""", """    const u8* src = vm_base + off;
    { const FpLay* L = fp_lay_find(src);   /* [#409] */
      if (L) { dr->fp_lay = L; dr->fp_snap = L->code; dr->fp_snap_len = L->len; return; } }
    static struct { const u8* src; const u8* copy;""")

rep("""    FpMemo* me = NULL;
    if (s_memo_on && s_fp_snap_cur && fpuc == s_fp_snap_cur)
""", """    FpMemo* me = NULL; FpMemo lay_me;
    if (s_fp_lay_cur && fpuc == s_fp_lay_cur->code) {   /* [#409] known since the program was first seen */
        lay_me.usz = s_fp_lay_cur->size; lay_me.k = s_fp_lay_cur->nk; lay_me.code = s_fp_lay_cur->hash; me = &lay_me;
    } else
    if (s_memo_on && s_fp_snap_cur && fpuc == s_fp_snap_cur)
""")
rep("s_fp_snap_cur = dr->fp_snap; s_fp_snap_cur_len = dr->fp_snap_len;",
    "s_fp_snap_cur = dr->fp_snap; s_fp_snap_cur_len = dr->fp_snap_len; s_fp_lay_cur = dr->fp_lay;", 2)
rep("s_fp_snap_cur = NULL; s_fp_snap_cur_len = 0;", "s_fp_snap_cur = NULL; s_fp_snap_cur_len = 0; s_fp_lay_cur = NULL;")
rep("            if (dr->fp_snap && dr->fp_snap_len) {\n                /* [NHL local patch #187]", """            if (dr->fp_lay && vm_base && foff != 0xFFFFFFFFu)   /* [#409] */
                fp_lay_consts(dr->fp_lay, vm_base + foff, &ts[20]);
            else if (dr->fp_snap && dr->fp_snap_len) {
                /* [NHL local patch #187]""")

# ---- b) pipeline of the pre-pass reused
i = s.index("        if (dr->fp_addr) vp_get_fp_pso(dr->vs_idx, dr->fp_addr, dr->blend_key,")
s = s[:i] + s[i:].replace("        if (dr->fp_addr) vp_get_fp_pso(", "        dr->pso_pre = NULL;\n        if (dr->fp_addr) dr->pso_pre = vp_get_fp_pso(", 1)
j = s.index("        s_fxc_collect = 0;\n", i)
s = s[:j] + "        dr->pso_pre_key = s_fp_last_key; dr->pso_pre_exp = ms_exp(dr, dr->fp_exp32);   /* [#409] */\n" + s[j:]
rep("""                ID3D12PipelineState* dpso =
                    dr->fp_addr ? vp_get_fp_pso(""", """                /* [#409] same draw, same key: only a pipeline the pre-pass could not give is looked up again */
                const int pre_ok = dr->pso_pre && !s_live_cull && !s_live_depth && dr->pso_pre_exp == ms_exp(dr, lexp);
                if (pre_ok) s_fp_last_key = dr->pso_pre_key;
                ID3D12PipelineState* dpso = pre_ok ? dr->pso_pre :
                    dr->fp_addr ? vp_get_fp_pso(""")
old = "fp_shadow_from_draw(dr);   /* #190 */\n                /* [#108]"
rep(old, "if (!dr->pso_pre || s_live_cull || s_live_depth || dr->pso_pre_exp != ms_exp(dr, dr->fp_exp32)) fp_shadow_from_draw(dr);   /* #190 */\n                /* [#108]")

# ---- c) copies
rep("memcpy(dst + a * 128, (const char*)st->vertex_constants + a * 128, (size_t)n * 128u);",
    "up_copy(dst + a * 128, (const char*)st->vertex_constants + a * 128, (size_t)n * 128u);")
rep("            memcpy(half + gdst, vm_base + g0, g1 - g0);\n", "            up_copy(half + gdst, vm_base + g0, g1 - g0);\n")
rep("    memcpy(cb + VP_CB_ATTR_VEC4 * 16, d, sizeof *d);\n", "    up_copy(cb + VP_CB_ATTR_VEC4 * 16, d, sizeof *d);\n")
s, n = re.subn(r'if \(getenv\("BLENDDBG"\)\) \{', 'static int blenddbg = -1; if (blenddbg < 0) blenddbg = getenv("BLENDDBG") ? 1 : 0;\n                if (blenddbg) {', s)
print('BLENDDBG', n)

# ---- d) state that is already set
exec_pso = """                s_d3d.cmd_list->lpVtbl->SetPipelineState(s_d3d.cmd_list,
                                                         dpso ? dpso : vpso);
"""
exec_vp = """                    s_d3d.cmd_list->lpVtbl->RSSetViewports(s_d3d.cmd_list, 1, &dvp);
                    s_d3d.cmd_list->lpVtbl->RSSetScissorRects(s_d3d.cmd_list, 1, &dsc);
"""
exec_tab = """                gh.ptr += (u64)(DRAW_SRV_BASE + dr->srv_win * D3D_TEX_UNITS) * s_d3d.srv_inc;   /* #185 */
                s_d3d.cmd_list->lpVtbl->SetGraphicsRootDescriptorTable(s_d3d.cmd_list, 1, gh);
"""
rep(exec_pso, "@@PSO@@"); rep(exec_vp, "@@VP@@"); rep(exec_tab, "@@TAB@@")
out = []; cnt = [0, 0, 0]
for l in s.split('\n'):
    m = re.match(r'(\s*)((?:s_d3d\.cmd_list|cl)->lpVtbl->(SetPipelineState|RSSetViewports|SetGraphicsRootDescriptorTable|SetGraphicsRootSignature|SetDescriptorHeaps)\(.*)$', l)
    if m:
        k = {'SetPipelineState': 0, 'RSSetViewports': 1}.get(m.group(3), 2); cnt[k] += 1
        l = m.group(1) + ('s_st_pso = NULL; ', 's_st_vp_ok = 0; ', 's_st_tab = ~0ull; ')[k] + m.group(2)
    out.append(l)
s = '\n'.join(out)
print('state sites (pipeline, viewport, table):', cnt)
s = s.replace("@@PSO@@", """                { ID3D12PipelineState* const np = dpso ? dpso : vpso;
                  if (np != s_st_pso) { s_d3d.cmd_list->lpVtbl->SetPipelineState(s_d3d.cmd_list, np); s_st_pso = np; } }
""")
s = s.replace("@@VP@@", """                    static D3D12_VIEWPORT st_vp; static D3D12_RECT st_sc;   /* [#409] */
                    if (!s_st_vp_ok || memcmp(&st_vp, &dvp, sizeof dvp) || memcmp(&st_sc, &dsc, sizeof dsc)) {
                        s_d3d.cmd_list->lpVtbl->RSSetViewports(s_d3d.cmd_list, 1, &dvp);
                        s_d3d.cmd_list->lpVtbl->RSSetScissorRects(s_d3d.cmd_list, 1, &dsc);
                        st_vp = dvp; st_sc = dsc; s_st_vp_ok = 1;
                    }
""")
s = s.replace("@@TAB@@", """                gh.ptr += (u64)(DRAW_SRV_BASE + dr->srv_win * D3D_TEX_UNITS) * s_d3d.srv_inc;   /* #185 */
                if (gh.ptr != s_st_tab) { s_d3d.cmd_list->lpVtbl->SetGraphicsRootDescriptorTable(s_d3d.cmd_list, 1, gh); s_st_tab = gh.ptr; }
""")
# the state variables, right after the record type
k = s.index("} D3D12DrawRecord;\n") + len("} D3D12DrawRecord;\n")
s = s[:k] + """/* [#409] what the open command list has set for guest draws; any other setter forgets it */
static ID3D12PipelineState* s_st_pso; static int s_st_vp_ok; static u64 s_st_tab = ~0ull;
""" + s[k:]
open(f, 'wb').write((s.replace('\n', '\r\n') if crlf else s).encode('latin-1'))
print('ok', f)
