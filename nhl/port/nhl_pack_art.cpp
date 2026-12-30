/* [NHL-375] Team-pack art from plain pictures. A pack maker drops PNGs in the pack folder and the game makes
 * its own file formats from them at run time: Apt picture files (.big: a BIGF with one RefPack-compressed DDS)
 * for logos, league logos and portraits, and RenderWare 4 texture files (.rpsgl, DXT1 / DXT3) for the ice.
 * Every output is one of the game's own files, read from the player's install, with the picture swapped --
 * nothing of the game is shipped. Port of tools/nhl_teampack_logos.py (which stays for making files ahead). */
#include "nhl_pack_art.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <thread>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include "miniz.h"
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")

static uint32_t rb32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t rl32(const uint8_t* p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static void wb32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* ---- pictures -------------------------------------------------------------------------------------- */
bool pa_load(const std::filesystem::path& path, PaImg& im)
{
    im = PaImg();
    const HRESULT ci = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    IWICImagingFactory* fac = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    IWICFormatConverter* cv = nullptr;
    const std::wstring w = path.wstring();
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, (void**)&fac)) &&
        SUCCEEDED(fac->CreateDecoderFromFilename(w.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(fac->CreateFormatConverter(&cv)) &&
        SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        UINT W = 0, H = 0;
        if (SUCCEEDED(cv->GetSize(&W, &H)) && W && H && W <= 8192 && H <= 8192) {
            im.px.resize((size_t)W * H * 4);
            if (SUCCEEDED(cv->CopyPixels(nullptr, W * 4, (UINT)im.px.size(), im.px.data()))) { im.w = (int)W; im.h = (int)H; ok = true; }
        }
    }
    if (cv) cv->Release();
    if (fr) fr->Release();
    if (dec) dec->Release();
    if (fac) fac->Release();
    if (SUCCEEDED(ci)) CoUninitialize();
    if (!ok) im = PaImg();
    return ok;
}

static PaImg canvas(int W, int H) { PaImg c; c.w = W; c.h = H; c.px.assign((size_t)W * H * 4, 0); return c; }

/* [NHL-378] f(first, last) over 0..n on every core; small jobs stay on this thread */
template <class F> static void in_parts(int n, bool big, const F& f)
{
    const int t = big ? std::clamp((int)std::thread::hardware_concurrency(), 1, 16) : 1;
    if (t < 2 || n < t) { f(0, n); return; }
    std::vector<std::thread> v;
    for (int i = 1; i < t; i++) v.emplace_back([&, i] { f((int)((int64_t)n * i / t), (int)((int64_t)n * (i + 1) / t)); });
    f(0, n / t);
    for (auto& x : v) x.join();
}

/* Area-average / bilinear resize with premultiplied alpha */
static PaImg resized(const PaImg& s, int W, int H)
{
    W = std::max(1, W); H = std::max(1, H);
    if (s.w == W && s.h == H) return s;
    PaImg o = canvas(W, H);
    struct Tap { int a; std::vector<float> w; };
    auto taps = [](int in, int out) {
        std::vector<Tap> t((size_t)out);
        const double sc = (double)in / out, r = std::max(1.0, sc);   /* triangle filter, widened when shrinking */
        for (int i = 0; i < out; i++) {
            const double c = (i + 0.5) * sc - 0.5;
            const int a = (int)std::floor(c - r) + 1, b = (int)std::ceil(c + r) - 1;
            Tap& k = t[(size_t)i];
            k.a = std::clamp(a, 0, in - 1);
            const int e = std::clamp(b, k.a, in - 1);
            double sum = 0;
            for (int x = k.a; x <= e; x++) { const double v = std::max(0.0, 1.0 - std::fabs(x - c) / r); k.w.push_back((float)v); sum += v; }
            if (sum <= 0) { k.w.assign(1, 1.f); k.a = std::clamp((int)std::lround(c), 0, in - 1); sum = 1; }
            for (float& v : k.w) v = (float)(v / sum);
        }
        return t;
    };
    const auto tx = taps(s.w, W), ty = taps(s.h, H);
    in_parts(H, (size_t)W * H > 1000000, [&](int from, int to) {
    std::vector<float> mid;
    for (int y0 = from; y0 < to; y0 += 64) {   /* [NHL-378] 64 rows at a time: only the source rows those need are held */
    const int y1 = std::min(to, y0 + 64), sa = ty[(size_t)y0].a;
    int se = sa; for (int y = y0; y < y1; y++) se = std::max(se, ty[(size_t)y].a + (int)ty[(size_t)y].w.size());
    mid.resize((size_t)W * (se - sa) * 4);
    for (int y = sa; y < se; y++)
        for (int x = 0; x < W; x++) {
            float v[4] = {};
            const Tap& k = tx[(size_t)x];
            for (size_t i = 0; i < k.w.size(); i++) {
                const uint8_t* p = &s.px[((size_t)y * s.w + k.a + i) * 4];
                const float a = p[3] * k.w[i];
                v[0] += p[0] * a; v[1] += p[1] * a; v[2] += p[2] * a; v[3] += a;
            }
            memcpy(&mid[((size_t)(y - sa) * W + x) * 4], v, sizeof v);
        }
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < W; x++) {
            float v[4] = {};
            const Tap& k = ty[(size_t)y];
            for (size_t i = 0; i < k.w.size(); i++) {
                const float* p = &mid[(((size_t)(k.a - sa) + i) * W + x) * 4];
                for (int c = 0; c < 4; c++) v[c] += p[c] * k.w[i];
            }
            uint8_t* d = &o.px[((size_t)y * W + x) * 4];
            if (v[3] > 0.25f) for (int c = 0; c < 3; c++) d[c] = (uint8_t)std::clamp((int)std::lround(v[c] / v[3]), 0, 255);
            d[3] = (uint8_t)std::clamp((int)std::lround(v[3]), 0, 255);
        }
    } });
    return o;
}

static PaImg fitted(const PaImg& s, double bw, double bh)
{
    const double k = std::min(bw / s.w, bh / s.h);
    return resized(s, (int)std::lround(s.w * k), (int)std::lround(s.h * k));
}

static void blend(PaImg& c, const PaImg& s, int x0, int y0, int alpha_pc = 100)
{
    for (int y = std::max(0, -y0); y < s.h && y + y0 < c.h; y++)
        for (int x = std::max(0, -x0); x < s.w && x + x0 < c.w; x++) {
            const uint8_t* p = &s.px[((size_t)y * s.w + x) * 4];
            uint8_t* d = &c.px[((size_t)(y + y0) * c.w + x + x0) * 4];
            const int a = p[3] * alpha_pc / 100, inv = d[3] * (255 - a) / 255, t = a + inv;
            if (!t) continue;
            for (int i = 0; i < 3; i++) d[i] = (uint8_t)((p[i] * a + d[i] * inv) / t);
            d[3] = (uint8_t)t;
        }
}

PaImg pa_load_crest(const std::filesystem::path& path)
{
    PaImg im;
    if (!pa_load(path, im)) return im;
    bool opaque = true;
    for (size_t i = 3; i < im.px.size(); i += 4) if (im.px[i] != 255) { opaque = false; break; }
    if (opaque) {   /* no transparency: clear the near-white area connected to the border */
        std::vector<uint8_t> m((size_t)im.w * im.h);
        std::vector<int> st;
        auto push = [&](int x, int y) {
            if (x < 0 || y < 0 || x >= im.w || y >= im.h) return;
            const size_t i = (size_t)y * im.w + x;
            const uint8_t* p = &im.px[i * 4];
            if (m[i] || std::min(p[0], std::min(p[1], p[2])) <= 235) return;
            m[i] = 1; st.push_back((int)i);
        };
        for (int x = 0; x < im.w; x++) { push(x, 0); push(x, im.h - 1); }
        for (int y = 0; y < im.h; y++) { push(0, y); push(im.w - 1, y); }
        while (!st.empty()) {
            const int i = st.back(); st.pop_back();
            const int x = i % im.w, y = i / im.w;
            push(x + 1, y); push(x - 1, y); push(x, y + 1); push(x, y - 1);
        }
        for (size_t i = 0; i < m.size(); i++) if (m[i]) im.px[i * 4 + 3] = 0;
    }
    int x0 = im.w, y0 = im.h, x1 = -1, y1 = -1;
    for (int y = 0; y < im.h; y++) for (int x = 0; x < im.w; x++)
        if (im.px[((size_t)y * im.w + x) * 4 + 3] > 8) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
    if (x1 < 0 || (x0 == 0 && y0 == 0 && x1 == im.w - 1 && y1 == im.h - 1)) return im;
    PaImg c = canvas(x1 - x0 + 1, y1 - y0 + 1);
    for (int y = 0; y < c.h; y++) memcpy(&c.px[(size_t)y * c.w * 4], &im.px[((size_t)(y + y0) * im.w + x0) * 4], (size_t)c.w * 4);
    return c;
}

