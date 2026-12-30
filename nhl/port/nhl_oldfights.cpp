/* Old fights: NHL 10-13 style first-person fights ([game] old_fights = 1 -> NHL_OLD_FIGHTS).
 *
 * Legacy still has most of the old fight system (the switch at 0x024DCFB5, the first-person camera 23, the
 * old pad set-up "NHL10_Fighting", the old fight signals), but its animation graph and parts of its code
 * were cut or rewired for the new system. This puts it back together:
 *   - the animations: NHL 13's FGT10 graph imported into anim.cba (built from the user's own discs by
 *     tools/oldfights_anim, read from <install>\\oldfights\\anim.cba in place of the disc's; AntAssetPP goes
 *     from 16 to 17 MB in memory at boot so it fits, eboot.elf is not touched);
 *   - a thread here that drives the fight the way the old code expected: the switch while the players
 *     square up, old controls, glove drop timing, intro, first-person camera, health, the CPU fighter, the
 *     knockout and the end of the fight;
 *   - hooks in the lifted code (tools/nhl_hooks.py, OLDFIGHTS-*) for what lives in code:
 *       func_010CC134 / func_010CC088 entry (signal get / set): the fight routine (func_0111A298, also
 *         lifted as func_0111A28C) and func_01117A1C ask the NEW system's signals; during an old fight they
 *         get the old ones, chosen by the call's return address (see sig_map);
 *       func_010CC088 entry, call from 0x0111A518: a held glove / stick drop happens there instead;
 *       func_01117B90 entry (drop gloves / stick): held back until the glove-drop scene reaches that point;
 *       func_0111E280 / func_0111E3B4 entry (health bar value / name): read the old fight's data;
 *       func_0017DF20 after `r4 = 146`: the HUD shows the two health bars instead of the button hints.
 *   - the NHL 11 knockout sound (<install>\oldfights\whoom.wav), which Legacy no longer has.
 *
 * Contributed against v1.0.7 (tested there as a plug-in DLL), added as LOCAL_PATCHES #376. */
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>
#include <algorithm>
#include <map>
#include <string>
#include <random>
#include <vector>
#pragma comment(lib, "winmm.lib")

extern "C" uint8_t* vm_base;

typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64;

/* ---- what the hooks read (set by the thread below) */
extern "C" volatile int nhl_of_code = 0;   /* the fight routine asks the old signals */
extern "C" volatile int nhl_of_bars = 0;   /* health bars on, and their value / name from the old fight */
extern "C" volatile int nhl_of_hold = 0;   /* glove / stick drops held back */
static std::atomic<u32> drop_player{0}, drop_stick{0}, drop_glv{0};
static std::atomic<int> in_drop{0};

