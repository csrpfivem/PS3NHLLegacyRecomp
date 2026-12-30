/* [NHL local patch #419] Shader preloading progress at the bottom of the window (user 2026-12-29).
 * Drawn with ClearRenderTargetView rectangles on the swap-chain buffer: no shader or pipeline of its
 * own, and nothing of it reaches the guest's surfaces or captures. "Ready" = everything the preloader
 * started is finished, the extra vertex shaders of state 6 included. NHL_PRELOAD_BAR=0 = off. */
static int pre_progress(void)   /* 0..100, -1 = nothing to show */
{
    static int top, fin;
    int v = 0;
    if (s_pre_state <= 0) return -1;
    if (fin) return 100;
    if (s_pre_state == 2) v = s_pre_n ? 5 * s_pre_cur / s_pre_n : 0;
    else if (s_pre_state == 3) v = 5 + (s_pre_nps ? 45 * s_pre_cur / s_pre_nps : 0);
    else if (s_pre_state == 4) {
        int d = 0;
        for (int i = 0; i < s_pre_n; i++) d += s_pre_rows[i].done != 0;
        for (int i = 0; i < PRE_PSOJOBS; i++) d -= s_pre_jobs[i].state != 0;
        v = 50 + (d > 0 ? 40 * d / s_pre_n : 0);
    } else if (s_pre_state >= 5) {
        const int left = pre_pool_left(), togo = s_pre_state == 6 ? s_pre_nvp - s_pre_cur : 0;
        if (!left && !togo) {
            fin = 1;
            fprintf(stderr, "[PRELOAD] all done, %.1f s after start%c", (ps3_qpc_us() - s_pre_t0) / 1e6, 10);
            return 100;
        }
        const int l = left + togo;
        v = 90 + (l < s_pre_nvp ? 9 * (s_pre_nvp - l) / s_pre_nvp : 0);
    }
    if (v > 99) v = 99;
    if (v > top) top = v;
    return top;
}
static const struct { char c; u8 r[7]; } s_bar_font[] = {   /* 5x7, bit 4 = left */
    {'0',{14,17,19,21,25,17,14}}, {'1',{4,12,4,4,4,4,14}}, {'2',{14,17,1,2,4,8,31}}, {'3',{31,2,4,2,1,17,14}},
    {'4',{2,6,10,18,31,2,2}}, {'5',{31,16,30,1,1,17,14}}, {'6',{6,8,16,30,17,17,14}}, {'7',{31,1,2,4,8,8,8}},
    {'8',{14,17,17,14,17,17,14}}, {'9',{14,17,17,15,1,2,12}}, {'%',{24,25,2,4,8,19,3}},
    {'A',{14,17,17,31,17,17,17}}, {'D',{28,18,17,17,17,18,28}}, {'E',{31,16,16,30,16,16,31}}, {'G',{14,17,16,23,17,17,15}},
    {'H',{17,17,17,31,17,17,17}}, {'I',{14,4,4,4,4,4,14}}, {'N',{17,17,25,21,19,17,17}}, {'P',{30,17,17,30,16,16,16}},
    {'R',{30,17,17,30,20,18,17}}, {'S',{15,16,16,14,1,1,30}}, {'Y',{17,17,17,10,4,4,4}} };
static void bar_fill(ID3D12GraphicsCommandList* cl, D3D12_CPU_DESCRIPTOR_HANDLE rtv, const float* c, const D3D12_RECT* r, UINT n)
{
    if (n) cl->lpVtbl->ClearRenderTargetView(cl, rtv, c, n, r);
}
static void pre_bar_draw(ID3D12GraphicsCommandList* cl, D3D12_CPU_DESCRIPTOR_HANDLE rtv, u32 w, u32 h)
{
    static int on = -1; static unsigned long long t_done;
    if (on < 0) { const char* e = getenv("NHL_PRELOAD_BAR"); on = !(e && *e == '0'); }
    if (!on) return;
    const int pc = pre_progress();
    if (pc < 0) return;
    if (pc >= 100) {
        const unsigned long long now = ps3_qpc_us();
        if (!t_done) t_done = now;
        if (now - t_done > 4000000ull) { on = 0; return; }
    }
    LONG u = (LONG)h / 360; if (u < 1) u = 1;
    const LONG bw = 160 * u, pad = 6 * u, ph = 26 * u, pw = bw + 2 * pad;
    if ((LONG)w < pw || (LONG)h < ph + 4 * u) return;
    const LONG x0 = ((LONG)w - pw) / 2, y0 = (LONG)h - ph - 4 * u;
    static const float panel[4] = {0.04f, 0.05f, 0.07f, 1}, track[4] = {0.20f, 0.22f, 0.26f, 1},
                       blue[4] = {0.16f, 0.55f, 0.95f, 1}, green[4] = {0.20f, 0.75f, 0.35f, 1}, white[4] = {0.95f, 0.96f, 0.98f, 1};
    char t[40];
    if (pc >= 100) snprintf(t, sizeof t, "SHADERS READY"); else snprintf(t, sizeof t, "PREPARING SHADERS %d%%", pc);
    D3D12_RECT r = { x0, y0, x0 + pw, y0 + ph }; bar_fill(cl, rtv, panel, &r, 1);
    const LONG by = y0 + ph - pad - 5 * u;
    r = (D3D12_RECT){ x0 + pad, by, x0 + pad + bw, by + 5 * u }; bar_fill(cl, rtv, track, &r, 1);
    r.right = r.left + bw * pc / 100; if (r.right > r.left) bar_fill(cl, rtv, pc >= 100 ? green : blue, &r, 1);
    D3D12_RECT g[512]; UINT n = 0;
    LONG x = x0 + (pw - ((LONG)strlen(t) * 6 - 1) * u) / 2;
    const LONG ty = y0 + 5 * u;
    for (const char* c = t; *c; c++, x += 6 * u)
        for (u32 i = 0; i < sizeof s_bar_font / sizeof s_bar_font[0]; i++) {
            if (s_bar_font[i].c != *c) continue;
            for (int y = 0; y < 7; y++)
                for (int a = 0; a < 5; a++) {
                    if (!(s_bar_font[i].r[y] >> (4 - a) & 1)) continue;
                    int b = a; while (b < 4 && (s_bar_font[i].r[y] >> (3 - b) & 1)) b++;
                    if (n < 512) g[n++] = (D3D12_RECT){ x + a * u, ty + y * u, x + (b + 1) * u, ty + (y + 1) * u };
                    a = b;
                }
            break;
        }
    bar_fill(cl, rtv, white, g, n);
}