PaImg pa_placeholder(const std::string& text, uint32_t rgb)
{
    const int S = 512;
    const int r = rgb >> 16 & 255, g = rgb >> 8 & 255, b = rgb & 255, lum = (r * 299 + g * 587 + b * 114) / 1000;
    const int tc = lum > 140 ? 20 : 240;
    PaImg o = canvas(S, S);
    /* the text's coverage, drawn white on black by GDI */
    std::vector<uint8_t> cov((size_t)S * S);
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = S; bi.bmiHeader.biHeight = -S; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bm = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (bm && bits) {
        HGDIOBJ old = SelectObject(dc, bm);
        memset(bits, 0, (size_t)S * S * 4);
        const std::wstring wt = std::filesystem::u8path(text).wstring();
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(255, 255, 255));
        for (int size = 240; size > 30; size -= 8) {
            HFONT f = CreateFontW(-size, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Arial");
            HGDIOBJ of = SelectObject(dc, f);
            SIZE sz = {};
            GetTextExtentPoint32W(dc, wt.c_str(), (int)wt.size(), &sz);
            const bool fits = sz.cx <= S * 66 / 100 && sz.cy <= S * 6 / 10;
            if (fits) TextOutW(dc, (S - sz.cx) / 2, (S - sz.cy) / 2, wt.c_str(), (int)wt.size());
            SelectObject(dc, of); DeleteObject(f);
            if (fits) break;
        }
        GdiFlush();
        for (size_t i = 0; i < cov.size(); i++) cov[i] = ((const uint8_t*)bits)[i * 4 + 1];
        SelectObject(dc, old);
    }
    if (bm) DeleteObject(bm);
    if (dc) DeleteDC(dc);
    for (int y = 0; y < S; y++) for (int x = 0; x < S; x++) {
        const double d = std::hypot(x + 0.5 - S / 2, y + 0.5 - S / 2);
        const double out = std::clamp(S / 2 - 8 - d + 0.5, 0.0, 1.0), in = std::clamp(S / 2 - 40 - d + 0.5, 0.0, 1.0);
        const double k = 0.55 + 0.45 * in, t = cov[(size_t)y * S + x] / 255.0 * in;
        uint8_t* p = &o.px[((size_t)y * S + x) * 4];
        p[0] = (uint8_t)(r * k * (1 - t) + tc * t); p[1] = (uint8_t)(g * k * (1 - t) + tc * t); p[2] = (uint8_t)(b * k * (1 - t) + tc * t);
        p[3] = (uint8_t)std::lround(out * 255);
    }
    return o;
}

PaImg pa_crest(const PaImg& logo, int W, int H, double frac, bool colours15)
{
    PaImg c = canvas(W, H);
    const PaImg l = fitted(logo, W * frac, H * frac);
    blend(c, l, (W - l.w) / 2, (H - l.h) / 2);
    if (colours15) for (size_t i = 0; i < c.px.size(); i++) if ((i & 3) != 3) c.px[i] &= 0xF8;
    return c;
}
/* The logo's main colour: the most common one that is not white, grey or near black (else the most common) */
uint32_t pa_main_colour(const PaImg& im)
{
    struct Bin { uint32_t n = 0, r = 0, g = 0, b = 0; };
    std::vector<Bin> bin(4096);
    for (size_t i = 0; i + 3 < im.px.size(); i += 4) {
        const uint8_t* p = &im.px[i];
        if (p[3] < 200) continue;
        Bin& q = bin[(size_t)(p[0] >> 4) << 8 | (size_t)(p[1] >> 4) << 4 | p[2] >> 4];
        q.n++; q.r += p[0]; q.g += p[1]; q.b += p[2];
    }
    const Bin* any = nullptr; const Bin* col = nullptr;
    for (const Bin& q : bin) {
        if (!q.n) continue;
        if (!any || q.n > any->n) any = &q;
        const int r = (int)(q.r / q.n), g = (int)(q.g / q.n), b = (int)(q.b / q.n), hi = std::max({ r, g, b }), lo = std::min({ r, g, b });
        if (hi > 50 && (hi - lo) * 100 > hi * 35 && (!col || q.n > col->n)) col = &q;
    }
    if (!col) col = any;
    return col ? (col->r / col->n) << 16 | (col->g / col->n) << 8 | col->b / col->n : 0x2A4A7Au;
}
static void fill_colour(PaImg& c, uint32_t rgb, int x0, int y0, int x1, int y1)   /* a little darker at the top */
{
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        const double k = 0.80 + 0.35 * (y - y0) / std::max(1, y1 - y0);
        uint8_t* p = &c.px[((size_t)y * c.w + x) * 4];
        for (int i = 0; i < 3; i++) p[i] = (uint8_t)std::min(255.0, (rgb >> (16 - 8 * i) & 255) * k);
        p[3] = 255;
    }
}
PaImg pa_backdrop(const PaImg& logo, int W, int H)
{
    PaImg c = canvas(W, H);
    const PaImg l = fitted(logo, W * 1.10, H * 0.95);
    blend(c, l, (W - l.w) / 2, (H - l.h) / 2);
    const double R = std::min(W, H) * 0.515;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        const double d = std::hypot(x + 0.5 - W / 2.0, y + 0.5 - H / 2.0);
        uint8_t& a = c.px[((size_t)y * W + x) * 4 + 3];
        a = (uint8_t)(a * (d >= R ? 0.0 : 0.5 + 0.5 * std::cos(d / R * 3.14159265)));
    }
    return c;
}
/* The bar behind a team's name (128 x 64, seen (7,9)-(121,55)): a glossy pill in the team's colour, logo cropped by it */
PaImg pa_pill(const PaImg& logo, int W, int H, uint32_t rgb)
{
    PaImg c = canvas(W, H);
    const double x0 = W * 7 / 128.0, y0 = H * 9 / 64.0, x1 = W * 121 / 128.0, y1 = H * 55 / 64.0, r = H * 7 / 64.0;
    fill_colour(c, rgb, (int)x0, (int)y0, (int)std::ceil(x1), (int)std::ceil(y1));
    const PaImg l = fitted(logo, (x1 - x0) * 0.92, (y1 - y0) * 1.75);
    blend(c, l, (int)std::lround((x0 + x1 - l.w) / 2), (int)std::lround((y0 + y1 - l.h) / 2));
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        uint8_t* p = &c.px[((size_t)y * W + x) * 4];
        const double px = x + 0.5, py = y + 0.5;
        if (py < (y0 + y1) / 2) { const double g = 0.10 + 0.22 * ((y0 + y1) / 2 - py) / ((y1 - y0) / 2); for (int i = 0; i < 3; i++) p[i] = (uint8_t)(p[i] + (255 - p[i]) * std::clamp(g, 0.0, 0.32)); }
        const double dx = std::max({ x0 + r - px, px - (x1 - r), 0.0 }), dy = std::max({ y0 + r - py, py - (y1 - r), 0.0 });
        p[3] = (uint8_t)(p[3] * std::clamp(r - std::hypot(dx, dy) + 0.5, 0.0, 1.0));
    }
    return c;
}
/* A calendar day (seen (7,6)-(90,79) of 128 x 128): the logo fills it, cut at the top left corner, soft at the edges */
PaImg pa_calendar(const PaImg& logo, int W, int H)
{
    PaImg c = canvas(W, H);
    const double k = W / 128.0, x0 = 7 * k, y0 = 6 * k, x1 = 90 * k, y1 = 79 * k, soft = 9 * k;
    const PaImg l = fitted(logo, (x1 - x0) * 1.12, (y1 - y0) * 1.12);
    blend(c, l, (int)std::lround((x0 + x1 - l.w) / 2), (int)std::lround((y0 + y1 - l.h) / 2));
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        const double px = x + 0.5, py = y + 0.5;
        const double cut = ((px - x0) + (py - y0) - 30 * k) / 1.41421356;
        const double t = std::clamp(std::min({ px - x0, x1 - px, py - y0, y1 - py, cut }) / soft, 0.0, 1.0);
        uint8_t* p = &c.px[((size_t)y * W + x) * 4];
        p[3] = (uint8_t)(p[3] * (1 - (1 - t) * (1 - t)));
        for (int i = 0; i < 3; i++) p[i] &= 0xF8;
    }
    return c;
}
/* The logo in the upper half and its reflection fading out below it */
PaImg pa_reflection(const PaImg& logo, int W, int H)
{
    PaImg c = canvas(W, H);
    const int top = std::min(H, W);
    const PaImg l = fitted(logo, W * 0.72, top * 0.72);
    const int x0 = (W - l.w) / 2, y0 = (top - l.h) / 2, n = l.h * 45 / 100;
    blend(c, l, x0, y0);
    for (int d = 0; d < n && y0 + l.h + 2 + d < H; d++) for (int x = 0; x < l.w; x++) {
        const uint8_t* s = &l.px[((size_t)(l.h - 1 - d) * l.w + x) * 4];
        uint8_t* p = &c.px[((size_t)(y0 + l.h + 2 + d) * W + x0 + x) * 4];
        memcpy(p, s, 3); const double f = 1.0 - (double)d / n; p[3] = (uint8_t)(s[3] * 0.34 * f * std::sqrt(f));
    }
    return c;
}
PaImg pa_portrait(const PaImg& face, int W, int H)
{
    /* the big file (512 x 512) shows its upper half; the small one (256 x 128) all of it */
    const int vis = std::min(H, W / 2);
    PaImg c = canvas(W, H);
    const PaImg l = fitted(face, vis, vis * 0.98);
    blend(c, l, (W - l.w) / 2, vis - l.h);
    return c;
}
PaImg pa_cover(const PaImg& im, int W, int H)
{
    const double k = std::max((double)W / im.w, (double)H / im.h);
    PaImg c = canvas(W, H);
    const PaImg l = resized(im, (int)std::lround(im.w * k), (int)std::lround(im.h * k));
    blend(c, l, (W - l.w) / 2, (H - l.h) / 2);
    return c;
}
PaImg pa_stretch(const PaImg& im, int W, int H) { return resized(im, W, H); }
PaImg pa_strip(const PaImg& im, int W, int H)
{
    if (im.w <= im.h) return resized(im, W, H);
    PaImg t = canvas(im.h, im.w);   /* a quarter turn clockwise: the strip's left end is the top */
    for (int y = 0; y < im.h; y++) for (int x = 0; x < im.w; x++)
        memcpy(&t.px[((size_t)x * t.w + (im.h - 1 - y)) * 4], &im.px[((size_t)y * im.w + x) * 4], 4);
    return resized(t, W, H);
}
PaImg pa_center_ice(const PaImg& logo, int W, int H)
{
    PaImg c = pa_crest(logo, W, H, 0.80);
    const int g = W * 14 / 1024;
    for (int y = 0; y < H; y++) for (int x = W / 2 - g; x < W / 2 + g; x++) memset(&c.px[((size_t)y * W + x) * 4], 0, 4);
    return c;
}