static u8 b(u32 a) { return vm_base[a]; }
static u32 rd(u32 a) { const u8* p = vm_base + a; return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static u64 rd64(u32 a) { return (u64)rd(a) << 32 | rd(a + 4); }
static float rdf(u32 a) { u32 v = rd(a); float f; memcpy(&f, &v, 4); return f; }
static void wr8(u32 a, u8 v) { vm_base[a] = v; }
static void wr32(u32 a, u32 v) { u8* p = vm_base + a; p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static void wr64(u32 a, u64 v) { wr32(a, (u32)(v >> 32)); wr32(a + 4, (u32)v); }
static u32 fbits(float f) { u32 v; memcpy(&v, &f, 4); return v; }
static void wrf(u32 a, float f) { wr32(a, fbits(f)); }

/* ---- hooks */
/* signal number by return address: during an old fight the routine asks the old system instead */
struct SigMap { u32 lr, from, to; };
static const SigMap sig_map[] = {
    {0x0111A518, 294, 608}, {0x0111A52C, 159, 608},   /* tug reaction clears: an unused signal (no-op) */
    {0x0111A718, 461, 123},                           /* "punched" message */
    {0x0111AF74, 460, 120}, {0x0111B2C0, 461, 120},   /* end of fight: who won (SIG_Fight_Winner) */
    {0x01117A54, 345, 120}, {0x01117A84, 345, 120},   /* who leads -> winner */
    {0x01117A68, 346, 113}, {0x01117A98, 346, 113},   /* who is led -> knocked out (SIG_Fight_knocked_out) */
};
extern "C" uint64_t nhl_oldfights_sig(uint32_t lr, uint64_t r4)
{
    for (const SigMap& m : sig_map)
        if (m.lr == lr && (u32)r4 == m.from) return m.to;
    return r4;
}
/* func_010CC088 called from 0x0111A518 while a drop is due: r3..r5 = player, stick, gloves for func_01117B90 */
extern "C" int nhl_oldfights_drop(uint32_t lr, uint64_t* r3)
{
    if (lr != 0x0111A518) return 0;
    const u32 p = drop_player.load();
    if (!p) return 0;
    r3[0] = p; r3[1] = drop_stick.load(); r3[2] = drop_glv.load();
    in_drop = 1; drop_player = 0;
    return 1;
}
extern "C" void nhl_oldfights_dropped(void) { in_drop = 0; }
extern "C" int nhl_oldfights_hold(void) { return nhl_of_hold && !in_drop; }
/* func_0111E280: r3 = the bar, r4 & 1 = its side. The health is at FightContext +0x30 / +0x34. */
extern "C" double nhl_oldfights_bar_value(uint32_t r3, uint32_t r4) { return (double)rdf(r3 + 4 * (r4 & 1) + 0x30); }
/* func_0111E3B4: the roster line-up slot of the fighter on that side (second team -20), -1 = none */
extern "C" int64_t nhl_oldfights_bar_name(uint32_t r3, uint32_t r4)
{
    const u32 side = r4 & 1, f = rd(r3 + 8 * side);
    return f ? (int64_t)((int8_t)b(f + 0x39) - 20 * (int)side) : -1;
}

/* ---- the fight */
static double now() {
    static LARGE_INTEGER f; LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c); return (double)c.QuadPart / f.QuadPart;
}
#define LOG(...) do { printf("[oldfights] " __VA_ARGS__); printf("\n"); fflush(stdout); } while (0)

static const u32 F = 0x24DCFB5, A = 0x24D2AB0, ST = A + 0x74, INP = 0x24DEC71;   /* switch, fight, state, gEnableNewInputSystem */
enum { S_STRAIGHT = 278, S_LEFT = 281, S_RIGHT = 283, S_TUG = 286, S_BLOCK = 290, S_REACTB = 159 + 188, S_REACTS = 294 + 188, S_INTRO = 310 };
static const u32 P1 = 0x98, P2 = 0x130;   /* the two fighters at A + o */

static int sig(u32 o, int i) {   /* -1 no storage, 0 off, else the value */
    u32 g = rd(rd(rd(rd(A + o) + 0x50) + 0x1D30) + 8), w = rd(rd(0x24387B4 + 4 * (i - 188)) + 0x18), n = w & 0x7fff;
    if (n >= 55) return -1;
    u32 pg = rd(rd(g + 36) + 4 * n), off = (w >> 16) & 0xff;
    if (!pg || !((rd64(pg + 0xE0 + 8 * (off >> 6)) >> (off & 63)) & 1)) return 0;
    return b(pg + off + 4);
}
static bool on_(u32 o, int i) { return sig(o, i) > 0; }
static bool put(u32 o, int i, u8 v) {
    u32 g = rd(rd(rd(rd(A + o) + 0x50) + 0x1D30) + 8), w = rd(rd(0x24387B4 + 4 * (i - 188)) + 0x18), n = w & 0x7fff;
    if (n >= 55) return false;
    u32 pg = rd(rd(g + 36) + 4 * n), off = (w >> 16) & 0xff;
    if (!pg) return false;
    u32 q = pg + 0xE0 + 8 * (off >> 6); u64 m = rd64(q);
    if ((m >> (off & 63)) & 1) wr8(pg + off + 4, v);
    else if (v) { wr32(pg + off, 0); wr8(pg + off + 4, v); wr64(q, m | (1ull << (off & 63))); }
    return true;
}
static bool is_cpu(u32 o) { return b(rd(A + o) + 0x21C) == 0xff; }

static const u32 REACH = 0x111A274;   /* knockout only if the fist is within 0.3048 m of the head; any distance after the KO */
static void reach(bool on) { u32 w = on ? fbits(100.0f) : 0x3e9c0ebf; if (rd(REACH) != w) wr32(REACH, w); }

static const u32 DMGA[4] = {0x2442AC4, 0x2442AF4, 0x2442B24, 0x2442B54};   /* punch strength: fast, regular, wind-up, tug */
static const float DMGV[4] = {.9f, .9f, 1.2f, 1.1f};
static u32 DM0[4]; static bool DMS[4];
static void damage(bool on) {
    for (int i = 0; i < 4; i++) {
        u32 a = DMGA[i] + 0x28, c = rd(a), w = fbits(DMGV[i]);
        if (on && c != w) { DM0[i] = c; DMS[i] = true; wr32(a, w); }
        else if (!on && c == w && DMS[i]) wr32(a, DM0[i]);
    }
}

typedef std::vector<u8> Bytes;
template <class Fn> static void scan(u32 lo, u32 hi, const Bytes& pat, Fn fn) {
    u32 a = lo;
    while (a < hi) {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery(vm_base + a, &mi, sizeof mi)) break;
        u8* end = (u8*)mi.BaseAddress + mi.RegionSize;
        u32 e = (u32)std::min<u64>((u64)(end - vm_base), hi);
        if (mi.State == MEM_COMMIT && !(mi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) && e > a + pat.size()) {
            u8* p = vm_base + a; u8* q = vm_base + e - pat.size();
            for (; p <= q; p++) {
                p = (u8*)memchr(p, pat[0], q - p + 1);
                if (!p) break;
                if (!memcmp(p, pat.data(), pat.size())) fn((u32)(p - vm_base));
            }
        }
        if (e <= a) break;
        a = e;
    }
}
/* Legacy pins both hands at full strength in its fight arm step (JointToEffectorFeatureAsset, joints 86/117); NHL 13 pins nothing */
static std::vector<u32> PINS;
static void pins(bool on) {
    static const u8 mid[8] = {0, 0, 0, 0x56, 0, 0, 0, 0x75}, z[8] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    if (on) {
        Bytes p(12, 0xff); p.insert(p.end(), mid, mid + 8); p.insert(p.end(), 4, 0xff);
        PINS.clear(); scan(0x40000000, 0x41800000, p, [&](u32 a) { PINS.push_back(a + 12); });
    }
    const u8* w = on ? z : mid;
    for (u32 x : PINS) {
        u8* c = vm_base + x;
        if (memcmp(c, w, 8) && (!memcmp(c, z, 8) || !memcmp(c, mid, 8))) memcpy(c, w, 8);
    }
}
/* Legacy-only hand IK of its fighting processor (clinch grab, block, punch stopping at the head); NHL 13 has none */
static std::vector<u32> IKB;
static void handik(bool on) {
    static const int IKOFF[] = {0, 1, 28, 44, 60, 108};
    if (on) {
        static const u8 k[24] = {0x3d, 0x4c, 0xcc, 0xcd, 0x3e, 0x4c, 0xcc, 0xcd, 0, 0, 0, 0, 0xbd, 0xcc, 0xcc, 0xcd, 0xbd, 0xcc, 0xcc, 0xcd, 0, 0, 0, 0};
        IKB.clear();
        scan(0x40000000, 0x44000000, Bytes(k, k + 24), [&](u32 a) {
            u32 x = a - 4; if (b(x) == 1 && b(x + 28) == 1 && b(x + 108) == 1) IKB.push_back(x); });
    }
    for (u32 x : IKB) for (int o : IKOFF) if (b(x + o) != (on ? 0 : 1)) wr8(x + o, on ? 0 : 1);
}

