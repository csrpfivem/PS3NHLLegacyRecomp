/* [NHL local patch #329] 32 teams (Puck Peak's patch, built in).
 *
 * Puck Peak's "32 teams and the year 2026" patch for NHL Legacy (github.com/MatusRiedl/
 * nhl-legacy-pc-online-blueline, MIT; TEAMS_VERSION 0.29, the 1.01 text is in
 * nhl/t32/puckpeak_101_patch.yml) has three parts. Here:
 *  - code: the 155 game functions it changes are lifted from the patched EBOOT
 *    (tools/nhl_t32_lift.py + nhl_t32_extract.py -> nhl_t32_funcs.cpp). Each stock
 *    func_X runs its func_X_t32 copy while nhl_t32_on is set.
 *  - data: 4 words written at boot (the All-Star teams, the 1345-row NHL calendars).
 *  - league files: the game reads db/nhlng-meta.xml and db/nhlng.db from the game's
 *    folder before cacheboot.big. With 32 teams on, those two opens get copies of the
 *    game's own files (from cacheboot.big) fitted like Puck Peak's fit_meta / fit_db:
 *    more rows for Be a GM, wider team fields, 1345-row calendars, and the next seasons'
 *    calendars of the chosen season (#330). Rebuilt at every boot in the temp folder;
 *    nothing in the game folder changes.
 * Rosters: a Puck Peak 32-team roster, or the player's own roster converted as it loads
 * (#330, nhl_t32_roster.cpp). The roster fit (nhl_roster.cpp) follows the room words
 * written here.
 *
 * Setting [game] team32 / env NHL_TEAM32=1. Default off.
 */
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <sys/stat.h>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace fs = std::filesystem;

extern "C" uint8_t* vm_base;
extern "C" int nhl_t32_on = 0;
/* [#330] The season the game shows: its own 2015 is shown as 2015 + k (Puck Peak: 11 = 2026-27).
 * Setting [game] team32_season / env NHL_T32_SEASON = the autumn year, 2021 .. 2026. The date
 * converter moves the game's years 2010 .. 2015+k-1, so a Be a GM / Be a Pro career keeps real
 * dates for k-1 seasons (2021-22: 5, 2026-27: 10, as Puck Peak's). */
extern "C" int nhl_t32_k = 11;

extern "C" {
extern int (*ps3_fs_guest_override)(const char* guest, char* out, size_t cap);
void ps3_fs_translate(const char* guest, char* out, size_t cap);
extern int nhl_stock_edits, nhl_equip_more;                                /* #377 blocks for the game's own teams */
extern int nhl_teampacks_on;                                               /* #333 */
int nhl_teampack_art_override(const char* guest, char* out, size_t cap);   /* #333 */
const char* cellSaveData_get_root(void);
extern const char* nhl_roster_last_error;
int nhl_roster_is_roster(const uint8_t* f, size_t n);
int nhl_roster_table_info(const uint8_t* f, size_t n, const char* name, unsigned* cap, unsigned* count);
int nhl_db_verify(const uint8_t* p, size_t n);
typedef unsigned (*nhl_db_depth_fn)(const char table[4], const char field[4], unsigned bits, void* user);
int nhl_t32_fit_db(const uint8_t* in, size_t n, nhl_db_depth_fn depth, void* user,
                   const uint8_t* roster, size_t roster_n, unsigned calendar_rows,
                   uint8_t** out, size_t* out_n, int* widened);
}
/* [#330] nhl_t32_roster.cpp / nhl_roster.cpp */
bool t32_league_calendars(std::vector<uint8_t>& db, uint32_t& dbsize, std::string& err);
int t32_convert(std::vector<uint8_t>& db, uint32_t& dbsize);
extern int (*nhl_roster_save32)(std::vector<uint8_t>& db, uint32_t dbsize);        /* #355, nhl_roster.cpp */
int t32_save(std::vector<uint8_t>& db, uint32_t dbsize);                           /* #355, nhl_t32_roster.cpp */
void nhlr_fix_crcs(std::vector<uint8_t>& db, uint32_t dbsize);
int nhlr_widen(std::vector<uint8_t>& db, uint32_t dbsize, nhl_db_depth_fn depth, void* user, int* widened);
extern int (*nhl_roster_convert)(std::vector<uint8_t>& db, uint32_t& dbsize);
int nhl_stock_names_convert(std::vector<uint8_t>& db, uint32_t& dbsize);           /* #331, nhl_t32_roster.cpp */
extern "C" int nhl_more_leagues;                                                   /* #332, nhl_roster.cpp */
extern "C" int nhl_more_teams;                                                     /* #333, nhl_roster.cpp */
extern "C" unsigned nhl_team_cap, nhl_equip_cap;
extern int (*nhl_roster_names)(std::vector<uint8_t>& db, uint32_t& dbsize);