PaImg pa_jersey_preview(const std::vector<PaImg>& stock, uint32_t rgb)
{
    PaImg o;
    if (stock.size() < 2) return o;
    const int W = stock[0].w, H = stock[0].h;
    std::vector<float> m((size_t)W * H);
    for (size_t i = 0; i < stock.size(); i++) for (size_t j = i + 1; j < stock.size(); j++) {
        if (stock[j].w != W || stock[j].h != H || stock[i].w != W || stock[i].h != H) return o;
        for (size_t p = 0; p < m.size(); p++) for (int c = 0; c < 3; c++)
            if (std::abs(stock[i].px[p * 4 + c] - stock[j].px[p * 4 + c]) > 28) m[p] = 1;
    }
    auto pass = [&](int mode) {   /* 0 grow, 1 shrink, 2 soften */
        std::vector<float> n(m.size());
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            float hi = 0, lo = 1, s = 0; int k = 0;
            for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                const int xx = x + dx, yy = y + dy;
                if (xx < 0 || yy < 0 || xx >= W || yy >= H) continue;
                const float v = m[(size_t)yy * W + xx]; hi = std::max(hi, v); lo = std::min(lo, v); s += v; k++;
            }
            n[(size_t)y * W + x] = mode == 0 ? hi : mode == 1 ? lo : s / k;
        }
        m.swap(n);
    };
    pass(0); pass(1); pass(2);
    o = stock[0];
    const float col[3] = { (float)(rgb >> 16 & 255), (float)(rgb >> 8 & 255), (float)(rgb & 255) };
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        const float k = m[(size_t)y * W + x], sh = 1.05f - 0.2f * y / H;
        uint8_t* p = &o.px[((size_t)y * W + x) * 4];
        for (int c = 0; c < 3; c++) p[c] = (uint8_t)std::clamp(p[c] * (1 - k) + std::min(255.f, col[c] * sh) * k, 0.f, 255.f);
        p[3] = std::max(p[3], (uint8_t)(k * 255));
    }
    return o;
}

/* ---- DXT ------------------------------------------------------------------------------------------- */
static uint16_t c565(const float* c)
{
    const int r = std::clamp((int)std::lround(c[0] * 31 / 255), 0, 31), g = std::clamp((int)std::lround(c[1] * 63 / 255), 0, 63), b = std::clamp((int)std::lround(c[2] * 31 / 255), 0, 31);
    return (uint16_t)(r << 11 | g << 5 | b);
}
static void e565(uint16_t v, float* c) { c[0] = (v >> 11) * 255.f / 31; c[1] = (v >> 5 & 63) * 255.f / 63; c[2] = (v & 31) * 255.f / 31; }
/* one 4 x 4 colour block (four-colour mode) */
static void dxt_colour(const uint8_t* px, uint8_t* out, bool weigh_alpha)
{
    float mean[3] = {}, wsum = 0, w[16];
    for (int i = 0; i < 16; i++) { w[i] = weigh_alpha ? px[i * 4 + 3] / 255.f + 0.002f : 1.f; wsum += w[i]; for (int c = 0; c < 3; c++) mean[c] += px[i * 4 + c] * w[i]; }
    for (float& v : mean) v /= wsum;
    float cov[6] = {};
    for (int i = 0; i < 16; i++) {
        const float d[3] = { px[i * 4] - mean[0], px[i * 4 + 1] - mean[1], px[i * 4 + 2] - mean[2] };
        cov[0] += w[i] * d[0] * d[0]; cov[1] += w[i] * d[0] * d[1]; cov[2] += w[i] * d[0] * d[2]; cov[3] += w[i] * d[1] * d[1]; cov[4] += w[i] * d[1] * d[2]; cov[5] += w[i] * d[2] * d[2];
    }
    float ax[3] = { 0.9f, 1.0f, 0.7f };
    for (int k = 0; k < 8; k++) {
        const float t[3] = { cov[0] * ax[0] + cov[1] * ax[1] + cov[2] * ax[2], cov[1] * ax[0] + cov[3] * ax[1] + cov[4] * ax[2], cov[2] * ax[0] + cov[4] * ax[1] + cov[5] * ax[2] };
        const float m = std::max({ std::fabs(t[0]), std::fabs(t[1]), std::fabs(t[2]) });
        if (m < 1e-6f) break;
        for (int c = 0; c < 3; c++) ax[c] = t[c] / m;
    }
    float lo = 1e9f, hi = -1e9f; int il = 0, ih = 0;
    for (int i = 0; i < 16; i++) {
        if (weigh_alpha && px[i * 4 + 3] < 8) continue;
        const float d = px[i * 4] * ax[0] + px[i * 4 + 1] * ax[1] + px[i * 4 + 2] * ax[2];
        if (d < lo) { lo = d; il = i; }
        if (d > hi) { hi = d; ih = i; }
    }
    float a[3] = { (float)px[ih * 4], (float)px[ih * 4 + 1], (float)px[ih * 4 + 2] }, b[3] = { (float)px[il * 4], (float)px[il * 4 + 1], (float)px[il * 4 + 2] };
    float best = 1e30f; uint8_t bb[8] = {};
    for (int it = 0; it < 3; it++) {
        uint16_t e0 = c565(a), e1 = c565(b);
        if (e0 < e1) std::swap(e0, e1);
        float p[4][3]; e565(e0, p[0]); e565(e1, p[1]);
        for (int c = 0; c < 3; c++) { p[2][c] = (2 * p[0][c] + p[1][c]) / 3; p[3][c] = (p[0][c] + 2 * p[1][c]) / 3; }
        uint32_t idx = 0; float err = 0;
        float aa = 0, ab = 0, bbk = 0, ta[3] = {}, tb[3] = {};
        static const float kA[4] = { 1, 0, 2.f / 3, 1.f / 3 };
        for (int i = 0; i < 16; i++) {
            float bd = 1e30f; int bi = 0;
            for (int k = 0; k < (e0 == e1 ? 1 : 4); k++) {
                float d = 0; for (int c = 0; c < 3; c++) { const float q = px[i * 4 + c] - p[k][c]; d += q * q; }
                if (d < bd) { bd = d; bi = k; }
            }
            idx |= (uint32_t)bi << (2 * i); err += bd * w[i];
            const float u = kA[bi], v = 1 - u;
            aa += w[i] * u * u; ab += w[i] * u * v; bbk += w[i] * v * v;
            for (int c = 0; c < 3; c++) { ta[c] += w[i] * u * px[i * 4 + c]; tb[c] += w[i] * v * px[i * 4 + c]; }
        }
        if (err < best) {
            best = err;
            bb[0] = (uint8_t)e0; bb[1] = (uint8_t)(e0 >> 8); bb[2] = (uint8_t)e1; bb[3] = (uint8_t)(e1 >> 8);
            for (int k = 0; k < 4; k++) bb[4 + k] = (uint8_t)(idx >> (8 * k));
        }
        const float det = aa * bbk - ab * ab;
        if (std::fabs(det) < 1e-5f) break;
        for (int c = 0; c < 3; c++) { a[c] = std::clamp((ta[c] * bbk - tb[c] * ab) / det, 0.f, 255.f); b[c] = std::clamp((tb[c] * aa - ta[c] * ab) / det, 0.f, 255.f); }
    }
    memcpy(out, bb, 8);
}
static void dxt_alpha(const uint8_t* px, uint8_t* out)
{
    int lo = 255, hi = 0;
    for (int i = 0; i < 16; i++) { lo = std::min(lo, (int)px[i * 4 + 3]); hi = std::max(hi, (int)px[i * 4 + 3]); }
    out[0] = (uint8_t)hi; out[1] = (uint8_t)lo;
    uint64_t bits = 0;
    if (hi > lo) for (int i = 0; i < 16; i++) {
        int bd = 1 << 30, bi = 0;
        for (int k = 0; k < 8; k++) {
            const int v = k == 0 ? hi : k == 1 ? lo : ((8 - k) * hi + (k - 1) * lo) / 7;
            const int d = std::abs(v - px[i * 4 + 3]);
            if (d < bd) { bd = d; bi = k; }
        }
        bits |= (uint64_t)bi << (3 * i);
    }
    for (int k = 0; k < 6; k++) out[2 + k] = (uint8_t)(bits >> (8 * k));
}
/* DXT3: four bits of alpha a texel */
static void dxt3_alpha(const uint8_t* px, uint8_t* out)
{
    for (int i = 0; i < 8; i++) out[i] = (uint8_t)((px[i * 8 + 3] * 15 + 127) / 255 | (px[i * 8 + 7] * 15 + 127) / 255 << 4);
}
/* im and its smaller copies into `room` bytes at `out` (as many levels as fit); bs 8 = DXT1, 16 = DXT5 (dxt3: DXT3) */
static bool dxt_levels(const PaImg& im, int bs, uint8_t* out, size_t room, bool mips, bool dxt3 = false)
{
    PaImg cur = im;
    size_t at = 0;
    for (;;) {
        const int bw = std::max(1, (cur.w + 3) / 4), bh = std::max(1, (cur.h + 3) / 4);
        const size_t need = (size_t)bw * bh * bs;
        if (at + need > room) return at > 0;
        in_parts(bh, bw * bh > 60000, [&](int from, int to) { for (int by = from; by < to; by++) for (int bx = 0; bx < bw; bx++) {
            uint8_t px[64];
            for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++)
                memcpy(px + (y * 4 + x) * 4, &cur.px[((size_t)std::min(cur.h - 1, by * 4 + y) * cur.w + std::min(cur.w - 1, bx * 4 + x)) * 4], 4);
            uint8_t* o = out + at + ((size_t)by * bw + bx) * bs;
            if (bs == 16) { if (dxt3) dxt3_alpha(px, o); else dxt_alpha(px, o); dxt_colour(px, o + 8, true); }
            else dxt_colour(px, o, false);
        } });
        at += need;
        if (!mips || (cur.w == 1 && cur.h == 1)) return true;
        cur = resized(cur, std::max(1, cur.w / 2), std::max(1, cur.h / 2));
    }
}