static std::mt19937 rng(GetTickCount());
static double U(double a, double z) { return std::uniform_real_distribution<double>(a, z)(rng); }
static const double INTRO = 6.6, FALL = 8.3, CPUX = 0.08;   /* NHL 13 intro 3 length; loser's fall; CPU's extra damage */
struct Mark { int t; u32 o, stick, glv; };   /* the intro's drop marks, in 1/60 s */
static const Mark MARK[4] = {{48, P1, 1, 0}, {112, P2, 1, 0}, {144, P1, 0, 1}, {188, P2, 0, 1}};
static bool onf, made, done, haveH;
static double on_t, tI, tS, t4, ko, pt, camtry, camt;
static std::vector<Mark> todo;
static std::map<u32, double> began, cpu;
static std::map<u32, bool> was, washp;
static float H[2];
struct Pulse { double until; u32 o; int s; };
static std::vector<Pulse> P;
static wchar_t whoom[MAX_PATH];

static void gloves(bool on) { if (!on) drop_player = 0; nhl_of_hold = on; }
static void pulse(u32 o, int s, int ms) { put(o, s, 1); P.push_back({now() + ms / 1000.0, o, s}); }
static void pulses(bool all = false) {
    double t = now();
    for (size_t i = 0; i < P.size();) {
        if (all || t > P[i].until) { put(P[i].o, P[i].s, 0); P.erase(P.begin() + i); }
        else { put(P[i].o, P[i].s, 1); i++; }
    }
}
static void intro() {
    double t = now();
    if (tI && t - tI > INTRO + 1) return;
    if (!tS) {   /* both fighters need storage for the signal before the routine is told to leave it alone */
        bool a = put(P1, S_REACTB, 1), c = put(P2, S_REACTS, 1);
        if (!(a && c)) return;
        tS = t; began.clear(); nhl_of_code = 1;
    }
    for (auto [o, g] : {std::pair<u32, int>{P1, S_REACTB}, {P2, S_REACTS}}) {
        if (began.count(o)) continue;
        if (on_(o, S_INTRO)) { began[o] = t; put(o, g, 0); if (!tI) { tI = t; todo.assign(MARK, MARK + 4); } }
        else if (t - tS < 9) put(o, g, 1);
        else { began[o] = t; put(o, g, 0); }
    }
    if (!tI) {
        if (began.size() == 2) { tI = t - INTRO; todo.assign(MARK, MARK + 4); }   /* no scene at all: drop everything and fight */
        else return;
    }
    if (!todo.empty() && t - tI > todo[0].t / 60.0 && !drop_player) {
        Mark m = todo[0]; todo.erase(todo.begin());
        drop_stick = m.stick; drop_glv = m.glv; drop_player = rd(A + m.o);
    }
    if (todo.empty() && t - tI > INTRO && nhl_of_hold && !drop_player) gloves(false);
}
static void firstperson() {   /* if the game chose another camera at the start, ask for first person (23) */
    u32 o = rd(0x2179D28);
    if (!o || rd(o + 0x1C0) == 23 || rd(o + 0x1F0) || now() - camtry < 1) return;
    camtry = now(); wr32(o + 0x1F0, 23);
}
static void cam() {   /* first-person eye: up 0, forward 0.11 m, view width 0.72 (Legacy's sits inside the helmet) */
    if (now() - camt < 1) return;
    camt = now();
    for (u32 a : {0x1C9DC7Cu, 0x1C9DBC0u}) {
        if (rd(a + 0x3C) != fbits(0.72f)) wrf(a + 0x3C, 0.72f);
        if (rd(a + 0x7C) != fbits(0.0f)) wrf(a + 0x7C, 0.0f);
        if (rd(a + 0x80) != fbits(0.11f)) wrf(a + 0x80, 0.11f);
    }
}
static void fightlogic() {
    if (done) return;
    u32 c = rd(0x2275B78);   /* FightContext: +0x30/+0x34 health, +0x2C winner, +0x11 end */
    if (!c) return;
    float h[2] = {rdf(c + 0x30), rdf(c + 0x34)};
    if (haveH && (h[0] != H[0] || h[1] != H[1])) {   /* the CPU's punches hurt 8% more */
        float nh[2] = {h[0], h[1]}; bool ch = false;
        for (int k = 0; k < 2; k++)
            if (!is_cpu(k ? P2 : P1) && h[k] < H[k] && h[k] > 0) { nh[k] = std::max(0.0f, h[k] - (float)CPUX * (H[k] - h[k])); ch = true; }
        if (ch) { wrf(c + 0x30, nh[0]); wrf(c + 0x34, nh[1]); h[0] = nh[0]; h[1] = nh[1]; }
    }
    H[0] = h[0]; H[1] = h[1]; haveH = true;
    double t = now();
    if (t - t4 > .6) nhl_of_code = 1;
    float lo = std::min(h[0], h[1]);
    if (lo <= 0 || t - t4 > 80) {   /* old mode never ends a fight by itself */
        bool out = lo <= 0;
        if (!ko) { ko = t; if (out) PlaySoundW(whoom, nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT); pulses(true); }
        if (out) reach(true);
        if (t - ko > (out ? FALL : 1.5)) { wr32(c + 0x2C, out ? (h[1] <= 0 ? 0 : 1) : 2); wr8(c + 0x11, 1); done = true; }
        return;
    }
    if (!tI || t - tI < INTRO) return;
    for (auto [o, e] : {std::pair<u32, u32>{P1, P2}, {P2, P1}}) {
        bool tug = on_(o, S_TUG);
        if (tug && !was[o]) pulse(e, S_REACTB, 90);   /* the other fighter reacts to a tug */
        was[o] = tug;
        if (!is_cpu(o)) continue;
        /* the computer fighter (old mode sends it nothing): blocks some punches as they start, attacks often */
        bool hp = on_(e, S_STRAIGHT) || on_(e, S_LEFT) || on_(e, S_RIGHT);
        if (hp && !washp[o] && cpu.count(o) && U(0, 1) < .35) { pulse(o, S_BLOCK, 450); cpu[o] = std::max(cpu[o], t + .45); }
        washp[o] = hp;
        if (cpu.count(o) && t < cpu[o]) continue;
        if (!cpu.count(o)) { cpu[o] = t + .8; continue; }
        double r = U(0, 1); cpu[o] = t + U(.25, .75);
        if (r < .52) pulse(o, S_STRAIGHT, 80);
        else if (r < .77) { pulse(o, U(0, 1) < .5 ? S_LEFT : S_RIGHT, 450); cpu[o] += .25; }
        else if (r < .85) pulse(o, S_BLOCK, 500);
        else pulse(o, S_TUG, 80);
        if (r < .77 && U(0, 1) < .35) cpu[o] = t + U(.2, .35) + (r >= .52 ? .25 : 0);   /* combo */
    }
}
static u32 pend() { u32 m = rd(0x2442290); return m ? b(m + 1) : 0; }   /* FightPending: 1 = a fight was agreed */
static int squaring() {   /* players squaring up (+0x8C == 26) */
    u32 t = rd(0x227A3C8); if (!t) return 0;
    int c = 0;
    for (int i = 0; i < 41; i++) { u32 q = rd(t + 0xC0 + 4 * i); if (q && rd(q + 0x8C) == 26 && (rd(q + 0x84) & 0x20000000)) c++; }
    return c;
}
static void switch_off() {
    wr8(F, 0); nhl_of_code = 0; nhl_of_bars = 0; pins(false); handik(false); gloves(false); onf = false;
}
static void tick() {
    cam();
    double t = now();
    u8 s = b(ST);
    if (onf && (s == 3 || s == 4)) intro();
    u8 want = s ? 0 : 1;   /* the old pad set-up (NHL10_Fighting) only while a fight runs */
    if (b(INP) != want) wr8(INP, want);
    if (s == 4) {
        if (!t4) { t4 = t; ko = 0; done = false; haveH = false; cpu.clear(); was.clear(); washp.clear(); damage(true); }
        pulses(); firstperson(); fightlogic();
    } else if (t4) { t4 = 0; P.clear(); nhl_of_code = 0; damage(false); reach(false); }
    u32 pe = pend(); int sq = (pe && !s) ? squaring() : 0;
    if (pe == 1 && !s) { if (!pt) pt = t; } else pt = 0;
    if (pe == 1 && !s && !onf) gloves(true);
    else if (!onf && pe != 1 && !s) gloves(false);
    if (!onf && (s || sq || pt)) {   /* the switch must be on when the fight is created (energy, camera 23 read it then) */
        wr8(F, 1); nhl_of_bars = 1; pins(true); handik(true);
        onf = true; on_t = t; tI = tS = 0; todo.clear(); gloves(true); made = false;
        LOG("fight: switch on (state %d)", s);
    }
    if (onf) {
        if (s) made = true;
        if (made && s == 0) { switch_off(); LOG("fight over"); }
        else if (!made && t - on_t > 12) { switch_off(); LOG("no fight came of it"); }
        else if (!b(F)) wr8(F, 1);
    }
}
static int safe_tick() {
    __try { tick(); return 0; }
    __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) { return 1; }
}
static DWORD WINAPI run(void*) {
    for (;;) { if (vm_base) safe_tick(); Sleep(4); }
}

