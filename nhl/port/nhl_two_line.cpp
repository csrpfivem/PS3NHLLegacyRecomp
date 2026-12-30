/* Two-Line Pass option in the Rules menus.
 *
 * EA's two-line pass rule is still in the game, and so is its setting: id 13, "TWOLINESOFFSIDE",
 * Off/On, in the table at 0x01A99808. No Rules list shows it, and its text is gone. This adds it to
 * the lists and supplies the text. EA's own code stores it and passes it to the match. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern "C" uint8_t* vm_base;

static uint32_t rd32(uint32_t a) { const uint8_t* p = vm_base + a; return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void wr32(uint32_t a, uint32_t v) { uint8_t* p = vm_base + a; p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* Entry of func_00197698 (GetCategorySettingsIDs): r4 = game mode, r5 = category (2 = Rules).
 * List table: 0x023143B4 + 376 * category + 8 * mode = { list pointer, count }. */
extern "C" void nhl_two_line_menu(uint32_t mode, uint32_t category)
{
    /* Unused guest bytes between the two ELF segments (020DFAE8..020E0000); the last word holds the
     * running end. The port's own injected memory would do as well. */
    const uint32_t lo = 0x020DFB00u, hi = 0x020DFFC0u;
    if (category != 2 || mode >= 47 || mode == 5 || mode == 6) return;   /* 5 and 6 look like the online match screens */
    const uint32_t e = 0x023143B4u + 376 * 2 + 8 * mode, p = rd32(e), n = rd32(e + 4);
    if (p < 0x01A94000u || p >= 0x01A95000u || n == 0 || n > 40) return;   /* empty, or already replaced */
    bool offsides = false, icing = false;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t id = rd32(p + 4 * i);
        if (id == 13) return;
        offsides |= id == 11;
        icing |= id == 12;
    }
    if (!offsides || !icing) return;
    uint32_t end = rd32(hi);
    if (end < lo || end > hi) end = lo;
    if (end + 4 * (n + 1) > hi) return;
    uint32_t o = end;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t id = rd32(p + 4 * i);
        wr32(o, id); o += 4;
        if (id == 12) { wr32(o, 13); o += 4; }   /* right after Icing */
    }
    wr32(hi, o);
    wr32(e, end);
    wr32(e + 4, (o - end) / 4);
}

/* func_000D9EEC (LanguageManager lookup): r4 = out, r5 = key, r6 = size. 1 = answered here. */
extern "C" int nhl_two_line_text(uint32_t out, uint32_t key, uint32_t size)
{
    if (!out || !key || size < 2) return 0;
    const char* k = (const char*)vm_base + key;
    const char* s;
    if (!strcmp(k, "TWOLINESOFFSIDE")) s = "Two-Line Pass";
    else if (!strcmp(k, "TWOLINESOFFSIDE_Desc")) s = "Stops play when a pass from behind a team's own blue line is received past the center red line.";
    else if (!strcmp(k, "2LinePass")) { s = "Two-Line Pass"; printf("[two-line] called\n"); fflush(stdout); }   /* the stoppage banner */
    else return 0;
    size_t n = strlen(s);
    if (n > size - 1) n = size - 1;
    memcpy(vm_base + out, s, n);
    vm_base[out + n] = 0;
    return 1;
}