namespace t32 {

inline uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
inline uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
inline void put_be32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* ---- the data words (addr, 1.01 word, 32-team word) ---- */
const uint32_t kData[][3] = {
    { 0x01AB2428u, 0x1Eu, 0xDCu },     /* All-Star game: Eastern All-Stars from EASHL 1 */
    { 0x01AB242Cu, 0x1Fu, 0xDDu },     /* All-Star game: Western All-Stars from EASHL 2 */
    { 0x01ACE784u, 1291u, 1345u },     /* room: nhlfutureschedule 1345 rows */
    { 0x01ACE78Cu, 1291u, 1345u },     /* room: nhlschedule 1345 rows */
};
const unsigned kCalendarRows = 1345;   /* 32 teams x 84 games / 2 + the All-Star row */

/* ---- fit_meta: the description's edits (gamepatch.META_ROWS / META_TEAMS / META_KEYS / META_MASKS) ---- */
struct Rows { const char* table; int rows; };
const Rows kMetaRows[] = {
    { "leaguegmdata", 32 }, { "leaguestaffdata", 32 }, { "leaguedraftpick", 32 * 42 },
    { "nhlschedule", 1345 - 1231 }, { "nhlfutureschedule", 1345 - 1231 }, { "stockteamsalaryextras", 2 },
};
struct High { const char* table; const char* field; long long high; };
const High kMetaHigh[] = {
    { "leaguegamemodesvars", "team", 31 }, { "leaguescoutvisits", "team", 31 },
    { "leaguefreeagentdata", "originalteamid", 31 }, { "leaguefreeagentdata", "signedteamid", 31 },
    { "leaguerookiedata", "draftteam", 31 }, { "leaguecontractoffers", "teamnotification", 31 },
    { "leaguedraftpick", "origteamid", 31 }, { "leaguedraftpick", "owner", 31 },
    { "leagueplayerbiotable", "proteam", 31 }, { "leagueplayerbiotable", "tradeblockteam", 31 },
    { "leagueplayerbiotable", "draftteam", 31 }, { "exhibitionplayerbiotable", "proteam", 31 },
    { "leagueteams", "ahlaffiliate", 126 },
    { "leaguestates", "value", 4294967295LL },
};

int bit_len(unsigned long long v) { int n = 0; while (v) { n++; v >>= 1; } return n; }

/* The tag with attribute `name` set to `value` (appended when the tag has none). */
std::string set_attr(const std::string& tag, const std::string& name, const std::string& value)
{
    const std::string key = " " + name + "=\"";
    size_t p = tag.find(key);
    if (p != std::string::npos) {
        const size_t v0 = p + key.size(), v1 = tag.find('"', v0);
        return tag.substr(0, v0) + value + tag.substr(v1);
    }
    size_t end = tag.size() - (tag.size() >= 2 && tag.compare(tag.size() - 2, 2, "/>") == 0 ? 2 : 1);
    size_t cut = end;
    while (cut > 0 && tag[cut - 1] == ' ') cut--;
    return tag.substr(0, cut) + " " + name + "=\"" + value + "\"" + tag.substr(end);
}

std::string get_attr(const std::string& tag, const std::string& name)
{
    const std::string key = " " + name + "=\"";
    size_t p = tag.find(key);
    if (p == std::string::npos) return std::string();
    const size_t v0 = p + key.size();
    return tag.substr(v0, tag.find('"', v0) - v0);
}

/* {table name: (start, end)} of every <table name="..."> ... </table>. */
std::map<std::string, std::pair<size_t, size_t>> meta_blocks(const std::string& t)
{
    std::map<std::string, std::pair<size_t, size_t>> out;
    const std::string key = "<table name=\"";
    for (size_t p = t.find(key); p != std::string::npos; p = t.find(key, p + 1)) {
        const size_t n0 = p + key.size(), n1 = t.find('"', n0);
        const size_t e = t.find("</table>", p);
        if (n1 == std::string::npos || e == std::string::npos) break;
        out[t.substr(n0, n1 - n0)] = { p, e };
    }
    return out;
}

/* [#332] more leagues: the 4-bit league fields to 0..31 (5 bits); nhl_roster.cpp kLeagueFields */
const High kLeagueHigh[] = {
    { "exhibitionteams", "league", 31 }, { "leagueteams", "league", 31 },
    { "stockawardstable", "league", 31 }, { "leaguestaffdata", "scoutassleague", 31 },
};

/* [#333] more teams probe: the 8-bit team-id fields of the roster tables to 9 bits; nhl_roster.cpp kTeamFields */
const High kTeamHigh[] = {
    { "exhibitionplayerbiotable", "team", 510 }, { "exhibitionplayerbiotable", "juniorteam", 510 },
    { "exhibitionrostertable", "team", 511 },
    { "stockteamequipmenttable", "team", 510 }, { "stockgoalieequipment", "team", 510 },
    { "stockteamjerseys", "teamid", 511 }, { "customteamjerseys", "teamid", 511 },
    { "exhibitionteamstrategies", "index", 511 }, { "exhibitionteams", "index", 511 },
    { "exhibitionteams", "rivalteam", 510 }, { "exhibitionteams", "rivalteam2", 510 },
    { "stockretirednumbertable", "team", 511 },
    { "customteamequipmenttable", "team", 510 },
    /* [#335] the league (Season / Be a GM) copies: 8-bit roster slots there wrapped KHL 256+ to 0+ (tmplay61) */
    { "leagueteams", "teamid", 511 }, { "leagueteams", "rivalteam", 510 }, { "leagueteams", "rivalteam2", 510 },
    { "leagueplayerbiotable", "team", 510 }, { "leagueplayerbiotable", "juniorteam", 510 },
    { "leaguecustomteamequipmenttable", "team", 510 }, { "leaguecustomteamjerseys", "teamid", 511 },
    { "leagueawardstable", "team", 511 }, { "stockawardstable", "team", 511 },
    { "leaguetransactiontable", "team", 510 }, { "leaguetransactiontable", "team2", 510 },
    { "leagueretirementtable", "team", 510 }, { "buildaistrategies", "template_team_id", 510 },
};

struct Edit { size_t s, e; std::string with; };

bool high_edits(const std::string& text, const High* list, size_t n, std::vector<Edit>& edits, std::string& err)
{
    auto blocks = meta_blocks(text);
    for (size_t i = 0; i < n; i++) {
        const High& h = list[i];
        auto it = blocks.find(h.table);
        if (it == blocks.end()) { err = std::string("no table ") + h.table; return false; }
        const std::string key = std::string("<field name=\"") + h.field + "\" ";
        size_t s = text.find(key, it->second.first);
        if (s == std::string::npos || s >= it->second.second) { err = std::string("no field ") + h.table + "." + h.field; return false; }
        const size_t e = text.find('>', s) + 1;
        std::string tag = text.substr(s, e - s);
        if (tag.size() < 3 || tag.compare(tag.size() - 2, 2, "/>") != 0) { err = "field tag"; return false; }
        const long long low = strtoll(get_attr(tag, "rangelow").c_str(), nullptr, 10);
        const int bits = std::max(1, bit_len((unsigned long long)(h.high - low)));
        tag = set_attr(set_attr(tag, "rangehigh", std::to_string(h.high)), "depth", std::to_string(bits));
        edits.push_back({ s, e, tag });
    }
    return true;
}

void apply_edits(std::string& text, std::vector<Edit>& edits)
{
    std::sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.s > b.s; });
    for (const Edit& d : edits) text.replace(d.s, d.e - d.s, d.with);
}

