/* [NHL local patch #388] Recorder for relocatable SPU jobs (audio effects, ANT nodes ...): the basis for checking
 * native replacements offline. Off by default (one predicted branch per job entry and per transfer).
 *   NHL_JOBREC=1       [JOBREC] every 10 s: per image calls, cycles (own and with nested jobs), bytes moved
 *   NHL_JOBREC=<dir>   also <dir>/<img>_<entry offset>_<n>.jrec for calls 1, 2, 4, 8 ... and 30 spread ones (every 1009th) of every image:
 *     u32 'JREC', version 3, image, load base, entry pc, return address, sizeof(spu_context), registry key; the spu_context before;
 *     events { u32 cmd, lsa, ea, size; data (size bytes, GET = what arrived, PUT = what was sent) }, cmd 0 ends;
 *     the spu_context after; u32 atomics, nested jobs. */
int g_nhl_jobrec = -1;
typedef struct { long long n, cyc, self, bytes; uint32_t key; } nhl_jr_stat;   /* key = image << 18 | entry offset */
static nhl_jr_stat s_jr[2048];
static char s_jr_dir[260];
typedef struct nhl_jr_run { struct nhl_jr_run* up; int img; uint32_t depth; unsigned long long child; long long bytes;
                            uint8_t* buf; size_t len, cap; uint32_t atomics, nested; } nhl_jr_run;
static SPU_THREAD_LOCAL nhl_jr_run* t_jr;
static SPU_THREAD_LOCAL void (*t_jr_fn)(spu_context*);
static SPU_THREAD_LOCAL int t_jr_img;
static SPU_THREAD_LOCAL uint32_t t_jr_base, t_jr_key;

