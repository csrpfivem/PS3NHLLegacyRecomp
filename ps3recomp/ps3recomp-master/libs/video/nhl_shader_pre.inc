/* [NHL local patch #402] Shader preloading.
 *
 * A fresh install compiled each shader the first time something using it was drawn: ~180 shaders
 * while the game waited (3.9 s in total on a fast PC, one freeze of 1.6 s at the first match) and
 * ~100 more in the background with their draws left out until ready.
 *
 * All of NHL's vertex and fragment programs sit uncompressed in the player's own secure0.big (Cg
 * binaries). nhl_shader_list.inc names the pipelines a normal session needs -- fingerprints and
 * draw state only, nothing of the game. Soon after boot:
 *   1. a background thread reads the player's decrypted secure0.big and finds the programs by hash;
 *   2. the render thread, in small slices, runs each through the same functions a draw uses
 *      (vp_get_vs_slow / vp_get_fp_pso), so the shader text cannot differ from the live path;
 *   3. compiling goes to the #225 pool at low rank (a shader a draw asks for goes first), pipeline
 *      creation to two background threads; finished ones enter the live cache.
 * Pipelines met in play that are not in the list go to SHADER_CACHE_DIR/pipes.bin and are preloaded
 * from the next boot on (also after a driver update, which empties the driver's own cache).
 * NHL_PRELOAD=0 = off. NHL_PRELOAD_US = render-thread time per frame. */
static const u32 s_pre_list[] = {
#include "nhl_shader_list.inc"
    0 };
enum { PRE_ROW = 30, PRE_MAXROWS = 12288, PRE_PSOJOBS = 256, PRE_PROGS = 2048 };
typedef struct { u32 hash; const u8* p; u32 len; } PreProg;
typedef struct { ShPipe k; const PreProg *vp, *fp; int vs_idx, ps, done; } PreRow;
typedef struct { ShPipe k; const PreProg* fp; unsigned long long k1, k2; u32 len; int asked; } PrePs;
typedef struct { D3D12_GRAPHICS_PIPELINE_STATE_DESC pd; D3D12_INPUT_ELEMENT_DESC il[16];
                 ID3DBlob *vs, *ps; VPFPEntry e; HRESULT hr; volatile LONG state; } PreJob;   /* 0 free, 1 queued, 2 busy, 3 done */
extern char g_nhl_secure_path[1200];   /* edat.c; set by cellFsSdataOpen */
static PreRow* s_pre_rows; static int s_pre_n, s_pre_nlist;
static PrePs* s_pre_ps; static int s_pre_nps;
static PreProg s_pre_vp[PRE_PROGS], s_pre_fp[PRE_PROGS]; static int s_pre_nvp, s_pre_nfp;
static volatile LONG s_pre_ready;
static int s_pre_state;   /* 0 waiting, 1 loading, 2 VS, 3 PS, 4 pipelines, 6 the other VSs, 5 done, -1 off */
static PreJob s_pre_jobs[PRE_PSOJOBS]; static HANDLE s_pre_sem;
static unsigned long long s_pre_t0, s_pre_us;
static int s_pre_built, s_pre_skip, s_pre_cur, s_pre_open;
static FILE* s_pre_f; static ShPipe* s_pre_local; static int s_pre_nlocal;
static u32 s_pre_seen[1 << 15]; static int s_pre_nseen;

