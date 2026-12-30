# [#409b] Unchanged textures: python -I nhl_e409b.py <port dir> (after nhl_e409.py)
#  The first bind of a texture in a picture tests for "unchanged" before any layout work, and a
#  texture that has stayed the same for 8 full checks is sampled at 128 places instead of 512
#  (the full check every 8-15 pictures stays).
import sys, os
port = sys.argv[1]
f = os.path.join(port, 'ps3recomp', 'ps3recomp-master', 'libs', 'video', 'rsx_d3d12_backend.c')
raw = open(f, 'rb').read().decode('latin-1'); crlf = '\r\n' in raw; s = raw.replace('\r\n', '\n')
if '[#409b]' in s: sys.exit('already done')
if '[#409]' not in s: sys.exit('nhl_e409.py first')
def rep(old, new):
    global s
    if s.count(old) != 1: sys.exit('found %d: %s' % (s.count(old), old[:100]))
    s = s.replace(old, new)
rep("    u32 stable;         /* [#134] full checksum matches since the last upload */\n",
    "    u32 stable;         /* [#134] full checksum matches since the last upload */\n"
    "    u32 scsum2;         /* [#409b] 128-place checksum, taken when stable reached 8 */\n")
rep("static u32 tex_csum_sampled(const u8* base, u32 nbytes)\n{\n", """static u32 tex_csum_sampled2(const u8* base, u32 nbytes)   /* [#409b] */
{
    u64 h = 0xCBF29CE484222325ull ^ nbytes; const u64 P = 0x100000001B3ull;
    if (nbytes < 256u) return tex_csum(base, nbytes);
    for (u32 i = 0; i < 64u; i += 8) { u64 a, b; memcpy(&a, base + i, 8); memcpy(&b, base + nbytes - 64u + i, 8);
                                       h = (h ^ a) * P; h = (h ^ b) * P; }
    const u32 step = (nbytes - 8u) / 128u;
    for (u32 i = 0, o = 0; i < 128u; i++, o += step) { u64 a; memcpy(&a, base + o, 8); h = (h ^ a) * P; }
    return (u32)(h ^ (h >> 32));
}
static u32 tex_csum_sampled(const u8* base, u32 nbytes)
{
""")
rep("    rsx_tex_layout tl;\n    rsx_texture_layout(fmt, w, h, &tl);\n    /* [NHL local patch #173]", """    /* [#409b] the usual case first: known texture, unchanged */
    { static int quick = -1;
      if (quick < 0) quick = (getenv("TEX_LAZY_VERIFY") || getenv("TEX_NOCACHE") || getenv("NHL_COOKIE_WHITE") || getenv("NHL_TEX_PITCH")) ? 0 : 1;
      const int hs = (quick && !snap) ? s_tex_hint[tex_hint_at(off, w, h, fmt, cube)] - 1 : -1;
      if (hs >= 0) {
          VPTexSlot* c = &s_d3d.vp_tex[hs];
          const int lazy = tex_lazy(); const u32 fc = (u32)s_d3d.frame_count;
          if (c->res && c->key == off && c->w == w && c->h == h && c->fmt == fmt && c->cube == cube &&
              c->pitch == (((fmt & 0x20u) && !cube) ? tex_pitch : 0u) &&
              c->hbytes > 32768u && c->stable >= 2 && lazy > 0 && fc - c->ok_frame < (u32)lazy + ((u32)hs & 7u) &&
              (c->stable >= 8 ? tex_csum_sampled2(vm_base + c->off, c->hbytes) == c->scsum2
                              : tex_csum_sampled(vm_base + c->off, c->hbytes) == c->scsum)) {
              c->used = 1; c->last_frame = fc; return hs;
          }
      } }
    rsx_tex_layout tl;
    rsx_texture_layout(fmt, w, h, &tl);
    /* [NHL local patch #173]""")
rep("                c->used = 1; c->ok_frame = fc; if (c->stable < 255u) c->stable++;\n",
    "                c->used = 1; c->ok_frame = fc; if (c->stable < 255u) c->stable++;\n"
    "                if (c->stable == 8u && nb > 32768u) c->scsum2 = tex_csum_sampled2(vm_base + c->off, nb);   /* [#409b] */\n")
open(f, 'wb').write((s.replace('\n', '\r\n') if crlf else s).encode('latin-1')); print('ok', f)