static void rp_deadline(spu_context* ctx);
/* an entry = a branch into a program whose return address lies outside it (not a jump table inside a running call) */
static int nhl_jobrec_is_entry(spu_context* ctx, int slot, int img)
{
    const uint32_t lo = ctx->resident_code[slot].lsa, sz = ctx->resident_code[slot].size;
    const uint32_t lr = ctx->gpr[0]._u32[0] & SPU_LS_MASK;
    if (g_nhl_jobrec == 3) { rp_deadline(ctx); return 0; }
    if (ctx->policy_mode || lr - lo < sz) return 0;
    if (t_jr && t_jr->img == img && t_jr->depth + 1 == ctx->host_depth) return 0;
    return 1;
}
static nhl_jr_stat* jr_stat(uint32_t key)
{
    for (uint32_t h = (key * 2654435761u) >> 21, i = 0; i < 2048; i++, h = (h + 1) & 2047) {
        uint32_t k = __atomic_load_n(&s_jr[h].key, __ATOMIC_RELAXED);
        if (k == key) return &s_jr[h];
        if (!k && __atomic_compare_exchange_n(&s_jr[h].key, &k, key, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return &s_jr[h];
        if (k == key) return &s_jr[h];
    }
    return &s_jr[0];
}

static int nhl_jobrec_init(void)
{
    const char* e = getenv("NHL_JOBREC");
    int m = 0;
    if (e && *e && strcmp(e, "0")) { m = 1; if (strcmp(e, "1")) { snprintf(s_jr_dir, sizeof s_jr_dir, "%s", e); m = 2; } }
    g_nhl_jobrec = m;
    if (m) fprintf(stderr, "[JOBREC] on (%s)\n", m == 2 ? s_jr_dir : "counts only");
    return m;
}
static void jr_put(nhl_jr_run* r, const void* p, size_t n)
{
    if (!r->buf) return;
    if (r->len + n > r->cap) {
        size_t c = r->cap * 2; while (c < r->len + n) c *= 2;
        uint8_t* b = c > (64u << 20) ? NULL : (uint8_t*)realloc(r->buf, c);
        if (!b) { free(r->buf); r->buf = NULL; return; }
        r->buf = b; r->cap = c;
    }
    memcpy(r->buf + r->len, p, n); r->len += n;
}
void nhl_jobrec_dma(spu_context* ctx, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t cmd)
{
    nhl_jr_run* r = t_jr;
    if (!r) return;
    r->bytes += size;
    for (; r; r = r->up)   /* a nested job's transfers belong to its callers' recordings too */
        if (r->buf) { const uint32_t h[4] = { cmd, lsa, ea, size }; jr_put(r, h, 16); jr_put(r, &ctx->ls[lsa & SPU_LS_MASK], size); }
}
static void nhl_jobrec_report(void)
{
    static volatile long long s_next; static nhl_jr_stat last[2048];
    const long long now = (long long)(spu_host_ns() / 1000000ull);
    long long due = s_next;
    if (now < due || !__atomic_compare_exchange_n(&s_next, &due, now + 10000, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED) || !due) return;
    for (int i = 0; i < 2048; i++) {
        const nhl_jr_stat c = s_jr[i], l = last[i];
        if (c.n == l.n) continue;
        fprintf(stderr, "[JOBREC] img=%u off=%X calls %lld Mcyc %.2f self %.2f KB %.0f\n", c.key >> 18, c.key & 0x3FFFFu, c.n - l.n,
                (double)(c.cyc - l.cyc) / 1e6, (double)(c.self - l.self) / 1e6, (double)(c.bytes - l.bytes) / 1024.0);
        last[i] = c;
    }
    fprintf(stderr, "[JOBREC] ---- 10 s\n");
}
static void nhl_jobrec_thunk(spu_context* ctx)
{
    void (*fn)(spu_context*) = t_jr_fn;
    const int img = t_jr_img & 2047;
    const uint32_t lr = ctx->gpr[0]._u32[0] & SPU_LS_MASK, base = t_jr_base, off = (ctx->pc - base) & SPU_LS_MASK, pc0 = ctx->pc;
    nhl_jr_stat* const st = jr_stat(((uint32_t)img << 18) | off);
    while (t_jr && ctx->host_depth <= t_jr->depth) t_jr = t_jr->up;   /* left by a job that was halted */
    nhl_jr_run r; memset(&r, 0, sizeof r);
    r.up = t_jr; r.img = img; r.depth = ctx->host_depth;
    if (r.up) r.up->nested++;
    const long long n = __atomic_add_fetch(&st->n, 1, __ATOMIC_RELAXED);
    if (g_nhl_jobrec == 2 && ((n & (n - 1)) == 0 || (n % 1009 == 0 && n <= 1009 * 30))) {
        r.cap = 1u << 20; r.buf = (uint8_t*)malloc(r.cap);
        const uint32_t h[8] = { 0x4345524Au, 3u, (uint32_t)img, base, pc0, lr, (uint32_t)sizeof *ctx, t_jr_key };
        jr_put(&r, h, 32); jr_put(&r, ctx, sizeof *ctx);
    }
    t_jr = &r;
    const int at_root = ctx->host_depth == 0;
    const unsigned long long t0 = __rdtsc();
    ctx->host_depth++;
    fn(ctx);
    if (g_spu_trampoline_fn || (ctx->pc & SPU_LS_MASK) != lr) spu_drain_call(ctx, lr); else ctx->drain_ret_pc = 0;
    ctx->host_depth--;
    const unsigned long long dt = __rdtsc() - t0;
    t_jr = r.up;
    if (r.up) r.up->child += dt;
    __atomic_fetch_add(&st->cyc, (long long)dt, __ATOMIC_RELAXED);
    __atomic_fetch_add(&st->self, (long long)(dt - (r.child < dt ? r.child : dt)), __ATOMIC_RELAXED);
    __atomic_fetch_add(&st->bytes, r.bytes, __ATOMIC_RELAXED);
    if (r.buf) {
        const uint32_t z[4] = { 0, 0, 0, 0 }, tail[2] = { r.atomics, r.nested };
        jr_put(&r, z, 16); jr_put(&r, ctx, sizeof *ctx); jr_put(&r, tail, 8);
    }
    if (r.buf) {
        char path[320]; snprintf(path, sizeof path, "%s/%04d_%05X_%lld.jrec", s_jr_dir, img, off, n);
        FILE* f = fopen(path, "wb"); if (f) { fwrite(r.buf, 1, r.len, f); fclose(f); }
        free(r.buf);
    }
    nhl_jobrec_report();
    if (at_root) g_spu_trampoline_fn = spu_indirect_branch;   /* what SPU_RET does at depth 0 */
}

/* ---- replay: NHL_JOBREPLAY=<dir>[;filter] (called from main before the game boots) ----------------------------
 * Runs every recorded job through the lifted code and, where one is registered, the native version, on the same
 * registers, local store, GET data and channel reads. The lifted run is compared with the recording (is the
 * replay itself faithful?), the native run with the lifted run. */
typedef struct { int img; uint32_t key; spu_fn fn; const char* name; uint32_t scratch_lo, scratch_hi; } nhl_native_ent;
static nhl_native_ent s_nat[256];
static int s_nat_n;
static volatile int s_nat_off;      /* replay: 1 = lookups serve the lifted code */
/* scratch: a span of the program's own LS (offsets) the native version need not leave as the lifted code does */
void nhl_native_register(int img, uint32_t key, spu_fn fn, const char* name, uint32_t scratch_lo, uint32_t scratch_hi)
{
    if (s_nat_n < 256) { nhl_native_ent* e = &s_nat[s_nat_n++]; e->img = img; e->key = key; e->fn = fn; e->name = name;
                         e->scratch_lo = scratch_lo; e->scratch_hi = scratch_hi; }
}
static const nhl_native_ent* nhl_native_find(int img, uint32_t key)
{
    for (int i = 0; i < s_nat_n; i++) if (s_nat[i].img == img && s_nat[i].key == key) return &s_nat[i];
    return NULL;
}
static spu_fn nhl_native_sub(uint32_t key, int img, spu_fn fn)
{
    if (s_nat_off || !s_nat_n) return fn;
    const nhl_native_ent* e = nhl_native_find(img, key);
    return e ? e->fn : fn;
}

typedef struct { uint32_t cmd, lsa, ea, size; const uint8_t* data; int used; } nhl_rp_ev;
static nhl_rp_ev* s_ev; static int s_ev_lo, s_ev_n, s_ev_cur, s_ev_ch, s_rp_bad; static char s_rp_msg[400];
static unsigned long long s_rp_t0;
static void rp_fail(const char* what, uint32_t a, uint32_t b, uint32_t c, uint32_t pc)
{
    if (!s_rp_bad++) { snprintf(s_rp_msg, sizeof s_rp_msg, "%s %X %X %X pc %05X (event %d of %d)", what, a, b, c, pc, s_ev_cur, s_ev_n);
        if (getenv("NHL_JOBVERB")) { fprintf(stderr, "[RP]   %s\n", s_rp_msg); fflush(stderr); } }
    if (s_rp_bad > 200 && s_spu_halt_armed) { s_spu_halt_armed = 0; longjmp(s_spu_halt_env, 3); }
}
static void rp_deadline(spu_context* ctx)   /* ~0.25 s: the longest real job takes about 2 ms */
{
    if (s_spu_halt_armed && __rdtsc() - s_rp_t0 > 1000000000ull) { rp_fail("job never ends", 0, 0, 0, ctx->pc & SPU_LS_MASK); longjmp(s_spu_halt_env, 3); }
}
int nhl_jobrec_replay_dma(spu_context* ctx, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t cmd)
{
    if (!size) return 0;   /* a no-op, not recorded */
    const int get = mfc_is_get(cmd);
    lsa &= SPU_LS_MASK;
    while (s_ev_lo < s_ev_n && s_ev[s_ev_lo].used) s_ev_lo++;   /* nearly always in recorded order */
    for (int i = s_ev_lo; i < s_ev_n; i++) {
        nhl_rp_ev* e = &s_ev[i];
        if (e->used || (e->cmd >> 16) || !!mfc_is_get(e->cmd) != get || e->ea != ea || e->size != size) continue;
        e->used = 1; s_ev_cur = i;
        if (get) { if (ea - g_spu_code_lo < g_spu_code_len) spu_code_get(ctx, lsa, ea, size, e->data); else memcpy(&ctx->ls[lsa], e->data, size); spu_overlay_note_get(ctx, ea, &ctx->ls[lsa], size); }
        else if (memcmp(&ctx->ls[lsa], e->data, size)) {
            uint32_t k = 0; while (ctx->ls[lsa + k] == e->data[k]) k++;
            if (getenv("NHL_JOBVERB")) { int nd = 0; for (uint32_t q = 0; q + 4 <= size; q += 4) if (memcmp(&ctx->ls[lsa + q], &e->data[q], 4) && nd++ < 6) {
                const uint8_t* x = &ctx->ls[lsa + q]; const uint8_t* y = &e->data[q];
                fprintf(stderr, "[RP]     +%X got %02X%02X%02X%02X want %02X%02X%02X%02X\n", q, x[0], x[1], x[2], x[3], y[0], y[1], y[2], y[3]); } }
            rp_fail("PUT differs: ea size at", ea, size, k, ctx->pc & SPU_LS_MASK);
        }
        return 0;
    }
    rp_fail(get ? "GET not in recording: ea size lsa" : "PUT not in recording: ea size lsa", ea, size, lsa, ctx->pc & SPU_LS_MASK);
    return 0;
}
static uint32_t rp_channel(spu_context* ctx, uint32_t code)
{
    for (int i = s_ev_ch; i < s_ev_n; i++)
        if (s_ev[i].cmd == code) { s_ev[i].used = 1; s_ev_ch = i + 1; return s_ev[i].lsa; }
    rp_fail("channel read not in recording", code, 0, 0, ctx->pc & SPU_LS_MASK);
    return 0;
}
static int spu_mfc_atomic(spu_context* ctx, uint32_t cmd);
/* every atomic command goes through here (event cmd = 0x20000 | command, lsa = atomic_stat << 24 | lsa) */
static int nhl_jobrec_atomic(spu_context* ctx, uint32_t cmd)
{
    if (__builtin_expect(g_nhl_jobrec <= 1, 1)) return spu_mfc_atomic(ctx, cmd);
    if (cmd != MFC_GETLLAR_CMD && cmd != MFC_PUTLLC_CMD && cmd != MFC_PUTLLUC_CMD && cmd != MFC_PUTQLLUC_CMD) return 0;
    const uint32_t ea = ctx->mfc_eal & ~127u, lsa = ctx->mfc_lsa & SPU_LS_MASK;
    if (g_nhl_jobrec == 3) {
        for (int i = 0; i < s_ev_n; i++) {
            nhl_rp_ev* e = &s_ev[i];
            if (e->used || e->cmd != (0x20000u | cmd) || e->ea != ea) continue;
            e->used = 1; s_ev_cur = i; ctx->atomic_stat = e->lsa >> 24;
            if (cmd == MFC_GETLLAR_CMD) { memcpy(&ctx->ls[lsa], e->data, 128); ctx->resv_ea = ea; ctx->resv_valid = 1; }
            else if (memcmp(&ctx->ls[lsa], e->data, 128)) rp_fail("atomic store differs: ea", ea, cmd, 0, ctx->pc & SPU_LS_MASK);
            return 1;
        }
        rp_fail("atomic not in recording: ea cmd", ea, cmd, 0, ctx->pc & SPU_LS_MASK);
        ctx->atomic_stat = 0; return 1;
    }
    const int r = spu_mfc_atomic(ctx, cmd);
    if (r && t_jr) {
        t_jr->atomics++;
        for (nhl_jr_run* u = t_jr; u; u = u->up) if (u->buf) { const uint32_t h[4] = { 0x20000u | cmd, lsa | ctx->atomic_stat << 24, ea, 128 }; jr_put(u, h, 16); jr_put(u, &ctx->ls[lsa], 128); }
    }
    return r;
}
static void nhl_jobrec_ch(uint32_t code, uint32_t v)
{
    for (nhl_jr_run* u = t_jr; u; u = u->up) if (u->buf) { const uint32_t h[4] = { code, v, 0, 0 }; jr_put(u, h, 16); }
}

typedef struct { unsigned long long cyc; char msg[400]; int bad; } nhl_rp_res;
/* one run; 0 = it ended in a halt or was given up. Own function: nothing here is read after the longjmp. */
static __attribute__((noinline)) unsigned long long rp_once(spu_context* c, spu_fn fn, uint32_t lr)
{
    if (setjmp(s_spu_halt_env)) { s_spu_halt_armed = 0; rp_fail("job halted", 0, 0, 0, 0); return 0; }
    s_spu_halt_armed = 1;
    s_restore_cyc = 0; const unsigned long long t0 = __rdtsc(); s_rp_t0 = t0;
    fn(c);
    if (g_spu_trampoline_fn || (c->pc & SPU_LS_MASK) != lr) spu_drain_call(c, lr);
    return __rdtsc() - t0 - s_restore_cyc;
}
/* NHL_LOADSKIP=2 + NHL_JOBELF=<EBOOT.elf>: junk in place of the code that was in local store before the recording began,
 * in every 128-byte block that still holds the program's own bytes (a slot may be stale, its space reused by stores) */
static void rp_junk_code(spu_context* c, uint32_t pc0)
{
    static uint8_t* elf; static long n; static int tried;
    memset(s_rp_blk, 0, sizeof s_rp_blk);
    if ((g_spu_loadskip < 0 ? spu_loadskip_init() : g_spu_loadskip) != 2) return;
    if (!tried) { tried = 1; const char* e = getenv("NHL_JOBELF"); FILE* f = e ? fopen(e, "rb") : NULL;
        if (f) { fseek(f, 0, SEEK_END); n = ftell(f); rewind(f); elf = malloc((size_t)n); fread(elf, 1, (size_t)n, f); fclose(f); }
        else fprintf(stderr, "[LOADSKIP] no NHL_JOBELF: code loaded before the recording is not checked\n"); }
    if (!elf) return;
    for (unsigned i = 0; i < SPU_RESIDENT_SLOTS; i++) {
        if (!c->resident_code[i].image_id) continue;
        const uint32_t ea = c->resident_code[i].source_ea, lsa = c->resident_code[i].lsa, end = ea + c->resident_code[i].size;
        static int own = -1; if (own < 0) own = getenv("NHL_JUNKOWN") ? atoi(getenv("NHL_JUNKOWN")) : 0;   /* 1 = only the job's own program, 2 = only the others */
        if (own && (own == 1) != (pc0 - lsa < c->resident_code[i].size)) continue;
        for (int k = 0; k < g_nhl_code_span_n; k++)
            for (uint32_t a = g_nhl_code_span[k][0]; a >= ea && a < g_nhl_code_span[k][1] && a + 128 <= end; a += 128) {
                const uint32_t l = lsa + (a - ea);
                if ((l & 15) || l + 128 > SPU_LS_SIZE || a - 0x10000u + 128 > (uint32_t)n || memcmp(&c->ls[l], elf + (a - 0x10000u), 128)) continue;
                memset(&c->ls[l], 0xCB, 128); memset(&s_rp_blk[l >> 4], 1, 8);
            }
    }
}
static void rp_run(spu_context* c, const spu_context* before, uint32_t pc0, uint32_t lr, int reps, nhl_rp_res* out, uint32_t key, int img)
{
    out->cyc = ~0ull; out->bad = 0; out->msg[0] = 0;
    for (int k = 0; k < reps; k++) {
        memcpy(c, before, sizeof *c); c->ls = c->ls_store; c->irq_frame = NULL; c->ch_wait_cv = c->ch_wait_lock = NULL;
        for (int i = 0; i < s_ev_n; i++) s_ev[i].used = 0;
        rp_junk_code(c, pc0);   /* #395 */
        if (!k) spu_ibc_clear();
        s_ev_lo = s_ev_cur = s_ev_ch = s_rp_bad = 0; s_rp_msg[0] = 0; g_spu_trampoline_fn = 0;
        { int slot = spu_resident_slot_of(c, pc0); if (slot >= 0) spu_resident_enter(c, slot); }
        c->pc = pc0; c->host_depth = 1; c->status = 0;
        spu_fn fn = spu_lookup(key, img);
        if (!fn) { out->bad = 1; snprintf(out->msg, sizeof out->msg, "no function for the entry"); return; }
        const unsigned long long dt = rp_once(c, fn, lr);
        if (!dt) k = reps; else if (dt < out->cyc) out->cyc = dt;
        s_spu_halt_armed = 0; g_spu_trampoline_fn = 0;
        if (!s_rp_bad) for (int i = 0; i < s_ev_n; i++)
            if (!s_ev[i].used && (s_ev[i].cmd == (0x20000u | MFC_PUTLLC_CMD) || (!(s_ev[i].cmd >> 16) && !mfc_is_get(s_ev[i].cmd)))) { s_ev_cur = i; rp_fail("recorded PUT never sent: ea size", s_ev[i].ea, s_ev[i].size, 0, 0); break; }
        if (s_rp_bad && !out->bad) { out->bad = 1; snprintf(out->msg, sizeof out->msg, "%s", s_rp_msg); }
    }
}
/* strict = every register and byte; else what a caller may rely on (r1, r3, r80-r127, LS outside the dead stack + scratch) */
static void rp_compare(const spu_context* a, const spu_context* b, int strict, uint32_t s_lo, uint32_t s_hi, nhl_rp_res* out)
{
    /* NHL_JOBLAX=1 (#390): r13-r79 at the exit are not compared: the optimiser drops dead temporaries */
    static int lax = -1; if (lax < 0) lax = getenv("NHL_JOBLAX") != NULL;
    const uint32_t sp = a->gpr[1]._u32[0] & SPU_LS_MASK, st = strict || sp < 0x1000 ? sp : sp - 0x1000;
    int nr = 0, fr = -1; uint32_t nb = 0, fb = 0, lb = 0;
    for (int r = 0; r < 128; r++) if (((strict && (!lax || r < 13)) || r == 1 || r == 3 || r >= 80) && memcmp(&a->gpr[r], &b->gpr[r], 16)) { nr++; if (fr < 0) fr = r; }
    for (uint32_t i = 0; i < SPU_LS_SIZE; i++) if (a->ls_store[i] != b->ls_store[i]) {
        if (!strict && ((i >= st && i < sp) || (i >= s_lo && i < s_hi))) continue;
        if (!nb++) fb = i; lb = i; }
    if ((nr || nb) && !out->bad) {
        out->bad = 1;
        int p = snprintf(out->msg, sizeof out->msg, "%d regs", nr);
        if (nr) p += snprintf(out->msg + p, sizeof out->msg - p, " (first r%d %08X %08X want %08X %08X)", fr, b->gpr[fr]._u32[0], b->gpr[fr]._u32[1], a->gpr[fr]._u32[0], a->gpr[fr]._u32[1]);
        snprintf(out->msg + p, sizeof out->msg - p, ", %u LS bytes %05X..%05X (sp %05X)", nb, fb, lb, sp);
    }
}
static DWORD WINAPI nhl_replay_thread(void* arg)
{
    char dir[260], pat[320]; const char* flt = "";
    snprintf(dir, sizeof dir, "%s", (const char*)arg);
    { char* q = strchr(dir, ';'); if (q) { *q = 0; flt = (const char*)arg + (q - dir) + 1; } }
    const int reps = getenv("NHL_JOBREPS") ? atoi(getenv("NHL_JOBREPS")) : 5, strict = getenv("NHL_JOBSTRICT") != NULL;
    const int natonly = getenv("NHL_JOBNATIVE") != NULL;
    g_nhl_jobrec = 3;
    { extern void spu_float_thread_init(void); spu_float_thread_init(); }   /* as an SPU thread (lv2_register.c, #142) */
    spu_context* before = _aligned_malloc(sizeof *before, 64), *after = _aligned_malloc(sizeof *after, 64),
               * a = _aligned_malloc(sizeof *a, 64), *b = _aligned_malloc(sizeof *b, 64);
    typedef struct { int img; uint32_t off; const char* name; int n, okl, okn; double cl, cn; char ml[460], mn[460]; } row;
    static row rows[1024]; int nrow = 0;
    snprintf(pat, sizeof pat, "%s\\*%s*.jrec", dir, flt);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) { fprintf(stderr, "[REPLAY] no files: %s\n", pat); return 1; }
    do {
        char path[600]; snprintf(path, sizeof path, "%s\\%s", dir, fd.cFileName);
        FILE* f = fopen(path, "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); const long len = ftell(f); rewind(f);
        uint8_t* buf = malloc((size_t)len); fread(buf, 1, (size_t)len, f); fclose(f);
        const uint32_t* hd = (const uint32_t*)buf;
        if (getenv("NHL_JOBVERB")) { fprintf(stderr, "[RP] %s\n", fd.cFileName); fflush(stderr); }
        if (hd[0] != 0x4345524Au || hd[1] != 3u || hd[6] != sizeof(spu_context)) { fprintf(stderr, "[REPLAY] %s: other format\n", fd.cFileName); free(buf); continue; }
        const int img = (int)hd[2]; const uint32_t base = hd[3], pc0 = hd[4], lr = hd[5], key = hd[7], off = pc0 - base;
        const nhl_native_ent* ne = nhl_native_find(img, key);
        if (natonly && !ne) { free(buf); continue; }
        const uint8_t* p = buf + 32; memcpy(before, p, sizeof *before); p += sizeof *before;
        const uint8_t* q = p; s_ev_n = 0;
        while (((const uint32_t*)q)[0]) { q += 16 + ((const uint32_t*)q)[3]; s_ev_n++; }
        s_ev = calloc((size_t)s_ev_n + 1, sizeof *s_ev);
        for (int i = 0; i < s_ev_n; i++) { const uint32_t* e = (const uint32_t*)p; s_ev[i] = (nhl_rp_ev){ e[0], e[1], e[2], e[3], p + 16, 0 }; p += 16 + e[3]; }
        memcpy(after, p + 16, sizeof *after); s_code_ref = after->ls_store;
        nhl_rp_res rl, rn; memset(&rn, 0, sizeof rn);
        s_nat_off = 1; rp_run(a, before, pc0, lr, reps, &rl, key, img); spu_code_restore(a, after->ls_store); rp_compare(after, a, 1, 0, 0, &rl);
        row* w = NULL; for (int i = 0; i < nrow; i++) if (rows[i].img == img && rows[i].off == off) w = &rows[i];
        if (!w && nrow < 1024) { w = &rows[nrow++]; w->img = img; w->off = off; w->name = ne ? ne->name : ""; }
        if (w) {
            w->n++; w->cl += (double)rl.cyc; if (!rl.bad) w->okl++; else if (!w->ml[0]) snprintf(w->ml, sizeof w->ml, "%s: %s", fd.cFileName, rl.msg);
            if (ne) {
                s_nat_off = 0; rp_run(b, before, pc0, lr, reps, &rn, key, img); spu_code_restore(b, after->ls_store);
                rp_compare(a, b, strict, base + ne->scratch_lo, base + ne->scratch_hi, &rn);
                w->cn += (double)rn.cyc; if (!rn.bad) w->okn++; else if (!w->mn[0]) snprintf(w->mn, sizeof w->mn, "%s: %s", fd.cFileName, rn.msg);
            }
        }
        free(s_ev); s_ev = NULL; free(buf);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    for (int i = 0; i < nrow; i++) {
        const row* w = &rows[i];
        fprintf(stderr, "[REPLAY] img=%d off=%X %s files %d lifted ok %d kcyc %.1f", w->img, w->off, w->name, w->n, w->okl, w->cl / w->n / 1e3);
        if (w->name[0]) fprintf(stderr, " | native ok %d kcyc %.1f = %.2fx", w->okn, w->cn / w->n / 1e3, w->cn > 0 ? w->cl / w->cn : 0.0);
        fprintf(stderr, "\n"); if (w->ml[0]) fprintf(stderr, "    lifted: %s\n", w->ml); if (w->mn[0]) fprintf(stderr, "    NATIVE: %s\n", w->mn);
    }
    fprintf(stderr, "[REPLAY] done\n"); fflush(stderr);
    return 0;
}
void nhl_jobrec_replay(void)
{
    const char* e = getenv("NHL_JOBREPLAY");
    if (!e || !*e) return;
    HANDLE t = CreateThread(NULL, 256u << 20, nhl_replay_thread, (void*)e, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    SetThreadAffinityMask(t, 4); WaitForSingleObject(t, INFINITE); ExitProcess(0);
}
