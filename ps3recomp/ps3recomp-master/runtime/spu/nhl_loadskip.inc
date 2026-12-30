/* [NHL local patch #395] Loads of SPU program code that nothing reads. The job manager and the animation and audio
 * programs copy whole programs from the EBOOT into local store many hundreds of times a second, but the lifted code
 * never looks at the instructions there. g_nhl_code_span (nhl_code_spans.c, made by tools/nhl_code_spans.py) lists the
 * EA spans that hold nothing but instructions; a GET leaves those out and puts a 16-byte marker at the start of each.
 * Should the interpreter ever have to run such code, spu_code_restore() first puts the bytes back from the markers.
 *   NHL_LOADSKIP=0 copy everything (default)   =1 leave code out   =2 check: also fill the left-out part with junk */
#define SPU_CODE_MAGIC 0xC0DE5CEDu
extern const uint32_t g_nhl_code_span[][2]; extern const int g_nhl_code_span_n;
int g_spu_loadskip = -1;
volatile int g_loadskip_live = -1;   /* NHL_PLACE_FILE token loadskip=0/1 */
uint32_t g_spu_code_lo = 0, g_spu_code_len = 0xFFFFFFFFu;   /* EA window of the spans; before the first use: everything */
SPU_THREAD_LOCAL int t_spu_interp_on;                       /* the interpreter runs: it needs what it loads */
static int spu_loadskip_init(void)
{
    const char* e = getenv("NHL_LOADSKIP"); const char* r = getenv("NHL_JOBREC");
    int m = e && *e ? atoi(e) : 0;   /* off: no gain measured on the PC (2026-12-27); to be tried on the Deck */
    if (r && *r && strcmp(r, "0")) m = 0;                   /* recordings hold the real bytes */
    if (g_nhl_code_span_n < 1) m = 0;
    if (m) { g_spu_code_lo = g_nhl_code_span[0][0]; g_spu_code_len = g_nhl_code_span[g_nhl_code_span_n - 1][1] - g_spu_code_lo; }
    else g_spu_code_len = 0;
    if (m) fprintf(stderr, "[LOADSKIP] mode %d\n", m);
    return g_spu_loadskip = m;
}
static const uint8_t* s_code_ref;   /* replay: the game's memory is not loaded, the recording's local store has the code */
static uint8_t s_rp_blk[SPU_LS_SIZE / 16];   /* replay: quadwords filled with junk  */
/* a GET of [ea, ea+size) to lsa, bytes from src */
void spu_code_get(spu_context* ctx, uint32_t lsa, uint32_t ea, uint32_t size, const uint8_t* src)
{
    int m = g_spu_loadskip; if (m < 0) m = spu_loadskip_init();
    uint8_t* const d = &ctx->ls[lsa];
    if (!m || t_spu_interp_on || g_loadskip_live == 0 || size < 256 || (lsa & 15)) { if (d != src) memcpy(d, src, size); return; }
    int lo = 0, hi = g_nhl_code_span_n;                     /* first span that ends after ea */
    while (lo < hi) { const int k = (lo + hi) >> 1; if (g_nhl_code_span[k][1] > ea) hi = k; else lo = k + 1; }
    uint32_t pos = 0;
    for (; lo < g_nhl_code_span_n && g_nhl_code_span[lo][0] < ea + size; lo++) {
        const uint32_t a = g_nhl_code_span[lo][0] > ea ? g_nhl_code_span[lo][0] - ea : 0u;
        const uint32_t b = g_nhl_code_span[lo][1] < ea + size ? g_nhl_code_span[lo][1] - ea : size;
        if (b < a + 256u) continue;
        if (a > pos && d != src) memcpy(d + pos, src + pos, a - pos);
        if (__builtin_expect(m == 2, 0)) { memset(d + a, 0xCB, b - a); if (s_code_ref) memset(&s_rp_blk[(lsa + a) >> 4], 1, (b - a) >> 4); }
        const uint32_t w[4] = { SPU_CODE_MAGIC, ea + a, b - a, lsa + a }; memcpy(d + a, w, 16);
        pos = b;
    }
    if (pos < size && d != src) memcpy(d + pos, src + pos, size - pos);
}
/* every marker still in place: its bytes come back from ref (an image of the local store) or, without one, from memory */
static unsigned long long s_restore_cyc;   /* replay: taken off the job's time */
int spu_code_restore(spu_context* ctx, const uint8_t* ref)
{
    if (g_spu_loadskip <= 0) return 0;
    int n = 0;
    const unsigned long long t0 = __rdtsc();
    static volatile long s_scans;
    if (!s_code_ref) { const long k = InterlockedIncrement(&s_scans); if (!(k & (k - 1))) fprintf(stderr, "[LOADSKIP] the interpreter was entered %ld times (img=%d pc=0x%05X)\n", k, ctx->image_id, ctx->pc & SPU_LS_MASK); }
    if (s_code_ref) for (uint32_t b = 0; b < SPU_LS_SIZE / 16; b++) if (s_rp_blk[b]) {
        uint64_t j[2]; memcpy(j, &ctx->ls[b * 16], 16);
        if (j[0] == 0xCBCBCBCBCBCBCBCBull && j[1] == j[0]) { memcpy(&ctx->ls[b * 16], (ref ? ref : s_code_ref) + b * 16, 16); n++; }
    }
    for (uint32_t a = 0; a < SPU_LS_SIZE; a += 16) {
        uint32_t w[4]; memcpy(w, &ctx->ls[a], 16);
        if (w[0] != SPU_CODE_MAGIC || w[3] != a || w[2] > SPU_LS_SIZE - a || w[1] - g_spu_code_lo >= g_spu_code_len) continue;
        memcpy(&ctx->ls[a], ref ? ref + a : s_code_ref ? s_code_ref + a : vm_base + w[1], w[2]); n++;
    }
    if (n && !ref) { static volatile long c; const long k = InterlockedIncrement(&c);
        if (k <= 8 || !(k & (k - 1))) fprintf(stderr, "[LOADSKIP] #%ld: %d code spans put back for the interpreter (img=%d pc=0x%05X)\n", k, n, ctx->image_id, ctx->pc & SPU_LS_MASK); }
    if (s_code_ref) s_restore_cyc += __rdtsc() - t0;
    return n;
}
/* NHL_BRROOTS=1: every (image, offset) a branch through a register reaches, once each: entry points for nhl_code_spans.py */
static void spu_brroot_note(int img, uint32_t off)
{
    static int on = -1; if (on < 0) on = getenv("NHL_BRROOTS") != NULL;
    static volatile uint8_t seen[1u << 19];   /* image (2048) x offset hashed: a clash only prints one entry less */
    if (!on) return;
    const uint32_t h = (((uint32_t)img << 16) ^ (off >> 2)) * 2654435761u >> 10, bit = 1u << (h & 7);
    if (seen[h >> 3] & bit) return;
    seen[h >> 3] |= (uint8_t)bit; fprintf(stderr, "[BRROOT] %d %X\n", img, off);
}
