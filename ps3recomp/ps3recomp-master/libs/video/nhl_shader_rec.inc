/* [NHL local patch #402] Shader recorder (maintainer): NHL_SHADER_REC=<file> appends every vertex
 * program, fragment program and pipeline this run built. tools/nhl_shader_list.py turns the records
 * into the list the preloader uses (hashes and state only, no program bytes).
 * Chunk: u32 tag, u32 len, data. 'VPRG' {u32 hash, gpu, start; bytes}, 'FPRG' {u32 code; bytes},
 * 'PIPE' ShPipe. */
typedef struct { u32 vhash, vgpu, fcode, blend, nrt, rtfmt, exp32, cmask, cull, cube, stencil, clamp, ptmin, shadow_on; u8 sh[16][4]; } ShPipe;
static FILE* s_shrec; static int s_shrec_state = -1;
static u32 s_shrec_seen[1 << 16];
static int shrec_on(void)
{
    if (s_shrec_state < 0) { const char* e = getenv("NHL_SHADER_REC"); s_shrec_state = 0;
        if (e && *e && (s_shrec = fopen(e, "ab")) != NULL) s_shrec_state = 1; }
    return s_shrec_state;
}
static int shrec_new(u32 h)
{
    if (!h) h = 1;
    for (u32 i = h & 0xFFFFu, n = 0; n < 0x10000u; n++, i = (i + 1) & 0xFFFFu) {
        if (s_shrec_seen[i] == h) return 0;
        if (!s_shrec_seen[i]) { s_shrec_seen[i] = h; return 1; } }
    return 0;
}
static void shrec_put(u32 tag, const void* a, u32 na, const void* b, u32 nb)
{
    const u32 h[2] = { tag, na + nb };
    fwrite(h, 4, 2, s_shrec); fwrite(a, 1, na, s_shrec); if (nb) fwrite(b, 1, nb, s_shrec); fflush(s_shrec);
}
static void shrec_vp(u32 hash, u32 gpu, u32 start, const u8* p, u32 n)
{
    if (!shrec_on() || !shrec_new(hash ^ 0x11111111u)) return;
    const u32 a[3] = { hash, gpu, start }; shrec_put(0x47525056u, a, sizeof a, p, n);
}
static void shrec_pipe(ShPipe* k, const u8* fp, u32 n)
{
    if (!shrec_on()) return;
    if (shrec_new(k->fcode ^ 0x22222222u)) shrec_put(0x47525046u, &k->fcode, 4, fp, n);
    if (shrec_new(fxc_fnv32((const u8*)k, sizeof *k))) shrec_put(0x45504950u, k, sizeof *k, NULL, 0);
}