static std::string anim_path;
/* the game asks /dev_hdd1/gamedata/anim/anim.cba, then USRDIR, then the disc: always the fight file while on */
extern "C" int nhl_oldfights_file(const char* guest, char* out, size_t cap)
{
    static const char tail[] = "/gamedata/anim/anim.cba";
    const size_t n = strlen(guest);
    if (anim_path.empty() || n < sizeof tail - 1 || strcmp(guest + n - (sizeof tail - 1), tail) != 0 || anim_path.size() >= cap) return 0;
    strcpy(out, anim_path.c_str());
    static std::atomic<int> once{0};
    if (!once.exchange(1)) LOG("animations: %s", out);
    return 1;
}
static bool anim_ok(const char* p)   /* an animation file with NHL 13's fight graph in it */
{
    FILE* f = fopen(p, "rb");
    if (!f) return false;
    std::vector<char> d;
    _fseeki64(f, 0, SEEK_END); const long long n = _ftelli64(f); _fseeki64(f, 0, SEEK_SET);
    if (n > 1000 && n < 64ll << 20) { d.resize((size_t)n); if (fread(d.data(), 1, d.size(), f) != d.size()) d.clear(); }
    fclose(f);
    static const char want[] = "Layers Controller_FGT10";
    return !d.empty() && !memcmp(d.data(), "GD.", 3) && std::search(d.begin(), d.end(), want, want + sizeof want - 1) != d.end();
}
/* the allocator table's AntAssetPP line (EBOOT 1.01, 0x01B051ED): 16 MB -> 17 MB for the bigger file */
static bool anim_memory(void)
{
    char* p = (char*)vm_base + 0x01B051EDu;
    static const char was[] = "size=16.0M, debugsize=16.0M", now17[] = "size=17.0M, debugsize=17.0M";
    if (memcmp(p, "AntAssetPP", 10) != 0) return false;
    for (int i = 10; i < 80; i++) {
        if (!memcmp(p + i, was, sizeof was - 1)) { memcpy(p + i, now17, sizeof now17 - 1); return true; }
        if (!memcmp(p + i, now17, sizeof now17 - 1)) return true;
    }
    return false;
}

extern "C" void nhl_oldfights_boot(void)
{
    const char* e = getenv("NHL_OLD_FIGHTS");
    if (!e || strcmp(e, "1")) return;
    GetModuleFileNameW(nullptr, whoom, MAX_PATH);
    wchar_t* s = wcsrchr(whoom, L'\\');
    if (!s || (size_t)(s + 1 - whoom) + 24 > MAX_PATH) { LOG("off: install path too long"); return; }
    /* the switch without the animations would leave the fighters without a pose: stay on the new fights */
    char anim[MAX_PATH];
    GetModuleFileNameA(nullptr, anim, MAX_PATH);
    strcpy(strrchr(anim, '\\') + 1, "oldfights\\anim.cba");
    if (!anim_ok(anim)) { LOG("off: %s is missing or has no NHL 13 fights (tools/oldfights_anim makes it)", anim); return; }
    if (!anim_memory()) { LOG("off: the animation memory setting is not where it should be"); return; }
    anim_path = anim;
    wcscpy(s + 1, L"oldfights\\whoom.wav");
    if (HANDLE h = CreateThread(nullptr, 0, run, nullptr, 0, nullptr)) CloseHandle(h);
    LOG("on");
}