bool fit_leagues(std::string& text, std::string& err)
{
    std::vector<Edit> edits;
    if (!high_edits(text, kLeagueHigh, sizeof kLeagueHigh / sizeof *kLeagueHigh, edits, err)) return false;
    apply_edits(text, edits);
    return true;
}

bool fit_teams(std::string& text, std::string& err)
{
    std::vector<Edit> edits;
    if (!high_edits(text, kTeamHigh, sizeof kTeamHigh / sizeof *kTeamHigh, edits, err)) return false;
    apply_edits(text, edits);
    return true;
}

bool fit_meta(std::string& text, std::string& err)
{
    auto blocks = meta_blocks(text);
    std::vector<Edit> edits;
    for (const Rows& r : kMetaRows) {
        auto it = blocks.find(r.table);
        if (it == blocks.end()) { err = std::string("no table ") + r.table; return false; }
        const size_t s = it->second.first, e = text.find('>', s) + 1;
        edits.push_back({ s, e, set_attr(text.substr(s, e - s), "maxinsert", std::to_string(r.rows)) });
    }
    if (!high_edits(text, kMetaHigh, sizeof kMetaHigh / sizeof *kMetaHigh, edits, err)) return false;
    apply_edits(text, edits);
    return true;
}
/* {table shortname + field shortname: depth} of a description. */
std::map<std::string, unsigned> meta_depths(const std::string& t)
{
    std::map<std::string, unsigned> out;
    const std::string key = "<table name=\"";
    for (size_t p = t.find(key); p != std::string::npos; p = t.find(key, p + 1)) {
        const size_t te = t.find('>', p), end = t.find("</table>", p);
        if (te == std::string::npos || end == std::string::npos) break;
        const std::string tshort = get_attr(t.substr(p, te - p + 1), "shortname");
        if (tshort.size() != 4) continue;
        for (size_t f = t.find("<field ", te); f != std::string::npos && f < end; f = t.find("<field ", f + 1)) {
            const std::string tag = t.substr(f, t.find('>', f) - f + 1);
            const std::string fshort = get_attr(tag, "shortname"), d = get_attr(tag, "depth");
            if (fshort.size() == 4 && !d.empty()) out[tshort + fshort] = (unsigned)strtoul(d.c_str(), nullptr, 10);
        }
    }
    return out;
}

unsigned depth_of(const char table[4], const char field[4], unsigned bits, void* user)
{
    auto* m = (std::map<std::string, unsigned>*)user;
    auto it = m->find(std::string(table, 4) + std::string(field, 4));
    return it == m->end() ? bits : it->second;
}

/* ---- files ---- */
bool read_file(const std::string& path, std::vector<uint8_t>& out, size_t at = 0, size_t n = (size_t)-1)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    if (n == (size_t)-1) { fseek(f, 0, SEEK_END); n = (size_t)ftell(f) - at; }
    out.resize(n);
    fseek(f, (long)at, SEEK_SET);
    const bool ok = fread(out.data(), 1, n, f) == n;
    fclose(f);
    return ok;
}

bool write_file(const std::string& path, const void* p, size_t n)
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(p, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

/* A file of an EB v3 archive (cacheboot.big; files stored, not packed). */
bool eb_read(const std::string& big, const char* want, std::vector<uint8_t>& out)
{
    std::vector<uint8_t> h;
    if (!read_file(big, h, 0, 0x30) || h[0] != 'E' || h[1] != 'B' || be16(&h[2]) != 3) return false;
    const uint32_t count = be32(&h[4]), noff = be32(&h[12]), nsize = be32(&h[16]);
    const uint32_t fnl = h[20], dnl = h[21], ndirs = be16(&h[22]);
    std::vector<uint8_t> tab, names;
    if (count == 0 || count > 100000 || !read_file(big, tab, 0x30, (size_t)count * 16) || !read_file(big, names, noff, nsize)) return false;
    const size_t d0 = ((size_t)count * fnl + 15) / 16 * 16;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* rec = &names[(size_t)i * fnl];
        const uint32_t di = be16(rec);
        if (di >= ndirs || d0 + (size_t)(di + 1) * dnl > names.size()) continue;
        std::string dir((const char*)&names[d0 + (size_t)di * dnl], strnlen((const char*)&names[d0 + (size_t)di * dnl], dnl));
        std::string nm((const char*)rec + 2, strnlen((const char*)rec + 2, fnl - 2));
        if ((dir.empty() ? nm : dir + "/" + nm) != want) continue;
        const uint8_t* e = &tab[(size_t)i * 16];
        if (be32(e + 4) != 0) return false;   /* packed: not expected in cacheboot.big */
        return read_file(big, out, (size_t)be32(e) * 16, be32(e + 8));
    }
    return false;
}