/* ---- RefPack --------------------------------------------------------------------------------------- */
static bool ref_decode(const uint8_t* s, size_t n, std::vector<uint8_t>& out)
{
    if (n < 6 || s[1] != 0xFB) return false;
    size_t p = 2; const int nb = s[0] & 0x80 ? 4 : 3;
    size_t us = 0; for (int i = 0; i < nb; i++) us = us << 8 | s[p++];
    if (us > 64u << 20) return false;
    out.clear(); out.reserve(us + 4);
    while (p < n && out.size() < us) {
        const uint8_t b0 = s[p];
        size_t lit = 0, len = 0, off = 0; bool end = false;
        if (b0 < 0x80) { if (p + 2 > n) return false; lit = b0 & 3; len = ((b0 >> 2) & 7) + 3; off = ((size_t)(b0 & 0x60) << 3) + s[p + 1] + 1; p += 2; }
        else if (b0 < 0xC0) { if (p + 3 > n) return false; lit = s[p + 1] >> 6; len = (b0 & 0x3F) + 4; off = ((size_t)(s[p + 1] & 0x3F) << 8) + s[p + 2] + 1; p += 3; }
        else if (b0 < 0xE0) { if (p + 4 > n) return false; lit = b0 & 3; len = ((size_t)(b0 & 0x0C) << 6) + s[p + 3] + 5; off = ((size_t)(b0 & 0x10) << 12) + ((size_t)s[p + 1] << 8) + s[p + 2] + 1; p += 4; }
        else if (b0 < 0xFC) { lit = ((size_t)(b0 & 0x1F) + 1) * 4; p++; }
        else { lit = b0 & 3; p++; end = true; }
        if (p + lit > n) return false;
        out.insert(out.end(), s + p, s + p + lit); p += lit;
        if (len) { if (off > out.size()) return false; for (size_t i = 0; i < len; i++) out.push_back(out[out.size() - off]); }
        if (end) break;
    }
    if (out.size() < us) return false;
    out.resize(us);
    return true;
}
static std::vector<uint8_t> ref_encode(const std::vector<uint8_t>& d)
{
    const size_t n = d.size();
    std::vector<uint8_t> o = { 0x10, 0xFB, (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n };
    std::vector<int> head(1 << 16, -1), prev(n, -1);
    auto key = [&](size_t i) { return (size_t)((d[i] * 2654435761u ^ d[i + 1] * 40503u ^ d[i + 2] * 65599u * 7) >> 3 & 0xFFFF); };
    size_t i = 0, lit = 0;
    auto lits = [&](size_t upto) { while (upto - lit >= 4) { const size_t k = std::min<size_t>(112, (upto - lit) & ~(size_t)3); o.push_back((uint8_t)(0xE0 + (k - 4) / 4)); o.insert(o.end(), d.begin() + lit, d.begin() + lit + k); lit += k; } };
    while (i < n) {
        size_t bl = 0, bo = 0;
        if (i + 3 <= n) {
            int tries = 24; const size_t m = std::min<size_t>(1028, n - i);
            for (int p = head[key(i)]; p >= 0 && tries--; p = prev[(size_t)p]) {
                const size_t off = i - (size_t)p;
                if (off > 131072) break;
                size_t ln = 0; while (ln < m && d[(size_t)p + ln] == d[i + ln]) ln++;
                if (ln > bl) { bl = ln; bo = off; if (ln == m) break; }
            }
            if (!(bl >= 3 && (bo <= 1024 || (bl >= 4 && bo <= 16384) || bl >= 5))) bl = 0;
        }
        if (bl) {
            lits(i);
            const size_t r = i - lit, of = bo - 1, L = bl;
            if (bo <= 1024 && L <= 10) { o.push_back((uint8_t)(((of >> 3) & 0x60) | ((L - 3) << 2) | r)); o.push_back((uint8_t)of); }
            else if (bo <= 16384 && L >= 4 && L <= 67) { o.push_back((uint8_t)(0x80 | (L - 4))); o.push_back((uint8_t)((r << 6) | (of >> 8))); o.push_back((uint8_t)of); }
            else { o.push_back((uint8_t)(0xC0 | ((of >> 12) & 0x10) | (((L - 5) >> 6) & 0x0C) | r)); o.push_back((uint8_t)(of >> 8)); o.push_back((uint8_t)of); o.push_back((uint8_t)(L - 5)); }
            o.insert(o.end(), d.begin() + lit, d.begin() + lit + r);
            for (size_t j = i; j < i + L && j + 3 <= n; j++) { const size_t k = key(j); prev[j] = head[k]; head[k] = (int)j; }
            i += L; lit = i;
        } else {
            if (i + 3 <= n) { const size_t k = key(i); prev[i] = head[k]; head[k] = (int)i; }
            i++;
        }
    }
    lits(n);
    o.push_back((uint8_t)(0xFC + (n - lit)));
    o.insert(o.end(), d.begin() + lit, d.end());
    return o;
}

/* ---- Apt picture files ----------------------------------------------------------------------------- */
struct BigEnt { size_t off, size, field; };
static bool big_entries(const std::vector<uint8_t>& b, std::vector<BigEnt>& es, size_t& tex)
{
    if (b.size() < 16 || memcmp(b.data(), "BIG", 3) != 0) return false;
    const uint32_t n = rb32(&b[8]);
    size_t p = 16; bool have = false;
    for (uint32_t i = 0; i < n && n < 1000; i++) {
        if (p + 9 > b.size()) return false;
        const BigEnt e = { rb32(&b[p]), rb32(&b[p + 4]), p };
        p += 8; while (p < b.size() && b[p]) p++; p++;
        if (e.off + e.size > b.size()) return false;
        if (!have && e.size > 1000 && b[e.off] == 0x10 && b[e.off + 1] == 0xFB) { tex = es.size(); have = true; }
        es.push_back(e);
    }
    return have;
}
static bool big_dds(const std::vector<uint8_t>& b, std::vector<BigEnt>& es, size_t& t, std::vector<uint8_t>& dds, int& w, int& h)
{
    if (!big_entries(b, es, t) || !ref_decode(&b[es[t].off], es[t].size, dds) || dds.size() < 128 || memcmp(dds.data(), "DDS ", 4) != 0) return false;
    h = (int)rl32(&dds[12]); w = (int)rl32(&dds[16]);
    return w > 0 && h > 0 && w <= 4096 && h <= 4096;
}
bool pa_big_size(const std::vector<uint8_t>& b, int& w, int& h) { std::vector<BigEnt> es; size_t t = 0; std::vector<uint8_t> d; return big_dds(b, es, t, d, w, h); }
bool pa_big_read(const std::vector<uint8_t>& b, PaImg& im)
{
    std::vector<BigEnt> es; size_t t = 0; std::vector<uint8_t> d; int w = 0, h = 0;
    if (!big_dds(b, es, t, d, w, h) || memcmp(&d[84], "DXT", 3) == 0 || d.size() < 128 + (size_t)w * h * 4) return false;
    im = canvas(w, h);
    for (size_t i = 0; i < (size_t)w * h; i++) { const uint8_t* p = &d[128 + i * 4]; uint8_t* q = &im.px[i * 4]; q[0] = p[2]; q[1] = p[1]; q[2] = p[0]; q[3] = p[3]; }
    return true;
}
bool pa_big_make(const std::vector<uint8_t>& b, const PaImg& im, std::vector<uint8_t>& out)
{
    std::vector<BigEnt> es; size_t t = 0; std::vector<uint8_t> d; int w = 0, h = 0;
    if (!big_dds(b, es, t, d, w, h) || im.w != w || im.h != h) return false;
    const bool dxt5 = memcmp(&d[84], "DXT5", 4) == 0, dxt1 = memcmp(&d[84], "DXT1", 4) == 0;
    PaImg c = im;
    for (size_t i = 0; i < c.px.size(); i += 4) if (!c.px[i + 3]) c.px[i] = c.px[i + 1] = c.px[i + 2] = 0;
    if (dxt5 || dxt1) { if (!dxt_levels(c, dxt5 ? 16 : 8, &d[128], d.size() - 128, true)) return false; }
    else {
        if (d.size() < 128 + (size_t)w * h * 4) return false;
        for (size_t i = 0; i < (size_t)w * h; i++) { const uint8_t* p = &c.px[i * 4]; uint8_t* q = &d[128 + i * 4]; q[0] = p[2]; q[1] = p[1]; q[2] = p[0]; q[3] = p[3]; }
    }
    const std::vector<uint8_t> z = ref_encode(d);
    std::vector<uint8_t> chk;
    if (!ref_decode(z.data(), z.size(), chk) || chk != d) return false;
    const size_t o0 = es[t].off, oe = (o0 + es[t].size + 63) & ~(size_t)63, ne = (o0 + z.size() + 63) & ~(size_t)63;
    size_t end = 0; for (const auto& e : es) end = std::max(end, e.off + e.size);
    out.assign(b.begin(), b.begin() + (ptrdiff_t)o0);
    out.insert(out.end(), z.begin(), z.end());
    out.resize(ne, 0);
    if (oe < end) out.insert(out.end(), b.begin() + (ptrdiff_t)oe, b.begin() + (ptrdiff_t)end);
    for (size_t i = 0; i < es.size(); i++) {
        if (i == t) wb32(&out[es[i].field + 4], (uint32_t)z.size());
        else if (es[i].off >= oe) wb32(&out[es[i].field], (uint32_t)(es[i].off - oe + ne));
    }
    const uint32_t sz = (uint32_t)out.size();
    out[4] = (uint8_t)sz; out[5] = (uint8_t)(sz >> 8); out[6] = (uint8_t)(sz >> 16); out[7] = (uint8_t)(sz >> 24);
    return true;
}

/* ---- RenderWare 4 texture files -------------------------------------------------------------------- */
bool pa_unchunk(const std::vector<uint8_t>& f, std::vector<uint8_t>& raw)
{
    if (f.size() < 0x28 || memcmp(f.data(), "chunkzip", 8) != 0) { raw = f; return !f.empty(); }
    const uint32_t us = rb32(&f[12]), ch = rb32(&f[16]), n = rb32(&f[20]), al = rb32(&f[24]);
    if (!ch || !al || n > 100000 || us > 256u << 20) return false;
    raw.clear(); raw.reserve(us);
    size_t pos = 0x28;
    for (uint32_t c = 0; c < n; c++) {
        if (pos + 8 > f.size()) return false;
        const uint32_t cs = rb32(&f[pos]), ty = rb32(&f[pos + 4]); pos += 8;
        if (pos + cs > f.size()) return false;
        const size_t want = std::min<size_t>(ch, us - raw.size()), at = raw.size();
        raw.resize(at + want);
        if (ty == 1) { if (tinfl_decompress_mem_to_mem(&raw[at], want, &f[pos], cs, 0) != want) return false; }
        else if (cs == want) memcpy(&raw[at], &f[pos], cs);
        else return false;
        pos += cs; pos = (pos + 8 + al - 1) / al * al - 8;
    }
    return raw.size() == us;
}
struct Rw4Tex { size_t pix, size, name, name_len; int w, h, bs; };
static bool rw4_tex(const std::vector<uint8_t>& d, Rw4Tex& t)
{
    if (d.size() < 0x40 || memcmp(d.data(), "\x89RW4", 4) != 0) return false;
    const uint32_t n = rb32(&d[0x20]), dict = rb32(&d[0x30]);
    if (!n || n > 1000 || (uint64_t)dict + (uint64_t)n * 24 > d.size()) return false;
    auto ent = [&](uint32_t i, int k) { return rb32(&d[dict + (size_t)i * 24 + (size_t)k * 4]); };
    uint64_t gend = 0; int ras = -1, nam = -1, nr = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (ent(i, 5) == 0x10030) gend = std::max<uint64_t>(gend, (uint64_t)ent(i, 0) + ent(i, 2));
        if (ent(i, 5) == 0x20003) { ras = (int)i; nr++; }
        if (ent(i, 5) == 0xEC0010) nam = (int)i;
    }
    if (nr != 1 || nam < 0 || !gend || gend > d.size()) return false;
    const uint32_t rp = ent((uint32_t)ras, 0);
    if ((uint64_t)rp + 0x38 > d.size()) return false;
    const uint32_t pi = rb32(&d[rp]);
    if (pi >= n || ent(pi, 5) != 0x10030) return false;
    t.w = d[rp + 0x30] << 8 | d[rp + 0x31]; t.h = d[rp + 0x32] << 8 | d[rp + 0x33];
    /* [NHL-377] the pictures start after the main part (its size and alignment: 0x44, 0x48); some mods' files have bytes left over at the end */
    const uint64_t al = std::max<uint64_t>(1, rb32(&d[0x48])), base = (rb32(&d[0x44]) + al - 1) / al * al;
    t.pix = (size_t)((base && al <= 4096 && base + gend <= d.size() ? base : d.size() - gend) + ent(pi, 0)); t.size = ent(pi, 2);
    t.name = ent((uint32_t)nam, 0); t.name_len = ent((uint32_t)nam, 2);
    if (!t.w || !t.h || t.pix + t.size > d.size() || t.name + t.name_len > d.size()) return false;
    t.bs = t.size * 4 >= (size_t)t.w * t.h * 3 ? 16 : 8;
    return t.size < (size_t)t.w * t.h * 3 / 2 + 4096;
}
bool pa_rw4_size(const std::vector<uint8_t>& f, int& w, int& h)
{
    std::vector<uint8_t> d; Rw4Tex t;
    if (!pa_unchunk(f, d) || !rw4_tex(d, t)) return false;
    w = t.w; h = t.h; return true;
}
bool pa_rw4_make(const std::vector<uint8_t>& f, const PaImg& im, const std::string& from, const std::string& to, std::vector<uint8_t>& out)
{
    Rw4Tex t;
    if (from.size() != to.size() || !pa_unchunk(f, out) || !rw4_tex(out, t) || im.w != t.w || im.h != t.h) return false;
    PaImg c = im;
    if (t.bs == 8) for (size_t i = 0; i < c.px.size(); i += 4) {   /* no alpha there: white ice behind */
        for (int k = 0; k < 3; k++) c.px[i + k] = (uint8_t)((c.px[i + k] * c.px[i + 3] + 0xE6 * (255 - c.px[i + 3])) / 255);
        c.px[i + 3] = 255;
    }
    if (!dxt_levels(c, t.bs, &out[t.pix], t.size, true, true)) return false;
    int n = 0;   /* "_<from>_" in the texture's name */
    for (size_t i = t.name + 8; i + from.size() + 2 <= t.name + t.name_len; i++)
        if (out[i] == '_' && memcmp(&out[i + 1], from.data(), from.size()) == 0 && (out[i + 1 + from.size()] == '_' || out[i + 1 + from.size()] == '.'))
            { memcpy(&out[i + 1], to.data(), to.size()); n++; }
    return n > 0;
}

