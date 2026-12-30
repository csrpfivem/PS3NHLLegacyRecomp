# [#410] Vertex data that has not changed is not copied again: python -I nhl_e410.py <port dir> (after nhl_e409.py)
import sys, os, shutil
port = sys.argv[1]
f = os.path.join(port, 'ps3recomp', 'ps3recomp-master', 'libs', 'video', 'rsx_d3d12_backend.c')
raw = open(f, 'rb').read().decode('latin-1'); crlf = '\r\n' in raw; s = raw.replace('\r\n', '\n')
if '[#410]' in s: sys.exit('already done')
if '[#409]' not in s: sys.exit('nhl_e409.py first')
def rep(old, new, n=1):
    global s
    if s.count(old) != n: sys.exit('expected %d, found %d: %s' % (n, s.count(old), old[:110]))
    s = s.replace(old, new)

rep("#define VP_RAW_BYTES      (96u << 20)   /* [#125] raw vertex bytes per frame half */\n",
    "#define VP_RAW_BYTES      (96u << 20)   /* [#125] raw vertex bytes per frame half */\n"
    "#define VP_KEEP_SEG       (12u << 20)   /* [#410] kept vertex data, 4 parts after the two halves */\n")
rep("rb.Width = (u64)VP_RAW_BYTES * 2u;", "rb.Width = (u64)VP_RAW_BYTES * 2u + (u64)VP_KEEP_SEG * 4u;   /* #410 */")
rep("s_d3d.vp_raw_offset = 0;", "s_d3d.vp_raw_offset = 0; s_vr_gen++;", 2)
rep("static ID3D12PipelineState* s_st_pso; static int s_st_vp_ok;",
    "static u32 s_vr_gen = 1;   /* [#410] batch number: the per-picture vertex area starts over */\n"
    "static ID3D12PipelineState* s_st_pso; static int s_st_vp_ok;")
rep("static struct { u64 draws, idx, bytes, fb_vs,", "static struct { u64 draws, idx, bytes, kept, stale, fb_vs,")
rep("%.1f MB raw | CPU fallback", "%.1f MB raw, %.1f MB reused (%llu stale) | CPU fallback")
rep("s_gv.bytes / 1048576.0, s_gv.fb_vs", "s_gv.bytes / 1048576.0, s_gv.kept / 1048576.0, s_gv.stale, s_gv.fb_vs")