std::mutex g_mu;
int g_state = 0;                        /* 0 not built, 1 built, -1 failed */
std::map<std::string, unsigned> g_depths;   /* [#335] the fitted description's field depths (league saves) */
std::string g_meta_path, g_db_path;

void build_league_files()
{
    char big[1200];
    ps3_fs_translate("/dev_bdvd/PS3_GAME/USRDIR/cacheboot.big", big, sizeof big);
    std::vector<uint8_t> meta_b, db;
    if (!eb_read(big, "db/nhlng-meta.xml", meta_b) || !eb_read(big, "db/nhlng.db", db)) {
        printf("[t32] league files: cannot read the game's db files from %s\n", big);
        g_state = -1; return;
    }
    std::string meta(meta_b.begin(), meta_b.end()), err;
    if (nhl_t32_on && !fit_meta(meta, err)) { printf("[t32] league files: description not as expected (%s)\n", err.c_str()); g_state = -1; return; }
    if (nhl_more_leagues && !fit_leagues(meta, err)) {   /* [#332] */
        printf("[t32] league files: description not as expected for more leagues (%s)\n", err.c_str()); g_state = -1; return;
    }
    if (nhl_more_teams && !fit_teams(meta, err)) {   /* [#333] */
        printf("[t32] league files: description not as expected for more teams (%s)\n", err.c_str()); g_state = -1; return;
    }
    auto depths = meta_depths(meta);
    uint8_t* o = nullptr; size_t on = 0; int widened = 0;
    if (!nhl_t32_fit_db(db.data(), db.size(), depth_of, &depths, nullptr, 0, nhl_t32_on ? kCalendarRows : 0, &o, &on, &widened)) {
        printf("[t32] league files: database not as expected (%s)\n", nhl_roster_last_error);
        g_state = -1; return;
    }
    /* [#330] the next seasons' calendars of the chosen season (the roster's own when one is loaded) */
    std::vector<uint8_t> fitted(o, o + on);
    free(o);
    uint32_t fsize = be32(&fitted[8]);
    if (nhl_t32_on && !t32_league_calendars(fitted, fsize, err)) {
        printf("[t32] league files: next seasons' calendars not written (%s)\n", err.c_str());
        g_state = -1; return;
    }
    nhlr_fix_crcs(fitted, fsize);
    g_depths = depths;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "NHLLegacy_t32";
    fs::create_directories(dir, ec);
    g_meta_path = (dir / "nhlng-meta.xml").string();
    g_db_path = (dir / "nhlng.db").string();
    const bool ok = write_file(g_meta_path, meta.data(), meta.size()) && write_file(g_db_path, fitted.data(), fitted.size());
    const int verified = nhl_db_verify(fitted.data(), fitted.size());
    if (!ok) { printf("[t32] league files: cannot write %s\n", dir.string().c_str()); g_state = -1; return; }
    if (nhl_t32_on)
        printf("[t32] league files fitted: %d fields wider, calendars %u rows, next seasons %d-%02d%s%s -> %s\n",
               widened, kCalendarRows, 2015 + nhl_t32_k, (2016 + nhl_t32_k) % 100, nhl_more_leagues ? ", 5-bit leagues" : "",
               verified ? "" : " (CRC CHECK FAILED)", dir.string().c_str());
    else printf("[leagues] league files fitted: %d fields wider (%s%s)%s -> %s\n", widened,
                nhl_more_leagues ? "5-bit leagues" : "", nhl_more_teams ? ", 9-bit team ids" : "",
                verified ? "" : " (CRC CHECK FAILED)", dir.string().c_str());
    g_state = 1;
}

bool ends_with(const char* s, const char* suf)
{
    const size_t a = strlen(s), b = strlen(suf);
    return a >= b && _stricmp(s + a - b, suf) == 0;
}

int nhl_art_on = 0;   /* [NHL-377] pictures for the game's own teams, or the NHL 13 fights' file, without a team pack */
int league_override(const char* guest, char* out, size_t cap)
{
    if ((nhl_teampacks_on || nhl_art_on) && nhl_teampack_art_override(guest, out, cap)) return 1;   /* #333 pack teams' in-game art */
    if (!(nhl_t32_on || nhl_more_leagues || nhl_more_teams) || strncmp(guest, "/dev_hdd0/game/", 15) != 0) return 0;
    const bool meta = ends_with(guest, "/USRDIR/db/nhlng-meta.xml"), db = ends_with(guest, "/USRDIR/db/nhlng.db");
    if (!meta && !db) return 0;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_state == 0) build_league_files();
    if (g_state != 1) return 0;   /* the game's own files then (cacheboot.big) */
    snprintf(out, cap, "%s", (meta ? g_meta_path : g_db_path).c_str());
    for (char* p = out; *p; p++) if (*p == '\\') *p = '/';
    return 1;
}

}  // namespace t32
using namespace t32;

/* [NHL local patch #335] A league save's database (Season / Be a GM / Be a Pro ...) widened to the
 * fields the running game uses (nhl_roster.cpp league_save_load). 1 = ok (*widened = fields changed;
 * 0 when no setting widens anything), 0 = not possible (nhl_roster_last_error). */