/* ---- [NHL-384] texture files with several textures ------------------------------------------------------ */
struct Rw4One { std::string name; size_t ras, pix_ent, pix, size, name_at; int w, h; uint32_t fmt; };
static bool rw4_all(const std::vector<uint8_t>& d, std::vector<Rw4One>& ts, size_t& base)
{
    if (d.size() < 0x60 || memcmp(d.data(), "\x89RW4", 4) != 0) return false;
    const uint32_t n = rb32(&d[0x20]), dict = rb32(&d[0x30]);
    if (!n || n > 1000 || (uint64_t)dict + (uint64_t)n * 24 > d.size()) return false;
    const auto ent = [&](uint32_t i, int k) { return rb32(&d[dict + (size_t)i * 24 + (size_t)k * 4]); };
    const size_t al = std::max<size_t>(1, rb32(&d[0x48]));
    base = (rb32(&d[0x44]) + al - 1) / al * al;
    for (uint32_t i = 0; i < n; i++) {
        if (ent(i, 5) != 0xEC0010) continue;
        const size_t no = ent(i, 0);
        if (no + 8 > d.size()) return false;
        const uint32_t c = rb32(&d[no]);
        for (uint32_t k = 0; k < c && k < 1000 && no + 20 + (size_t)k * 12 <= d.size(); k++) {
            const size_t e = no + 8 + (size_t)k * 12, na = rb32(&d[e]); const uint32_t ri = rb32(&d[e + 8]);
            if (rb32(&d[e + 4]) != 0x20003 || ri >= n || na >= d.size()) continue;
            const size_t rp = ent(ri, 0);
            if (rp + 0x38 > d.size()) return false;
            const uint32_t pi = rb32(&d[rp]);
            if (pi >= n || ent(pi, 5) != 0x10030 || base + ent(pi, 0) + ent(pi, 2) > d.size()) return false;
            ts.push_back({ std::string((const char*)&d[na], strnlen((const char*)&d[na], d.size() - na)), rp, dict + (size_t)pi * 24, base + ent(pi, 0), ent(pi, 2), na,
                           d[rp + 0x30] << 8 | d[rp + 0x31], d[rp + 0x32] << 8 | d[rp + 0x33], rb32(&d[rp + 0x20]) });
        }
    }
    return !ts.empty();
}
bool pa_rw4_put(std::vector<uint8_t>& d, const std::string& pre, const std::string& suf, const PaImg& im, int most)
{
    std::vector<Rw4One> ts; size_t base = 0;
    if (!im.ok() || !rw4_all(d, ts, base)) return false;
    const Rw4One* t = nullptr;
    for (const auto& x : ts) if (x.name.compare(0, pre.size(), pre) == 0 && x.name.find(suf) != std::string::npos) t = &x;
    if (!t || t->w < 4 || t->h < 4 || t->fmt < 0x83F0 || t->fmt > 0x83F3) return false;
    int W = t->w, H = t->h;
    while (std::max(W, H) * 2 <= most && im.w * 4 > W * 5) { W *= 2; H *= 2; }   /* only as large as the picture is worth */
    const int bs = t->fmt < 0x83F2 ? 8 : 16;
    PaImg c = im.w == W && im.h == H ? im : resized(im, W, H);
    if (bs == 8) for (size_t i = 0; i < c.px.size(); i += 4) { for (int k = 0; k < 3; k++) c.px[i + k] = (uint8_t)((c.px[i + k] * c.px[i + 3] + 0xE6 * (255 - c.px[i + 3])) / 255); c.px[i + 3] = 255; }
    if (W == t->w) return dxt_levels(c, bs, &d[t->pix], t->size, true, t->fmt == 0x83F2);
    size_t need = 0; int levels = 0;
    for (int w = W, h = H; ; w = std::max(1, w / 2), h = std::max(1, h / 2)) { need += (size_t)((w + 3) / 4) * ((h + 3) / 4) * bs; levels++; if (w == 1 && h == 1) break; }
    std::vector<const Rw4One*> order;
    for (const auto& x : ts) order.push_back(&x);
    std::sort(order.begin(), order.end(), [](const Rw4One* a, const Rw4One* b) { return a->pix < b->pix; });
    const auto put = [&](std::vector<uint8_t>& o, size_t p, uint32_t v) { o[p] = (uint8_t)(v >> 24); o[p + 1] = (uint8_t)(v >> 16); o[p + 2] = (uint8_t)(v >> 8); o[p + 3] = (uint8_t)v; };
    std::vector<uint8_t> o(d.begin(), d.begin() + (ptrdiff_t)base);
    for (const Rw4One* x : order) {
        o.resize(base + (o.size() - base + 0x7F) / 0x80 * 0x80, 0);
        const size_t at = o.size();
        if (x == t) {
            o.resize(at + need);
            if (!dxt_levels(c, bs, &o[at], need, true, t->fmt == 0x83F2)) return false;
            put(o, t->pix_ent + 8, (uint32_t)need);
            o[t->ras + 0x30] = (uint8_t)(W >> 8); o[t->ras + 0x31] = (uint8_t)W; o[t->ras + 0x32] = (uint8_t)(H >> 8); o[t->ras + 0x33] = (uint8_t)H; o[t->ras + 0x34] = (uint8_t)levels;
        } else o.insert(o.end(), d.begin() + (ptrdiff_t)x->pix, d.begin() + (ptrdiff_t)(x->pix + x->size));
        put(o, x->pix_ent, (uint32_t)(at - base));
    }
    put(o, 0x4C, (uint32_t)(o.size() - base));
    d.swap(o);
    return true;
}
int pa_rw4_flat(std::vector<uint8_t>& d, const std::string& pre)
{
    std::vector<Rw4One> ts; size_t base = 0; int n = 0;
    if (!rw4_all(d, ts, base)) return 0;
    for (const auto& t : ts) {
        if (t.name.compare(0, pre.size(), pre) != 0 || (t.name.find("_nm.") == std::string::npos && t.name.find("_sm.") == std::string::npos)) continue;
        const size_t bs = t.fmt < 0x83F2 ? 8 : 16;
        std::map<std::string, int> hist; const std::string* top = nullptr; int most = 0;
        for (size_t p = t.pix; p + bs <= t.pix + t.size; p += bs) { const auto it = hist.try_emplace(std::string((const char*)&d[p], bs), 0).first; if (++it->second > most) { most = it->second; top = &it->first; } }
        if (!top) continue;
        const std::string b = *top;
        for (size_t p = t.pix; p + bs <= t.pix + t.size; p += bs) memcpy(&d[p], b.data(), bs);
        n++;
    }
    return n;
}
int pa_rw4_rename(std::vector<uint8_t>& d, const std::string& to)
{
    std::vector<Rw4One> ts; size_t base = 0; int n = 0;
    if (!rw4_all(d, ts, base)) return 0;
    std::vector<uint8_t> tail;   /* names that got longer: after the header block, before the pixels */
    std::vector<std::pair<size_t, size_t>> moved;   /* old place of the name, new place in tail */
    for (const auto& t : ts) {   /* jersey_1_5_3_0_nm.Raster: the three numbers after the kind. Mods have files with another jersey's id inside */
        const size_t a = t.name.find('_');
        size_t b = a; int k = 0;
        while (b != std::string::npos && b < t.name.size() && k < 3) {
            size_t e = b + 1; while (e < t.name.size() && isdigit((unsigned char)t.name[e])) e++;
            if (e == b + 1 || e >= t.name.size() || (t.name[e] != '_' && t.name[e] != '.')) break;
            b = e; k++;
        }
        if (k != 3) continue;
        const std::string nw = t.name.substr(0, a + 1) + to + t.name.substr(b);
        if (nw.size() > t.name.size()) { moved.push_back({ t.name_at, tail.size() }); tail.insert(tail.end(), nw.begin(), nw.end()); tail.push_back(0); }
        else for (size_t i = 0; i < t.name.size(); i++) d[t.name_at + i] = i < nw.size() ? (uint8_t)nw[i] : 0;
        n++;
    }
    if (!moved.empty()) {
        const auto put = [&](size_t p, uint32_t v) { d[p] = (uint8_t)(v >> 24); d[p + 1] = (uint8_t)(v >> 16); d[p + 2] = (uint8_t)(v >> 8); d[p + 3] = (uint8_t)v; };
        const size_t al = std::max<size_t>(0x80, rb32(&d[0x48])), old = base;
        tail.resize((tail.size() + al - 1) / al * al, 0);
        const uint32_t cnt = rb32(&d[0x20]), dict = rb32(&d[0x30]);
        for (uint32_t i = 0; i < cnt; i++) {
            if (rb32(&d[dict + (size_t)i * 24 + 20]) != 0xEC0010) continue;
            const size_t no = rb32(&d[dict + (size_t)i * 24]); const uint32_t c = rb32(&d[no]);
            for (uint32_t k = 0; k < c && k < 1000 && no + 20 + (size_t)k * 12 <= old; k++)
                for (const auto& m : moved) if (rb32(&d[no + 8 + (size_t)k * 12]) == m.first) { put(no + 8 + (size_t)k * 12, (uint32_t)(old + m.second)); break; }
        }
        put(0x44, (uint32_t)(old + tail.size()));
        d.insert(d.begin() + (ptrdiff_t)old, tail.begin(), tail.end());
    }
    return n == (int)ts.size() ? n : 0;
}