rep("/* Copy the bytes guest vertices lo..hi read into vp_raw and fill the attribute\n", r"""/* [#410] In a match about 45% of the raw vertex bytes were large pieces the GPU already had: the
 * same mesh in several passes of a picture, and arena meshes that never change. A piece of 4 KB or
 * more is remembered by address and length:
 *  - again in the same picture: the first copy is used;
 *  - unchanged for some pictures (full checksum each time): copied once into a kept area and used
 *    from there. After that 64 places are compared on every use and everything every 8-15 pictures;
 *  - changed: back to a copy per picture, and each change makes the next trust take longer.
 * The kept area has 4 parts used in turn; a part is emptied 3 pictures before it is filled again.
 * NHL_VTX_KEEP=0 = copy always, 2 = check every use in full and count the stale ones. */
typedef struct { u32 ea, len, smp, ring, ring_gen, loc, part_gen, seen, full_gen; u64 h; u8 part, chg; u16 same; } VrEnt;
static VrEnt s_vr[2048][4];
static struct { u32 cur, off, gen[4], free_at; } s_vrk = { 0, 0, { 1, 1, 1, 1 }, 0 };
static u32 vr_sample(const u8* p, u32 n)
{
    u64 h = n; const u64 P = 0x9E3779B97F4A7C15ull; const u32 step = (n - 8u) / 63u;
    for (u32 i = 0, o = 0; i < 64u; i++, o += step) { u64 a; memcpy(&a, p + o, 8); h = (h ^ a) * P; h ^= h >> 31; }
    return (u32)(h ^ (h >> 32));
}
static u64 vr_full(const u8* p, u32 n)
{
    const u64 P = 0x9E3779B97F4A7C15ull;
    u64 h0 = n, h1 = 1, h2 = 2, h3 = 3; u32 i = 0;
    for (; i + 32 <= n; i += 32) {
        u64 a, b, c, d; memcpy(&a, p + i, 8); memcpy(&b, p + i + 8, 8); memcpy(&c, p + i + 16, 8); memcpy(&d, p + i + 24, 8);
        h0 = (h0 ^ a) * P; h1 = (h1 ^ b) * P; h2 = (h2 ^ c) * P; h3 = (h3 ^ d) * P;
        h0 ^= h0 >> 32; h1 ^= h1 >> 32; h2 ^= h2 >> 32; h3 ^= h3 >> 32;
    }
    for (; i < n; i++) h0 = (h0 ^ p[i]) * P;
    return h0 ^ (h1 * 31u) ^ (h2 * 961u) ^ (h3 * 29791u);
}
/* Where the bytes ea..ea+len are for the GPU, from the start of this picture's half: a copy it
 * already has, or gdst after copying them there (*used = 1). *te: the entry, for undoing. */
static u32 vr_place(u32 ea, u32 len, const u8* p, u8* half, u32 gdst, int* used, VrEnt** te)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("NHL_VTX_KEEP"); on = e ? atoi(e) : 1; }
    *used = 1; *te = NULL;
    if (!on || len < 4096u || len > VP_KEEP_SEG / 4u) { up_copy(half + gdst, p, len); return gdst; }
    const u32 gen = s_vr_gen, keep0 = (2u - s_d3d.vp_parity) * VP_RAW_BYTES;   /* kept area, seen from this half */
    VrEnt* set = s_vr[(ea * 0x9E3779B1u ^ len * 0x85EBCA77u) >> 21];
    VrEnt* e = NULL; VrEnt* old = &set[0];
    for (int i = 0; i < 4; i++) {
        if (set[i].ea == ea && set[i].len == len) { e = &set[i]; break; }
        if (gen - set[i].seen > gen - old->seen) old = &set[i];
    }
    const u32 smp = vr_sample(p, len);
    if (!e) {
        memset(old, 0, sizeof *old); e = old;
        e->ea = ea; e->len = len;
    } else if (e->smp == smp) {
        if (e->ring_gen == gen) {   /* already copied for this picture */
            if (on == 2 && vr_full(p, len) != e->h) s_gv.stale++;
            *used = 0; s_gv.kept += len; e->seen = gen; return e->ring;
        }
        const int kept = e->loc && e->part_gen == s_vrk.gen[e->part];
        if (kept && gen - e->full_gen < 8u + ((ea >> 8) & 7u)) {
            if (on == 2 && vr_full(p, len) != e->h) s_gv.stale++;
            *used = 0; s_gv.kept += len; e->seen = gen; return keep0 + e->loc;
        }
        if (gen != e->seen) {
            const u64 h = vr_full(p, len);
            if (e->h == h) {
                if (e->same < 60000u) e->same++;
                e->full_gen = gen; e->seen = gen;
                if (kept) { *used = 0; s_gv.kept += len; return keep0 + e->loc; }
                if (e->same >= (4u << e->chg) && gen >= s_vrk.free_at) {
                    u32 at = ((s_vrk.off + 15u) & ~15u) + (ea & 15u);
                    if (at + len + 32u > VP_KEEP_SEG) {   /* next part; whatever it held is copied anew */
                        s_vrk.cur = (s_vrk.cur + 1u) & 3u; s_vrk.off = 0; s_vrk.gen[s_vrk.cur]++; s_vrk.free_at = gen + 3u;
                    } else {
                        s_vrk.off = at + len + 16u;
                        e->part = (u8)s_vrk.cur; e->part_gen = s_vrk.gen[s_vrk.cur];
                        e->loc = s_vrk.cur * VP_KEEP_SEG + at;
                        up_copy(half + keep0 + e->loc, p, len);
                        *used = 0; return keep0 + e->loc;
                    }
                }
            } else {
                if (e->same && e->chg < 8u) e->chg++;
                e->same = 0; e->loc = 0;
            }
            e->h = h;
        }
    } else {
        if (e->same && e->chg < 8u) e->chg++;
        e->same = 0; e->loc = 0; e->h = 0;
    }
    if (on == 2) e->h = vr_full(p, len);
    e->smp = smp; e->seen = gen; e->ring = gdst; e->ring_gen = gen; *te = e;
    up_copy(half + gdst, p, len);
    return gdst;
}
/* Copy the bytes guest vertices lo..hi read into vp_raw and fill the attribute
""")
rep("""    u32 g0 = 0, g1 = 0, gdst = 0; int open = 0;
""", """    u32 g0 = 0, g1 = 0, gdst = 0; int open = 0, gs = 0, nte = 0; VrEnt* te[16];   /* #410 */
""")
i = s.index("    for (int i = 0; i <= ns; i++) {\n        if (open && (i == ns || seg[i].ea0 > g1 + 256u)) {")
j = s.index("            open = 0;\n", i)
s = s[:i] + """    for (int i = 0; i <= ns; i++) {
        if (open && (i == ns || seg[i].ea0 > g1 + 256u)) {   /* close the group: copy it, or point at the copy there is */
            int used; VrEnt* t1;
            const u32 at = vr_place(g0, g1 - g0, vm_base + g0, half, gdst, &used, &t1);   /* #410 */
            if (t1) te[nte++] = t1;
            if (used) off = gdst + (g1 - g0) + 16u;          /* pad: vf_be32 may read one dword past */
            else for (int q = gs; q < i; q++) d->attr[seg[q].k][0] += at - gdst;
""" + s[j:]
rep("            g0 = seg[i].ea0; g1 = seg[i].ea1; open = 1;\n", "            g0 = seg[i].ea0; g1 = seg[i].ea1; open = 1; gs = i;\n")
rep("if ((u64)gdst + (g1 - g0) + 32u > VP_RAW_BYTES) { s_gv.fb_room++; return 0; }",
    "if ((u64)gdst + (g1 - g0) + 32u > VP_RAW_BYTES) {\n"
    "            while (nte) te[--nte]->ring_gen = 0;   /* #410: those bytes are given back */\n"
    "            s_gv.fb_room++; return 0; }")
bak = os.path.join(port, 'runs', 'before_410'); os.makedirs(bak, exist_ok=True)
shutil.copy2(f, os.path.join(bak, 'rsx_d3d12_backend.c'))
open(f, 'wb').write((s.replace('\n', '\r\n') if crlf else s).encode('latin-1')); print('ok', f)