int nhl_league_save_widen(std::vector<uint8_t>& db, uint32_t dbsize, int* widened)
{
    *widened = 0;
    if (!(nhl_t32_on || nhl_more_leagues || nhl_more_teams)) return 1;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_state == 0) build_league_files();
    if (g_state != 1) { nhl_roster_last_error = "the game's league files were not fitted"; return 0; }
    return nhlr_widen(db, dbsize, depth_of, &g_depths, widened);
}

/* Boot (before the game runs): 32 teams on when [game] team32 / NHL_TEAM32 says so. */
extern "C" void nhl_t32_boot(void)
{
    const char* e = getenv("NHL_TEAM32");
    if (!e || *e != '1') return;
    for (const auto& w : kData) {
        if (t32::be32(vm_base + w[0]) != w[1]) {
            printf("[boot] 32 teams: word at 0x%08X is 0x%X, not the 1.01 game's 0x%X -- left off\n", w[0], t32::be32(vm_base + w[0]), w[1]);
            return;
        }
    }
    for (const auto& w : kData) t32::put_be32(vm_base + w[0], w[2]);
    ps3_fs_guest_override = league_override;
    if (const char* s = getenv("NHL_T32_SEASON")) {
        const int y = atoi(s);
        if (y >= 2021 && y <= 2026) nhl_t32_k = y - 2015;
        else printf("[boot] 32 teams: season %s not offered (2021-2026), using 2026-27\n", s);
    }
    nhl_t32_on = 1;
    nhl_roster_convert = t32_convert;   /* [#330] the player's rosters become 32-team rosters as they load */
    nhl_roster_save32 = t32_save;       /* [#355] 30-team rosters saved back with 5-bit rights */
    printf("[boot] 32 teams on (Puck Peak 32-team patch %s), season %d-%02d: data words written, league files fitted on first read, rosters converted as they load\n",
           "0.29", 2015 + nhl_t32_k, (2016 + nhl_t32_k) % 100);
}

/* [#331] The game's own database (cacheboot.big db/nhlng.db), for the stock team names. */
bool nhl_t32_stock_db(std::vector<uint8_t>& db)
{
    char big[1200];
    ps3_fs_translate("/dev_bdvd/PS3_GAME/USRDIR/cacheboot.big", big, sizeof big);
    return t32::eb_read(big, "db/nhlng.db", db);
}

/* [#332] The game's league enum is 0..21: the 16 roster leagues (0 NHL .. 15 EASHL) and its own
 * groups 16 CHL, 17 United States, 18 Russia, 19 rest of the world, 20 HUT, 21 legend teams
 * (three copies of the 22 names: 0x21BADFC, 0x21C9770, 0x21F5AD8; the league -> code map
 * 0x1A89DA0). New leagues are 22..31 (5 bits); a roster league 16..21 would be one of the
 * game's groups. With more leagues on, the 32-entry tables below (guest memory next to the
 * save-data scratch, inject base + 0x140000) answer the lookups (hooks in the recompiled
 * func_00164D1C name, func_00164D00 code, func_00370E84 list). Names 22..31: "LEAGUE 22" ..,
 * or [game] league_names / NHL_LEAGUE_NAMES = "22=Name;23=Name". Code: 5 (as custom teams). */
extern "C" uint32_t ppu_hle_inject_base;
extern "C" uint32_t nhl_league_names_va = 0, nhl_league_map_va = 0;
extern "C" int nhl_league_trace;
extern "C" int nhl_teampacks_on;                                   /* #333 nhl_roster.cpp: a team pack is installed */
extern "C" const char* nhl_teampack_league_name(unsigned id);
extern "C" int nhl_teampack_league_code(unsigned id);   /* [#375] its league logo's file number */

/* [#332] The Play Now cycler's league name (func_002BE360, ppu_recomp_025): the game looks the
 * league's name up as a text key, which a new league does not have (lgplay5: blank). For 22..31
 * the 0x100-byte result buffer `buf` (guest) gets the league's own name. */
extern "C" void nhl_league_name_text(uint32_t buf, uint32_t id)
{
    if (!nhl_league_names_va || id < 22 || id >= 32) return;
    if (nhl_league_trace) {
        printf("[leagues] trace: name text for league %u was", id);
        for (int i = 0; i < 8; i++) printf(" %02X", vm_base[buf + i]);
        printf("\n");
    }
    const uint32_t s = t32::be32(vm_base + nhl_league_names_va + id * 4);
    size_t n = 0;
    while (n < 0xFF && vm_base[s + n]) { vm_base[buf + n] = vm_base[s + n]; n++; }
    vm_base[buf + n] = 0;
}
static const uint32_t kLeagueNames = 0x021BADFCu, kLeagueMap = 0x01A89DA0u;
static const unsigned kGameLeagues = 22, kAllLeagues = 32;