/* ---- [NHL-377] the game's own pictures, for the Team Pack Editor ------------------------------------ */
static bool dxt_read(const uint8_t* s, size_t n, int w, int h, int kind, PaImg& im)   /* kind 1, 3 or 5 */
{
    const int bs = kind == 1 ? 8 : 16, bw = (w + 3) / 4, bh = (h + 3) / 4;
    if ((size_t)bw * bh * bs > n) return false;
    im = canvas(w, h);
    for (int by = 0; by < bh; by++) for (int bx = 0; bx < bw; bx++, s += bs) {
        const uint8_t* c = kind == 1 ? s : s + 8;
        const uint16_t a = (uint16_t)(c[0] | c[1] << 8), b = (uint16_t)(c[2] | c[3] << 8);
        float p[4][3]; e565(a, p[0]); e565(b, p[1]);
        const bool four = kind != 1 || a > b;
        for (int k = 0; k < 3; k++) { p[2][k] = four ? (2 * p[0][k] + p[1][k]) / 3 : (p[0][k] + p[1][k]) / 2; p[3][k] = four ? (p[0][k] + 2 * p[1][k]) / 3 : 0; }
        const uint32_t ix = rl32(c + 4);
        uint64_t ab = 0; int al[8] = {};
        if (kind == 5) {
            for (int k = 0; k < 6; k++) ab |= (uint64_t)s[2 + k] << (8 * k);
            al[0] = s[0]; al[1] = s[1];
            for (int k = 2; k < 8; k++) al[k] = al[0] > al[1] ? ((8 - k) * al[0] + (k - 1) * al[1]) / 7 : k < 6 ? ((6 - k) * al[0] + (k - 1) * al[1]) / 5 : k == 6 ? 0 : 255;
        }
        for (int i = 0; i < 16; i++) {
            const int x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
            if (x >= w || y >= h) continue;
            const int k = (int)(ix >> (2 * i) & 3);
            uint8_t* q = &im.px[((size_t)y * w + x) * 4];
            for (int j = 0; j < 3; j++) q[j] = (uint8_t)std::lround(p[k][j]);
            q[3] = kind == 1 ? (uint8_t)(!four && k == 3 ? 0 : 255) : kind == 3 ? (uint8_t)((s[i / 2] >> (i & 1 ? 4 : 0) & 15) * 17) : (uint8_t)al[ab >> (3 * i) & 7];
        }
    }
    return true;
}
bool pa_any_read(const std::vector<uint8_t>& f, PaImg& im)
{
    if (f.size() > 16 && memcmp(f.data(), "BIG", 3) == 0) {
        if (pa_big_read(f, im)) return true;
        std::vector<BigEnt> es; size_t t = 0; std::vector<uint8_t> d; int w = 0, h = 0;
        if (!big_dds(f, es, t, d, w, h) || memcmp(&d[84], "DXT", 3) != 0) return false;
        return dxt_read(&d[128], d.size() - 128, w, h, d[87] - '0', im);
    }
    std::vector<uint8_t> d; Rw4Tex t;
    if (!pa_unchunk(f, d) || !rw4_tex(d, t)) return false;
    return dxt_read(&d[t.pix], t.size, t.w, t.h, t.bs == 8 ? 1 : 3, im);
}
void pa_dxt3_chain(const PaImg& im, std::vector<uint8_t>& out)
{
    size_t n = 0;
    for (int w = im.w, h = im.h; ; w = std::max(1, w / 2), h = std::max(1, h / 2)) { n += (size_t)((w + 3) / 4) * ((h + 3) / 4) * 16; if (w == 1 && h == 1) break; }
    out.resize(n);
    dxt_levels(im, 16, out.data(), n, true, true);
}
bool pa_rw4_pixels(const std::vector<uint8_t>& f, std::vector<uint8_t>& px, int& w, int& h)
{
    std::vector<uint8_t> d; Rw4Tex t;
    if (!pa_unchunk(f, d) || !rw4_tex(d, t)) return false;
    const size_t n = std::min(t.size, (size_t)((t.w + 3) / 4) * ((t.h + 3) / 4) * t.bs);
    px.assign(d.begin() + (ptrdiff_t)t.pix, d.begin() + (ptrdiff_t)(t.pix + n)); w = t.w; h = t.h;
    return true;
}
/* [NHL-378] A drawn rink usually has its boards as a dark line around it: not part of the ice. The dark, colourless pixels
 * joined to the picture's edge are that line; they and all outside them get the ice beside them (so the lines on the ice
 * go on to the boards). Left alone when it isn't a thin line around the whole picture. */
