/* Scorebug mods. A mod that replaces the scorebug (fe/ion/game/overlays/overlay_0.big) can add
 * USRDIR/scorebug.ini to ask for two things the game's own files cannot change:
 *
 *   extended_score = 1                  the score text becomes "goals|shots|NNg,NNg,": goals, shots on goal,
 *                                       then jersey number (2+ digits) and goals (1 digit) of each scorer
 *   hide_area = 0.2188 0.7854 -0.0171 0.175
 *                                       left right top bottom, as fractions of the screen: the scorebug hides
 *                                       while the puck is in this area (EA's is 0.05 0.42 0.08 0.25, and also
 *                                       counts the users' skaters)
 *
 * Without the file nothing changes. The hooks are in tools/nhl_hooks.py: SCOREBUG-AREA and
 * SCOREBUG-TEXT. */
#include "ppu_recomp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
#define DRAIN_TRAMPOLINE(ctx) do { \
    while (g_trampoline_fn) { \
        void(*_tf)(void*) = g_trampoline_fn; \
        g_trampoline_fn = 0; \
        _tf((void*)(ctx)); \
    } \
} while(0)

extern "C" uint8_t* vm_base;
extern "C" void ps3_fs_translate(const char* guest, char* out, size_t cap);

static bool g_text = false, g_hide = false;
static float g_area[4];   /* left, right, top, bottom */

static float rdf(uint32_t a) { const uint32_t v = (uint32_t)vm_read32(a); float f; memcpy(&f, &v, 4); return f; }

/* At boot, after the mods are in place. */
extern "C" void nhl_scorebug_boot(void)
{
    char path[1024], line[256];
    ps3_fs_translate("/dev_hdd0/game/BLUS31540/USRDIR/scorebug.ini", path, sizeof path);
    FILE* f = fopen(path, "rb");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        int on;
        float a[4];
        if (sscanf(line, " extended_score = %d", &on) == 1) g_text = on != 0;
        else if (sscanf(line, " hide_area = %f %f %f %f", &a[0], &a[1], &a[2], &a[3]) == 4) {
            g_hide = isfinite(a[0]) && isfinite(a[1]) && isfinite(a[2]) && isfinite(a[3]);
            memcpy(g_area, a, sizeof a);
        }
    }
    fclose(f);
    printf("[scorebug] scorebug.ini: extended score %s, own hide area %s\n", g_text ? "on" : "off", g_hide ? "on" : "off");
}

/* Entry of func_002AF2E0: r3 = a world position (16-byte vector); r3 = 1 if it is on screen inside the scorebug's
 * area. func_001716C0 asks it for the puck, then for the two users' skaters. 1 = answered here. */
extern "C" int nhl_scorebug_area(ppu_context* ctx)
{
    if (!g_hide) return 0;
    const uint64_t lr = ctx->lr, sp = ctx->gpr[1];
    if ((uint32_t)lr == 0x00171848u || (uint32_t)lr == 0x00171888u) { ctx->gpr[3] = 0; return 1; }   /* a user's skater */
    /* the same projection as the game: out, position, the current camera's block */
    ctx->gpr[1] = sp - 0x90;
    vm_write64(ctx->gpr[1], sp);
    const uint32_t out = (uint32_t)ctx->gpr[1] + 0x70;
    ctx->gpr[4] = ctx->gpr[3];
    ctx->gpr[3] = out;
    ctx->gpr[5] = 0x024FFFE0u + ((uint32_t)vm_read16(0x02500060u) << 6);
    ctx->lr = 0x002AF328;
    func_01546670(ctx); DRAIN_TRAMPOLINE(ctx);
    const float x = rdf(out), y = rdf(out + 4);
    ctx->gpr[1] = sp;
    ctx->lr = lr;
    ctx->gpr[3] = x > g_area[0] && x < g_area[1] && y > g_area[2] && y < g_area[3];
    return 1;
}

static char* put(char* p, unsigned v, int digits)
{
    char t[12];
    int n = 0;
    do t[n++] = (char)('0' + v % 10); while ((v /= 10) || n < digits);
    while (n) *p++ = t[--n];
    return p;
}

/* func_001716C0, right after it formatted a team's score ("%d") into the scorebug's data: side 0 home, 1 away. */
extern "C" void nhl_scorebug_text(uint32_t text, uint32_t side)
{
    if (!g_text) return;
    const uint32_t match = vm_read32(0x0222FF14u) + 4 * side;
    const uint32_t stats = vm_read32(match + 0x90), roster = vm_read32(match + 0x7C);
    char* p = (char*)vm_base + text;
    p += strlen(p);
    *p++ = '|';
    p = put(p, vm_read16(stats + 30), 1);   /* team stat 15: shots on goal */
    *p++ = '|';
    /* 18 players: record 624 bytes from +556, jersey number at +75; stats 86 bytes from +0x86, goals at +3.
     * The field holds 64 bytes: at most 12 scorers. */
    if (roster)
        for (uint32_t i = 0, left = 12; i < 18 && left; i++) {
            const unsigned goals = vm_read8(stats + 0x86 + 86 * i + 3);
            if (!goals) continue;
            p = put(p, vm_read8(roster + 556 + 624 * i + 75), 2);
            *p++ = (char)('0' + (goals > 9 ? 9 : goals));
            *p++ = ',';
            left--;
        }
    *p = 0;
}