static void league_tables_build()
{
    const uint32_t base = ppu_hle_inject_base + 0x00140000u;
#ifdef _WIN32
    if (!VirtualAlloc(vm_base + base, 0x1000, MEM_COMMIT, PAGE_READWRITE)) { printf("[boot] more leagues: no guest memory for the tables\n"); return; }
#endif
    std::string names[kAllLeagues];
    for (unsigned i = kGameLeagues; i < kAllLeagues; i++) {
        const char* p = nhl_teampack_league_name(i);   /* #333 a team pack's league */
        names[i] = p ? std::string(p) : "LEAGUE " + std::to_string(i);
    }
    if (const char* s = getenv("NHL_LEAGUE_NAMES")) {
        std::string all(s);
        for (size_t p = 0; p < all.size(); ) {
            size_t q = all.find(';', p); if (q == std::string::npos) q = all.size();
            const std::string item = all.substr(p, q - p);
            const size_t eq = item.find('=');
            const unsigned id = eq == std::string::npos ? 0 : (unsigned)atoi(item.c_str());
            if (id >= kGameLeagues && id < kAllLeagues && eq + 1 < item.size()) names[id] = item.substr(eq + 1, 30);
            p = q + 1;
        }
    }
    const uint32_t tab = base, map = base + 0x80, str = base + 0x100;
    for (unsigned i = 0; i < kAllLeagues; i++) {
        uint32_t name = 0, code = 5;
        if (i < kGameLeagues) { name = t32::be32(vm_base + kLeagueNames + i * 4); code = t32::be32(vm_base + kLeagueMap + i * 4); }
        else {
            name = str + (i - kGameLeagues) * 32;
            memset(vm_base + name, 0, 32);
            memcpy(vm_base + name, names[i].c_str(), std::min<size_t>(names[i].size(), 31));
            code = (uint32_t)nhl_teampack_league_code(i);
        }
        t32::put_be32(vm_base + tab + i * 4, name);
        t32::put_be32(vm_base + map + i * 4, code);
    }
    nhl_league_names_va = tab; nhl_league_map_va = map;
    std::string extra;
    for (unsigned i = kGameLeagues; i < kAllLeagues; i++) extra += (i > kGameLeagues ? ", " : "") + std::to_string(i) + " " + names[i];
    printf("[boot] more leagues: tables at 0x%08X, new leagues %s\n", base, extra.c_str());
}

/* [#332] NHL_LEAGUE_TRACE=1 (test): each new (lookup, league id, caller) of the league lookups is
 * logged once -- to find the code behind a screen (lgplay2: the league option 0x1A9A7B0 is not
 * the Play Now league cycler). */
extern "C" int nhl_league_trace = 0;
extern "C" void nhl_league_trace_log(int which, uint64_t id, uint64_t lr)
{
    static std::mutex mu;
    static std::vector<uint64_t> seen;
    const uint64_t key = (uint64_t)which << 48 | (lr & 0xFFFFFFFFu) << 8 | (id & 0xFF);
    std::lock_guard<std::mutex> lk(mu);
    if (std::find(seen.begin(), seen.end(), key) != seen.end() || seen.size() > 4000) return;
    seen.push_back(key);
    static const char* const kWhat[] = { "code (func_00164D00)", "name (func_00164D1C)", "list (func_00370E84)", "cycler entry (func_002BE360)",
                                         "GetIDs filter (func_002BD848)", "league register (func_00288F4C) r5","league register (func_00288F4C) index" };
    printf("[leagues] trace: %s league %d from 0x%08X\n", kWhat[which], (int)(int32_t)id, (uint32_t)lr);
    fflush(stdout);
}

/* [#334] Season "League type" option (TXT_LEAGUETYPE): option records 0x1A9A654 / 0x1A9A714 (words
 * 9 = last value 10, 11 = count 11, 12 = value names 0x21C99E4: 0 NHL .. 9 WHL, 10 CUSTOM; the names
 * array is shared with other options) and the value -> league id table 0x1AC53C4 (T[value] =
 * 0,1,2,3,4,5,6,9,10,11, then 0 x6; count 10 / cap 16 at 0x1AC53BC; read by func_0034AAEC). A pack league with a season
 * (nhl_pack_season_idx) becomes value 11, 12, 13: its own names array (inject base + 0x140400) and
 * the table's free words ([11..13]; [10] = CUSTOM -> 0). The third record (0x1A9AE54, values 0..9, no CUSTOM) is left alone. */