static int pre_seen_add(const ShPipe* k)   /* 1 = new */
{
    u32 h = fxc_fnv32((const u8*)k, sizeof *k); if (!h) h = 1;
    if (s_pre_nseen >= PRE_MAXROWS) return 0;
    for (u32 i = h & 0x7FFFu;; i = (i + 1) & 0x7FFFu) {
        if (s_pre_seen[i] == h) return 0;
        if (!s_pre_seen[i]) { s_pre_seen[i] = h; s_pre_nseen++; return 1; } }
}
/* session settings out of the key: any MSAA count is stored as 2x */
static void pre_norm(ShPipe* k) { if (k->exp32 & (3u << 28)) k->exp32 = (k->exp32 & ~(3u << 28)) | (1u << 28); }
static u32 pre_exp(const ShPipe* k)   /* ... and back in (ms_exp) */
{
    u32 x = k->exp32;
    if (!(x & (3u << 28))) return x;
    const int n = msaa_count();
    const int fi = k->rtfmt == DXGI_FORMAT_R16G16B16A16_FLOAT ? 1 : k->rtfmt == DXGI_FORMAT_R32G32B32A32_FLOAT ? 2 :
                   k->rtfmt == DXGI_FORMAT_R32_FLOAT ? 3 : 0;
    x &= ~(3u << 28);
    if (n <= 1 || !s_ms_fmt_ok[fi]) { if (x & (1u << 27)) x = (x & ~(1u << 27)) | (1u << 25); return x; }
    return x | ((u32)(n == 2 ? 1 : n == 4 ? 2 : 3) << 28);
}
static int pre_on(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("NHL_PRELOAD"); v = !(e && *e == '0') && async_on(); }
    return v;
}
/* the embedded list + this player's own file into the seen table, once */
static void pre_open(void)
{
    if (s_pre_open) return;
    s_pre_open = 1;
    s_pre_nlist = (int)((sizeof s_pre_list / 4 - 1) / PRE_ROW);
    for (int i = 0; i < s_pre_nlist; i++) { ShPipe k; memcpy(&k, s_pre_list + i * PRE_ROW, sizeof k); pre_seen_add(&k); }
    const char* dir = getenv("SHADER_CACHE_DIR"); if (!dir || !*dir) dir = "shadercache";
    CreateDirectoryA(dir, NULL);
    char path[MAX_PATH]; snprintf(path, sizeof path, "%s/pipes.bin", dir);
    long good = 0;
    s_pre_f = fopen(path, "r+b"); if (!s_pre_f) s_pre_f = fopen(path, "w+b");
    if (!s_pre_f) return;
    s_pre_local = (ShPipe*)malloc(PRE_MAXROWS * sizeof(ShPipe));
    ShPipe k; u32 h[2];
    while (s_pre_local && s_pre_nlocal < PRE_MAXROWS && fread(h, 4, 2, s_pre_f) == 2 && h[0] == 0x32504950u &&
           fread(&k, sizeof k, 1, s_pre_f) == 1 && fxc_fnv32((const u8*)&k, sizeof k) == h[1]) {
        good = ftell(s_pre_f);
        if (pre_seen_add(&k)) s_pre_local[s_pre_nlocal++] = k; }
    _chsize_s(_fileno(s_pre_f), good); fseek(s_pre_f, good, SEEK_SET);
}
/* vp_get_fp_pso built a pipeline for a draw */
static void pre_learn(const ShPipe* live)
{
    if (!pre_on()) return;
    pre_open();
    ShPipe k = *live; pre_norm(&k);
    if (!pre_seen_add(&k) || !s_pre_f) return;
    const u32 h[2] = { 0x32504950u, fxc_fnv32((const u8*)&k, sizeof k) };
    fwrite(h, 4, 2, s_pre_f); fwrite(&k, sizeof k, 1, s_pre_f); fflush(s_pre_f);
}
static u32 pre_be32(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static const PreProg* pre_find(const PreProg* t, int n, u32 hash)
{
    for (int i = 0; i < n; i++) if (t[i].hash == hash) return &t[i];
    return NULL;
}
static DWORD WINAPI pre_load_thread(LPVOID unused)
{
    (void)unused;
    extern u32 rsx_vp_program_size_instrs(const u8*, u32);
    u8* b = NULL; size_t len = 0;
    FILE* f = fopen(g_nhl_secure_path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END); const long l = ftell(f); fseek(f, 0, SEEK_SET);
        if (l > 64 && l < (64 << 20) && (b = (u8*)malloc((size_t)l)) != NULL) len = fread(b, 1, (size_t)l, f);
        fclose(f);
    }
    /* CgBinaryProgram (big-endian): profile 7003 vp / 7004 fp, revision 6, total size, ..., [6] ucode size, [7] ucode offset */
    for (size_t i = 0; i + 64 < len; i++) {
        if (b[i] || b[i + 1] || b[i + 2] != 0x1B || (b[i + 3] != 0x5B && b[i + 3] != 0x5C) || pre_be32(b + i + 4) != 6) continue;
        const int fp = b[i + 3] == 0x5C;
        const u32 total = pre_be32(b + i + 8), us = pre_be32(b + i + 24), uo = pre_be32(b + i + 28);
        if (total > (1u << 20) || us < 16 || us > FP_MAX_BYTES || uo > total || us > total || i + uo + us > len) continue;
        u8* p = (u8*)calloc(1, us + 256u);   /* zero tail: see fp_snapshot */
        if (!p) break;
        u32 h, n = us;
        if (fp) {
            u32 sz = 0;
            memcpy(p, b + i + uo, us);
            h = rsx_fp_code_hash_size(p, us, &sz) ^ 0x9E3779B9u;
            n = us + 256u; if (n > FP_MAX_BYTES) n = FP_MAX_BYTES;
        } else {
            for (u32 q = 0; q + 4 <= us; q += 4) { const u8* s = b + i + uo + q; p[q] = s[3]; p[q + 1] = s[2]; p[q + 2] = s[1]; p[q + 3] = s[0]; }
            const u32 ni = rsx_vp_program_size_instrs(p, us); if (ni) n = ni * 16u;
            h = vp_hash_ucode(p, n);
        }
        PreProg* t = fp ? s_pre_fp : s_pre_vp; int* c = fp ? &s_pre_nfp : &s_pre_nvp;
        if (pre_find(t, *c, h) || *c >= PRE_PROGS) { free(p); continue; }
        t[*c].hash = h; t[*c].p = p; t[*c].len = n; (*c)++;
    }
    free(b);
    const int maxr = s_pre_nlist + s_pre_nlocal;
    s_pre_rows = (PreRow*)calloc((size_t)maxr + 1, sizeof(PreRow)); s_pre_ps = (PrePs*)calloc((size_t)maxr + 1, sizeof(PrePs));
    for (int i = 0; s_pre_rows && s_pre_ps && i < maxr; i++) {
        PreRow r; memset(&r, 0, sizeof r);
        if (i < s_pre_nlist) memcpy(&r.k, s_pre_list + i * PRE_ROW, sizeof r.k); else r.k = s_pre_local[i - s_pre_nlist];
        r.vp = pre_find(s_pre_vp, s_pre_nvp, r.k.vhash ^ (r.k.vgpu ? VS_GPU_SALT : 0u));
        r.fp = pre_find(s_pre_fp, s_pre_nfp, r.k.fcode);
        if (!r.vp || !r.fp) { s_pre_skip++; continue; }
        /* rows sharing one pixel shader text */
        ShPipe q = r.k; q.vhash = q.vgpu = q.blend = q.nrt = q.rtfmt = q.cmask = q.cull = q.stencil = 0; q.exp32 &= 0x0E00FFFFu;
        for (r.ps = 0; r.ps < s_pre_nps; r.ps++) if (!memcmp(&s_pre_ps[r.ps].k, &q, sizeof q)) break;
        if (r.ps == s_pre_nps) { s_pre_ps[s_pre_nps].k = q; s_pre_ps[s_pre_nps].fp = r.fp; s_pre_nps++; }
        s_pre_rows[s_pre_n++] = r;
    }
    InterlockedExchange(&s_pre_ready, 1);
    return 0;
}
static DWORD WINAPI pre_pso_thread(LPVOID unused)
{
    (void)unused; t_pl_bg = 1;
    for (;;) {
        WaitForSingleObject(s_pre_sem, INFINITE);
        for (int i = 0; i < PRE_PSOJOBS; i++) {
            PreJob* j = &s_pre_jobs[i];
            if (InterlockedCompareExchange(&j->state, 2, 1) != 1) continue;
            j->hr = pl_create(&j->pd, &j->e.pso);
            InterlockedExchange(&j->state, 3);
            break;
        }
    }
}
/* vp_get_fp_pso (s_pre_mode 2): the finished description goes to the pipeline threads */
static void pre_queue_pso(const D3D12_GRAPHICS_PIPELINE_STATE_DESC* pd, ID3DBlob* vs, ID3DBlob* ps, const VPFPEntry* e)
{
    for (int i = 0; i < PRE_PSOJOBS; i++) {
        PreJob* j = &s_pre_jobs[i];
        if (j->state != 0) continue;
        j->pd = *pd; j->e = *e; j->e.pso = NULL; j->vs = vs; j->ps = ps;
        vs->lpVtbl->AddRef(vs); ps->lpVtbl->AddRef(ps);
        if (pd->InputLayout.NumElements) { memcpy(j->il, pd->InputLayout.pInputElementDescs, sizeof j->il); j->pd.InputLayout.pInputElementDescs = j->il; }
        s_pre_mode = 3;   /* taken */
        InterlockedExchange(&j->state, 1);
        ReleaseSemaphore(s_pre_sem, 1, NULL);
        return;
    }
    s_pre_mode = 4;   /* none free */
}
static int pre_collect(void)   /* finished pipelines into the live cache; returns jobs still out */
{
    int busy = 0;
    for (int i = 0; i < PRE_PSOJOBS; i++) {
        PreJob* j = &s_pre_jobs[i];
        if (j->state == 0) continue;
        if (j->state != 3) { busy++; continue; }
        const VPFPEntry* e = &j->e;
        int have = FAILED(j->hr) || !e->pso || s_d3d.vp_fp_n >= VP_FP_CACHE * 3 / 4 || s_d3d.vp_vs[e->vs_idx].hash != e->vs_hash;
        for (int q = s_fph_head[e->ucode_hash & (VP_FP_BUCKETS - 1)] - 1; !have && q >= 0; q = s_fph_next[q] - 1) {
            const VPFPEntry* c = &s_d3d.vp_fp[q];
            have = c->ucode_hash == e->ucode_hash && c->vs_idx == e->vs_idx && c->vs_hash == e->vs_hash && c->blend == e->blend &&
                   c->nrt == e->nrt && c->rtfmt == e->rtfmt && c->exp32 == e->exp32 && c->cmask == e->cmask && c->cull == e->cull &&
                   c->cube_mask == e->cube_mask && c->stencil == e->stencil;
        }
        if (have) { if (e->pso) e->pso->lpVtbl->Release(e->pso); }
        else {
            const int slot = s_d3d.vp_fp_n++, b = (int)(e->ucode_hash & (VP_FP_BUCKETS - 1));
            s_fph_next[slot] = s_fph_head[b]; s_d3d.vp_fp[slot] = *e; s_fph_head[b] = slot + 1; s_pre_built++;
        }
        j->vs->lpVtbl->Release(j->vs); j->ps->lpVtbl->Release(j->ps);
        j->e.pso = NULL; j->state = 0;
    }
    return busy;
}
static int pre_vs(const PreProg* p, int gpu)   /* slot of this program, its compile queued */
{
    static rsx_state st;
    memcpy(st.vp_ucode, p->p, p->len); st.vp_ucode_bytes = p->len; st.transform_program_start = 0;
    s_async_sync = 0; s_pre_mode = 1;
    const int idx = vp_get_vs_slow(&st, gpu, NULL);
    s_async_sync = 1; s_pre_mode = 0;
    return idx;
}
static void pre_call(const PreRow* r, const PreProg* fp, const ShPipe* k, int mode)
{
    s_fp_snap_cur = fp->p; s_fp_snap_cur_len = fp->len; s_fp_cur_rt = 0;
    s_fp_cur_clamp = k->clamp; s_fp_cur_ptmin = k->ptmin; s_fp_cur_shadow_on = (int)k->shadow_on;
    memcpy(s_fp_cur_shadow, k->sh, sizeof k->sh);
    s_pre_mode = mode; s_async_sync = 0; s_pre_len = 0;
    /* address 1 = local offset 0: only has to resolve, the program is the snapshot */
    vp_get_fp_pso(r ? r->vs_idx : -1, 1u, k->blend, (int)k->nrt, (DXGI_FORMAT)k->rtfmt, (int)pre_exp(k), k->cmask, k->cull, k->cube, k->stencil);
    s_async_sync = 1; s_fp_snap_cur = NULL; s_fp_snap_cur_len = 0; s_fp_cur_clamp = s_fp_cur_ptmin = 0; s_fp_cur_shadow_on = 0;
}
static int pre_pool_left(void)
{
    int n = 0;
    if (!s_aj_init) return 0;
    EnterCriticalSection(&s_aj_cs);
    for (int i = 0; i < ASYNC_SLOTS; i++) n += s_aj[i].state >= 0;
    LeaveCriticalSection(&s_aj_cs);
    return n;
}
/* once per render_frame, after async_drain */
static void pre_step(void)
{
    if (s_pre_state < 0 || s_pre_state == 5) return;
    if (!pre_on()) { s_pre_state = -1; return; }
    if (s_pre_state == 0) {
        if (!s_d3d.vp_ready || !g_nhl_secure_path[0]) return;
        pre_open(); if (!s_pl_state) pl_init();
        shadow_scale();   /* sets a constant the shader text uses */
        s_pre_t0 = ps3_qpc_us(); s_pre_state = 1;
        HANDLE h = CreateThread(NULL, 0, pre_load_thread, NULL, 0, NULL);
        if (!h) { s_pre_state = -1; return; }
        SetThreadPriority(h, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(h);
        s_pre_sem = CreateSemaphoreA(NULL, 0, PRE_PSOJOBS, NULL);
        for (int i = 0; i < 2; i++) { h = CreateThread(NULL, 4u << 20, pre_pso_thread, NULL, 0, NULL);
            if (h) { SetThreadPriority(h, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(h); } }
        return;
    }
    if (s_pre_state == 1) {
        if (!s_pre_ready) return;
        fprintf(stderr, "[PRELOAD] %d vertex + %d pixel programs in the game's own file; %d pipelines to prepare (%d learned here), %d shader texts, %d unknown%c",
                s_pre_nvp, s_pre_nfp, s_pre_n, s_pre_nlocal, s_pre_nps, s_pre_skip, 10);
        s_pre_state = s_pre_n ? 2 : 5; s_pre_cur = 0;
        if (s_pre_state == 5) return;
    }
    const unsigned long long t0 = ps3_qpc_us();
    static long long lim = -1; if (lim < 0) { const char* e = getenv("NHL_PRELOAD_US"); lim = e ? atoll(e) : 0; }
    const unsigned long long budget = lim ? (unsigned long long)lim : (t0 - s_pre_t0 < 20000000ull ? 4000u : 1500u);
    #define PRE_TIME() (ps3_qpc_us() - t0 < budget)
    if (s_pre_state == 2) {   /* vertex shaders */
        while (s_pre_cur < s_pre_n && PRE_TIME()) {
            PreRow* r = &s_pre_rows[s_pre_cur++];
            r->vs_idx = pre_vs(r->vp, (int)r->k.vgpu);
            if (r->vs_idx < 0) r->done = 1;
        }
        if (s_pre_cur >= s_pre_n) { s_pre_state = 3; s_pre_cur = 0; }
    }
    if (s_pre_state == 3) {   /* pixel shader texts */
        if (pre_pool_left() < ASYNC_SLOTS * 3 / 4)
            while (s_pre_cur < s_pre_nps && PRE_TIME()) {
                PrePs* p = &s_pre_ps[s_pre_cur++];
                pre_call(NULL, p->fp, &p->k, 1); s_pre_mode = 0;
                p->k1 = s_pre_k1; p->k2 = s_pre_k2; p->len = s_pre_len;
            }
        if (s_pre_cur >= s_pre_nps) { s_pre_state = 4; s_pre_cur = 0; }
    }
    if (s_pre_state == 4) {   /* pipelines whose two shaders are ready */
        const int out = pre_collect(); int left = 0;
        const int idle = pre_pool_left() == 0;   /* nothing compiling: what is missing now failed */
        for (int i = s_pre_cur; i < s_pre_n; i++) {
            PreRow* r = &s_pre_rows[i];
            if (r->done) { if (i == s_pre_cur) s_pre_cur++; continue; }
            if (!PRE_TIME()) { left = 1; break; }
            const PrePs* p = &s_pre_ps[r->ps]; const VPVSEntry* v = &s_d3d.vp_vs[r->vs_idx];
            if (!p->len || v->hash != r->k.vhash) { r->done = 1; continue; }
            if (!v->vs || !fxc_has(p->k1, p->k2, 1u, p->len)) { if (idle) r->done = 1; else left = 1; continue; }
            left = 1;
            if (out >= PRE_PSOJOBS / 2) break;
            pre_call(r, r->fp, &r->k, 2);
            const int taken = s_pre_mode != 4;   /* 4 = no free job */
            s_pre_mode = 0;
            if (taken) r->done = 1; else break;
        }
        if (!left && !out) {
            s_pre_state = 6; s_pre_cur = 0;
            fprintf(stderr, "[PRELOAD] ready: %d pipelines prepared, %.1f s after start, render thread %.0f ms in all%c",
                    s_pre_built, (ps3_qpc_us() - s_pre_t0) / 1e6, (s_pre_us + ps3_qpc_us() - t0) / 1000.0, 10);
        }
    }
    /* every other vertex program in its GPU-fetch form: the slowest shaders to compile, and there
     * are few, so content the list has not seen finds them ready */
    else if (s_pre_state == 6) {
        while (s_pre_cur < s_pre_nvp && PRE_TIME()) pre_vs(&s_pre_vp[s_pre_cur++], 1);
        if (s_pre_cur >= s_pre_nvp) s_pre_state = 5;
    }
    #undef PRE_TIME
    s_pre_us += ps3_qpc_us() - t0;
}