static void drop_outline(PaImg& s)
{
    const int w = s.w, h = s.h;
    std::vector<uint8_t> m((size_t)w * h);   /* 1 = the line, 2 = outside it */
    std::vector<int> q;
    const auto dark = [&](size_t i) { const uint8_t* p = &s.px[i * 4]; const int hi = std::max({ p[0], p[1], p[2] }), lo = std::min({ p[0], p[1], p[2] }); return p[3] > 128 && hi < 150 && hi - lo < 45; };
    const auto spread = [&](uint8_t v, const auto& ok) {
        for (size_t k = 0; k < q.size(); k++) {
            const int x = q[k] % w, y = q[k] / w;
            for (int d = 0; d < 8; d++) {
                static const int DX[8] = { 1, -1, 0, 0, 1, 1, -1, -1 }, DY[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
                if (v == 2 && d > 3) break;
                const int a = x + DX[d], b = y + DY[d];
                if (a < 0 || b < 0 || a >= w || b >= h) continue;
                const size_t i = (size_t)b * w + a;
                if (!m[i] && ok(i)) { m[i] = v; q.push_back((int)i); }
            }
        }
    };
    const int e = std::max(2, w / 300);   /* the cut may be a pixel or two outside the line */
    int side[4] = {};
    const auto seed = [&](int x, int y, int k) { const size_t i = (size_t)y * w + x; if (dark(i)) { side[k]++; if (!m[i]) { m[i] = 1; q.push_back((int)i); } } };
    for (int y = h * 4 / 10; y < h * 6 / 10; y++) for (int x = 0; x < e; x++) { seed(x, y, 0); seed(w - 1 - x, y, 1); }
    for (int x = w * 4 / 10; x < w * 6 / 10; x++) for (int y = 0; y < e; y++) { seed(x, y, 2); seed(x, h - 1 - y, 3); }
    if (side[0] < h / 10 || side[1] < h / 10 || side[2] < w / 10 || side[3] < w / 10) return;
    spread(1, dark);
    if (q.size() > (size_t)w * h / 20) return;
    const int grow = 2 + w / 450;   /* its soft edge */
    std::vector<int> ring = q;
    for (int g = 0; g < grow; g++) {
        std::vector<int> next;
        for (const int i : ring) for (const int d : { 1, -1, w, -w }) {
            const int x = i % w, j = i + d;
            if ((d == 1 && x == w - 1) || (d == -1 && x == 0) || j < 0 || j >= w * h || m[(size_t)j]) continue;
            m[(size_t)j] = 1; next.push_back(j);
        }
        ring.swap(next);
    }
    q.clear();
    for (const int i : { 0, w - 1, (h - 1) * w, h * w - 1 }) if (!m[(size_t)i]) { m[(size_t)i] = 2; q.push_back(i); }
    spread(2, [](size_t) { return true; });
    if (q.size() > (size_t)w * h / 8) return;   /* it ran inside: the line has a gap */
    int first = -1, last = -1;
    for (int y = 0; y < h; y++) {
        const size_t r = (size_t)y * w;
        int a = 0, b = w - 1;
        while (a < w && m[r + a]) a++;
        while (b >= 0 && m[r + b]) b--;
        if (a >= w || b - a < w / 5) continue;
        if (first < 0) first = y;
        last = y;
        for (int x = 0; x < a; x++) memcpy(&s.px[(r + x) * 4], &s.px[(r + a) * 4], 4);
        for (int x = b + 1; x < w; x++) memcpy(&s.px[(r + x) * 4], &s.px[(r + b) * 4], 4);
    }
    if (first < 0) return;
    for (int y = 0; y < first; y++) memcpy(&s.px[(size_t)y * w * 4], &s.px[(size_t)first * w * 4], (size_t)w * 4);
    for (int y = last + 1; y < h; y++) memcpy(&s.px[(size_t)y * w * 4], &s.px[(size_t)last * w * 4], (size_t)w * 4);
}
PaImg pa_full_ice(const PaImg& im, int W)
{
    PaImg s = im;
    if (im.w > im.h) {   /* drawn lying: a quarter turn */
        s = canvas(im.h, im.w);
        for (int y = 0; y < im.h; y++) for (int x = 0; x < im.w; x++) memcpy(&s.px[((size_t)x * s.w + (im.h - 1 - y)) * 4], &im.px[((size_t)y * im.w + x) * 4], 4);
    }
    const int H = W * 2, S = W / 1024;
    /* two kinds: the 1:2 template (its sides are the wide rink's), or a drawing of a rink in its true shape, maybe with a margin */
    int x0 = s.w, x1 = -1, y0_ = s.h, y1_ = -1;
    {
        std::vector<int> cx((size_t)s.w), cy((size_t)s.h);
        for (int y = 0; y < s.h; y++) for (int x = 0; x < s.w; x++) {
            const uint8_t* q = &s.px[((size_t)y * s.w + x) * 4];
            if (q[3] > 40 && std::min({ q[0], q[1], q[2] }) < 150) { cx[(size_t)x]++; cy[(size_t)y]++; }
        }
        for (int x = 0; x < s.w; x++) if (cx[(size_t)x] > s.h / 100) { x0 = std::min(x0, x); x1 = x; }
        for (int y = 0; y < s.h; y++) if (cy[(size_t)y] > s.w / 100) { y0_ = std::min(y0_, y); y1_ = y; }
    }
    const bool cut = x1 > x0 && y1_ > y0_ && (y1_ - y0_) > 2.15 * (x1 - x0) && (y1_ - y0_) < 2.6 * (x1 - x0) && y1_ - y0_ > s.h * 7 / 10;
    const bool real = cut || s.h > 2.15 * s.w;
    if (cut) {
        PaImg q = canvas(x1 - x0 + 1, y1_ - y0_ + 1);
        for (int y = 0; y < q.h; y++) memcpy(&q.px[(size_t)y * q.w * 4], &s.px[((size_t)(y + y0_) * s.w + x0) * 4], (size_t)q.w * 4);
        s = q;
    }
    if (real) drop_outline(s);
    if (real) {   /* the narrow rink takes the middle 86 % of the width; the edge goes on outward */
        const int iw = 880 * S, dx = (W - iw) / 2;
        const PaImg q = resized(s, iw, H);
        s = canvas(W, H);
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) memcpy(&s.px[((size_t)y * W + x) * 4], &q.px[((size_t)y * iw + std::clamp(x - dx, 0, iw - 1)) * 4], 4);
    } else {
        s = resized(s, W, H);
        long dark = 0;   /* the narrow rink on the template, black beside it: the edge goes on outward for the wide rink */
        for (int y = H / 4; y < H * 3 / 4; y++) for (int x = 0; x < 60 * S; x++) { const uint8_t* q = &s.px[((size_t)y * W + x) * 4]; dark += q[3] < 40 || std::max({ q[0], q[1], q[2] }) < 60; }
        if (dark > 60L * S * (H / 2) * 9 / 10)
            for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (x < 74 * S || x > W - 1 - 74 * S) memcpy(&s.px[((size_t)y * W + x) * 4], &s.px[((size_t)y * W + (x < 74 * S ? 74 * S : W - 1 - 74 * S)) * 4], 4);
    }
    {   /* black or nothing outside its rounded corners: the ice goes on there too, the boards and the cut below end it (the wide rink's corners are further out) */
        const auto off = [&](int x, int y) { const uint8_t* q = &s.px[((size_t)y * W + x) * 4]; return q[3] < 128 || std::max({ q[0], q[1], q[2] }) < 60; };
        for (int k = 0; k < H * 3 / 10; k++) for (const int y : { H * 3 / 10 - 1 - k, H - H * 3 / 10 + k }) for (int side = 0; side < 2; side++) {
            const auto at = [&](int x) { return side ? W - 1 - x : x; };
            int e = 0; while (e < W / 2 && off(at(e), y)) e++;
            if (e == 0) continue;
            const int in = y < H / 2 ? y + 1 : y - 1;
            for (int x = 0; x < std::min(e + 4 * S, W / 2); x++) {
                const bool none = e >= W / 2;   /* a whole dark row (the picture's rim): the row before it */
                memcpy(&s.px[((size_t)y * W + at(x)) * 4], none ? &s.px[((size_t)in * W + at(x)) * 4] : &s.px[((size_t)y * W + at(e + 4 * S < W / 2 ? e + 4 * S : e)) * 4], 4);
            }
        }
    }
    /* where the picture's lines are (part of its length from the middle) and where the game has them (cm): dots, blue line, circles, goal line, end */
    static const double Tt[6] = { 0, .1090, .1358, .3249, .4246, .5 }, Tr[6] = { 0, .0998, .1270, .3431, .4434, .5 }, X[6] = { 0, 636, 778, 2045, 2682, 3047.9 };
    const double* T = real ? Tr : Tt;
    PaImg o = canvas(W, H);
    in_parts(H, S > 1, [&](int from, int to) { for (int y = from; y < to; y++) {
        const double v = (y + .5) / H - .5, x = std::fabs(v) * 2 * X[5];
        int i = 1; while (i < 5 && x > X[i]) i++;
        const double t = T[i - 1] + (T[i] - T[i - 1]) * (x - X[i - 1]) / (X[i] - X[i - 1]);
        const double sy = std::clamp((.5 + (v < 0 ? -t : t)) * H - .5, 0.0, H - 1.0);
        const int y0 = (int)sy, y1 = std::min(y0 + 1, H - 1); const float f = (float)(sy - y0);
        for (int c = 0; c < W; c++) {
            const uint8_t* a = &s.px[((size_t)y0 * W + c) * 4]; const uint8_t* b = &s.px[((size_t)y1 * W + c) * 4]; uint8_t* d = &o.px[((size_t)y * W + c) * 4];
            for (int k = 0; k < 4; k++) d[k] = (uint8_t)std::lround(a[k] * (1 - f) + b[k] * f);
            const double cx = x - (3048 - 850), cz = std::fabs((c + .5) / W - .5) / .000331 - (1506 - 850);   /* the rounded corners */
            if (cx > 0 && cz > 0 && cx * cx + cz * cz > 850. * 850) d[3] = 0;
        }
    } });
    return o;
}
bool pa_rw4_tall(std::vector<uint8_t>& f)
{
    std::vector<uint8_t> d; Rw4Tex t;
    if (!pa_unchunk(f, d) || !rw4_tex(d, t) || t.w != 1024 || t.h != 1024 || t.bs != 16) return false;
    const auto put = [&](size_t o, uint32_t v) { d[o] = (uint8_t)(v >> 24); d[o + 1] = (uint8_t)(v >> 16); d[o + 2] = (uint8_t)(v >> 8); d[o + 3] = (uint8_t)v; };
    const uint32_t n = rb32(&d[0x20]), dict = rb32(&d[0x30]); uint32_t size = 0, levels = 0;
    for (int w = 1024, h = 2048; ; w = std::max(1, w / 2), h = std::max(1, h / 2)) { size += (uint32_t)((w + 3) / 4 * ((h + 3) / 4) * 16); levels++; if (w == 1 && h == 1) break; }
    for (uint32_t i = 0; i < n; i++) {
        const size_t e = dict + (size_t)i * 24; const uint32_t ty = rb32(&d[e + 20]);
        if (ty == 0x10030) { if (rb32(&d[e + 8]) != t.size || rb32(&d[0x4C]) != t.size) return false; put(e + 8, size); }
        if (ty == 0x20003) { const uint32_t r = rb32(&d[e]); d[r + 0x32] = 8; d[r + 0x33] = 0; d[r + 0x34] = (uint8_t)levels; }
    }
    put(0x4C, size);
    d.resize(t.pix + size);
    f.swap(d);
    return true;
}
bool pa_ice_mesh(const std::vector<uint8_t>& f, bool intl, std::vector<uint8_t>& out)
{
    if (!pa_unchunk(f, out) || out.size() < 0x80 || rb32(&out[0]) != 0x89525734u) return false;
    const auto get = [&](size_t o) { const uint32_t v = rb32(&out[o]); float x; memcpy(&x, &v, 4); return x; };
    const auto put = [&](size_t o, double x) { const float y = (float)x; uint32_t v; memcpy(&v, &y, 4); out[o] = (uint8_t)(v >> 24); out[o + 1] = (uint8_t)(v >> 16); out[o + 2] = (uint8_t)(v >> 8); out[o + 3] = (uint8_t)v; };
    const auto near_ = [](double a, double b) { return std::fabs(a - b) < .6; };
    const double X = 3047.9, Z = intl ? 1505.5 : 1298.8;
    const size_t V = 18, S = 44;
    const double UP = 1.0;   /* a centimetre above the rink's own lines, ads and centre line: covers them all */
    /* the logo's piece: 18 corners at +-22, +-74, +-521 by 0, +-521 */
    size_t at = 0; int found = 0;
    for (size_t o = rb32(&out[0x44]); o + V * S <= out.size(); o += 4) {
        size_t i = 0;
        for (; i < V; i++) {
            const double x = std::fabs(get(o + i * S)), y = get(o + i * S + 4), z = std::fabs(get(o + i * S + 8));
            if (!(near_(x, 22.2) || near_(x, 73.6) || near_(x, 521.3)) || !near_(y, 0) || !(near_(z, 0) || near_(z, 521.2))) break;
        }
        if (i == V) { at = o; found++; o += V * S - 4; }
    }
    if (found != 1) return false;
    int half[18];
    for (size_t i = 0; i < V; i++) half[i] = get(at + i * S) < 0 ? -1 : 1;
    for (int side = -1; side <= 1; side += 2) {   /* all it carries runs straight along each half: f = a + b |x| + c z */
        int v0 = -1, vx = -1, vz = -1;
        for (size_t i = 0; i < V; i++) {
            const double x = get(at + i * S) * side, z = get(at + i * S + 8);
            if (half[i] != side) continue;
            if (near_(x, 22.2) && near_(z, 0)) v0 = (int)i;
            if (near_(x, 521.3) && near_(z, 0)) vx = (int)i;
            if (near_(x, 22.2) && near_(z, 521.2)) vz = (int)i;
        }
        if (v0 < 0 || vx < 0 || vz < 0) return false;
        double a[6], b[6], c[6];
        for (size_t k = 0; k < 6; k++) {
            const double f0 = get(at + (size_t)v0 * S + 12 + k * 4), x0 = std::fabs(get(at + (size_t)v0 * S)), x1 = std::fabs(get(at + (size_t)vx * S));
            b[k] = (get(at + (size_t)vx * S + 12 + k * 4) - f0) / (x1 - x0);
            c[k] = (get(at + (size_t)vz * S + 12 + k * 4) - f0) / get(at + (size_t)vz * S + 8);
            a[k] = f0 - b[k] * x0;
        }
        for (size_t i = 0; i < V; i++) {
            const size_t o = at + i * S;
            const double x = get(o) * side, z = get(o + 8);
            if (half[i] != side) continue;
            const double nx = near_(x, 22.2) ? 0 : near_(x, 73.6) ? X / 2 : X, nz = near_(z, 0) ? 0 : z < 0 ? -Z : Z;
            put(o, nx * side); put(o + 8, nz); put(o + 4, UP);
            for (size_t k = 0; k < 6; k++) put(o + 12 + k * 4, a[k] + b[k] * nx + c[k] * nz);
            put(o + 32, std::min(.99, std::max(.01, (double)get(o + 32))));   /* the half rink's own picture repeats: its board edge showed as a thin line at centre ice */
            put(o + 36, .5 - nz * .000331); put(o + 40, .5 + nx * side / (2 * X));
        }
    }
    for (size_t o = 0; o + 32 <= rb32(&out[0x44]); o += 4)   /* its box, for what the camera sees */
        if (near_(get(o), -521.3) && near_(get(o + 8), -521.2) && near_(get(o + 16), 521.3) && near_(get(o + 24), 521.2)) { put(o, -X); put(o + 8, -Z); put(o + 16, X); put(o + 20, UP); put(o + 24, Z); }
    return true;
}
PaImg pa_lying(const PaImg& im)
{
    PaImg t = canvas(im.h, im.w);   /* a quarter turn back (pa_strip) */
    for (int y = 0; y < im.h; y++) for (int x = 0; x < im.w; x++) memcpy(&t.px[((size_t)(im.w - 1 - x) * t.w + y) * 4], &im.px[((size_t)y * im.w + x) * 4], 4);
    return resized(t, 512, 36);
}
PaImg pa_shrink(const PaImg& im, int most) { return !im.ok() || std::max(im.w, im.h) <= most ? im : fitted(im, most, most); }
bool pa_save_png(const std::filesystem::path& path, const PaImg& im)
{
    if (!im.ok()) return false;
    size_t n = 0;
    void* png = tdefl_write_image_to_png_file_in_memory(im.px.data(), im.w, im.h, 4, &n);
    if (!png) return false;
    FILE* f = _wfopen(path.c_str(), L"wb");
    bool ok = f && fwrite(png, 1, n, f) == n;
    if (f) ok = fclose(f) == 0 && ok;
    mz_free(png);
    return ok;
}