extern "C" int nhl_pack_season_idx(int league);
static int g_rec3_league[6], g_rec3_count = 0;
static void season_league_types()
{
    static const uint32_t kTypeMap = 0x01AC53C4u, kTypeNames = 0x021C99E4u, kRecs[2] = { 0x01A9A654u, 0x01A9A714u };
    static const uint32_t kStock[10] = { 0, 1, 2, 3, 4, 5, 6, 9, 10, 11 };
    bool ok = true;   /* the ids start AT kTypeMap (count 10 / cap 16 sit just before it, at 0x1AC53BC) */
    for (int i = 0; ok && i < 10; i++) ok = t32::be32(vm_base + kTypeMap + i * 4) == kStock[i];
    for (int i = 10; ok && i < 16; i++) ok = t32::be32(vm_base + kTypeMap + i * 4) == 0;
    for (uint32_t r : kRecs) ok = ok && t32::be32(vm_base + r + 6 * 4) == 0x01A991F8u && t32::be32(vm_base + r + 9 * 4) == 10 &&
                                      t32::be32(vm_base + r + 11 * 4) == 11 && t32::be32(vm_base + r + 12 * 4) == kTypeNames;
    if (!ok) {
        printf("[boot] season leagues: league type tables not the 1.01 game's -- left off (map");
        for (int i = 0; i < 16; i++) printf(" %X", t32::be32(vm_base + kTypeMap + i * 4));
        for (uint32_t r : kRecs) { printf("; rec %08X:", r); for (int i = 0; i < 13; i++) printf(" %X", t32::be32(vm_base + r + i * 4)); }
        printf(")\n");
        return;
    }
    const uint32_t names = ppu_hle_inject_base + 0x00140400u;
    for (int v = 0; v < 11; v++) t32::put_be32(vm_base + names + v * 4, t32::be32(vm_base + kTypeNames + v * 4));
    int v = 11;
    std::string added;
    for (int lg = 22; lg < 32 && v <= 13; lg++) {
        if (nhl_pack_season_idx(lg) < 0) continue;
        t32::put_be32(vm_base + names + v * 4, t32::be32(vm_base + nhl_league_names_va + lg * 4));
        t32::put_be32(vm_base + kTypeMap + v * 4, (uint32_t)lg);
        added += (added.empty() ? "" : ", ") + std::to_string(v) + " = league " + std::to_string(lg);
        v++;
    }
    if (v == 11) return;
    for (uint32_t r : kRecs) {
        t32::put_be32(vm_base + r + 9 * 4, (uint32_t)(v - 1));
        t32::put_be32(vm_base + r + 11 * 4, (uint32_t)v);
        t32::put_be32(vm_base + r + 12 * 4, names);
    }
    /* tmplay56: Season's menu is the third record 0x1A9AE54 (values 0..9 = NHL..WHL, no CUSTOM). Its pack
     * leagues are values 10.. (own names array at inject + 0x140440); value 10 is CUSTOM in the other two,
     * so values >= 10 go through nhl_league_type_lookup (func_0034AAEC) instead of the table. */
    static const uint32_t kRec3 = 0x01A9AE54u;
    if (t32::be32(vm_base + kRec3 + 6 * 4) == 0x01A991F8u && t32::be32(vm_base + kRec3 + 9 * 4) == 9 &&
        t32::be32(vm_base + kRec3 + 11 * 4) == 10 && t32::be32(vm_base + kRec3 + 12 * 4) == kTypeNames) {
        const uint32_t names3 = ppu_hle_inject_base + 0x00140440u;
        for (int i = 0; i < 10; i++) t32::put_be32(vm_base + names3 + i * 4, t32::be32(vm_base + kTypeNames + i * 4));
        int n3 = 0;
        for (int i = 11; i < v; i++, n3++) {
            g_rec3_league[n3] = (int)t32::be32(vm_base + kTypeMap + i * 4);
            t32::put_be32(vm_base + names3 + (10 + n3) * 4, t32::be32(vm_base + names + i * 4));
        }
        t32::put_be32(vm_base + kRec3 + 9 * 4, (uint32_t)(9 + n3));
        t32::put_be32(vm_base + kRec3 + 11 * 4, (uint32_t)(10 + n3));
        t32::put_be32(vm_base + kRec3 + 12 * 4, names3);
        g_rec3_count = n3;
        printf("[boot] season leagues: season menu values 10.. = %d pack league(s)\n", n3);
    } else {
        printf("[boot] season leagues: season menu record not the 1.01 game's -- left off\n");
    }
    printf("[boot] season leagues: league type values %s\n", added.c_str());
}

/* [NHL-335] Season start (func_00289400 loc_0028A130, ppu_recomp_023) reads its league from the season
 * object's +0x2AC, which holds 0 (NHL) for a pack league (tmplay71: the pick lives only in the Season
 * menu's settings, +0xC3C = 22) -> the KHL season got the NHL calendar (32-team: games vs slots 30 / 31).
 * 0 there + the Season menu's live pick a pack league with a season = that league. */
static uint32_t g_season_menu_obj;   /* the Season menu's settings object (+0xC38 1, league at +0xC3C); set by the lookup below */
extern "C" uint32_t nhl_season_league_fix(uint32_t lg)
{
    if (lg != 0 || !nhl_more_leagues || !g_season_menu_obj) return lg;
    const uint32_t o = g_season_menu_obj;
    if (t32::be32(vm_base + o + 0xC38) != 1) return lg;
    const uint32_t c = t32::be32(vm_base + o + 0xC3C);
    if (c < 22 || c > 31 || nhl_pack_season_idx((int)c) < 0) return lg;
    printf("[teams] season start: league %u (Season menu pick; the season object said 0)\n", c);
    fflush(stdout);
    return c;
}

/* [#334] func_0034AAEC reads the league id for a League type value from 0x1AC53C4[value] (two places).
 * Value 10 is CUSTOM in the 0x1A9A654 / 0x1A9A714 menus (table -> 0) but the first pack league in Season's
 * 0x1A9AE54 menu. TEMP (tmplay57): value 10 -> pack league always; trace logs obj+0xC38 (mode?) to tell
 * the menus apart. */
extern "C" uint32_t nhl_league_type_lookup(uint32_t va, uint32_t value, uint32_t obj)
{
    if (t32::be32(vm_base + obj + 0xC38) == 1) g_season_menu_obj = obj;
    uint32_t lg = t32::be32(vm_base + va);
    if (nhl_more_leagues && value >= 10 && (int)value - 10 < g_rec3_count && t32::be32(vm_base + obj + 0xC38) == 1)
        lg = (uint32_t)g_rec3_league[value - 10];   /* tmplay57: Season's menu = obj +0xC38 1 */
    if (nhl_league_trace || value >= 10)
        printf("[leagues] league type value %u -> league %u (obj %08X +C38 %d +C3C %d)\n", value, lg, obj,
               (int)t32::be32(vm_base + obj + 0xC38), (int)t32::be32(vm_base + obj + 0xC3C)), fflush(stdout);
    return lg;
}

extern "C" void nhl_groups_boot(void);   /* [NHL-335] nhl_groups.cpp */
/* [#332] Boot: more leagues (5-bit league ids) when [game] more_leagues / NHL_MORE_LEAGUES says so (default off). */
extern "C" void nhl_more_leagues_boot(void)
{
    const char* e = getenv("NHL_MORE_LEAGUES");
    if ((!e || *e != '1') && !nhl_teampacks_on) return;
    if (t32::be32(vm_base + kLeagueNames) != 0x01A895ACu || t32::be32(vm_base + kLeagueNames + 21 * 4) != 0x01A89EB4u) {
        printf("[boot] more leagues: league tables not the 1.01 game's -- left off\n");
        return;
    }
    league_tables_build();
    if (!nhl_league_names_va) return;
    if (const char* t = getenv("NHL_LEAGUE_TRACE")) nhl_league_trace = *t == '1';
    nhl_more_leagues = 1;
    ps3_fs_guest_override = league_override;
    printf("[boot] more leagues on: league ids 0..31, new leagues 22..31 (5-bit league fields; rosters widened as they load, "
           "narrowed as they save)\n");
    season_league_types();
    nhl_groups_boot();   /* [NHL-335] pack groups 49..63 (nhl_groups.cpp) */
}

/* [#333] Boot: more teams PROBE (env NHL_MORE_TEAMS=1, test only): the EBOOT room words of the team
 * tables (ids 28 / 29 = exhibitionteams / exhibitionteamstrategies, 252) to nhl_team_cap and the team
 * equipment (id 122, 6000) to nhl_equip_cap; the league files get 9-bit team ids (fit_teams). */
extern "C" void nhl_more_teams_boot(void)
{
    const char* e = getenv("NHL_MORE_TEAMS");
    const char* fights = getenv("NHL_OLD_FIGHTS");
    if (nhl_stock_edits || (fights && *fights == '1')) { t32::nhl_art_on = 1; ps3_fs_guest_override = league_override; }   /* [NHL-377] */
    if (nhl_equip_more && (!e || *e != '1') && !nhl_teampacks_on) {   /* [NHL-377] a pack raises it below */
        if (t32::be32(vm_base + 0x01ACE7D0u) == 122 && t32::be32(vm_base + 0x01ACE7D0u + 4) == 6000) t32::put_be32(vm_base + 0x01ACE7D0u + 4, nhl_equip_cap);
        else { nhl_equip_more = 0; printf("[boot] glove / helmet colours: room table not as expected, no rows added\n"); }
    }
    if ((!e || *e != '1') && !nhl_teampacks_on) return;
    static const uint32_t kRoomTeamA = 0x01ACE758u, kRoomTeamB = 0x01ACE760u, kRoomEquip = 0x01ACE7D0u;
    if (t32::be32(vm_base + kRoomTeamA) != 28 || t32::be32(vm_base + kRoomTeamA + 4) != 252 ||
        t32::be32(vm_base + kRoomTeamB) != 29 || t32::be32(vm_base + kRoomTeamB + 4) != 252 ||
        t32::be32(vm_base + kRoomEquip) != 122 || t32::be32(vm_base + kRoomEquip + 4) != 6000) {
        printf("[boot] more teams: room table not the 1.01 game's -- left off\n");
        return;
    }
    t32::put_be32(vm_base + kRoomTeamA + 4, nhl_team_cap);
    t32::put_be32(vm_base + kRoomTeamB + 4, nhl_team_cap);
    t32::put_be32(vm_base + kRoomEquip + 4, nhl_equip_cap);
    nhl_more_teams = 1;
    ps3_fs_guest_override = league_override;
    printf("[boot] more teams on: room for %u teams / %u equipment rows, 9-bit team ids%s\n", nhl_team_cap, nhl_equip_cap,
           getenv("NHL_TEAM_PROBE") ? ", NHL_TEAM_PROBE set" : "");
}

/* [#331] Boot: stock team names on when [game] stock_names / NHL_STOCK_NAMES says so (default off). */
extern "C" void nhl_stock_names_boot(void)
{
    const char* e = getenv("NHL_STOCK_NAMES");
    if (!e || *e != '1') return;
    nhl_roster_names = nhl_stock_names_convert;
    printf("[boot] stock team names on: rosters' teams (not custom teams) get the game's own names as they load\n");
}

/* Test tool: the fitted files from a cacheboot.big and an optional roster (rtest --t32). */
extern "C" int nhl_t32_offline(const char* big, const char* roster_path, const char* out_dir)
{
    std::vector<uint8_t> meta_b, db, roster;
    if (!eb_read(big, "db/nhlng-meta.xml", meta_b) || !eb_read(big, "db/nhlng.db", db)) { fprintf(stderr, "no db files\n"); return 0; }
    printf("stock db verifies: %d\n", nhl_db_verify(db.data(), db.size()));
    std::string meta(meta_b.begin(), meta_b.end()), err;
    if (!fit_meta(meta, err)) { fprintf(stderr, "fit_meta: %s\n", err.c_str()); return 0; }
    auto depths = meta_depths(meta);
    if (roster_path && !read_file(roster_path, roster)) { fprintf(stderr, "no roster\n"); return 0; }
    uint8_t* o = nullptr; size_t on = 0; int widened = 0;
    if (!nhl_t32_fit_db(db.data(), db.size(), depth_of, &depths, roster.empty() ? nullptr : roster.data(), roster.size(),
                        kCalendarRows, &o, &on, &widened)) { fprintf(stderr, "fit_db: %s\n", nhl_roster_last_error); return 0; }
    printf("fitted: %d fields wider, %zu -> %zu bytes, verifies: %d\n", widened, db.size(), on, nhl_db_verify(o, on));
    const std::string d = out_dir;
    const bool ok = write_file(d + "/nhlng-meta.xml", meta.data(), meta.size()) && write_file(d + "/nhlng.db", o, on);
    free(o);
    return ok;
}
