/* [NHL local patch #328] More jersey slots.
 *
 * The roster database's jersey table ('wgjx', table id 123) holds 749 rows: the
 * capacity comes from the game's "room" table at 0x1ACE6F0 (35 {id, capacity}
 * pairs, read only by func_003DEB84 when the empty database is built). A roster
 * save must be exactly the size of that database or the game calls it damaged.
 *
 * So with more slots on, the jersey word (0x1ACE7DC) is raised at boot, and every
 * roster the game reads through cellSaveData is presented resized to the running
 * capacity (rows kept, new rows = the game's 0xDB filler). When the game writes a
 * roster whose jerseys still fit in 749, it is written back at the stock size, so
 * a roster saved here keeps working on RPCS3 / a PS3. Nothing on disk changes
 * unless the game saves.
 *
 * Roster save ("PS3RosterFile", found 2026-11-23):
 *   0x10 crc32 (zlib) of file[0x1C:]      0x24 section size = file size - 0x2C
 *   0x28 CRC-32/BZIP2 of file[0x2C:]      0x2C u32 LE compressed length
 *   0x30 zlib stream of {EA DB, 4 filler bytes}, then zero padding to the section end
 * EA DB ("DB" 0008): +0x08 size, +0x10 table count, +0x14 CRC; index at 0x18 of
 *   {name, offset}; tables at 0x18 + 8n + offset. Table header 0x28 bytes: +0x00
 *   chained CRC (previous table's fields+rows, the index for the first table),
 *   +0x08 record bytes, +0x14 u16 capacity, +0x16 u16 count, +0x1C field count,
 *   +0x24 CRC of header[+4:+0x24]; then 16-byte field descriptors and the rows.
 *   The DB's last word is the chained CRC of the last table. All DB CRCs are the
 *   MSB-first 0x04C11DB7 CRC with init 0xFFFFFFFF and no final xor.
 */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <map>
#include <set>
#include <string>
#include <filesystem>   /* #333 team packs */
#include <mutex>
#include <memory>   /* #378 */
#include <thread>   /* #377 */
#include <chrono>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef near
#undef far
#undef small
#include "miniz.h"
#include "nhl_groups.h"   /* [NHL-335] */
#include <functional>
#include "nhl_pack_art.h"   /* [NHL-375] */
/* [NHL-375] what nhl_pack_more.inc needs to know about this game */
#define NHL_PACK_TITLE "BLUS31540"
#define NHL_PACK_TEMP "NHLLegacy_teampacks"
#define NHL_PACK_GAME "NHL Legacy"
#define NHL_PACK_ROOM_ARENA 0x01ACE700u
#define NHL_PACK_ARENA_CAP 192u   /* the room table's own number of arenas */
#define NHL_PACK_SPOTS 76         /* the game's own ice ads */
#define NHL_PACK_ICE_SLOTS 0x02290EB0u   /* [383] which ad each ice picture slot shows; 17 and 18 = behind the nets */
#define NHL_PACK_ARENAS 187       /* arenas in the game's own database */
static const int kPackBaseYear = 2015;   /* the year the game's own calendar starts */

namespace {

inline uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
inline uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
inline void put_be32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
inline void put_be16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
inline void put_le32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

uint32_t crc_msb(const uint8_t* p, size_t n, uint32_t c = 0xFFFFFFFFu)
{
    static uint32_t tab[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = i << 24;
            for (int k = 0; k < 8; k++) v = (v & 0x80000000u) ? (v << 1) ^ 0x04C11DB7u : v << 1;
            tab[i] = v;
        }
        init = true;
    }
    for (size_t i = 0; i < n; i++) c = (c << 8) ^ tab[((c >> 24) ^ p[i]) & 0xFF];
    return c;
}

const uint8_t kMagic[16] = { 'P','S','3','R','o','s','t','e','r','F','i','l','e',0,0,0 };
const char    kJersey[4] = { 'w','g','j','x' };

struct Table { uint32_t idx_pos; uint32_t off; uint32_t start; };

}  // namespace

extern "C" const char* nhl_roster_last_error = "";

/* Is this buffer a roster save? (only the header is needed) */
extern "C" int nhl_roster_is_roster(const uint8_t* f, size_t n)
{
    return n >= 0x30 && memcmp(f, kMagic, 16) == 0;
}

/* [NHL local patch #335] A save holding a league database (Season, Be a GM, Be a Pro, playoffs,
 * tournaments): the roster save's envelope (16-byte name, CRC32 of 0x1C..end at 0x10, section
 * size at 0x24, CRC of the section at 0x28, deflate length at 0x2C, stream at 0x30) but the
 * section is a fixed region (the stream, then zeros) and other sections follow; the title splits
 * the file over DATA0000, DATA0001 ... (1 MB parts). */
static int is_league_save(const uint8_t* f, size_t n)
{
    static const char* const kNames[] = { "PS3SeasonFile", "PS3DynastyFile", "PS3BeAProFile", "PS3PlayoffFile",
                                          "PS3TournamentFi" /* the name field cuts it */ };
    if (n < 0x30) return 0;
    for (const char* k : kNames) {
        char want[16] = {};
        memcpy(want, k, strlen(k));
        if (memcmp(f, want, 16) == 0) return 1;
    }
    return 0;
}

/* Unpacks a roster save's DB (plus any bytes the stream holds after it). Some edited rosters
 * hold a DB bigger than their section-size word, so the output is not sized from it. */
static int roster_db(const uint8_t* f, size_t n, std::vector<uint8_t>& db, uint32_t& dbsize)
{
    if (!nhl_roster_is_roster(f, n)) { nhl_roster_last_error = "not a roster"; return 0; }
    const uint32_t sec = be32(f + 0x24);
    if (sec < 0x100 || sec > 0x1000000) { nhl_roster_last_error = "bad section size"; return 0; }
    db.resize((size_t)sec * 2 + 0x100000);
    mz_ulong dlen = (mz_ulong)db.size(), slen = (mz_ulong)(n - 0x30);
    if (mz_uncompress2(db.data(), &dlen, f + 0x30, &slen) != MZ_OK) { nhl_roster_last_error = "inflate failed"; return 0; }
    db.resize(dlen);
    if (dlen < 0x18 || db[0] != 'D' || db[1] != 'B' || be16(&db[2]) != 0x0008) { nhl_roster_last_error = "no DB"; return 0; }
    dbsize = be32(&db[8]);
    if (dbsize > dlen || dbsize < 0x20) { nhl_roster_last_error = "DB size past data"; return 0; }
    return 1;
}

/* The tables of a DB, with each one's end (next table in file order, or the final CRC word). */
struct Layout {
    uint32_t ntab = 0, base = 0;
    std::vector<Table> tabs;
    std::vector<uint32_t> order;   /* table numbers in file order */
};
static int db_layout(const std::vector<uint8_t>& db, uint32_t dbsize, Layout& L)
{
    L.ntab = be32(&db[0x10]);
    L.base = 0x18 + L.ntab * 8;
    if (L.ntab == 0 || L.ntab > 4096 || L.base >= dbsize) { nhl_roster_last_error = "bad table index"; return 0; }
    L.tabs.assign(L.ntab, Table{});
    for (uint32_t t = 0; t < L.ntab; t++) {
        L.tabs[t].idx_pos = 0x18 + t * 8;
        L.tabs[t].off = be32(&db[L.tabs[t].idx_pos + 4]);
        L.tabs[t].start = L.base + L.tabs[t].off;
        if (L.tabs[t].start + 0x28 > dbsize - 4) { nhl_roster_last_error = "table past DB end"; return 0; }
    }
    L.order.resize(L.ntab);
    for (uint32_t t = 0; t < L.ntab; t++) L.order[t] = t;
    std::sort(L.order.begin(), L.order.end(), [&](uint32_t a, uint32_t b) { return L.tabs[a].start < L.tabs[b].start; });
    return 1;
}
static int db_find(const std::vector<uint8_t>& db, const Layout& L, const char name[4])
{
    for (uint32_t t = 0; t < L.ntab; t++) if (memcmp(&db[L.tabs[t].idx_pos], name, 4) == 0) return (int)t;
    return -1;
}

/* Resizes table `name` of the unpacked DB in place (rows kept, new rows 0xDB). Returns 1 if
 * changed; 0 if already that size or not possible (reason in nhl_roster_last_error). The
 * checksums are fixed afterwards by db_fix_crcs. */
static int db_resize_table(std::vector<uint8_t>& db, uint32_t& dbsize, const char name[4], unsigned new_cap,
                           uint8_t fill = 0xDB)
{
    Layout L;
    if (!db_layout(db, dbsize, L)) return 0;
    const int ti = db_find(db, L, name);
    if (ti < 0) { nhl_roster_last_error = "no such table"; return 0; }
    uint32_t end = dbsize - 4;
    for (uint32_t k = 0; k + 1 < L.ntab; k++) if (L.order[k] == (uint32_t)ti) { end = L.tabs[L.order[k + 1]].start; break; }

    const uint32_t h = L.tabs[ti].start;
    const uint32_t recb = be32(&db[h + 0x08]);
    const uint32_t cap = be16(&db[h + 0x14]), cnt = be16(&db[h + 0x16]);
    const uint32_t fe = h + 0x28 + (uint32_t)db[h + 0x1C] * 16;
    if (recb == 0 || recb > 4096 || fe + (uint64_t)recb * cap != end) { nhl_roster_last_error = "table layout"; return 0; }
    if (new_cap == cap) { nhl_roster_last_error = "already that size"; return 0; }
    if (new_cap < cnt || new_cap == 0 || new_cap > 0xFFFF) { nhl_roster_last_error = "rows do not fit"; return 0; }
    if (new_cap < cap) {   /* only drop rows that are empty: the game's 0xDB filler, or zeros (editors) */
        for (size_t r = new_cap; r < cap; r++) {
            const uint8_t* row = &db[fe + r * recb];
            bool fill = true, zero = true;
            for (uint32_t b = 0; b < recb; b++) { fill &= row[b] == 0xDB; zero &= row[b] == 0; }
            if (!fill && !zero) { nhl_roster_last_error = "rows past the new size are in use"; return 0; }
        }
    }
    const int64_t delta = ((int64_t)new_cap - (int64_t)cap) * recb;
    const size_t at = fe + (size_t)recb * std::min(cap, new_cap);
    if (delta > 0) db.insert(db.begin() + at, (size_t)delta, fill);
    else db.erase(db.begin() + at, db.begin() + at + (size_t)(-delta));
    dbsize = (uint32_t)((int64_t)dbsize + delta);
    put_be32(&db[0x08], dbsize);
    put_be16(&db[h + 0x14], (uint16_t)new_cap);
    for (uint32_t t = 0; t < L.ntab; t++)
        if (L.tabs[t].start > h) put_be32(&db[L.tabs[t].idx_pos + 4], (uint32_t)((int64_t)L.tabs[t].off + delta));
    return 1;
}

/* Every DB checksum: table headers, DB header, the chain in file order and the final word. */
static void db_fix_crcs(std::vector<uint8_t>& db, uint32_t dbsize)
{
    Layout L;
    if (!db_layout(db, dbsize, L)) return;
    for (uint32_t t = 0; t < L.ntab; t++) put_be32(&db[L.tabs[t].start + 0x24], crc_msb(&db[L.tabs[t].start + 4], 0x20));
    put_be32(&db[0x14], crc_msb(&db[0], 0x14));
    for (uint32_t k = 0; k < L.ntab; k++) {
        const uint32_t cur = L.tabs[L.order[k]].start;
        const uint32_t prev = k == 0 ? 0 : L.tabs[L.order[k - 1]].start + 0x28;
        put_be32(&db[cur], k == 0 ? crc_msb(&db[0x18], L.base - 0x18) : crc_msb(&db[prev], cur - prev));
    }
    const uint32_t last = L.tabs[L.order[L.ntab - 1]].start + 0x28;
    put_be32(&db[dbsize - 4], crc_msb(&db[last], dbsize - 4 - last));
}

/* Packs DB + 4 filler bytes into a roster save with the header words of `f`. */
static int roster_pack(const uint8_t* f, const std::vector<uint8_t>& db, uint32_t dbsize, uint8_t** out, size_t* out_n)
{
    std::vector<uint8_t> sec_data(db.begin(), db.begin() + dbsize);
    if (db.size() >= (size_t)dbsize + 4) sec_data.insert(sec_data.end(), db.begin() + dbsize, db.begin() + dbsize + 4);
    else sec_data.insert(sec_data.end(), 4, 0xDB);
    const uint32_t new_sec = dbsize + 4;
    std::vector<uint8_t> comp(mz_compressBound((mz_ulong)sec_data.size()));
    mz_ulong clen = (mz_ulong)comp.size();
    if (mz_compress2(comp.data(), &clen, sec_data.data(), (mz_ulong)sec_data.size(), MZ_DEFAULT_COMPRESSION) != MZ_OK) { nhl_roster_last_error = "deflate failed"; return 0; }
    if ((uint64_t)clen + 4 > new_sec) { nhl_roster_last_error = "compressed roster does not fit"; return 0; }
    const size_t fsz = (size_t)0x2C + new_sec;
    uint8_t* o = (uint8_t*)calloc(1, fsz);
    if (!o) { nhl_roster_last_error = "out of memory"; return 0; }
    memcpy(o, f, 0x2C);
    put_be32(o + 0x24, new_sec);
    put_le32(o + 0x2C, (uint32_t)clen);
    memcpy(o + 0x30, comp.data(), clen);
    put_be32(o + 0x28, crc_msb(o + 0x2C, fsz - 0x2C) ^ 0xFFFFFFFFu);
    put_be32(o + 0x10, (uint32_t)mz_crc32(MZ_CRC32_INIT, o + 0x1C, fsz - 0x1C));
    *out = o; *out_n = fsz;
    return 1;
}

/* Capacity and row count of table `name` (4 chars); 0 if not a readable roster. */
extern "C" int nhl_roster_table_info(const uint8_t* f, size_t n, const char* name, unsigned* cap, unsigned* count)
{
    std::vector<uint8_t> db; uint32_t dbsize = 0; Layout L;
    if (!roster_db(f, n, db, dbsize) || !db_layout(db, dbsize, L)) return 0;
    const int t = db_find(db, L, name);
    if (t < 0) return 0;
    *cap = be16(&db[L.tabs[t].start + 0x14]); *count = be16(&db[L.tabs[t].start + 0x16]);
    return 1;
}
extern "C" int nhl_roster_jersey_info(const uint8_t* f, size_t n, unsigned* cap, unsigned* count)
{
    return nhl_roster_table_info(f, n, kJersey, cap, count);
}

/* Resizes tables names[i] (4 chars each) to caps[i]. Returns 1 with a malloc'd file in *out
 * when anything changed. A table that cannot take its size is left as it is and logged;
 * *failed (optional) counts those. */
extern "C" int nhl_roster_resize(const uint8_t* f, size_t n, const char* const* names, const unsigned* caps, int k,
                                 uint8_t** out, size_t* out_n, int* failed)
{
    *out = nullptr; *out_n = 0;
    if (failed) *failed = 0;
    std::vector<uint8_t> db; uint32_t dbsize = 0;
    if (!roster_db(f, n, db, dbsize)) return 0;
    int changed = 0;
    for (int i = 0; i < k; i++) {
        if (db_resize_table(db, dbsize, names[i], caps[i])) changed = 1;
        else if (strcmp(nhl_roster_last_error, "already that size") != 0) {
            if (failed) (*failed)++;
            printf("[roster]   table %.4s -> %u: %s\n", names[i], caps[i], nhl_roster_last_error);
        }
    }
    if (!changed) return 0;
    db_fix_crcs(db, dbsize);
    return roster_pack(f, db, dbsize, out, out_n);
}

extern "C" int nhl_roster_resize_jerseys(const uint8_t* f, size_t n, unsigned new_cap, uint8_t** out, size_t* out_n)
{
    const char* nm[1] = { kJersey };
    int failed = 0;
    const int r = nhl_roster_resize(f, n, nm, &new_cap, 1, out, out_n, &failed);
    return r && !failed;
}

/* [NHL local patch #329] The game's own database (db/nhlng.db, in cacheboot.big) made for
 * Puck Peak's 32-team patch, as their gamepatch.fit_db does (github.com/MatusRiedl/
 * nhl-legacy-pc-online-blueline, MIT):
 *  - every field as wide as the fitted description says (`depth(table, field, bits)`
 *    gives the description's bits, or `bits` for a field it does not change). A wider
 *    field pushes the fields after it along in every used row (the game packs a table's
 *    fields MSB-first in offset order, no gaps); the record length stays.
 *  - the NHL calendars (ihmS, byED) get room for 1345 rows (empty rows: zeros).
 *  - with a 32-team roster, the next seasons' calendars (byED, AJKN = ahlschedule) are
 *    the roster's: the game builds a new season from these.
 * Returns 1 with a malloc'd DB in *out; 0 with the reason in nhl_roster_last_error. */
typedef unsigned (*nhl_db_depth_fn)(const char table[4], const char field[4], unsigned bits, void* user);

static int db_table_end(const std::vector<uint8_t>& db, uint32_t dbsize, const Layout& L, int ti)
{
    for (uint32_t k = 0; k + 1 < L.ntab; k++) if (L.order[k] == (uint32_t)ti) return (int)L.tabs[L.order[k + 1]].start;
    return (int)(dbsize - 4);
}

static inline unsigned bit_at(const uint8_t* p, uint32_t i) { return (p[i >> 3] >> (7 - (i & 7))) & 1; }
static inline void bit_set(uint8_t* p, uint32_t i, unsigned b) { p[i >> 3] = (uint8_t)((p[i >> 3] & ~(0x80 >> (i & 7))) | (b << (7 - (i & 7)))); }

/* [#333] How the game lays out a table's record: integers whose width is a multiple of 16 first,
 * then text and integers whose width is a multiple of 8, then the rest; each group in field-name
 * order (byte compare). Reproduces every table of 6 rosters (234 tables, 2026-11-24). Text must
 * stay on byte boundaries (a team's abbreviation read one bit off = no team names). */
static unsigned field_class(uint32_t type, uint32_t bits) { return type == 0 ? 1 : bits % 16 == 0 ? 0 : bits % 8 == 0 ? 1 : 2; }

/* Table t's fields to widths want[k] (0 = keep), laid out as above; values kept (a narrower
 * integer must hold every used row's value, else *blocked++ and 0). Bits past the fields stay. */
static int db_relayout(std::vector<uint8_t>& db, const Layout& L, int t, const std::vector<uint32_t>& want, int* blocked)
{
    const uint32_t h = L.tabs[t].start, recb = be32(&db[h + 0x08]), rbits = recb * 8;
    const uint32_t cnt = be16(&db[h + 0x16]), nf = db[h + 0x1C];
    uint8_t* fd = &db[h + 0x28];
    uint8_t* rows = fd + nf * 16;
    struct F { uint32_t k, type, off, bits, nbits, noff; };
    std::vector<F> fs(nf);
    uint32_t old_used = 0;
    for (uint32_t k = 0; k < nf; k++) {
        const uint8_t* d = fd + k * 16;
        fs[k] = { k, be32(d), be32(d + 4), be32(d + 12), 0, 0 };
        fs[k].nbits = k < want.size() && want[k] ? want[k] : fs[k].bits;
        if (fs[k].type == 0 && fs[k].nbits != fs[k].bits) { nhl_roster_last_error = "text field width change"; return 0; }
        old_used = std::max(old_used, fs[k].off + fs[k].bits);
    }
    for (const F& f : fs)
        if (f.nbits < f.bits)
            for (uint32_t r = 0; r < cnt; r++)
                for (uint32_t i = 0; i < f.bits - f.nbits; i++)
                    if (bit_at(rows + (size_t)r * recb, f.off + i)) { if (blocked) (*blocked)++; nhl_roster_last_error = "value does not fit"; return 0; }
    std::vector<F> ord = fs;
    std::sort(ord.begin(), ord.end(), [&](const F& a, const F& b) {
        const unsigned ca = field_class(a.type, a.nbits), cb = field_class(b.type, b.nbits);
        return ca != cb ? ca < cb : memcmp(fd + a.k * 16 + 8, fd + b.k * 16 + 8, 4) < 0;
    });
    uint32_t used = 0;
    for (F& o : ord) { fs[o.k].noff = used; used += o.nbits; }
    if (used > rbits) { nhl_roster_last_error = "no room in the record"; return 0; }
    std::vector<uint8_t> old(recb);
    for (uint32_t r = 0; r < cnt; r++) {
        uint8_t* row = rows + (size_t)r * recb;
        memcpy(old.data(), row, recb);
        for (uint32_t i = used; i < old_used; i++) bit_set(row, i, 0);
        for (const F& f : fs) {
            const uint32_t lead = f.nbits > f.bits ? f.nbits - f.bits : 0, skip = f.bits > f.nbits ? f.bits - f.nbits : 0;
            for (uint32_t i = 0; i < lead; i++) bit_set(row, f.noff + i, 0);
            for (uint32_t i = 0; i + skip < f.bits; i++) bit_set(row, f.noff + lead + i, bit_at(old.data(), f.off + skip + i));
        }
    }
    for (const F& f : fs) { put_be32(fd + f.k * 16 + 4, f.noff); put_be32(fd + f.k * 16 + 12, f.nbits); }
    return 1;
}

/* Fields (tname.fname[i]) of one table to bits[i], relaid out. 1 changed, 0 not (see *blocked). */
static int db_set_widths(std::vector<uint8_t>& db, uint32_t dbsize, const char tname[4], const char* const* fnames,
                         const unsigned* bits, int n, int* blocked)
{
    Layout L;
    if (!db_layout(db, dbsize, L)) return 0;
    const int t = db_find(db, L, tname);
    if (t < 0) return 0;
    const uint32_t h = L.tabs[t].start, nf = db[h + 0x1C];
    std::vector<uint32_t> want(nf, 0);
    bool any = false;
    for (uint32_t k = 0; k < nf; k++)
        for (int i = 0; i < n; i++)
            if (memcmp(&db[h + 0x28 + k * 16 + 8], fnames[i], 4) == 0 && be32(&db[h + 0x28 + k * 16 + 12]) != bits[i]) { want[k] = bits[i]; any = true; }
    return any && db_relayout(db, L, t, want, blocked);
}

static int db_widen_fields(std::vector<uint8_t>& db, uint32_t dbsize, nhl_db_depth_fn depth, void* user, int* widened)
{
    Layout L;
    if (!db_layout(db, dbsize, L)) return 0;
    for (uint32_t t = 0; t < L.ntab; t++) {
        const uint32_t h = L.tabs[t].start;
        const char* tname = (const char*)&db[L.tabs[t].idx_pos];
        const uint32_t recb = be32(&db[h + 0x08]), rbits = recb * 8;
        const uint32_t cnt = be16(&db[h + 0x16]), nf = db[h + 0x1C];
        uint8_t* fd = &db[h + 0x28];
        uint8_t* rows = fd + nf * 16;
        {   /* [#333] a byte-sized integer becoming bit-sized moves to the bit group: lay the table out anew */
            std::vector<uint32_t> want(nf, 0);
            bool regroup = false;
            int n = 0;
            for (uint32_t k = 0; k < nf; k++) {
                const uint8_t* d = fd + k * 16;
                const uint32_t type = be32(d), bits = be32(d + 12);
                const unsigned w = depth(tname, (const char*)d + 8, bits, user);
                if (w == bits) continue;
                if (w < bits) { nhl_roster_last_error = "the description narrows a field"; return 0; }
                want[k] = w; n++;
                if (type != 0 && field_class(type, bits) == 1 && field_class(type, w) == 2) regroup = true;
            }
            if (regroup) {
                if (!db_relayout(db, L, (int)t, want, nullptr)) return 0;
                if (widened) *widened += n;
                continue;
            }
        }
        /* fields from the last to the first: a field's own offset is final when it is widened */
        std::vector<uint32_t> ord(nf);
        for (uint32_t k = 0; k < nf; k++) ord[k] = k;
        std::sort(ord.begin(), ord.end(), [&](uint32_t a, uint32_t b) { return be32(fd + a * 16 + 4) > be32(fd + b * 16 + 4); });
        for (uint32_t k : ord) {
            uint8_t* d = fd + k * 16;
            const uint32_t off = be32(d + 4), bits = be32(d + 12);
            const unsigned want = depth(tname, (const char*)d + 8, bits, user);
            if (want == bits) continue;
            if (want < bits) { nhl_roster_last_error = "the description narrows a field"; return 0; }
            const uint32_t extra = want - bits;
            uint32_t used = 0;
            for (uint32_t j = 0; j < nf; j++) used = std::max(used, be32(fd + j * 16 + 4) + be32(fd + j * 16 + 12));
            if (used + extra > rbits) { nhl_roster_last_error = "no room in the record for a wider field"; return 0; }
            std::vector<uint8_t> old(recb);
            for (uint32_t r = 0; r < cnt; r++) {
                uint8_t* row = rows + (size_t)r * recb;
                memcpy(old.data(), row, recb);
                for (uint32_t i = off; i < rbits; i++) {
                    const uint32_t bit = i < off + extra ? 0 : (old[(i - extra) >> 3] >> (7 - ((i - extra) & 7))) & 1;
                    row[i >> 3] = (uint8_t)((row[i >> 3] & ~(0x80 >> (i & 7))) | (bit << (7 - (i & 7))));
                }
            }
            for (uint32_t j = 0; j < nf; j++) {
                uint8_t* e = fd + j * 16;
                if (j == k) put_be32(e + 12, want);
                else if (be32(e + 4) > off) put_be32(e + 4, be32(e + 4) + extra);
            }
            if (widened) (*widened)++;
        }
    }
    return 1;
}

extern "C" int nhl_t32_fit_db(const uint8_t* in, size_t n, nhl_db_depth_fn depth, void* user,
                              const uint8_t* roster, size_t roster_n, unsigned calendar_rows,
                              uint8_t** out, size_t* out_n, int* widened)
{
    *out = nullptr; *out_n = 0;
    if (n < 0x20 || in[0] != 'D' || in[1] != 'B' || be16(in + 2) != 0x0008) { nhl_roster_last_error = "no DB"; return 0; }
    uint32_t dbsize = be32(in + 8);
    if (dbsize > n || dbsize < 0x20) { nhl_roster_last_error = "DB size past data"; return 0; }
    std::vector<uint8_t> db(in, in + n);
    if (!db_widen_fields(db, dbsize, depth, user, widened)) return 0;
    for (const char* tag : { "ihmS", "byED" }) {
        Layout L;
        if (!db_layout(db, dbsize, L)) return 0;
        const int ti = db_find(db, L, tag);
        if (ti < 0) { nhl_roster_last_error = "no calendar table"; return 0; }
        if (be16(&db[L.tabs[ti].start + 0x14]) < calendar_rows && !db_resize_table(db, dbsize, tag, calendar_rows, 0)) return 0;
    }
    if (roster) {
        std::vector<uint8_t> rdb; uint32_t rsize = 0; Layout R;
        if (!roster_db(roster, roster_n, rdb, rsize) || !db_layout(rdb, rsize, R)) return 0;
        for (const char* tag : { "byED", "AJKN" }) {
            Layout L;
            if (!db_layout(db, dbsize, L)) return 0;
            const int ti = db_find(db, L, tag), ri = db_find(rdb, R, tag);
            if (ti < 0 || ri < 0) { nhl_roster_last_error = "no next-season calendar table"; return 0; }
            const uint32_t rh = R.tabs[ri].start, nf = rdb[rh + 0x1C], recb = be32(&rdb[rh + 0x08]);
            const uint32_t rcap = be16(&rdb[rh + 0x14]), rcnt = be16(&rdb[rh + 0x16]);
            uint32_t h = L.tabs[ti].start;
            if (db[h + 0x1C] != nf || be32(&db[h + 0x08]) != recb || memcmp(&db[h + 0x28], &rdb[rh + 0x28], nf * 16) != 0)
                { nhl_roster_last_error = "the roster's calendar has other fields than the game's"; return 0; }
            if (be16(&db[h + 0x14]) < rcap && !db_resize_table(db, dbsize, tag, rcap, 0)) return 0;
            if (!db_layout(db, dbsize, L)) return 0;
            h = L.tabs[ti].start;
            const uint32_t cap = be16(&db[h + 0x14]);
            if (rcnt > cap) { nhl_roster_last_error = "the roster's calendar does not fit"; return 0; }
            uint8_t* rows = &db[h + 0x28 + nf * 16];
            memset(rows, 0, (size_t)cap * recb);
            memcpy(rows, &rdb[rh + 0x28 + nf * 16], (size_t)rcnt * recb);
            put_be16(&db[h + 0x16], (uint16_t)rcnt);
        }
    }
    db_fix_crcs(db, dbsize);
    uint8_t* o = (uint8_t*)malloc(db.size());
    if (!o) { nhl_roster_last_error = "out of memory"; return 0; }
    memcpy(o, db.data(), db.size());
    *out = o; *out_n = db.size();
    return 1;
}

/* [#330] The unpacked-DB helpers for the season converter (nhl_t32_roster.cpp). */
int nhlr_unpack(const uint8_t* f, size_t n, std::vector<uint8_t>& db, uint32_t& dbsize) { return roster_db(f, n, db, dbsize); }
int nhlr_resize(std::vector<uint8_t>& db, uint32_t& dbsize, const char name[4], unsigned cap, uint8_t fill)
{
    return db_resize_table(db, dbsize, name, cap, fill);
}
int nhlr_widen(std::vector<uint8_t>& db, uint32_t dbsize, nhl_db_depth_fn depth, void* user, int* widened)
{
    return db_widen_fields(db, dbsize, depth, user, widened);
}
void nhlr_fix_crcs(std::vector<uint8_t>& db, uint32_t dbsize) { db_fix_crcs(db, dbsize); }
static int db_narrow_field(std::vector<uint8_t>& db, uint32_t dbsize, const char tname[4], const char fname[4], unsigned to, int* blocked);
int nhlr_narrow(std::vector<uint8_t>& db, uint32_t dbsize, const char t[4], const char f[4], unsigned to, int* blocked)
{
    return db_narrow_field(db, dbsize, t, f, to, blocked);
}
/* [#355] Set while 32 teams are on (nhl_t32.cpp): a roster being saved, 30-team rosters' rights back to 5 bits. */
int (*nhl_roster_save32)(std::vector<uint8_t>& db, uint32_t dbsize) = nullptr;
int nhlr_pack(const uint8_t* f, std::vector<uint8_t>& db, uint32_t dbsize, uint8_t** out, size_t* out_n)
{
    db_fix_crcs(db, dbsize);
    return roster_pack(f, db, dbsize, out, out_n);
}
/* Set by nhl_t32_roster.cpp while 32 teams are on: changes a roster's DB as it loads (1 changed, 0 not). */
int (*nhl_roster_convert)(std::vector<uint8_t>& db, uint32_t& dbsize) = nullptr;
/* [#331] Set while stock team names are on: the teams' names back to the game's own (1 changed). */
int (*nhl_roster_names)(std::vector<uint8_t>& db, uint32_t& dbsize) = nullptr;

/* [NHL local patch #332] More leagues (framework for modders). The game keeps a team's league
 * in 4 bits (0 NHL .. 15 EASHL, all 16 used). With [game] more_leagues / NHL_MORE_LEAGUES=1
 * the 4-bit league fields get 5 bits (ids 0..31): the description (nhl_t32.cpp fit_leagues)
 * and the game's database say 5, a roster is widened as it loads and narrowed back to 4 as
 * it saves when no team is in a league past 15 (so it still loads on RPCS3 / a PS3 / with
 * the setting off). The 1-3 bit "league" fields of the Be a GM stats are another index
 * (the leagues a Be a GM career simulates) and stay. */
extern "C" int nhl_more_leagues = 0;
static const char* const kLeagueFields[][2] = {
    { "ttOk", "jjMx" },   /* exhibitionteams.league */
    { "sbGR", "jjMx" },   /* leagueteams.league (Be a GM) */
    { "Urkm", "jjMx" },   /* stockawardstable.league */
    { "RZbd", "yjlp" },   /* leaguestaffdata.scoutassleague */
};
static const unsigned kLeagueStockBits = 4, kLeagueBits = 5;

static unsigned league_depth(const char t[4], const char f[4], unsigned bits, void*)
{
    if (bits != kLeagueStockBits) return bits;
    for (const auto& lf : kLeagueFields) if (memcmp(t, lf[0], 4) == 0 && memcmp(f, lf[1], 4) == 0) return kLeagueBits;
    return bits;
}

static uint32_t row_get(const uint8_t* row, uint32_t off, uint32_t n)
{
    uint32_t v = 0;
    for (uint32_t i = off; i < off + n; i++) v = v << 1 | ((row[i >> 3] >> (7 - (i & 7))) & 1);
    return v;
}
static void row_put(uint8_t* row, uint32_t off, uint32_t n, uint32_t v)
{
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t b = off + i, bit = (v >> (n - 1 - i)) & 1;
        row[b >> 3] = (uint8_t)((row[b >> 3] & ~(0x80 >> (b & 7))) | (bit << (7 - (b & 7))));
    }
}

/* Field `fname` of table `tname` narrowed to `to` bits when every used row's value fits (the
 * fields after it move back, the record's last bits become 0; the record length stays).
 * 1 narrowed, 0 not (no such table/field, already that narrow, or *blocked++ when a value
 * does not fit). */
static int db_narrow_field(std::vector<uint8_t>& db, uint32_t dbsize, const char tname[4], const char fname[4], unsigned to, int* blocked)
{
    Layout L;
    if (!db_layout(db, dbsize, L)) return 0;
    const int t = db_find(db, L, tname);
    if (t < 0) return 0;
    const uint32_t h = L.tabs[t].start, recb = be32(&db[h + 0x08]), rbits = recb * 8;
    const uint32_t cnt = be16(&db[h + 0x16]), nf = db[h + 0x1C];
    uint8_t* fd = &db[h + 0x28];
    uint8_t* rows = fd + nf * 16;
    int k = -1;
    for (uint32_t j = 0; j < nf; j++) if (memcmp(fd + j * 16 + 8, fname, 4) == 0) k = (int)j;
    if (k < 0) return 0;
    const uint32_t off = be32(fd + k * 16 + 4), bits = be32(fd + k * 16 + 12);
    if (bits <= to) return 0;
    for (uint32_t r = 0; r < cnt; r++)
        if (row_get(rows + (size_t)r * recb, off, bits) >> to) { if (blocked) (*blocked)++; return 0; }
    const uint32_t less = bits - to;
    std::vector<uint8_t> old(recb);
    for (uint32_t r = 0; r < cnt; r++) {
        uint8_t* row = rows + (size_t)r * recb;
        memcpy(old.data(), row, recb);
        for (uint32_t i = off; i < rbits; i++) {
            const uint32_t src = i + less;
            const uint32_t bit = src < rbits ? (old[src >> 3] >> (7 - (src & 7))) & 1 : 0;
            row[i >> 3] = (uint8_t)((row[i >> 3] & ~(0x80 >> (i & 7))) | (bit << (7 - (i & 7))));
        }
    }
    for (uint32_t j = 0; j < nf; j++) {
        uint8_t* e = fd + j * 16;
        if ((int)j == k) put_be32(e + 12, to);
        else if (be32(e + 4) > off) put_be32(e + 4, be32(e + 4) - less);
    }
    return 1;
}

/* NHL_LEAGUE_TEST=<team slot>:<league>[,...] (test): those teams of a loading roster put in
 * those leagues (the roster file itself is not changed until the game saves it). */
static int league_test_moves(std::vector<uint8_t>& db, uint32_t dbsize)
{
    const char* e = getenv("NHL_LEAGUE_TEST");
    if (!e || !*e) return 0;
    Layout L;
    if (!db_layout(db, dbsize, L)) return 0;
    const int t = db_find(db, L, "ttOk");
    if (t < 0) return 0;
    const uint32_t h = L.tabs[t].start, recb = be32(&db[h + 0x08]), cnt = be16(&db[h + 0x16]), nf = db[h + 0x1C];
    uint8_t* fd = &db[h + 0x28];
    int k = -1;
    for (uint32_t j = 0; j < nf; j++) if (memcmp(fd + j * 16 + 8, "jjMx", 4) == 0) k = (int)j;
    if (k < 0) return 0;
    const uint32_t off = be32(fd + k * 16 + 4), bits = be32(fd + k * 16 + 12);
    int moved = 0;
    for (const char* p = e; *p; ) {
        char* q = nullptr;
        const unsigned slot = (unsigned)strtoul(p, &q, 10);
        if (!q || *q != ':') break;
        const unsigned lg = (unsigned)strtoul(q + 1, &q, 10);
        if (slot < cnt && (lg >> bits) == 0) {
            uint8_t* row = fd + nf * 16 + (size_t)slot * recb;
            printf("[roster]   test: team %u league %u -> %u\n", slot, row_get(row, off, bits), lg);
            row_put(row, off, bits, lg);
            moved++;
        } else printf("[roster]   test: team %u league %u not possible (%u teams, %u-bit league)\n", slot, lg, cnt, bits);
        p = *q == ',' ? q + 1 : q;
        if (*q != ',') break;
    }
    return moved;
}

/* Bit L set = league L (22..31) has a team in the last roster that loaded. The Play Now league
 * list (hook [NHL-332] in func_002BD848, ppu_recomp_025.cpp) offers those leagues. */
extern "C" uint32_t nhl_league_extra_mask = 0;
static uint32_t league_extra_mask(const std::vector<uint8_t>& db, uint32_t dbsize)
{
    Layout L;
    if (!db_layout(db, dbsize, L)) return 0;
    const int t = db_find(db, L, "ttOk");
    if (t < 0) return 0;
    const uint32_t h = L.tabs[t].start, recb = be32(&db[h + 0x08]), cnt = be16(&db[h + 0x16]), nf = db[h + 0x1C];
    const uint8_t* fd = &db[h + 0x28];
    uint32_t mask = 0;
    for (uint32_t j = 0; j < nf; j++) {
        if (memcmp(fd + j * 16 + 8, "jjMx", 4) != 0) continue;
        for (uint32_t r = 0; r < cnt; r++) {
            const uint32_t lg = row_get(fd + nf * 16 + (size_t)r * recb, be32(fd + j * 16 + 4), be32(fd + j * 16 + 12));
            if (lg >= 22 && lg < 32) mask |= 1u << lg;
        }
    }
    if (mask) {
        printf("[roster] more leagues: new leagues with teams:");
        for (int i = 22; i < 32; i++) if (mask >> i & 1) printf(" %d", i);
        printf("\n");
    }
    return mask;
}

/* Load: the league fields to 5 bits (+ the test moves). 1 = changed. */
int nhl_leagues_load(std::vector<uint8_t>& db, uint32_t dbsize)
{
    std::vector<uint8_t> w = db;
    int widened = 0;
    if (!db_widen_fields(w, dbsize, league_depth, nullptr, &widened)) {
        printf("[roster] more leagues: league fields not widened (%s)\n", nhl_roster_last_error);
        return 0;
    }
    db.swap(w);
    const int moved = league_test_moves(db, dbsize);
    nhl_league_extra_mask = league_extra_mask(db, dbsize);
    if (widened) printf("[roster] more leagues: %d league fields 4 -> 5 bits\n", widened);
    return widened > 0 || moved > 0;
}

/* Save: the league fields back to 4 bits when every team's league fits. 1 = changed. */
int nhl_leagues_save(std::vector<uint8_t>& db, uint32_t dbsize)
{
    int narrowed = 0, blocked = 0;
    for (const auto& lf : kLeagueFields) narrowed += db_narrow_field(db, dbsize, lf[0], lf[1], kLeagueStockBits, &blocked);
    if (blocked) printf("[roster] more leagues: %d league field(s) keep 5 bits (a team in league 16+): this roster now "
                        "needs more leagues on to load\n", blocked);
    else if (narrowed) printf("[roster] more leagues: %d league fields back to 4 bits (loads anywhere)\n", narrowed);
    return narrowed > 0;
}

/* [NHL local patch #333] More teams PROBE (test only, env NHL_MORE_TEAMS=1). The roster's team
 * ids are 8 bits (252 teams, table full). Probe: every 8-bit team-id field of the roster gets 9
 * bits (description: nhl_t32.cpp fit_teams), the team tables room for nhl_team_cap rows (EBOOT
 * room words, nhl_t32.cpp nhl_more_teams_boot), and NHL_TEAM_PROBE=<source slot>[:<slot>] clones
 * a team into slot 256 (default) in league 22 with its roster entries, strategy, jerseys and
 * equipment; slots 252..slot-1 are player-less copies in league 14 (not offered in Play Now).
 * If anything keeps a team id in a byte, slot 256 shows as slot 0. A -1 ("no team") is stored as
 * value + 1 (cPbu.team 0 = none, 252 = slot 251), so a wider field keeps every value as is. */
extern "C" int nhl_more_teams = 0;
/* [NHL-354] nhl_tid.h: a team id's high byte that our writers did not tag (stray padding read as high bits).
 * Logged for the first 24 places, then every 1000th read, so the cause shows in a tester's log. */
extern "C" void nhl_tid_stray(uint64_t at, uint32_t byte)
{
    static uint32_t seen[24]; static unsigned nseen = 0, total = 0;
    total++;
    for (unsigned i = 0; i < nseen; i++) if (seen[i] == (uint32_t)at) { if (total % 1000 == 0) printf("[teams] untagged team-id high byte: %u reads so far\n", total); return; }
    if (nseen < 24) { seen[nseen++] = (uint32_t)at; printf("[teams] untagged team-id high byte 0x%02X at 0x%08X ignored (read as a stock team id)\n", byte, (uint32_t)at); fflush(stdout); }
}
extern "C" unsigned nhl_team_cap = 260, nhl_equip_cap = 6100;
static const char* const kTeamFields[][2] = {
    { "cPbu", "BSXd" }, { "cPbu", "yNbZ" },   /* exhibitionplayerbiotable.team, .juniorteam (-1..254) */
    { "ulGe", "BSXd" },                       /* exhibitionrostertable.team */
    { "vbHh", "BSXd" }, { "nAUy", "BSXd" },   /* stockteam / stockgoalie equipment.team (-1..254) */
    { "wgjx", "gXCm" }, { "cTuP", "gXCm" },   /* stockteamjerseys / customteamjerseys.teamid */
    { "oYeE", "qEfv" }, { "ttOk", "qEfv" },   /* exhibitionteamstrategies / exhibitionteams.index (key) */
    { "ttOk", "LSre" }, { "ttOk", "nVqS" },   /* exhibitionteams.rivalteam, rivalteam2 (-1..254) */
    { "LScw", "BSXd" },                       /* stockretirednumbertable.team */
    { "NDEo", "BSXd" },                       /* customteamequipmenttable.team (-1..254) */
};
static const unsigned kTeamStockBits = 8, kTeamBits = 9, kTeamStockCap = 252, kEquipStockCap = 6000;

static unsigned team_depth(const char t[4], const char f[4], unsigned bits, void*)
{
    if (bits != kTeamStockBits) return bits;
    for (const auto& tf : kTeamFields) if (memcmp(t, tf[0], 4) == 0 && memcmp(f, tf[1], 4) == 0) return kTeamBits;
    return bits;
}

struct TabRef { uint32_t h = 0, recb = 0, cap = 0, cnt = 0, nf = 0, rows = 0; };
static bool tab_ref(const std::vector<uint8_t>& db, uint32_t dbsize, const char name[4], TabRef& T)
{
    Layout L;
    if (!db_layout(db, dbsize, L)) return false;
    const int t = db_find(db, L, name);
    if (t < 0) return false;
    T.h = L.tabs[t].start; T.recb = be32(&db[T.h + 0x08]); T.cap = be16(&db[T.h + 0x14]); T.cnt = be16(&db[T.h + 0x16]);
    T.nf = db[T.h + 0x1C]; T.rows = T.h + 0x28 + T.nf * 16;
    return true;
}
static bool tab_field(const std::vector<uint8_t>& db, const TabRef& T, const char f[4], uint32_t& off, uint32_t& bits)
{
    for (uint32_t j = 0; j < T.nf; j++) {
        const uint8_t* d = &db[T.h + 0x28 + j * 16];
        if (memcmp(d + 8, f, 4) == 0) { off = be32(d + 4); bits = be32(d + 12); return true; }
    }
    return false;
}

/* Rows of `tname` whose `fname` holds `from` appended with `to` there (key field `kname`, when
 * given, moved by (to - from) * kmul). Returns rows added, -1 when they do not fit. */
/* [NHL-333] Default lines for a pack team whose source rows have none: the 2022 roster gives
 * European clubs no lineup (no g1 -> the goalie is pulled, one player shown on every line,
 * tmplay43). pos per row: 0 C, 1 LW, 2 RW, 3 D, 4 G, -1 unknown. ulGe line fields by shortname. */
static void pack_lines(std::vector<uint8_t>& db, const TabRef& T, uint32_t first, const std::vector<int>& pos)
{
    static const char* const LF[4][3] = { {"aAvX","ctKP","pfiv"}, {"PGhZ","PufE","Adsx"}, {"IkTY","CLEN","TbGw"}, {"pOUV","lxRC","mxhB"} };   /* lN lw c rw */
    static const char* const LD[3][2] = { {"opNr","bSAb"}, {"BvDt","OQOd"}, {"Sxps","Jmcc"} };                                              /* lN ld rd */
    static const char* const PP[2][5] = { {"iXft","OsHB","tIqR","sKFN","jxQx"}, {"Plxr","BnOW","MykP","NYLL","Onyv"} };                     /* ppN lw c rw ld rd */
    static const char* const PP4[2][4] = { {"FMkb","pPkW","XBWz","EGLX"}, {"Auad","yoNB","ajIB","BcVZ"} };                                  /* pp4_N lw c ld rd */
    static const char* const PK3[2][3] = { {"bNDE","rrTM","kQGw"}, {"oOKP","GtFK","VSQu"} };                                                /* pk3_N c ld rd */
    static const char* const PK4[2][4] = { {"BWVK","aRgN","bjni","AAai"}, {"EMLM","tmxm","WZZk","FGkk"} };                                  /* pk4_N lw c ld rd */
    static const char* const OT[3][4] = { {"RNeu","knGr","zAcO","QHRq"}, {"gvQw","zQng","iiSQ","hdfs"}, {"XxCx","Khwp","FIER","Wbtt"} };    /* ot_N lw c ld rd */
    static const char* const SO[5] = { "XUMR","pxVU","vBOv","AkyJ","uAxS" };                                                               /* s1..s5 */
    static const char* const XA[2] = { "sNcy","uklz" };                                                                                     /* x1 x2 */
    static const char* const GL[2] = { "WPGf","Imzy" };                                                                                     /* g1 g2 */
    const uint32_t cnt = (uint32_t)pos.size();
    auto row = [&](uint32_t i) { return &db[T.rows + (size_t)(first + i) * T.recb]; };
    uint32_t o = 0, b = 0;
    if (!tab_field(db, T, GL[0], o, b)) return;
    for (uint32_t i = 0; i < cnt; i++) if (row_get(row(i), o, b)) return;   /* the source has a lineup: keep it */
    auto clr = [&](const char* f) { uint32_t fo = 0, fb = 0; if (tab_field(db, T, f, fo, fb)) for (uint32_t i = 0; i < cnt; i++) row_put(row(i), fo, fb, 0); };
    for (auto& a : LF) for (auto f : a) clr(f);
    for (auto& a : LD) for (auto f : a) clr(f);
    for (auto& a : PP) for (auto f : a) clr(f);
    for (auto& a : PP4) for (auto f : a) clr(f);
    for (auto& a : PK3) for (auto f : a) clr(f);
    for (auto& a : PK4) for (auto f : a) clr(f);
    for (auto& a : OT) for (auto f : a) clr(f);
    for (auto f : SO) clr(f);
    for (auto f : XA) clr(f);
    for (auto f : GL) clr(f);
    std::vector<uint8_t> used(cnt, 0);
    auto pick = [&](std::initializer_list<int> pref, bool goalie) -> int {
        for (int pass = 0; pass < 2; pass++) {   /* pass 1 reuses a player when the roster is short */
            for (int p : pref) for (uint32_t i = 0; i < cnt; i++) if ((pass || !used[i]) && pos[i] == p) { used[i] = 1; return (int)i; }
            if (!goalie) for (uint32_t i = 0; i < cnt; i++) if ((pass || !used[i]) && pos[i] != 4) { used[i] = 1; return (int)i; }
        }
        return -1;
    };
    auto set = [&](int i, const char* f) { uint32_t fo = 0, fb = 0; if (i >= 0 && tab_field(db, T, f, fo, fb)) row_put(row((uint32_t)i), fo, fb, 1); };
    int F[4][3], D[3][2], G[2];
    for (int l = 0; l < 3; l++) { D[l][0] = pick({3}, false); D[l][1] = pick({3}, false); }
    for (int l = 0; l < 4; l++) { F[l][1] = pick({0, 1, 2}, false); F[l][0] = pick({1, 2, 0}, false); F[l][2] = pick({2, 1, 0}, false); }
    G[0] = pick({4}, true); G[1] = pick({4}, true);
    for (int l = 0; l < 4; l++) for (int k = 0; k < 3; k++) set(F[l][k], LF[l][k]);
    for (int l = 0; l < 3; l++) for (int k = 0; k < 2; k++) set(D[l][k], LD[l][k]);
    for (int n = 0; n < 2; n++) {
        set(F[n][0], PP[n][0]); set(F[n][1], PP[n][1]); set(F[n][2], PP[n][2]); set(D[n][0], PP[n][3]); set(D[n][1], PP[n][4]);
        set(F[n][0], PP4[n][0]); set(F[n][1], PP4[n][1]); set(D[n][0], PP4[n][2]); set(D[n][1], PP4[n][3]);
        set(F[n + 1][1], PK3[n][0]); set(D[n][0], PK3[n][1]); set(D[n][1], PK3[n][2]);
        set(F[n + 2][0], PK4[n][0]); set(F[n + 2][1], PK4[n][1]); set(D[n][0], PK4[n][2]); set(D[n][1], PK4[n][3]);
        set(G[n], GL[n]);
    }
    for (int n = 0; n < 3; n++) { set(F[n][0], OT[n][0]); set(F[n][1], OT[n][1]); set(D[n][0], OT[n][2]); set(D[n][1], OT[n][3]); }
    set(F[0][1], SO[0]); set(F[0][0], SO[1]); set(F[0][2], SO[2]); set(F[1][1], SO[3]); set(F[1][0], SO[4]);
    set(F[0][2], XA[0]); set(F[0][1], XA[1]);
}

static int clone_rows(std::vector<uint8_t>& db, uint32_t dbsize, const char tname[4], const char fname[4],
                      uint32_t from, uint32_t to, const char* kname = nullptr, uint32_t kmul = 0,
                      const char* only = nullptr, uint32_t only_val = 0,   /* [NHL-333] only rows whose `only` field holds only_val */
                      bool fit_roster = false)   /* [NHL-333] ulGe: keep a lineup the team record can hold */
{
    TabRef T;
    uint32_t off = 0, bits = 0, koff = 0, kbits = 0, ooff = 0, obits = 0;
    if (!tab_ref(db, dbsize, tname, T) || !tab_field(db, T, fname, off, bits)) return -1;
    if (kname && !tab_field(db, T, kname, koff, kbits)) return -1;
    if (only && !tab_field(db, T, only, ooff, obits)) return -1;
    std::vector<uint32_t> src;
    std::unordered_map<uint32_t, int> rpos;   /* [NHL-333] fit_roster: row -> position */
    std::set<uint32_t> spare_rows;   /* [#375] fit_roster: reserves, not dressed */
    for (uint32_t r = 0; r < T.cnt; r++) {
        const uint8_t* row = &db[T.rows + (size_t)r * T.recb];
        if (row_get(row, off, bits) == from && (!only || row_get(row, ooff, obits) == only_val)) src.push_back(r);
    }
    /* [NHL-333] The game's team record (func_00217928) gives each roster row a slot: dressed
     * (rosterstatus 1) skaters / goalies first, reserves after; it holds 60 slots and a bigger
     * cloned roster (Mannheim 33, Wilkes-Barre 30) ran past the 0x9678-byte record (heap + stack
     * overrun -> the matchup crash, tmplay18-38). The 2022 roster leaves rosterstatus 0 for
     * European clubs: all reserves -> generic filler players (tmplay41-42). Keep 18 skaters
     * (dressed first, 4th line last) + 2 goalies (g1/g2 or bio position 4), all set dressed
     * below; pack_lines() adds default lines when the source has none (tmplay43-44). */
    if (fit_roster) {
        /* position: ulGe.playerindex -> exhibitionplayers (caBZ) index -> playerid -> bio (cPbu) game_id -> position (4 = goalie) */
        std::unordered_map<uint32_t, uint32_t> pid, pos;
        { TabRef P, B; uint32_t io = 0, ib = 0, po = 0, pb = 0, go = 0, gb = 0, ao = 0, ab = 0;
          if (tab_ref(db, dbsize, "caBZ", P) && tab_field(db, P, "qEfv", io, ib) && tab_field(db, P, "qFky", po, pb))
              for (uint32_t r = 0; r < P.cnt; r++) { const uint8_t* row = &db[P.rows + (size_t)r * P.recb]; pid[row_get(row, io, ib)] = row_get(row, po, pb); }
          if (tab_ref(db, dbsize, "cPbu", B) && tab_field(db, B, "zIBw", go, gb) && tab_field(db, B, "aljv", ao, ab))
              for (uint32_t r = 0; r < B.cnt; r++) { const uint8_t* row = &db[B.rows + (size_t)r * B.recb]; pos[row_get(row, go, gb)] = row_get(row, ao, ab); } }
        uint32_t so = 0, sb = 0, g1o = 0, g1b = 0, g2o = 0, g2b = 0, xo = 0, xb = 0;
        const bool hs = tab_field(db, T, "jZSh", so, sb), hg = tab_field(db, T, "WPGf", g1o, g1b) && tab_field(db, T, "Imzy", g2o, g2b);
        const bool hx = tab_field(db, T, "TWSX", xo, xb);
        rpos.clear();
        uint32_t l4[3][2] = {};
        const bool has_l4 = tab_field(db, T, "pOUV", l4[0][0], l4[0][1]) && tab_field(db, T, "lxRC", l4[1][0], l4[1][1]) &&
                            tab_field(db, T, "mxhB", l4[2][0], l4[2][1]);
        struct Pick { uint32_t r, rank; };
        std::vector<Pick> sk, gk;
        for (uint32_t r : src) {
            const uint8_t* row = &db[T.rows + (size_t)r * T.recb];
            bool goalie = hg && (row_get(row, g1o, g1b) || row_get(row, g2o, g2b));
            int p = -1;
            if (hx) { auto a = pid.find(row_get(row, xo, xb)); if (a != pid.end()) { auto b = pos.find(a->second); if (b != pos.end()) p = (int)b->second; } }
            goalie = goalie || p == 4;
            rpos[r] = goalie ? 4 : p;
            bool fourth = false;
            if (has_l4) for (auto& fl : l4) fourth |= row_get(row, fl[0], fl[1]) != 0;
            const uint32_t rank = (hs && row_get(row, so, sb) ? 0u : 2u) + (fourth ? 1u : 0u);   /* dressed first, 4th line last */
            (goalie ? gk : sk).push_back({ r, rank });
        }
        auto by_rank = [](const Pick& a, const Pick& b) { return a.rank < b.rank; };
        std::stable_sort(sk.begin(), sk.end(), by_rank); std::stable_sort(gk.begin(), gk.end(), by_rank);
        /* 18 skaters + 2 goalies are dressed (rosterstatus 1 below). [#375] Up to 5 more skaters and a third goalie stay as reserves,
         * like an NHL club has: without them injuries left holes in the lines (a Season then hung at a faceoff with nobody on the ice) */
        const bool room = T.cnt + src.size() + 150 < T.cap;
        if (sk.size() > (room ? 23u : 18u)) sk.resize(room ? 23 : 18);
        if (gk.size() > (room ? 3u : 2u)) gk.resize(room ? 3 : 2);
        for (size_t i = 18; i < sk.size(); i++) spare_rows.insert(sk[i].r);
        for (size_t i = 2; i < gk.size(); i++) spare_rows.insert(gk[i].r);
        std::vector<uint32_t> keep;
        for (auto& p : sk) keep.push_back(p.r);
        for (auto& p : gk) keep.push_back(p.r);
        std::sort(keep.begin(), keep.end());
        if (!keep.empty()) src.swap(keep);
    }
    uint32_t dress_o = 0, dress_b = 0;
    const bool dress_ok = fit_roster && tab_field(db, T, "jZSh", dress_o, dress_b);
    if (T.cnt + src.size() > T.cap) { printf("[roster] team probe: %.4s has room for %u rows, needs %zu\n", tname, T.cap, T.cnt + src.size()); return -1; }
    uint32_t n = T.cnt;
    for (uint32_t r : src) {
        uint8_t* dst = &db[T.rows + (size_t)n * T.recb];
        memcpy(dst, &db[T.rows + (size_t)r * T.recb], T.recb);
        row_put(dst, off, bits, to);
        if (fit_roster && dress_ok) row_put(dst, dress_o, dress_b, spare_rows.count(r) ? 0u : 1u);   /* [NHL-333] the kept lineup plays: rosterstatus 1 (unset for European clubs in the 2022 roster -> all reserves -> filler players, tmplay42) */
        if (kname) {
            const uint32_t k = row_get(dst, koff, kbits) + (to - from) * kmul;
            if (k >> kbits) { printf("[roster] team probe: %.4s key %u does not fit %u bits\n", tname, k, kbits); return -1; }
            row_put(dst, koff, kbits, k);
        }
        n++;
    }
    if (fit_roster && !src.empty()) {   /* [NHL-333] default lines when the source has none */
        std::vector<int> pv;
        for (uint32_t r : src) { auto it = rpos.find(r); pv.push_back(it == rpos.end() ? -1 : it->second); }
        pack_lines(db, T, n - (uint32_t)src.size(), pv);
    }
    put_be16(&db[T.h + 0x16], (uint16_t)n);
    return (int)src.size();
}

static int team_probe(std::vector<uint8_t>& db, uint32_t dbsize)
{
    const char* e = getenv("NHL_TEAM_PROBE");
    if (!e || !*e) return 0;
    char* q = nullptr;
    const uint32_t src = (uint32_t)strtoul(e, &q, 10);
    const uint32_t slot = q && *q == ':' ? (uint32_t)strtoul(q + 1, &q, 10) : 256;
    const uint32_t league = q && *q == ':' ? (uint32_t)strtoul(q + 1, nullptr, 10) : 22;   /* #333 src:slot:league */
    TabRef T, S;
    uint32_t ioff = 0, ibits = 0, loff = 0, lbits = 0, soff = 0, sbits = 0;
    if (!tab_ref(db, dbsize, "ttOk", T) || !tab_field(db, T, "qEfv", ioff, ibits) || !tab_field(db, T, "jjMx", loff, lbits) ||
        !tab_ref(db, dbsize, "oYeE", S) || !tab_field(db, S, "qEfv", soff, sbits)) { printf("[roster] team probe: team tables not found\n"); return 0; }
    if (src >= T.cnt || slot < T.cnt || slot >= T.cap || slot >= S.cap || (slot >> ibits) || lbits < 5) {
        printf("[roster] team probe: %u -> %u not possible (%u teams, room %u, %u-bit ids, %u-bit leagues)\n", src, slot, T.cnt, T.cap, ibits, lbits);
        return 0;
    }
    for (uint32_t r = T.cnt; r <= slot; r++) {   /* team rows (index = slot) and strategies */
        uint8_t* d = &db[T.rows + (size_t)r * T.recb];
        memcpy(d, &db[T.rows + (size_t)src * T.recb], T.recb);
        row_put(d, ioff, ibits, r);
        row_put(d, loff, lbits, r == slot ? league : 14);
        uint8_t* s = &db[S.rows + (size_t)r * S.recb];
        memcpy(s, &db[S.rows + (size_t)src * S.recb], S.recb);
        row_put(s, soff, sbits, r);
    }
    put_be16(&db[T.h + 0x16], (uint16_t)(slot + 1));
    put_be16(&db[S.h + 0x16], (uint16_t)(slot + 1));
    const int ro = clone_rows(db, dbsize, "ulGe", "BSXd", src, slot, "XWot", 40);   /* roster entries: key = team x 40 + n */
    const int je = clone_rows(db, dbsize, "wgjx", "gXCm", src, slot);
    const int eq = clone_rows(db, dbsize, "vbHh", "BSXd", src + 1, slot + 1);       /* stored as team + 1 */
    const int rn = clone_rows(db, dbsize, "LScw", "BSXd", src, slot);
    printf("[roster] team probe: team %u cloned to slot %u (league %u; %u..%u fillers in league 14): %d roster entries, "
           "%d jerseys, %d equipment rows, %d retired numbers\n", src, slot, league, T.cnt, slot - 1, ro, je, eq, rn);
    return 1;
}

/* [NHL local patch #333] Team packs (for mods): every <game>/USRDIR/teampacks/*.ini (a mod's
 * USRDIR/teampacks folder, placed by the launcher's mod compose) adds teams to the roster as it
 * loads. A pack:
 *   [league]  id = 22..31, name = shown name
 *   [team]    slot = roster slot (252 and up), source = slot whose players / jerseys / arena /
 *             strategy / equipment are copied, league = id, city, name (full name), abbr (the art
 *             abbreviation: also the key of the name lookups), short (3 letters, default abbr),
 *             art = art id (logos fe/ion/artassets/teamlogos*\/<x><art>.big; default the source's)
 * A team whose slot the roster already holds with the same abbr is kept (a saved roster). A pack
 * turns more leagues and more teams on (nhl_teampacks_boot); the game asks the text database for
 * NHLTeamName_<abbr> / NHLTeamName_Abbr3_<abbr>, which nhl_loc_team_text answers from the packs. */
/* [NHL-336] `source` is optional: a team without one takes its pack's [league] source, else
 * kPackDefaultSource (Hartford Wolf Pack: a club with a lineup and a three-digit art id, so its in-game
 * art can be renamed to a pack art id). */
static const uint32_t kPackNoSource = 0xFFFFFFFFu, kPackDefaultSource = 39;
/* [NHL-336] plain = the team's in-game art as plain placeholders of colour 0xRRGGBB (pack_plain_art):
 * on for a team without its own source, or with `color =`; 0xFFFFFFFF = borrow the source's art. */
static const uint32_t kPackPlainDefault = 0xE0E0E0;
struct PackTeam { uint32_t slot = 0, src = kPackNoSource, league = 22, art = 0xFFFFFFFFu, plain = 0xFFFFFFFFu; std::string city, name, abbr, shrt, nick, line1, line2, file, conf, div;
                  int g_lg = -1, g_conf = -1, g_div = -1; /* [NHL-335] group ids (pack_groups_build) */
                  uint32_t c1 = 0xFFFFFFFFu, c2 = 0xFFFFFFFFu; /* [NHL-339] team colours (ttOk), else the source's */
                  /* [NHL-375] nhl_pack_more.inc: abbreviation as written (csv, pictures), pack folder, its [league] block, pictures, other keys */
                  std::string uabbr, sub, league_txt, src_txt; std::filesystem::path dir, logo, center_ice, center_line, full_ice;
                  int lref = -1, cline = -1; bool src_set = false; std::vector<std::pair<std::string, std::string>> ex; };
static std::vector<PackTeam> g_pack_teams;
/* [NHL-337] Glove / helmet colours, any team (NHL too), one block per setup in any teampacks/*.ini:
 *   [BOS Home Reebok Helmet]          abbr, setup, era, item (helmet / gloves)
 *   main = 27, 27, 27                 zones by name, R, G, B (0-255) or hex RRGGBB; a zone left out keeps its colour
 * setup = "universal" (equipment variant 0: what every jersey without its own row wears), a jersey
 * name of that team (home, away, alt, 2006-07 home / away / 2nd home, vintage), "variant N" (jersey
 * variant N), or left out (every setup); era = reebok / 90s / "era N", or left out (both).
 * Jersey variant N wears equipment variant N + 1 (user, 11-28: "varient 0 is the universal ...
 * varient 1 in the db is attached to jersey_1_0_0"); era 0 (Reebok) = jersey style 1, era 1 (90s) =
 * style 0. Every brand row of that setup gets the colours. `variant` below = the EQUIPMENT variant. */
/* [NHL-384] Your own jersey pictures, and new jerseys. A jersey block ([1_12_2 Jersey], [OFX Home Jersey]) takes pictures;
 * [BOS New Jersey], [BOS New Jersey 2] ... add a jersey to a team (nhl_pack_more.inc, "jerseys"). */
enum { JP_JERSEY, JP_NUMBERS, JP_PANTS, JP_SOCKS, JP_PREVIEW, JP_NORMAL, JP_SHINE, JP_N };
static const char* const kJerPicKeys[JP_N] = { "jersey", "numbers", "pants", "socks", "preview", "jersey_normal", "jersey_shine" };
struct JerseyPics { std::filesystem::path p[JP_N]; bool keep = false; /* the old crest's and stripes' stitching stays */
                    bool any() const { for (const auto& x : p) if (!x.empty()) return true; return false; } };
struct PackEquip { std::string abbr, file, head, name; uint32_t eq = 0; int era = -1, variant = -1, loc = -1; uint32_t zone[9];
                   int tex = -1; uint32_t tex_art = 0, tex_var = 0; /* [NHL-374] [<style>_<art>_<variant>] block: the jersey's texture id */
                   /* [NHL-384] pictures; a new jersey: its number, the one it copies, home / away / alternate, light / dark */
                   JerseyPics pics; int nwno = 0, ntype = -1, light = -1; std::string copy; };
static const uint32_t kItemJersey = 1;   /* [NHL-338] eq of a jersey name block ([BOS Home Reebok Jersey] name = ...) */
static const char* const kLocNames[7] = { "home", "away", "alt", "2006-07 home", "2006-07 away", "2006-07 2nd home", "vintage" };
static const char* const kHelmetZones[3] = { "main", "strap", "logo" };
static const char* const kGloveZones[9] = { "main", "middle", "middle piping", "thumb piping", "lower cuff", "wrist main", "wrist logo", "thumb", "extra piping" };
/* "[bos home reebok helmet]" (lower case) -> the block, false if it is not an equipment header */
static bool equip_header(const std::string& sec, PackEquip& e, std::string& err)
{
    std::vector<std::string> w;
    for (size_t p = 0; p < sec.size(); ) {
        while (p < sec.size() && sec[p] == ' ') p++;
        size_t q = sec.find(' ', p); if (q == std::string::npos) q = sec.size();
        if (q > p) w.push_back(sec.substr(p, q - p));
        p = q;
    }
    /* [NHL-374] The jersey's texture id instead of team / setup / era (user request 12-09: "[FLA Variant 2 Reebok
     * Jersey] is a lot more to type than 1_12_2"): [1_12_2] or [1_12_2 Jersey] = that jersey's name block,
     * [1_12_2 Helmet] / [1_12_2 Gloves] = the equipment it wears. jersey_1_12_2 works too. style 1 = Reebok
     * (era 0), style 0 = 90s (era 1); jersey variant N wears equipment variant N + 1. */
    if (!w.empty() && w.size() <= 2) {
        std::string id = w[0];
        if (id.compare(0, 7, "jersey_") == 0) id = id.substr(7);
        unsigned s = 0, a = 0, v = 0; int n = 0;
        if (!id.empty() && id[0] >= '0' && id[0] <= '9' && sscanf(id.c_str(), "%u_%u_%u%n", &s, &a, &v, &n) == 3 && n == (int)id.size()) {
            const std::string item = w.size() == 2 ? w[1] : "jersey";
            if (item == "helmet" || item == "helmets") e.eq = 8;
            else if (item == "gloves" || item == "glove") e.eq = 5;
            else if (item == "jersey" || item == "jerseys") e.eq = kItemJersey;
            else { err = "'" + item + "' after a jersey id is not Jersey, Helmet or Gloves"; return true; }
            e.tex = (int)s; e.tex_art = a; e.tex_var = v;
            e.era = s == 1 ? 0 : s == 0 ? 1 : (int)s;
            e.variant = (int)v + 1;
            for (int z = 0; z < 9; z++) e.zone[z] = 0xFFFFFFFFu;
            return true;
        }
    }
    /* [NHL-384] [BOS New Jersey], [BOS New Jersey 2], [BOS New Jersey 2 Helmet]: a jersey the pack adds; its texture id is
     * picked when the roster loads (pack_new_jerseys) */
    if (w.size() >= 3 && w.size() <= 5 && w[1] == "new" && w[2] == "jersey") {
        size_t i = 3;
        e.nwno = 1;
        if (i < w.size() && w[i].find_first_not_of("0123456789") == std::string::npos) e.nwno = atoi(w[i++].c_str());
        const std::string item = i < w.size() ? w[i++] : "jersey";
        e.eq = item == "helmet" || item == "helmets" ? 8 : item == "gloves" || item == "glove" ? 5 : kItemJersey;
        if (i < w.size() || e.nwno < 1 || (e.eq == kItemJersey && item != "jersey")) { err = "a new jersey is [BOS New Jersey], [BOS New Jersey 2], [BOS New Jersey 2 Helmet] or [BOS New Jersey 2 Gloves]"; return true; }
        e.abbr = w[0];
        for (int z = 0; z < 9; z++) e.zone[z] = 0xFFFFFFFFu;
        return true;
    }
    if (w.size() < 2) return false;
    const std::string item = w.back();
    if (item == "helmet" || item == "helmets") e.eq = 8;
    else if (item == "gloves" || item == "glove") e.eq = 5;
    else if (item == "jersey" || item == "jerseys") e.eq = kItemJersey;
    else return false;
    e.abbr = w[0];
    w.erase(w.begin()); w.pop_back();
    if (!w.empty() && w.back() == "reebok") { e.era = 0; w.pop_back(); }
    else if (!w.empty() && (w.back() == "90s" || w.back() == "90's" || w.back() == "ccm")) { e.era = 1; w.pop_back(); }
    else if (w.size() >= 2 && w[w.size() - 2] == "era") { e.era = atoi(w.back().c_str()); w.pop_back(); w.pop_back(); }
    std::string setup;
    for (const auto& x : w) setup += (setup.empty() ? "" : " ") + x;
    if (setup.compare(0, 8, "variant ") == 0) e.variant = atoi(setup.c_str() + 8) + 1;   /* jersey variant N -> equipment N + 1 */
    else if (setup == "universal") e.variant = 0;
    else if (!setup.empty()) {
        for (int i = 0; i < 7; i++) if (setup == kLocNames[i]) e.loc = i;
        if (e.loc < 0) { err = "'" + setup + "' is not a setup (universal, home, away, alt, 2006-07 home / away / 2nd home, vintage, variant N)"; return true; }
    }
    if (e.eq == kItemJersey && (setup.empty() || setup == "universal"))
        { err = "a jersey name needs the jersey (home, away, alt, 2006-07 home / away / 2nd home, vintage or variant N)"; return true; }
    for (int z = 0; z < 9; z++) e.zone[z] = 0xFFFFFFFFu;
    return true;
}
static std::vector<PackEquip> g_pack_equip;
/* [NHL-338] Jersey names. The jersey select screen asks func_0012F940 (jersey object, out, size) for a
 * jersey's name: it formats the jersey's location key (HOME, AWAY, ALTERNATEJERSEY, OLD_HOME, OLD_AWAY,
 * OLD_2NDHOME, VINTAGE_<style>_<art>_<variant>; location 7 = no name) and looks it up in the text
 * database. Object +0x08 art, +0x10 style, +0x14 variant (its id jersey_<style>_<art>_<variant>, from
 * func_0012F888), +0x1C location. The blocks resolve to (style, art, variant) on every roster load. */
static std::vector<PackEquip> g_pack_jerseys;
static std::map<uint64_t, std::string> g_jersey_text;
static uint64_t jersey_key(uint32_t style, uint32_t art, uint32_t variant) { return (uint64_t)style << 40 | (uint64_t)(art & 0xFFFFF) << 20 | (variant & 0xFFFFF); }
/* [NHL-333] A pack's own players (teampacks/*.csv: team,no,first,last,pos,shoots,age,country,role,ovr).
 * pos 0 C, 1 LW, 2 RW, 3 D, 4 G, 5 F (any forward); hand 0 L, 1 R; country = the bio code or -1;
 * [NHL-336] ovr = the overall the game shows (40..99), -1 = the template's. */
struct PackPlayer { std::string team, first, last; int no = 0, pos = 5, hand = 0, age = 25, country = -1, role = 0, ovr = -1;
                    /* [NHL-375] its file, the pack folder's name, the other columns; like = the player it copies (id) */
                    std::string file, sub; std::vector<std::pair<std::string, std::string>> ex; bool no_pos = false, no_hand = false; int64_t like = -1; bool age_set = false; };
static std::vector<PackPlayer> g_pack_players;
static std::string g_pack_league_names[32];
static int g_pack_league_ads[32] = {};   /* [NHL-372] stock league whose ice ads a pack league shows (nhl_hle.cpp) */
extern "C" void ps3_fs_translate(const char* guest, char* out, size_t cap);
extern "C" uint8_t* vm_base;

static std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') a++;
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

/* "R, G, B" (0..255 each) or hex RRGGBB -> 0xRRGGBB */
static bool parse_rgb(const std::string& v, uint32_t& out)
{
    if (v.size() == 6 && v.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos) { out = (uint32_t)strtoul(v.c_str(), nullptr, 16); return true; }
    int rgb[3], got = 0;
    for (size_t p = 0; p <= v.size() && got < 4; ) {
        size_t q = v.find(',', p); if (q == std::string::npos) q = v.size();
        const std::string x = trim(v.substr(p, q - p));
        if (x.empty() || x.size() > 3 || x.find_first_not_of("0123456789") != std::string::npos || atoi(x.c_str()) > 255) return false;
        if (got < 3) rgb[got] = atoi(x.c_str());
        got++; p = q + 1;
    }
    if (got != 3) return false;
    out = (uint32_t)rgb[0] << 16 | (uint32_t)rgb[1] << 8 | (uint32_t)rgb[2];
    return true;
}

/* [NHL-339] An existing team's identity: [BOS Team] (BOS = the team's key, its art abbreviation) with
 * city, name, abbr (the abbreviation shown), line1 / line2 (menu lines), conference, division, color1,
 * color2. Text fields: empty = the game's own. Pack teams take color1 / color2 in [team]. */
struct TeamEdit { std::string key, file, head, city, name, abbr, line1, line2; int conf = -1, div = -1; uint32_t c1 = 0xFFFFFFFFu, c2 = 0xFFFFFFFFu;
                  /* [NHL-377] pictures and the keys a pack team takes; art = the team's art id in the roster */
                  std::filesystem::path logo, center_ice, center_line, full_ice; int cline = -1; uint32_t art = 0xFFFFFFFFu; std::vector<std::pair<std::string, std::string>> ex; };
static std::vector<TeamEdit> g_team_edits;
/* [NHL-377] A block's key: BOS = the first team with that short name, CHI@52 = the one in roster row 52 (the Wolves share theirs with the Blackhawks) */
static bool edit_is(const std::string& key, uint32_t row, const std::string& abbr)
{
    const size_t at = key.find('@');
    return at == std::string::npos ? _stricmp(key.c_str(), abbr.c_str()) == 0 : (uint32_t)atoi(key.c_str() + at + 1) == row;
}
static bool team_edit_header(const std::string& sec, TeamEdit& e)
{
    const size_t sp = sec.find(' ');
    if (sp == std::string::npos || sp == 0 || trim(sec.substr(sp)) != "team") return false;
    e = TeamEdit();
    e.key = sec.substr(0, sp);
    for (auto& c : e.key) c = (char)toupper((unsigned char)c);
    return true;
}
static int conf_id(std::string v)
{
    for (auto& c : v) c = (char)tolower((unsigned char)c);
    if (!v.empty() && v.find_first_not_of("0123456789") == std::string::npos) return atoi(v.c_str());
    if (v.compare(0, 4, "east") == 0) return 2;
    if (v.compare(0, 4, "west") == 0) return 1;
    return -1;
}
static int div_id(std::string v)
{
    for (auto& c : v) c = (char)tolower((unsigned char)c);
    if (!v.empty() && v.find_first_not_of("0123456789") == std::string::npos) return atoi(v.c_str());
    if (v.compare(0, 8, "atlantic") == 0) return 5;
    if (v.compare(0, 5, "metro") == 0) return 6;
    if (v.compare(0, 7, "central") == 0) return 4;
    if (v.compare(0, 7, "pacific") == 0) return 3;
    return -1;
}

#define NHL_PACK_PART 1
#include "nhl_pack_more.inc"   /* [NHL-375] */

static void pack_read(const std::string& path, const std::string& fname)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return;
    std::string sec, line;
    PackTeam t; bool in_team = false; uint32_t pack_src = kPackNoSource;
    PackLeague lg; bool in_lg = false; int cur_lg = -1; std::string pack_src_txt;   /* [NHL-375] */
    const size_t slash = fname.find('/');
    const std::string sub = slash != std::string::npos ? fname.substr(0, slash) : std::filesystem::path(fname).stem().string();
    const FsPath asset_dir = g_packs_dir / sub;
    PackEquip eqb; bool in_eq = false; std::string eq_err;   /* [NHL-337] the equipment block being read */
    TeamEdit te; bool in_te = false;   /* [NHL-339] an existing team's block */
    const size_t first_team = g_pack_teams.size();
    auto flush = [&]() {
        if (in_eq) {
            bool any = false;
            for (int z = 0; z < 9; z++) any |= eqb.zone[z] != 0xFFFFFFFFu;
            if (!eq_err.empty()) printf("[teams] pack %s: [%s]: %s -- skipped\n", fname.c_str(), eqb.head.c_str(), eq_err.c_str());
            else if (eqb.eq == kItemJersey) { if (!eqb.name.empty() || eqb.nwno || eqb.pics.any()) { eqb.file = fname; g_pack_jerseys.push_back(eqb); } }   /* [NHL-338] */
            else if (any) { eqb.file = fname; g_pack_equip.push_back(eqb); }
        }
        in_eq = false; eq_err.clear();
        if (in_te) {
            if (te.logo.empty()) te.logo = pic_find(asset_dir / "logos", te.key);   /* [NHL-377] */
            if (te.center_ice.empty()) te.center_ice = pic_find(asset_dir / "center_ice", te.key);
            if (te.center_line.empty()) te.center_line = pic_find(asset_dir / "center_line", te.key);
            if (te.full_ice.empty()) te.full_ice = pic_find(asset_dir / "full_ice", te.key);
        }
        if (in_te) { te.file = fname; g_team_edits.push_back(te); }   /* [NHL-339] */
        in_te = false;
        if (in_lg && lg.stock) stock_league_add(lg);   /* [NHL-377] */
        else if (in_lg) { cur_lg = (int)g_leagues.size(); g_leagues.push_back(lg); }   /* [NHL-375] */
        in_lg = false;
        if (in_team) {   /* slot, abbreviation, art id: packs_resolve */
            t.file = fname; t.sub = sub; t.dir = asset_dir; t.lref = cur_lg;
            if (!t.name.empty()) g_pack_teams.push_back(t);
            else printf("[teams] pack %s: a team without a name%s%s skipped\n", fname.c_str(), t.uabbr.empty() ? "" : ": ", t.uabbr.c_str());
        }
        in_team = false; t = PackTeam();
    };
    char buf[512];
    while (fgets(buf, sizeof buf, f)) {
        line = buf;
        if (line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        size_t sc = line.find_first_of(";#");
        if (sc != std::string::npos && line[sc] == '#' && sc > 0) {   /* [NHL-375] key = #1F4E9A is a colour, not a comment */
            const size_t e = line.find_last_not_of(" \t", sc - 1), h = line.find_first_not_of("0123456789abcdefABCDEF", sc + 1);
            if (e != std::string::npos && line[e] == '=' && (h == std::string::npos ? line.size() : h) == sc + 7) { line.erase(sc, 1); sc = line.find_first_of(";#"); }
        }
        if (sc != std::string::npos) line.resize(sc);
        line = trim(line);
        if (line.empty()) continue;
        if (line[0] == '[') {
            flush();
            sec = trim(line.substr(1, line.find(']') - 1));
            for (auto& c : sec) c = (char)tolower((unsigned char)c);
            in_team = sec == "team";
            const int stock_lg = stock_league_header(sec);   /* [NHL-377] */
            in_lg = sec == "league" || stock_lg >= 0;
            if (in_lg) { lg = PackLeague(); if (stock_lg >= 0) { lg.stock = true; lg.id = stock_lg; } lg.file = fname; lg.sub = sub; lg.dir = asset_dir; }
            if (in_team || in_lg) continue;
            eqb = PackEquip();
            if (!in_team && team_edit_header(sec, te)) { in_te = true; te.head = sec; }   /* [NHL-339] */
            else if (!in_team && equip_header(sec, eqb, eq_err)) { in_eq = true; eqb.head = sec; }
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
        for (auto& c : k) c = (char)tolower((unsigned char)c);
        const uint32_t n = (uint32_t)strtoul(v.c_str(), nullptr, 10);
        if (in_te) {   /* [NHL-339] */
            const auto bad = [&](const char* what) { printf("[teams] pack %s: [%s]: %s = '%s' is not %s\n", fname.c_str(), te.head.c_str(), k.c_str(), v.c_str(), what); };
            if (k == "city") te.city = v.substr(0, 39);
            else if (k == "name") te.name = v.substr(0, 49);
            else if (k == "abbr" || k == "short") te.abbr = v.substr(0, 11);
            else if (k == "line1") te.line1 = v.substr(0, 63);
            else if (k == "line2") te.line2 = v.substr(0, 63);
            else if (k == "conference") { if (!v.empty() && (te.conf = conf_id(v)) < 0) bad("a conference (Eastern, Western)"); }
            else if (k == "division") { if (!v.empty() && (te.div = div_id(v)) < 0) bad("a division (Atlantic, Metropolitan, Central, Pacific)"); }
            else if (k == "color1" || k == "colour1") { if (!v.empty() && !parse_rgb(v, te.c1)) bad("a colour (R, G, B with each 0-255)"); }
            else if (k == "color2" || k == "colour2") { if (!v.empty() && !parse_rgb(v, te.c2)) bad("a colour (R, G, B with each 0-255)"); }
            else if (v.empty()) ;
            else if (k == "logo" || k == "full_ice" || k == "center_ice" || k == "centre_ice" || ((k == "center_line" || k == "centre_line") && is_pic_name(v))) {   /* [NHL-377] */
                const FsPath p = pic_named(asset_dir, k == "logo" ? "logos" : k == "full_ice" ? "full_ice" : k[7] == 'l' ? "center_line" : "center_ice", v);
                if (p.empty()) bad("a picture in the pack's folder");
                (k == "logo" ? te.logo : k == "full_ice" ? te.full_ice : k[7] == 'l' ? te.center_line : te.center_ice) = p;
            }
            else te.ex.push_back({ k == "centre_line" ? "center_line" : k, v });   /* pack_team_fields */
            continue;
        }
        if (in_eq && eqb.eq == kItemJersey) {   /* [NHL-338] name = the jersey's name on the select screen */
            if (k == "name") {
                std::string nm = v.substr(0, 63);
                while (!nm.empty() && ((unsigned char)nm.back() & 0xC0) == 0x80) nm.pop_back();   /* no cut UTF-8 character */
                if (!nm.empty() && (unsigned char)nm.back() >= 0xC0) nm.pop_back();
                eqb.name = nm;
            } else if (k == "stitching") eqb.pics.keep = v == "keep" || v == "Keep" || v == "1";   /* [NHL-384] */
            else if (eqb.nwno && k == "copy") eqb.copy = v;
            else if (eqb.nwno && k == "type") { std::string x = v; for (auto& c : x) c = (char)tolower((unsigned char)c); eqb.ntype = x == "home" ? 0 : x == "away" ? 1 : 2; }
            else if (eqb.nwno && k == "shade") eqb.light = v == "light" || v == "Light" ? 1 : v == "dark" || v == "Dark" ? 0 : -1;
            else {
                int pi = -1;
                for (int i = 0; i < JP_N; i++) if (k == kJerPicKeys[i]) pi = i;
                if (pi < 0) printf("[teams] pack %s: [%s]: '%s' is not a key of a jersey block\n", fname.c_str(), eqb.head.c_str(), k.c_str());
                else if (!v.empty() && (eqb.pics.p[pi] = pic_named(asset_dir, "jerseys", v)).empty()) printf("[teams] pack %s: [%s]: %s = '%s': no such picture in %s\n", fname.c_str(), eqb.head.c_str(), k.c_str(), v.c_str(), sub.c_str());
            }
            continue;
        }
        if (in_eq) {   /* [NHL-337] zone = RRGGBB */
            std::string kk;
            for (char ch : k) if (ch != ' ' || (!kk.empty() && kk.back() != ' ')) kk += ch;
            const int nz = eqb.eq == 8 ? 3 : 9;
            int z = -1;
            for (int i = 0; i < nz; i++) if (kk == (eqb.eq == 8 ? kHelmetZones[i] : kGloveZones[i])) z = i;
            if (z < 0) printf("[teams] pack %s: [%s]: '%s' is not a %s zone\n", fname.c_str(), eqb.head.c_str(), k.c_str(), eqb.eq == 8 ? "helmet" : "glove");
            else if (!parse_rgb(v, eqb.zone[z]) && !v.empty())
                printf("[teams] pack %s: [%s]: %s = '%s' is not a colour (R, G, B with each 0-255, or RRGGBB)\n", fname.c_str(), eqb.head.c_str(), k.c_str(), v.c_str());
            continue;
        }
        if (in_lg) {
            if (k == "source" && !lg.stock) { if (all_digits(v)) pack_src = n; else pack_src_txt = v; }   /* [NHL-336] the pack's default source */
            else league_key(lg, k, v, fname);
        } else if (in_team) {
            const auto colour = [&](uint32_t& c) {
                if (!v.empty() && !parse_rgb(v, c)) printf("[teams] pack %s: %s: %s = '%s' is not a colour (R, G, B with each 0-255, or RRGGBB)\n", fname.c_str(), t.name.c_str(), k.c_str(), v.c_str());
            };
            const auto picture = [&](FsPath& p, const char* where) {
                p = pic_named(asset_dir, where, v);
                if (p.empty()) printf("[teams] pack %s: %s: %s = '%s': no such picture in %s\n", fname.c_str(), t.name.c_str(), k.c_str(), v.c_str(), sub.c_str());
            };
            if (v.empty()) ;
            else if (k == "slot") t.slot = n;
            else if (k == "source") { t.src_set = true; if (all_digits(v)) t.src = n; else { t.src = kPackDefaultSource; t.src_txt = v; } }
            else if (k == "color" || k == "colour") colour(t.plain);
            else if (k == "league") t.league_txt = v;
            else if (k == "art") t.art = n;
            else if (k == "city") t.city = v;
            else if (k == "name") t.name = v;
            else if (k == "abbr") t.uabbr = v;
            else if (k == "short") t.shrt = v;
        else if (k == "nickname") t.nick = v;   /* news texts: "The <nickname> take the game" (default: the name without the city) */
            else if (k == "line1") t.line1 = v;   /* menu lines (default: the name split at the city) */
            else if (k == "line2") t.line2 = v;
            else if (k == "conference") t.conf = v.substr(0, 30);   /* [NHL-335] Season groups */
            else if (k == "division") t.div = v.substr(0, 30);
            else if (k == "color1" || k == "colour1") colour(t.c1);   /* [NHL-339] team colours */
            else if (k == "color2" || k == "colour2") colour(t.c2);
            else if (k == "logo") picture(t.logo, "logos");          /* [NHL-375] */
            else if (k == "center_ice" || k == "centre_ice") picture(t.center_ice, "center_ice");
            else if ((k == "center_line" || k == "centre_line") && is_pic_name(v)) picture(t.center_line, "center_line");
            else if (k == "full_ice") picture(t.full_ice, "full_ice");   /* [NHL-377] */
            else t.ex.push_back({ k == "centre_line" ? "center_line" : k, v });   /* the roster's fields: pack_team_fields */
        }
    }
    flush();
    fclose(f);
    int dflt = 0;
    for (size_t i = first_team; i < g_pack_teams.size(); i++)
        if (g_pack_teams[i].src == kPackNoSource) {
            g_pack_teams[i].src_txt = pack_src_txt;
            g_pack_teams[i].src = pack_src != kPackNoSource ? pack_src : kPackDefaultSource;
            if (g_pack_teams[i].plain == 0xFFFFFFFFu) g_pack_teams[i].plain = kPackPlainDefault;   /* no source of its own: plain art */
            dflt++;
        }
    if (dflt) printf("[teams] pack %s: %d team(s) without source use slot %u (%s)\n", fname.c_str(), dflt,
                     pack_src != kPackNoSource ? pack_src : kPackDefaultSource, pack_src != kPackNoSource ? "the [league] source" : "the built-in default");
}

/* teampacks/*.csv: one player per line (team,no,first,last,pos,shoots,age,country,role,ovr); ';' comments,
 * a header line starting "team" skipped. Country: a name below or the bio's number. */
static int pack_country(const std::string& c)
{
    static const struct { const char* n; int v; } k[] = {
        {"Canada", 0}, {"United States", 14}, {"USA", 14}, {"Denmark", 66}, {"Finland", 67}, {"Norway", 68}, {"Sweden", 69},
        {"Belarus", 70}, {"Estonia", 71}, {"Kazakhstan", 72}, {"Latvia", 74}, {"Lithuania", 75}, {"Russia", 76}, {"Ukraine", 77},
        {"Austria", 78}, {"Czech Republic", 82}, {"Czechia", 82}, {"Great Britain", 83}, {"France", 84}, {"Germany", 85},
        {"Italy", 87}, {"Poland", 91}, {"Slovakia", 95}, {"Slovenia", 96}, {"Switzerland", 97}, {"China", 103}, {"Japan", 109},
        {"South Korea", 118}, {"Korea", 118} };
    if (!c.empty() && isdigit((unsigned char)c[0])) return atoi(c.c_str()) & 0x7F;
    for (const auto& e : k) if (_stricmp(e.n, c.c_str()) == 0) return e.v;
    return -1;
}
/* [NHL-375] The first line may name the columns (any order, any of the names below or of nhl_pack_more.inc); without
 * it they are team,no,first,last,pos,shoots,age,country,role,ovr. Commas, or semicolons as some Excels save. */
static void pack_read_players(const std::string& path, const std::string& fname)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return;
    static const char* const kStd[] = { "team", "no", "first", "last", "pos", "shoots", "age", "country", "role", "ovr" };
    static const char* const kAlias[][2] = { { "number", "no" }, { "#", "no" }, { "jersey", "no" }, { "first name", "first" }, { "last name", "last" }, { "position", "pos" }, { "shoots/catches", "shoots" },
        { "hand", "shoots" }, { "nationality", "country" }, { "captain", "role" }, { "overall", "ovr" }, { "rating", "ovr" } };
    std::vector<std::string> cols(kStd, kStd + 10);
    const size_t slash = fname.find('/');
    char buf[4096];
    int n = 0, bad = 0; char sep = 0; bool first = true;
    while (fgets(buf, sizeof buf, f)) {
        std::string line = buf;
        if (line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        line = trim(line);
        if (line.empty() || line[0] == ';' || (line[0] == '#' && line[1] != ',')) continue;
        if (!sep) sep = line.find(',') == std::string::npos && line.find(';') != std::string::npos ? ';' : ',';
        const std::vector<std::string> c = csv_cells(line, sep);
        if (first) {
            first = false;
            std::vector<std::string> h;
            for (const auto& x : c) { std::string k = lower(x); for (const auto& a : kAlias) if (k == a[0]) k = a[1]; h.push_back(k); }
            const auto in = [&](const char* k) { return std::find(h.begin(), h.end(), k) != h.end(); };
            if (in("date") && in("home")) { fclose(f); return; }   /* a schedule */
            if (in("team") && (in("last") || in("first") || in("name"))) { cols = h; continue; }
            if (h[0] == "team") continue;
        }
        PackPlayer p;
        std::string pos, hand;
        p.file = fname; p.sub = slash != std::string::npos ? fname.substr(0, slash) : "";
        for (size_t i = 0; i < c.size() && i < cols.size(); i++) {
            const std::string& k = cols[i]; const std::string& v = c[i];
            if (v.empty() || k.empty()) continue;
            if (k == "team") p.team = v;
            else if (k == "no") p.no = atoi(v.c_str()) & 0x7F;
            else if (k == "first") p.first = v;
            else if (k == "last") p.last = v;
            else if (k == "name") { const size_t sp = v.find(' '); p.first = sp == std::string::npos ? "" : v.substr(0, sp); p.last = sp == std::string::npos ? v : trim(v.substr(sp)); }
            else if (k == "pos") pos = lower(v);
            else if (k == "shoots") hand = lower(v);
            else if (k == "age") { p.age = atoi(v.c_str()); p.age_set = true; }
            else if (k == "country") p.country = pack_country(v);
            else if (k == "role") p.role = lower(v)[0] == 'c' ? 1 : lower(v)[0] == 'a' ? 2 : 0;
            else if (k == "ovr") { if (isdigit((unsigned char)v[0])) p.ovr = std::clamp(atoi(v.c_str()), 36, 99); }
            else p.ex.push_back({ k, v });
        }
        if (p.team.empty() || p.last.empty()) { bad++; continue; }
        p.no_pos = pos.empty(); p.no_hand = hand.empty();
        p.pos = pos == "c" ? 0 : pos == "lw" ? 1 : pos == "rw" ? 2 : pos == "d" || pos == "ld" || pos == "rd" ? 3 : pos == "g" ? 4 : 5;
        p.hand = !hand.empty() && hand[0] == 'r' ? 1 : 0;
        g_pack_players.push_back(p); n++;
    }
    fclose(f);
    printf("[teams] pack %s: %d players%s\n", fname.c_str(), n, bad ? (", " + std::to_string(bad) + " bad lines").c_str() : "");
}

/* Boot (before the league and team boots): read the packs; any team turns more leagues / teams on. */
extern "C" int nhl_loc_teams;
extern "C" int nhl_teampacks_on = 0;
extern "C" int nhl_stock_edits = 0, nhl_equip_more = 0;   /* [NHL-377] nhl_t32.cpp: the picture override / the equipment table's room */
static void stock_edit_arts(std::vector<uint8_t>& db, uint32_t dbsize);
extern "C" unsigned nhl_arena_cap;   /* [NHL-375] nhl_pack_more.inc */

/* [NHL-333] In-game art of the pack teams. A pack's art id (its menu logos) has none of the game's
 * rendering files (player / pant / sock textures, center ice logo, banners, gloves, pads ...: names
 * like rendering/player/texlib_<art>.rpsgl, rendering/sock/sock_0_<art>_4_cm.rpsgl), so its players
 * drew solid blue and center ice a blue box (tmplay27). The game opens a loose file before its
 * archives (ps3_fs_guest_override); a rendering name holding a pack art id that the archives lack
 * is answered with the source team's file (same name, its art id), copied out of
 * cacherender.big / nocacherender.big once into %TEMP%\NHLLegacy_teampacks. */
static std::vector<std::pair<uint32_t, uint32_t>> g_art_map;   /* pack art -> source team art */
/* [NHL-338] pack art -> the source team's jersey art ids (wgjx LQDG of its home / away rows) where they differ
 * from its team art: a converted Legacy roster can have them apart (26-27Extras: LEM is team art 143, its
 * jerseys art 134). The game asks the jersey / pant / sock / name files under the pack art id; when the
 * source's team art has none of them (BAR drew blue), its jersey art's are tried. Ported from NHL 14. */
static std::vector<std::pair<uint32_t, std::vector<uint32_t>>> g_art_jersey;
static std::vector<std::pair<uint32_t, uint32_t>> g_art_plain; /* [NHL-336] pack art -> plain colour 0xRRGGBB */
static std::set<std::string> g_plain_off;                       /* [NHL-336i] placeholder files a pack maker deleted (rendering/...) */
struct EbFile { const std::string* big; uint64_t off; uint32_t size; };
static std::vector<std::string> g_eb_bigs;
static std::vector<std::pair<std::string, EbFile>> g_eb_files;   /* sorted by name: rendering/... */
static int g_eb_state = 0;
static std::mutex g_art_mu;

static uint32_t rd_be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void eb_index_add(const char* guest_big, const char* want, std::vector<std::pair<std::string, EbFile>>& files)   /* [NHL-375] the names under `want` */
{
    char path[1024];
    ps3_fs_translate(guest_big, path, sizeof path);
    FILE* f = fopen(path, "rb");
    if (!f) return;
    uint8_t h[0x30];
    if (fread(h, 1, sizeof h, f) != sizeof h || h[0] != 'E' || h[1] != 'B' || h[3] != 3) { fclose(f); return; }
    const uint32_t count = rd_be32(h + 4), noff = rd_be32(h + 12), nsize = rd_be32(h + 16), fnl = h[20], dnl = h[21], ndirs = (uint32_t)h[22] << 8 | h[23];
    std::vector<uint8_t> tab((size_t)count * 16), names(nsize);
    bool ok = count && count < 200000 && fnl > 2 && fread(tab.data(), 1, tab.size(), f) == tab.size();
    ok = ok && _fseeki64(f, noff, SEEK_SET) == 0 && fread(names.data(), 1, names.size(), f) == names.size();
    fclose(f);
    if (!ok) return;
    g_eb_bigs.push_back(path);
    const std::string* big = &g_eb_bigs.back();
    const size_t d0 = ((size_t)count * fnl + 15) / 16 * 16;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* rec = &names[(size_t)i * fnl];
        const uint32_t di = (uint32_t)rec[0] << 8 | rec[1];
        if (di >= ndirs || d0 + (size_t)(di + 1) * dnl > names.size() || rd_be32(&tab[(size_t)i * 16 + 4]) != 0) continue;
        std::string dir((const char*)&names[d0 + (size_t)di * dnl], strnlen((const char*)&names[d0 + (size_t)di * dnl], dnl));
        if ((dir + "/").compare(0, strlen(want), want) != 0) continue;
        std::string nm((const char*)rec + 2, strnlen((const char*)rec + 2, fnl - 2));
        files.push_back({ dir + "/" + nm, { big, (uint64_t)rd_be32(&tab[(size_t)i * 16]) * 16, rd_be32(&tab[(size_t)i * 16 + 8]) } });
    }
}
static const EbFile* eb_find(const std::string& name)
{
    auto it = std::lower_bound(g_eb_files.begin(), g_eb_files.end(), name, [](const std::pair<std::string, EbFile>& a, const std::string& b) { return a.first < b; });
    return it != g_eb_files.end() && it->first == name ? &it->second : nullptr;
}
/* The names inside a rendering file carry its art id ("jersey_0_180_0_cm.Raster") and the game looks
 * its textures up by the name it asked for ("jersey_0_606_0_cm.Raster"; the plain copy drew solid
 * blue, tmplay28). The names sit back to back, so only a same-length id is swapped in place: name
 * strings ([A-Za-z0-9_.], one '.', NUL-terminated) get their numeric tokens `from` -> `to`. The file
 * is chunkzip (deflate chunks) or plain; chunkzip is unpacked, renamed and packed again. */
static int rename_tokens(std::vector<uint8_t>& d, const std::string& from, const std::string& to)
{
    int n = 0;
    for (size_t i = 0; i < d.size(); ) {
        size_t j = i;
        while (j < d.size() && (isalnum(d[j]) || d[j] == '_' || d[j] == '.')) j++;
        if (j < d.size() && d[j] == 0 && j - i >= 8 && isalpha(d[i]) && (i == 0 || d[i - 1] == 0 || !isprint(d[i - 1]))) {
            const std::string s((const char*)&d[i], j - i);
            if (s.find('.') != std::string::npos && s.find('_') != std::string::npos)
                for (size_t p = 0; p < s.size(); ) {
                    size_t q = s.find_first_of("_.", p); if (q == std::string::npos) q = s.size();
                    if (q - p == from.size() && s.compare(p, q - p, from) == 0 && p > 0 && s[p - 1] == '_') { memcpy(&d[i + p], to.data(), to.size()); n++; }
                    p = q + 1;
                }
        }
        i = j + 1;
    }
    return n;
}
/* [NHL-336] Plain placeholder art. A rendering file is a PS3 RenderWare 4 arena (89 "RW4ps3", big
 * endian): 0x20 object count, 0x30 dictionary offset; dictionary = 24-byte {ptr, reloc, size, align,
 * type index, type id}. Type 0x20003 = raster (0x38 bytes: word 0 = the dictionary index of its pixels,
 * 0x30 / 0x32 u16 width / height), 0x10030 = pixels (in the graphics block, which ends the file),
 * 0xEC0010 = the names (count, then 12-byte {name offset, type, dictionary index} from +8). Pixels are
 * linear DXT1 (8-byte blocks) or DXT5 (16), PC block layout, all mips. Only colour maps ("..._cm.")
 * change, block by block (the shape kept in the indices / alpha, the colour replaced):
 *   centerlogo / ice_hotspot  -> transparent (nothing drawn on the ice)
 *   font / number             -> black or white against `rgb` (the jersey numbers stay readable)
 *   anything else             -> `rgb` (jersey, pants, socks, helmet, gloves, pads ...)
 * Normal / specular maps (_nm / _sm) become flat: every block = the map's most common block.
 * Returns the rasters changed. */
static int rw4_plain(std::vector<uint8_t>& d, uint32_t rgb)
{
    if (d.size() < 0x40 || memcmp(d.data(), "\x89RW4", 4) != 0) return 0;
    const uint32_t n = rd_be32(&d[0x20]), dict = rd_be32(&d[0x30]);
    if (!n || n > 100000 || (uint64_t)dict + (uint64_t)n * 24 > d.size()) return 0;
    auto ent = [&](uint32_t i, int k) { return rd_be32(&d[dict + (size_t)i * 24 + (size_t)k * 4]); };
    uint64_t gfx_end = 0, main_end = 0;
    int names = -1;
    for (uint32_t i = 0; i < n; i++) {
        if (ent(i, 5) == 0x10030) gfx_end = std::max<uint64_t>(gfx_end, (uint64_t)ent(i, 0) + ent(i, 2));
        else main_end = std::max<uint64_t>(main_end, (uint64_t)ent(i, 0) + ent(i, 2));
        if (ent(i, 5) == 0xEC0010 && names < 0) names = (int)i;
    }
    if (names < 0 || !gfx_end || gfx_end > d.size()) return 0;
    const uint64_t gfx = d.size() - gfx_end;
    if (gfx < main_end || gfx % 0x80) return 0;   /* the graphics block is aligned, after the objects */
    const uint32_t no = ent((uint32_t)names, 0), ns = ent((uint32_t)names, 2);
    if ((uint64_t)no + ns > d.size() || ns < 8) return 0;
    const uint32_t cnt = rd_be32(&d[no]);
    auto c565 = [](uint32_t c) { return (uint16_t)(((c >> 19) & 31) << 11 | ((c >> 10) & 63) << 5 | ((c >> 3) & 31)); };
    const uint32_t lum = ((rgb >> 16 & 255) * 299 + (rgb >> 8 & 255) * 587 + (rgb & 255) * 114) / 1000;
    const uint16_t main_c = c565(rgb), text_c = c565(lum > 140 ? 0x141414u : 0xF0F0F0u);
    int changed = 0;
    for (uint32_t k = 0; k < cnt && 8 + (uint64_t)(k + 1) * 12 <= ns; k++) {
        const size_t e = no + 8 + (size_t)k * 12;
        const uint32_t nameo = rd_be32(&d[e]), ty = rd_be32(&d[e + 4]), ri = rd_be32(&d[e + 8]);
        if (ty != 0x20003 || ri >= n || nameo >= d.size()) continue;
        const std::string nm((const char*)&d[nameo], strnlen((const char*)&d[nameo], d.size() - nameo));
        const bool cm = nm.find("_cm.") != std::string::npos, flat = nm.find("_nm.") != std::string::npos || nm.find("_sm.") != std::string::npos;
        if (!cm && !flat) continue;
        const uint32_t rp = ent(ri, 0);
        if (ent(ri, 2) < 0x38 || (uint64_t)rp + 0x38 > d.size()) continue;
        const uint32_t pi = rd_be32(&d[rp]), w = (uint32_t)d[rp + 0x30] << 8 | d[rp + 0x31], h = (uint32_t)d[rp + 0x32] << 8 | d[rp + 0x33];
        if (pi >= n || ent(pi, 5) != 0x10030 || !w || !h) continue;
        const uint64_t po = gfx + ent(pi, 0), psz = ent(pi, 2);
        if (po + psz > d.size()) continue;
        /* bytes a pixel with all mips: DXT1 0.67, DXT5 1.33, 32-bit 5.33 (name_*: a white tint mask, left as it is) */
        const uint64_t px = (uint64_t)w * h;
        if (psz >= px * 3 / 2) continue;
        const size_t bs = psz * 4 >= px * 3 ? 16 : 8;
        if (flat) {   /* normal / specular map: every block = its most common one (the flat cloth), so the
                         source's crest and stripes leave no relief or shine ("HARTFORD" showed, tmplay) */
            std::unordered_map<std::string, uint32_t> hist;
            std::string top; uint32_t topn = 0;
            for (uint64_t b = po; b + bs <= po + psz; b += bs) {
                uint32_t& c = hist[std::string((const char*)&d[b], bs)];
                if (++c > topn) { topn = c; top.assign((const char*)&d[b], bs); }
            }
            if (topn) for (uint64_t b = po; b + bs <= po + psz; b += bs) memcpy(&d[b], top.data(), bs);
            changed++;
            continue;
        }
        const bool ice = nm.compare(0, 10, "centerlogo") == 0 || nm.compare(0, 11, "ice_hotspot") == 0;
        const bool text = nm.compare(0, 5, "font_") == 0 || nm.compare(0, 5, "name_") == 0 || nm.compare(0, 6, "number") == 0;
        const uint16_t c = text ? text_c : main_c;
        for (uint64_t b = po; b + bs <= po + psz; b += bs) {
            uint8_t* p = &d[b];
            if (bs == 16) {
                if (ice) { p[0] = p[1] = 0; memset(p + 2, 0, 6); }   /* alpha 0 everywhere */
                p += 8;
                p[0] = p[2] = (uint8_t)c; p[1] = p[3] = (uint8_t)(c >> 8); memset(p + 4, 0, 4);
            } else {
                const uint16_t e0 = (uint16_t)(p[0] | p[1] << 8), e1 = (uint16_t)(p[2] | p[3] << 8);
                uint32_t idx = (uint32_t)p[4] | (uint32_t)p[5] << 8 | (uint32_t)p[6] << 16 | (uint32_t)p[7] << 24, ni = 0;
                if (ice) ni = 0xFFFFFFFFu;                                   /* 3-colour mode, index 3 = transparent */
                else if (e0 <= e1) for (int q = 0; q < 16; q++) if ((idx >> (2 * q) & 3) == 3) ni |= 3u << (2 * q);   /* keep the holes */
                const uint16_t cc = ice ? 0 : c;
                p[0] = p[2] = (uint8_t)cc; p[1] = p[3] = (uint8_t)(cc >> 8);   /* e0 == e1: 3-colour mode, index 0 = cc */
                p[4] = (uint8_t)ni; p[5] = (uint8_t)(ni >> 8); p[6] = (uint8_t)(ni >> 16); p[7] = (uint8_t)(ni >> 24);
            }
        }
        changed++;
    }
    return changed;
}

static bool rename_art(std::vector<uint8_t>& f, uint32_t src, uint32_t pack, int& renamed, uint32_t plain = 0xFFFFFFFFu)
{
    const std::string from = std::to_string(src), to = std::to_string(pack);
    renamed = 0;
    if (from.size() != to.size()) return false;
    if (f.size() < 0x28 || memcmp(f.data(), "chunkzip", 8) != 0) {
        renamed = rename_tokens(f, from, to);
        if (plain != 0xFFFFFFFFu) rw4_plain(f, plain);
        return true;
    }
    const uint32_t usize = rd_be32(&f[12]), chunk = rd_be32(&f[16]), nch = rd_be32(&f[20]), align = rd_be32(&f[24]);
    if (!chunk || !align || nch > 100000 || usize > 256u << 20) return false;
    std::vector<uint8_t> raw; raw.reserve(usize);
    std::vector<uint32_t> types;
    size_t pos = 0x28;
    for (uint32_t c = 0; c < nch; c++) {
        if (pos + 8 > f.size()) return false;
        const uint32_t cs = rd_be32(&f[pos]), ty = rd_be32(&f[pos + 4]); pos += 8;
        if (pos + cs > f.size()) return false;
        const size_t want = std::min<size_t>(chunk, usize - raw.size());
        const size_t at = raw.size(); raw.resize(at + want);
        if (ty == 1) { if (tinfl_decompress_mem_to_mem(&raw[at], want, &f[pos], cs, 0) != want) return false; }
        else if (cs == want) memcpy(&raw[at], &f[pos], cs);
        else return false;
        types.push_back(ty);
        pos += cs; pos = (pos + 8 + align - 1) / align * align - 8;
    }
    if (raw.size() != usize) return false;
    renamed = rename_tokens(raw, from, to);
    if (plain != 0xFFFFFFFFu) rw4_plain(raw, plain);
    std::vector<uint8_t> o(f.begin(), f.begin() + 0x28);
    for (uint32_t c = 0; c < nch; c++) {
        const size_t at = (size_t)c * chunk, len = std::min<size_t>(chunk, usize - at);
        o.resize(o.size() + 8);
        size_t cl = len; void* z = nullptr;
        if (types[c] == 1) { z = tdefl_compress_mem_to_heap(&raw[at], len, &cl, TDEFL_DEFAULT_MAX_PROBES); if (!z) return false; }
        const uint8_t* src_p = z ? (const uint8_t*)z : &raw[at];
        const size_t h = o.size() - 8;
        o[h] = (uint8_t)(cl >> 24); o[h + 1] = (uint8_t)(cl >> 16); o[h + 2] = (uint8_t)(cl >> 8); o[h + 3] = (uint8_t)cl;
        o[h + 4] = (uint8_t)(types[c] >> 24); o[h + 5] = (uint8_t)(types[c] >> 16); o[h + 6] = (uint8_t)(types[c] >> 8); o[h + 7] = (uint8_t)types[c];
        o.insert(o.end(), src_p, src_p + cl);
        if (z) mz_free(z);
        const size_t next = (o.size() + 8 + align - 1) / align * align - 8;
        if (c + 1 < nch) o.resize(next, 0);
    }
    f.swap(o);
    return true;
}

static void eb_index_locked()   /* g_art_mu held */
{
    if (g_eb_state != 0) return;
    g_eb_bigs.reserve(8);
    eb_index_add("/dev_bdvd/PS3_GAME/USRDIR/cacherender.big", "rendering/", g_eb_files);
    eb_index_add("/dev_bdvd/PS3_GAME/USRDIR/nocacherender.big", "rendering/", g_eb_files);
    std::sort(g_eb_files.begin(), g_eb_files.end(), [](const std::pair<std::string, EbFile>& a, const std::pair<std::string, EbFile>& b) { return a.first < b.first; });
    g_eb_state = g_eb_files.empty() ? -1 : 1;
    printf("[teams] pack art: %zu rendering files indexed, %zu art ids mapped\n", g_eb_files.size(), g_art_map.size());
}

/* [NHL-336i] A plain team's placeholder rendering files (jersey + name, pants, socks, logo, puck, banner,
 * centre ice, goalie helmet: every file of its source art id, renamed and plain-processed exactly like the
 * runtime redirect) written into <usrdir>\rendering\. Once there they are mod art and win over the
 * redirect, so a pack maker can draw over them. `man` (rel -> "RRGGBB hash") lists the files written here:
 * a file is rewritten only when its team colour changed AND it is still the one written (same hash), so
 * edited or hand-made art is never touched. g_art_mu held. */
static uint64_t fnv64(const uint8_t* p, size_t n) { uint64_t h = 1469598103934665603ull; while (n--) { h ^= *p++; h *= 1099511628211ull; } return h; }
static void plain_write_art(const std::string& usrdir, uint32_t art, uint32_t src, uint32_t plain,
                            std::map<std::string, std::string>& man, int& wrote, int& kept, int& failed, bool& dirty)
{
    const std::string from = std::to_string(src), to = std::to_string(art);
    char col[8]; snprintf(col, sizeof col, "%06X", plain);
    for (const auto& fe : g_eb_files) {
        const std::string& rel = fe.first;
        const size_t base = rel.rfind('/') + 1;
        std::string out = rel.substr(0, base);
        bool hit = false;
        for (size_t p = base; p <= rel.size(); ) {
            size_t q = rel.find_first_of("_.", p);
            if (q == std::string::npos) q = rel.size();
            std::string tok = rel.substr(p, q - p);
            if (tok == from) { tok = to; hit = true; }
            out += tok;
            if (q < rel.size()) out += rel[q];
            p = q + 1;
        }
        if (!hit || eb_find(out)) continue;   /* the game has this file itself */
        if (out.compare(0, 32, "rendering/icesurface/centerlogo_") == 0) {   /* [NHL-375] a team with a logo picture: made from it, no blank one in its way */
            bool pic = false;
            for (const auto& t : g_pack_teams) pic |= t.art == art && (!t.logo.empty() || !t.center_ice.empty());
            if (pic) {
                std::error_code ec;
                const std::filesystem::path h = std::filesystem::path(usrdir) / out;
                auto m = man.find(out);
                if (m != man.end() && m->second != "deleted" && std::filesystem::is_regular_file(h, ec)) {
                    std::vector<uint8_t> cur((size_t)std::filesystem::file_size(h, ec));
                    if (FILE* f = fopen(h.string().c_str(), "rb")) { cur.resize(fread(cur.data(), 1, cur.size(), f)); fclose(f); }
                    char hs[20]; snprintf(hs, sizeof hs, "%016llX", (unsigned long long)fnv64(cur.data(), cur.size()));
                    if (m->second.size() > 7 && m->second.compare(7, std::string::npos, hs) == 0) { std::filesystem::remove(h, ec); man.erase(m); dirty = true; }
                }
                continue;
            }
        }
        std::string host = usrdir + "\\" + out;
        for (auto& ch : host) if (ch == '/') ch = '\\';
        std::error_code ec;
        auto m = man.find(out);
        if (m != man.end() && (m->second == "deleted" || !std::filesystem::exists(host, ec))) {   /* removed by the pack maker: stays out, stock file used */
            if (m->second != "deleted") { m->second = "deleted"; dirty = true; }
            g_plain_off.insert(out);
            continue;
        }
        if (std::filesystem::exists(host, ec)) {
            if (m == man.end() || m->second.compare(0, 6, col) == 0) { kept++; continue; }   /* not ours, or already this colour */
            std::vector<uint8_t> cur;
            if (FILE* f = fopen(host.c_str(), "rb")) {
                _fseeki64(f, 0, SEEK_END); cur.resize((size_t)_ftelli64(f)); _fseeki64(f, 0, SEEK_SET);
                cur.resize(fread(cur.data(), 1, cur.size(), f)); fclose(f);
            }
            char hs[20]; snprintf(hs, sizeof hs, "%016llX", (unsigned long long)fnv64(cur.data(), cur.size()));
            if (m->second.size() < 8 || m->second.compare(7, std::string::npos, hs) != 0) { kept++; continue; }   /* edited since */
        }
        std::vector<uint8_t> buf(fe.second.size);
        FILE* f = fopen(fe.second.big->c_str(), "rb");
        bool ok = f && _fseeki64(f, (long long)fe.second.off, SEEK_SET) == 0 && fread(buf.data(), 1, buf.size(), f) == buf.size();
        if (f) fclose(f);
        int renamed = 0;
        ok = ok && rename_art(buf, src, art, renamed, plain);
        std::filesystem::create_directories(std::filesystem::path(host).parent_path(), ec);
        FILE* o = ok ? fopen(host.c_str(), "wb") : nullptr;
        ok = o && fwrite(buf.data(), 1, buf.size(), o) == buf.size();
        if (o) ok = fclose(o) == 0 && ok;
        if (!ok) { failed++; continue; }
        char hs[20]; snprintf(hs, sizeof hs, "%016llX", (unsigned long long)fnv64(buf.data(), buf.size()));
        man[out] = std::string(col) + " " + hs;
        dirty = true;
        wrote++;
    }
}
static std::map<std::string, std::string> man_read(const std::string& path)
{
    std::map<std::string, std::string> m;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        char line[1024];
        while (fgets(line, sizeof line, f)) {
            std::string l = line;
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            if (l.empty() || l[0] == '#') continue;
            const size_t sp = l.find(' ');
            if (sp != std::string::npos) m[l.substr(0, sp)] = l.substr(sp + 1);
        }
        fclose(f);
    }
    return m;
}
static void man_write(const std::string& path, const std::map<std::string, std::string>& m)
{
    if (FILE* f = fopen(path.c_str(), "wb")) {
        fprintf(f, "# Placeholder uniform files the game wrote for this pack's plain teams (colour, checksum).\n"
                   "# A listed file is redone when its team's colour changes, unless you edited it.\n"
                   "# Deleted a file? It stays out (marked deleted) and the game's stock file is used; remove its line to get the placeholder back.\n");
        for (const auto& e : m) fprintf(f, "%s %s\n", e.first.c_str(), e.second.c_str());
        fclose(f);
    }
}
static bool file_same(const std::string& a, const std::string& b)
{
    std::error_code ec;
    if (std::filesystem::file_size(a, ec) != std::filesystem::file_size(b, ec) || ec) return false;
    FILE* fa = fopen(a.c_str(), "rb"); FILE* fb = fopen(b.c_str(), "rb");
    bool same = fa && fb;
    char x[4096], y[4096];
    while (same) { const size_t n = fread(x, 1, sizeof x, fa); if (fread(y, 1, sizeof y, fb) != n || memcmp(x, y, n)) same = false; if (n < sizeof x) break; }
    if (fa) fclose(fa); if (fb) fclose(fb);
    return same;
}
/* Every boot (cheap when nothing is missing): each plain team's files go into the mod that holds its pack
 * (<install>\mods\<mod>\USRDIR\teampacks\<pack> with the same contents as the one loaded); the launcher
 * links them in on the next start. NHL_PLAIN_EXPORT=<folder> writes all plain teams to <folder> instead. */
static void pack_plain_export()
{
    std::lock_guard<std::mutex> lk(g_art_mu);
    char tp[1024], gm[1024];
    ps3_fs_translate("/dev_hdd0/game/BLUS31540/USRDIR/teampacks", tp, sizeof tp);
    ps3_fs_translate("/dev_hdd0/game", gm, sizeof gm);
    const std::filesystem::path mods = std::filesystem::path(gm).parent_path().parent_path().parent_path() / "mods";
    const char* forced = getenv("NHL_PLAIN_EXPORT");
    std::error_code ec;
    if (!forced && !std::filesystem::is_directory(mods, ec)) return;
    /* pack file -> owning mod USRDIR */
    std::map<std::string, std::string> owner;
    for (const auto& t : g_pack_teams) {
        if (t.plain == 0xFFFFFFFFu || t.art == 0xFFFFFFFFu || owner.count(t.file)) continue;
        if (forced) { owner[t.file] = forced; continue; }
        owner[t.file] = "";
        for (auto it = std::filesystem::directory_iterator(mods, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
            const std::filesystem::path u = it->path() / "USRDIR";
            if (file_same((u / "teampacks" / t.file).string(), std::string(tp) + "\\" + t.file)) { owner[t.file] = u.string(); break; }
        }
    }
    for (const auto& o : owner) {
        if (o.second.empty()) continue;
        const std::string mp = o.second + "\\teampacks\\" + std::filesystem::path(o.first).replace_extension().string() + ".uniforms.txt";
        auto man = man_read(mp);
        int wrote = 0, kept = 0, failed = 0;
        bool dirty = false;
        for (const auto& t : g_pack_teams) {
            if (t.file != o.first || t.plain == 0xFFFFFFFFu || t.art == 0xFFFFFFFFu) continue;
            uint32_t src = 0xFFFFFFFFu;
            for (const auto& m : g_art_map) if (m.first == t.art) src = m.second;
            if (src == 0xFFFFFFFFu || std::to_string(src).size() != std::to_string(t.art).size()) continue;
            eb_index_locked();   /* once; the redirect needs it too */
            if (g_eb_state != 1) return;
            plain_write_art(o.second, t.art, src, t.plain, man, wrote, kept, failed, dirty);
        }
        if (dirty) man_write(mp, man);
        if (wrote || failed) printf("[teams] uniforms: %d placeholder file(s) written to %s (%d kept, %d failed)\n", wrote, o.second.c_str(), kept, failed);
    }
}
#define NHL_PACK_PART 2
#include "nhl_pack_more.inc"   /* [NHL-375] */

extern "C" int nhl_oldfights_file(const char* guest, char* out, size_t cap);   /* nhl_oldfights.cpp */
extern "C" int nhl_teampack_art_override(const char* guest, char* out, size_t cap)
{
    if (g_art_inside) return 0;
    if (nhl_oldfights_file(guest, out, cap)) return 1;   /* [NHL-376] the fight animations */
    if (jersey_art_override(guest, out, cap)) return 1;   /* [NHL-384] pictures of jerseys, new jerseys */
    if (pack_gen_override(guest, out, cap)) return 1;   /* [NHL-375] made from a pack's picture */
    if (g_art_map.empty()) return 0;
    const char* r = strstr(guest, "/rendering/");
    /* hdd1: the system cache. Since PR #13 the game gets /dev_hdd1 as its cache mount (like RPCS3), so its
     * requests are /dev_hdd1/rendering/..; the old /dev_hdd1/cache/BLUS31540/.. form still maps there too. */
    if (!r || (strncmp(guest, "/dev_hdd0/game/BLUS31540/USRDIR/", 32) != 0 && strncmp(guest, "/dev_hdd1/", 10) != 0)) return 0;
    const std::string rel(r + 1);
    /* numeric name tokens (between '_' / '.' / the folder) that are pack art ids -> the source's */
    const size_t base = rel.rfind('/') + 1;
    const std::string name = rel.substr(base);
    std::string alt = rel.substr(0, base);
    bool hit = false;
    uint32_t pack_art = 0, src_art = 0;
    for (size_t p = 0; p <= name.size(); ) {
        size_t q = name.find_first_of("_.", p);
        if (q == std::string::npos) q = name.size();
        std::string tok = name.substr(p, q - p);
        if (!tok.empty() && tok.size() <= 5 && tok.find_first_not_of("0123456789") == std::string::npos)
            for (const auto& m : g_art_map) if (m.first == (uint32_t)atoi(tok.c_str())) { tok = std::to_string(m.second); hit = true; pack_art = m.first; src_art = m.second; break; }
        alt += tok;
        if (q < name.size()) alt += name[q];
        p = q + 1;
    }
    if (!hit) return 0;
    /* [NHL-336] A mod's own file for the pack art id wins (staged loose in USRDIR/rendering/...): the
     * game's normal path finds it. ps3_fs_translate calls back into this override; the guard stops that. */
    {
        char own[1024];
        std::error_code ec;
        g_art_inside = 1;
        ps3_fs_translate(guest, own, sizeof own);
        const bool here = std::filesystem::is_regular_file(own, ec);
        bool usrdir = false;
        if (!here && guest[5] == 'h' && guest[8] == '1') {   /* asked in the hdd1 cache: the mod's USRDIR copy */
            ps3_fs_translate(("/dev_hdd0/game/BLUS31540/USRDIR/" + rel).c_str(), own, sizeof own);
            usrdir = std::filesystem::is_regular_file(own, ec);
        }
        g_art_inside = 0;
        if (here) return 0;
        if (usrdir) { snprintf(out, cap, "%s", own); return 1; }
    }
    std::lock_guard<std::mutex> lk(g_art_mu);
    eb_index_locked();
    if (g_eb_state != 1 || eb_find(rel)) return 0;   /* the game has its own file: keep it */
    const EbFile* e = eb_find(alt);
    if (!e) {   /* [NHL-338] the source's jersey art ids (other than its team art) */
        for (const auto& j : g_art_jersey) {
            if (j.first != pack_art) continue;
            for (uint32_t ja : j.second) {
                if (std::to_string(ja).size() != std::to_string(pack_art).size()) continue;   /* rename_art keeps lengths */
                std::string a2 = rel.substr(0, base);
                for (size_t p = 0; p <= name.size(); ) {
                    size_t q = name.find_first_of("_.", p);
                    if (q == std::string::npos) q = name.size();
                    std::string tok = name.substr(p, q - p);
                    if (tok == std::to_string(pack_art)) tok = std::to_string(ja);
                    a2 += tok;
                    if (q < name.size()) a2 += name[q];
                    p = q + 1;
                }
                if ((e = eb_find(a2)) != nullptr) { alt = a2; src_art = ja; break; }
            }
            break;
        }
    }
    if (!e) return 0;
    std::error_code ec;
    const std::filesystem::path tmp = std::filesystem::temp_directory_path(ec);
    if (ec) return 0;
    uint32_t plain = 0xFFFFFFFFu;
    for (const auto& m : g_art_plain) if (m.first == pack_art) plain = m.second;
    if (g_plain_off.count(rel)) plain = 0xFFFFFFFFu;   /* [NHL-336i] the pack maker deleted this placeholder: stock look */
    char pdir[24] = "";
    if (plain != 0xFFFFFFFFu) snprintf(pdir, sizeof pdir, "_plain2_%06X", plain);   /* 2: _nm / _sm flattened too */
    std::string host = (tmp / "NHLLegacy_teampacks").string() + "\\" + std::to_string(src_art) + pdir + "\\" + rel;   /* v2: renamed inside */
    for (auto& c : host) if (c == '/') c = '\\';
    if (!std::filesystem::exists(host, ec)) {
        std::filesystem::create_directories(std::filesystem::path(host).parent_path(), ec);
        std::vector<uint8_t> buf(e->size);
        FILE* f = fopen(e->big->c_str(), "rb");
        bool ok = f && _fseeki64(f, (long long)e->off, SEEK_SET) == 0 && fread(buf.data(), 1, buf.size(), f) == buf.size();
        if (f) fclose(f);
        int renamed = 0;
        if (ok && !rename_art(buf, src_art, pack_art, renamed, plain)) {
            static int warned = 0;
            if (warned++ < 8) printf("[teams] pack art: %s not renamed (art %u -> %u: ids must have as many digits)\n", rel.c_str(), src_art, pack_art);
            return 0;
        }
        FILE* o = ok ? fopen(host.c_str(), "wb") : nullptr;
        ok = o && fwrite(buf.data(), 1, buf.size(), o) == buf.size();
        if (o) ok = fclose(o) == 0 && ok;
        if (!ok) return 0;
    }
    snprintf(out, cap, "%s", host.c_str());
    for (char* c = out; *c; c++) if (*c == '\\') *c = '/';
    return 1;
}

/* [NHL-335] Season groups of the pack leagues. The game's group table (0x21BABE8: 49 x {name, league
 * code}; 0 NHL, 1-2 its conferences, 3-6 divisions .. 31 WHL .. 48 CUSTOM_TEAMS) has no free entry; the
 * team fields leaguegroup / conferencegroup / divisiongroup are 6 bits, so ids 49..63 are free. Each pack
 * league with a season (>= 2 teams) gets a league group, then one per conference and one per division
 * (team keys conference = / division = ; a division belongs to its team's conference), in pack order.
 * nhl_groups.cpp puts them in a 64-entry copy of the table and builds Season's group tree from them. */
struct PackGroup { int id, league; std::string name; };
static std::vector<PackGroup> g_pack_groups;
static void pack_groups_build()
{
    g_pack_groups.clear();
    int next = NHL_GROUP_STOCK;
    auto add = [&](int league, const std::string& name) -> int {
        if (next >= NHL_GROUP_MAX) return -1;
        g_pack_groups.push_back({ next, league, name });
        return next++;
    };
    for (int lg = 22; lg < 32; lg++) {
        int n = 0;
        for (const auto& t : g_pack_teams) if ((int)t.league == lg) n++;
        if (n < 2) continue;
        const std::string lname = g_pack_league_names[lg].empty() ? "LEAGUE " + std::to_string(lg) : g_pack_league_names[lg];
        const int root = add(lg, lname);
        if (root < 0) { printf("[teams] groups: no free group id for league %d (ids 49..63 used up)\n", lg); break; }
        std::vector<std::pair<std::string, int>> confs, divs;   /* name -> id (divisions keyed "conf|div") */
        auto find = [](std::vector<std::pair<std::string, int>>& v, const std::string& k) { for (auto& e : v) if (_stricmp(e.first.c_str(), k.c_str()) == 0) return e.second; return -2; };
        for (auto& t : g_pack_teams) {
            if ((int)t.league != lg) continue;
            t.g_lg = t.g_conf = t.g_div = root;
            if (t.conf.empty()) continue;
            int c = find(confs, t.conf);
            if (c == -2) { c = add(lg, t.conf); confs.push_back({ t.conf, c }); }
            if (c < 0) continue;
            t.g_conf = t.g_div = c;
            if (t.div.empty()) continue;
            const std::string dk = t.conf + "|" + t.div;
            int d = find(divs, dk);
            if (d == -2) { d = add(lg, t.div); divs.push_back({ dk, d }); }
            if (d >= 0) t.g_div = d;
        }
        printf("[teams] groups: league %d %s = group %d, %zu conference(s), %zu division(s)\n", lg, lname.c_str(), root, confs.size(), divs.size());
    }
}
extern "C" int nhl_pack_group_list(int* ids, const char** names, int* leagues, int max)
{
    int i = 0;
    for (const auto& g : g_pack_groups) {
        if (i < max) { ids[i] = g.id; names[i] = g.name.c_str(); leagues[i] = g.league; }
        i++;
    }
    return i;
}
extern "C" int nhl_pack_tree_info(int league, NhlPackTree* out)
{
    memset(out, 0, sizeof *out);
    out->lg = -1;
    std::vector<int> conf_ids, div_ids;
    for (const auto& t : g_pack_teams) {
        if ((int)t.league != league || t.g_lg < 0 || out->n >= 60) continue;
        const int i = out->n++;
        out->slot[i] = (int)t.slot;
        out->lg = t.g_lg;
        out->team_conf[i] = out->team_div[i] = -1;
        if (t.g_conf != t.g_lg) {
            auto it = std::find(conf_ids.begin(), conf_ids.end(), t.g_conf);
            if (it == conf_ids.end()) { if (conf_ids.size() >= 8) continue; conf_ids.push_back(t.g_conf); it = conf_ids.end() - 1; }
            out->team_conf[i] = (int)(it - conf_ids.begin());
            if (t.g_div != t.g_conf) {
                auto jt = std::find(div_ids.begin(), div_ids.end(), t.g_div);
                if (jt == div_ids.end() && div_ids.size() < 16) {
                    div_ids.push_back(t.g_div); jt = div_ids.end() - 1;
                    out->div_conf[div_ids.size() - 1] = out->team_conf[i];
                }
                if (jt != div_ids.end()) out->team_div[i] = (int)(jt - div_ids.begin());
            }
        }
    }
    out->nconf = (int)conf_ids.size();
    for (int c = 0; c < out->nconf; c++) out->conf_id[c] = conf_ids[c];
    out->ndiv = (int)div_ids.size();
    for (int d = 0; d < out->ndiv; d++) out->div_id[d] = div_ids[d];
    /* a conference with divisions needs every one of its teams in one (else the tree drops them) */
    for (int i = 0; i < out->n; i++)
        if (out->team_conf[i] >= 0 && out->team_div[i] < 0)
            for (int j = 0; j < out->n; j++)
                if (out->team_conf[j] == out->team_conf[i] && out->team_div[j] >= 0) {
                    printf("[teams] groups: league %d slot %d has a conference but no division (others there do) -- groups off for this league\n", league, out->slot[i]);
                    out->nconf = out->ndiv = 0;
                    for (int k = 0; k < out->n; k++) out->team_conf[k] = out->team_div[k] = -1;
                    i = out->n; break;
                }
    return out->n >= 2 && out->lg >= 0;
}

/* A pack's name for league 22..31 (nullptr: none); [game] league_names wins (nhl_t32.cpp). */
extern "C" const char* nhl_teampack_league_name(unsigned id) { return id < 32 && !g_pack_league_names[id].empty() ? g_pack_league_names[id].c_str() : nullptr; }
extern "C" int nhl_teampack_league_ads(unsigned id) { return id < 32 ? g_pack_league_ads[id] : 0; }   /* [NHL-372] nhl_hle.cpp */
extern "C" void nhl_teampacks_boot(void)
{
    /* [NHL-336] test hook: NHL_PLAIN_TEST=<in.rpsgl>|<out.rpsgl>|<RRGGBB> runs the plain-art rewrite on one file */
    if (const char* pt = getenv("NHL_PLAIN_TEST")) {
        const std::string s(pt);
        const size_t a = s.find('|'), b = a == std::string::npos ? a : s.find('|', a + 1);
        if (b != std::string::npos) {
            std::vector<uint8_t> d;
            if (FILE* f = fopen(s.substr(0, a).c_str(), "rb")) {
                _fseeki64(f, 0, SEEK_END); d.resize((size_t)_ftelli64(f)); _fseeki64(f, 0, SEEK_SET);
                d.resize(fread(d.data(), 1, d.size(), f)); fclose(f);
            }
            const int n = rw4_plain(d, (uint32_t)strtoul(s.c_str() + b + 1, nullptr, 16) & 0xFFFFFF);
            if (FILE* o = fopen(s.substr(a + 1, b - a - 1).c_str(), "wb")) { fwrite(d.data(), 1, d.size(), o); fclose(o); }
            printf("[teams] plain test: %d raster(s) changed in %s\n", n, s.substr(0, a).c_str());
        }
    }
    char dir[1024];
    ps3_fs_translate("/dev_hdd0/game/BLUS31540/USRDIR/teampacks", dir, sizeof dir);
    std::vector<std::string> files;
    std::error_code ec;
    g_packs_dir = dir;   /* [NHL-375] files here, and packs in folders of their own */
    const auto scan = [&](const std::filesystem::path& d, const std::string& pre) {
        for (auto it = std::filesystem::directory_iterator(d, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
            std::string x = path_text(it->path().extension());
            for (auto& c : x) c = (char)tolower((unsigned char)c);
            if (it->is_regular_file(ec) && (x == ".ini" || x == ".csv")) files.push_back(pre + path_text(it->path().filename()));
        }
        ec.clear();
    };
    scan(dir, "");
    for (auto it = std::filesystem::directory_iterator(dir, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
        if (it->is_directory(ec)) scan(it->path(), path_text(it->path().filename()) + "/");
    ec.clear();
    std::sort(files.begin(), files.end());
    for (const auto& n : files) {
        std::string x = std::filesystem::path(n).extension().string();
        for (auto& c : x) c = (char)tolower((unsigned char)c);
        if (x == ".csv") pack_read_players(std::string(dir) + "\\" + n, n); else pack_read(std::string(dir) + "\\" + n, n);
    }
    packs_resolve();   /* [NHL-375] ids */
    if (!g_team_edits.empty()) nhl_loc_teams = 1;   /* [NHL-339] their names */
    if (!g_pack_equip.empty() || jersey_equip_room()) { nhl_equip_more = 1; nhl_equip_cap = kEquipStockCap + 100 + 4 * (unsigned)g_pack_equip.size() + jersey_equip_room(); }   /* [NHL-377] the stock table is full */
    if (!g_team_edits.empty() || !g_stock_leagues.empty()) {
        nhl_stock_edits = 1;
        std::vector<uint8_t> db;
        if (nhl_t32_stock_db(db) && db.size() > 0x20) stock_edit_arts(db, be32(&db[8]));   /* pictures asked for before a roster is loaded */
    }
    if (g_pack_teams.empty()) return;
    nhl_loc_teams = 1;
    std::sort(g_pack_teams.begin(), g_pack_teams.end(), [](const PackTeam& a, const PackTeam& b) { return a.slot < b.slot; });
    uint32_t top = 0;
    for (const auto& t : g_pack_teams) top = std::max(top, t.slot + 1);
    nhl_team_cap = top;   /* exactly: empty rows past the last team showed as a blank NHL team (tmplay30) */
    nhl_equip_cap = std::max(nhl_equip_cap, kEquipStockCap + 60 * (unsigned)g_pack_teams.size() + 100 + 4 * (unsigned)g_pack_equip.size() + jersey_equip_room());
    for (const auto& t : g_pack_teams) if (!t.ex.empty() || t.cline >= 0 || !t.logo.empty() || !t.center_ice.empty()) nhl_arena_cap = std::min(255u, nhl_arena_cap + 1);   /* [NHL-375] */
    nhl_teampacks_on = 1;   /* the league and team boots (nhl_t32.cpp) check this: more leagues / more teams on */
    pack_groups_build();    /* [NHL-335] */
    std::string names;
    for (int i = 22; i < 32; i++) if (!g_pack_league_names[i].empty()) names += (names.empty() ? "" : ", ") + std::to_string(i) + "=" + g_pack_league_names[i];
    printf("[boot] team packs: %zu file(s), %zu teams (slots %u..%u), room %u teams / %u equipment rows%s%s\n", files.size(),
           g_pack_teams.size(), g_pack_teams.front().slot, g_pack_teams.back().slot, nhl_team_cap, nhl_equip_cap,
           names.empty() ? "" : ", leagues ", names.c_str());
}

/* The packs' text: NHLTeamName_<abbr> = full name, NHLTeamName_Abbr3_<abbr> = short. 1 = answered
 * (guest `out`, `size` bytes). Hook [NHL-333] in func_000D9EEC (the text database lookup). */
extern "C" int nhl_loc_teams = 0;
extern "C" uint32_t ppu_hle_inject_base;
extern "C" int nhl_loc_team_text(uint32_t out, uint32_t key, uint32_t size)
{
    const char* k = (const char*)vm_base + key;
    if (size < 2) return 0;
    /* [#334] a new league's name (#332 table strings at inject + 0x140100, 32 bytes each, leagues 22..31)
     * used as a text key -- Season's League type menu (tmplay57: blank) -- is its own text */
    const uint32_t lstr = ppu_hle_inject_base + 0x00140100u, gstr = ppu_hle_inject_base + 0x00140800u;   /* [NHL-335] + group names (nhl_groups.cpp) */
    if (ppu_hle_inject_base && ((key >= lstr && key < lstr + 10 * 32) || (key >= gstr && key < gstr + (NHL_GROUP_MAX - NHL_GROUP_STOCK) * 32))) {
        const size_t n = std::min<size_t>(strnlen(k, 31), size - 1);
        memcpy(vm_base + out, k, n);
        vm_base[out + n] = 0;
        return 1;
    }
    int what = 0;   /* 1 full name, 2 short, 3 menu line 1 (small), 4 menu line 2 (big), 5 standings city */
    if (strncmp(k, "NHLTeamName_Abbr3_", 18) == 0) { what = 2; k += 18; }
    else if (strncmp(k, "NHLCityName_", 12) == 0) { what = 5; k += 12; }   /* [NHL-335] standings rows (tmplay76: blank unless the stock text had the city) */
    else if (strncmp(k, "NHLTeamName_", 12) == 0) { what = 1; k += 12; }
    else if (strncmp(k, "TXT_NICKNAME_ALT_", 17) == 0) { what = 6; k += 17; }   /* [#375] Season's news: was blank */
    else if (strncmp(k, "TXT_NICKNAME_", 13) == 0) { what = 6; k += 13; }
    else if (strncmp(k, "TEAMLINE1_", 10) == 0) { what = 3; k += 10; }
    else if (strncmp(k, "TEAMLINE2_", 10) == 0) { what = 4; k += 10; }
    else return 0;
    if (what != 6) for (auto it = g_team_edits.rbegin(); it != g_team_edits.rend(); ++it) {   /* [NHL-339] an existing team's block (the last one wins) */
        if (_stricmp(it->key.c_str(), k) != 0) continue;
        const std::string& v = what == 1 ? it->name : what == 2 ? it->abbr : what == 3 ? it->line1 : what == 4 ? it->line2 : it->city;
        if (v.empty()) break;   /* the game's own */
        const size_t n = std::min<size_t>(v.size(), size - 1);
        memcpy(vm_base + out, v.data(), n);
        vm_base[out + n] = 0;
        return 1;
    }
    for (const auto& t : g_pack_teams) {
        if (_stricmp(t.abbr.c_str(), k) != 0) continue;
        /* menu lines (as the game's CSKA: "CSKA" / "MOSCOW"): line1/line2 from the pack, else the name
         * split at the city -- "Ak Bars Kazan" -> Ak Bars / Kazan, "Shanghai Dragons" -> Shanghai / Dragons */
        std::string l1 = t.line1, l2 = t.line2;
        if (l1.empty() && l2.empty()) {
            const std::string& n = t.name; const std::string& c = t.city;
            if (!c.empty() && n.size() > c.size() + 1 && _stricmp(n.c_str() + n.size() - c.size(), c.c_str()) == 0)
                { l1 = trim(n.substr(0, n.size() - c.size())); l2 = c; }
            else if (!c.empty() && n.size() > c.size() + 1 && _strnicmp(n.c_str(), c.c_str(), c.size()) == 0)
                { l1 = c; l2 = trim(n.substr(c.size())); }
            else { l1 = c; l2 = n; }
        }
        std::string city = t.city.empty() ? l2 : t.city;
        if (what == 5) {   /* a city two teams of the league share (Moscow: CSKA / Dynamo / Spartak) -> the team part, as the game's own CSKA ("CSKA") */
            for (const auto& o : g_pack_teams)
                if (&o != &t && o.league == t.league && _stricmp(o.city.c_str(), city.c_str()) == 0) { if (!l1.empty() && _stricmp(l1.c_str(), city.c_str()) != 0) city = l1; break; }
        }
        std::string nick = t.nick;
        if (what == 6 && nick.empty()) {
            const std::string& n = t.name; const std::string& c = t.city;
            if (!c.empty() && n.size() > c.size() + 1 && _strnicmp(n.c_str(), c.c_str(), c.size()) == 0) nick = trim(n.substr(c.size()));
            else if (!c.empty() && n.size() > c.size() + 1 && _stricmp(n.c_str() + n.size() - c.size(), c.c_str()) == 0) nick = trim(n.substr(0, n.size() - c.size()));
            else nick = n;
        }
        const std::string v = what == 6 ? nick : what == 1 ? t.name : what == 2 ? (t.shrt.empty() ? t.abbr : t.shrt) : what == 3 ? l1 : what == 5 ? city : l2;
        const size_t n = std::min<size_t>(v.size(), size - 1);
        memcpy(vm_base + out, v.data(), n);
        vm_base[out + n] = 0;
        return 1;
    }
    return 0;
}

static void str_put(std::vector<uint8_t>& db, const TabRef& T, uint8_t* row, const char f[4], const std::string& v)
{
    uint32_t off = 0, bits = 0;
    if (!tab_field(db, T, f, off, bits) || (off & 7) || (bits & 7)) return;
    uint8_t* p = row + off / 8;
    memset(p, 0, bits / 8);
    memcpy(p, v.data(), std::min<size_t>(v.size(), bits / 8 - 1));
}

/* Rows of `tname` holding `from` in `fname` (counted, for the room check). */
static uint32_t count_rows(const std::vector<uint8_t>& db, uint32_t dbsize, const char tname[4], const char fname[4], uint32_t from,
                           const char* only = nullptr, uint32_t only_val = 0)   /* = clone_rows' `only` filter */
{
    TabRef T; uint32_t off = 0, bits = 0, ooff = 0, obits = 0, n = 0;
    if (!tab_ref(db, dbsize, tname, T) || !tab_field(db, T, fname, off, bits)) return 0;
    if (only && !tab_field(db, T, only, ooff, obits)) return 0;
    for (uint32_t r = 0; r < T.cnt; r++) {
        const uint8_t* row = &db[T.rows + (size_t)r * T.recb];
        n += row_get(row, off, bits) == from && (!only || row_get(row, ooff, obits) == only_val);
    }
    return n;
}

/* [NHL-333] A pack team's own players (teampacks/*.csv). Each player gets new rows in the six player
 * tables -- bio cPbu, index caBZ, ratings yvSd / yuHm, equipment ajmx / lVMf -- copied from a template
 * player of the source club (ratings, gear and contract at that club's level) with the pack's identity:
 * name, number, position, shoots, birth year, country, team; a generic face (head id >= 60000), no
 * commentary name, portrait or birthplace. Ids come from the gaps: game_id / index are 14 bits and the
 * stock ids reach 16343. The 22-23 roster has room (EBOOT room table: bios 7988, index 9955, skater
 * ratings / gear 7331, goalie 957). Tables stored sorted by key (bio, gear, goalie ratings) get the row
 * at its sorted place, the others at the end. Roster rows: 6 D + 12 forwards + 2 goalies dressed, up to
 * 17 / 3 reserves (the team record's slots); lines by pack_lines. -1 = not done (no room / no template):
 * the caller copies the source's roster instead. */
struct PTab { TabRef T; uint32_t ko = 0, kb = 0; bool sorted = false; };
static bool ptab(const std::vector<uint8_t>& db, uint32_t dbsize, const char name[4], const char key[4], PTab& P)
{
    if (!tab_ref(db, dbsize, name, P.T) || !tab_field(db, P.T, key, P.ko, P.kb)) return false;
    P.sorted = true;
    for (uint32_t r = 1; r < P.T.cnt && P.sorted; r++)
        P.sorted = row_get(&db[P.T.rows + (size_t)(r - 1) * P.T.recb], P.ko, P.kb) < row_get(&db[P.T.rows + (size_t)r * P.T.recb], P.ko, P.kb);
    return true;
}
static uint8_t* ptab_row(std::vector<uint8_t>& db, const PTab& P, uint32_t r) { return &db[P.T.rows + (size_t)r * P.T.recb]; }
static int64_t ptab_find(std::vector<uint8_t>& db, const PTab& P, uint32_t key)
{
    for (uint32_t r = 0; r < P.T.cnt; r++) if (row_get(ptab_row(db, P, r), P.ko, P.kb) == key) return r;
    return -1;
}
static uint8_t* ptab_add(std::vector<uint8_t>& db, PTab& P, const uint8_t* src, uint32_t key)
{
    if (P.T.cnt >= P.T.cap) return nullptr;
    std::vector<uint8_t> row(src, src + P.T.recb);   /* src may sit in the rows that move */
    row_put(row.data(), P.ko, P.kb, key);
    uint32_t at = P.T.cnt;
    if (P.sorted) { at = 0; while (at < P.T.cnt && row_get(ptab_row(db, P, at), P.ko, P.kb) < key) at++; }
    uint8_t* base = &db[P.T.rows];
    memmove(base + (size_t)(at + 1) * P.T.recb, base + (size_t)at * P.T.recb, (size_t)(P.T.cnt - at) * P.T.recb);
    memcpy(base + (size_t)at * P.T.recb, row.data(), P.T.recb);
    P.T.cnt++;
    put_be16(&db[P.T.h + 0x16], (uint16_t)P.T.cnt);
    return base + (size_t)at * P.T.recb;
}
static void fput(std::vector<uint8_t>& db, const TabRef& T, uint8_t* row, const char f[4], uint32_t v)
{
    uint32_t o = 0, b = 0;
    if (tab_field(db, T, f, o, b)) row_put(row, o, b, b >= 32 ? v : v & ((1u << b) - 1));
}
/* [NHL-336] The csv's ovr column. Ratings are 6 bits (0..63) and the game shows them + 36 (Crosby 60 = 96,
 * Price 56 = 92). The template's skill ratings all move by the same amount until rate_shown (below) gives
 * the wanted value, so the player keeps the template's strengths; c_overall is set to it too. Not moved: potential, durability and
 * the personality ones (fighting, aggression, discipline, puck-play frequency). */
static const char* const kRateSkater[] = { "Hvje", "KrwV", "ujcW", "VlLd", "YqOX", "TUty", "kIjD", "ckxF", "DCvJ", "fRaZ", "pyYq", "POYr",
                                            "YqXz", "bEdA", "KQBB", "iCvN", "zRrS", "oRUd", "OTvp", "oisw", "ObeE" };
static const char* const kRateGoalie[] = { "vcIl", "mshm", "DTrq", "ejux", "KzvQ", "nMNR", "fdgB", "kIjD", "SiKH", "UqhP", "fRaZ", "oLxj",
                                            "pyYq", "Nhuq", "bEdA", "miXH", "oRUd" };
/* The overall the game SHOWS is computed from the skills (weighted by player type); the stored c_overall is
 * stale in edited rosters (tmplay336d: templates picked by it showed 58 / 91 / 65 for 83 / 84 / 79). Fit on
 * six shown skaters (rate336 log): shown = 5.7 + 1.61 x mean of the skills above, within +-3. Checked in
 * tmplay336e: skaters came out 1.5 higher on average (-1..+4), goalies 3.5 (2 shown) -> offsets 7.2 / 9.2. */
static const double kRateA = 7.2, kRateAGoalie = 9.2, kRateB = 1.61;
struct RateFields { std::vector<std::pair<uint32_t, uint32_t>> f; double a = kRateA; };
static RateFields rate_fields(const std::vector<uint8_t>& db, const TabRef& T, bool goalie)
{
    RateFields r;
    r.a = goalie ? kRateAGoalie : kRateA;
    const char* const* f = goalie ? kRateGoalie : kRateSkater;
    const size_t nf = goalie ? sizeof kRateGoalie / sizeof *kRateGoalie : sizeof kRateSkater / sizeof *kRateSkater;
    for (size_t i = 0; i < nf; i++) { uint32_t o = 0, b = 0; if (tab_field(db, T, f[i], o, b) && b == 6) r.f.push_back({ o, b }); }
    return r;
}
static double rate_shown(const RateFields& F, const uint8_t* row)
{
    if (F.f.empty()) return 0;
    double s = 0;
    for (const auto& fb : F.f) s += row_get(row, fb.first, fb.second);
    return F.a + kRateB * s / (double)F.f.size();
}
static void pack_rate(std::vector<uint8_t>& db, const TabRef& T, uint8_t* row, bool goalie, int ovr)
{
    const RateFields F = rate_fields(db, T, goalie);
    if (F.f.empty()) return;
    /* move every skill by the same amount until the fit gives the wanted overall (clamping at 0 / 63
     * eats a little at the ends: one more pass makes up for it) */
    for (int pass = 0; pass < 3; pass++) {
        const int d = (int)std::lround((ovr - rate_shown(F, row)) / kRateB);
        if (!d) break;
        for (const auto& fb : F.f) row_put(row, fb.first, fb.second, (uint32_t)std::clamp((int)row_get(row, fb.first, fb.second) + d, 0, 63));
    }
    uint32_t oo = 0, ob = 0;
    if (tab_field(db, T, "FUWe", oo, ob) && ob == 6) row_put(row, oo, ob, (uint32_t)std::clamp(ovr - 36, 0, 63));
}

static int pack_players(std::vector<uint8_t>& db, uint32_t dbsize, const PackTeam& t, const std::vector<const PackPlayer*>& pl, int& dressed)
{
    PTab B, X, SR, SE, GR, GE, U;
    if (!ptab(db, dbsize, "cPbu", "zIBw", B) || !ptab(db, dbsize, "caBZ", "qEfv", X) || !ptab(db, dbsize, "yvSd", "zIBw", SR) ||
        !ptab(db, dbsize, "ajmx", "zIBw", SE) || !ptab(db, dbsize, "yuHm", "zIBw", GR) || !ptab(db, dbsize, "lVMf", "zIBw", GE) ||
        !ptab(db, dbsize, "ulGe", "XWot", U)) return -1;
    U.sorted = false;   /* roster rows: appended like clone_rows */
    uint32_t xpo = 0, xpb = 0, ubo = 0, ubb = 0, uxo = 0, uxb = 0, bpo = 0, bpb = 0, bho = 0, bhb = 0;
    if (!tab_field(db, X.T, "qFky", xpo, xpb) || !tab_field(db, U.T, "BSXd", ubo, ubb) || !tab_field(db, U.T, "TWSX", uxo, uxb) ||
        !tab_field(db, B.T, "aljv", bpo, bpb) || !tab_field(db, B.T, "DaPp", bho, bhb)) return -1;
    /* lineup: 2 G, 6 D, 12 F dressed (a short position filled from the other skaters); reserves <= 17 skaters, 3 goalies */
    std::vector<const PackPlayer*> g, d, f, sk, gk;
    for (auto* p : pl) (p->pos == 4 ? g : p->pos == 3 ? d : f).push_back(p);
    std::vector<uint8_t> ud(d.size()), uf(f.size());
    for (size_t i = 0; i < d.size() && i < 6; i++) { sk.push_back(d[i]); ud[i] = 1; }
    for (size_t i = 0; i < f.size() && i < 12; i++) { sk.push_back(f[i]); uf[i] = 1; }
    for (size_t i = 0; i < f.size() && sk.size() < 18; i++) if (!uf[i]) { sk.push_back(f[i]); uf[i] = 1; }
    for (size_t i = 0; i < d.size() && sk.size() < 18; i++) if (!ud[i]) { sk.push_back(d[i]); ud[i] = 1; }
    const size_t sk_dressed = sk.size();
    for (size_t i = 0; i < f.size() && sk.size() < sk_dressed + 17; i++) if (!uf[i]) sk.push_back(f[i]);
    for (size_t i = 0; i < d.size() && sk.size() < sk_dressed + 17; i++) if (!ud[i]) sk.push_back(d[i]);
    for (size_t i = 0; i < g.size() && i < 5; i++) gk.push_back(g[i]);
    const uint32_t ns = (uint32_t)sk.size(), ng = (uint32_t)gk.size(), n = ns + ng;
    if (!n || B.T.cnt + n > B.T.cap || X.T.cnt + n > X.T.cap || U.T.cnt + n > U.T.cap || SR.T.cnt + ns > SR.T.cap ||
        SE.T.cnt + ns > SE.T.cap || GR.T.cnt + ng > GR.T.cap || GE.T.cnt + ng > GE.T.cap) {
        printf("[teams]   %s: no room for %u own players (bios %u/%u, index %u/%u, skaters %u/%u, goalies %u/%u)\n", t.abbr.c_str(), n,
               B.T.cnt, B.T.cap, X.T.cnt, X.T.cap, SR.T.cnt, SR.T.cap, GR.T.cnt, GR.T.cap);
        return -1;
    }
    /* templates: the source club's roster players with bio + ratings + gear (any club's when it has none of a kind) */
    struct Tmpl { uint32_t gid, urow, xrow; int pos; };
    std::vector<Tmpl> ts, tg;
    std::unordered_map<uint32_t, uint32_t> xrow_of;   /* caBZ index -> row */
    for (uint32_t r = 0; r < X.T.cnt; r++) xrow_of[row_get(ptab_row(db, X, r), X.ko, X.kb)] = r;
    auto add_tmpl = [&](uint32_t ur, bool any_team) {
        const uint8_t* u = ptab_row(db, U, ur);
        if (!any_team && row_get(u, ubo, ubb) != t.src) return;
        auto xi = xrow_of.find(row_get(u, uxo, uxb)); if (xi == xrow_of.end()) return;
        const uint32_t gid = row_get(ptab_row(db, X, xi->second), xpo, xpb);
        const int64_t br = ptab_find(db, B, gid); if (br < 0) return;
        const int pos = (int)row_get(ptab_row(db, B, (uint32_t)br), bpo, bpb);
        const bool gl = pos == 4;
        if (ptab_find(db, gl ? GR : SR, gid) < 0 || ptab_find(db, gl ? GE : SE, gid) < 0) return;
        (gl ? tg : ts).push_back({ gid, ur, xi->second, pos });
    };
    for (uint32_t r = 0; r < U.T.cnt; r++) add_tmpl(r, false);
    for (uint32_t r = 0; r < U.T.cnt && (ts.empty() || tg.empty()); r++) {
        const size_t s0 = ts.size(), g0 = tg.size();
        add_tmpl(r, true);
        if (!s0 && ts.size() > 1) ts.resize(1);
        if (!g0 && tg.size() > 1) tg.resize(1);
        if (s0 && ts.size() > s0) ts.resize(s0);
        if (g0 && tg.size() > g0) tg.resize(g0);
    }
    if (ts.empty() || tg.empty()) return -1;
    /* [NHL-336] a player with ovr: the template is the roster player of his kind (forward / D / goalie) whose
     * shown overall (estimated from the skills, rate_shown) is nearest, from any club; pack_rate then makes up
     * the rest. The stored c_overall is stale in edited rosters, so it is not used. */
    struct Cand { Tmpl t; int ovr, cls; };
    std::vector<Cand> cands;
    bool want_ovr = false;
    for (auto* p : pl) want_ovr |= p->ovr >= 0;
    if (want_ovr) {
        auto keymap = [&](const PTab& P) { std::unordered_map<uint32_t, uint32_t> m; for (uint32_t r = 0; r < P.T.cnt; r++) m[row_get(ptab_row(db, P, r), P.ko, P.kb)] = r; return m; };
        const auto bm = keymap(B), srm = keymap(SR), sem = keymap(SE), grm = keymap(GR), gem = keymap(GE);
        const RateFields fs = rate_fields(db, SR.T, false), fg = rate_fields(db, GR.T, true);
        if (!fs.f.empty() && !fg.f.empty())
            for (uint32_t r = 0; r < U.T.cnt; r++) {
                const uint8_t* u = ptab_row(db, U, r);
                auto xi = xrow_of.find(row_get(u, uxo, uxb)); if (xi == xrow_of.end()) continue;
                const uint32_t gid = row_get(ptab_row(db, X, xi->second), xpo, xpb);
                auto bi = bm.find(gid); if (bi == bm.end()) continue;
                const int pos = (int)row_get(ptab_row(db, B, bi->second), bpo, bpb);
                const bool gl = pos == 4;
                const auto& rm = gl ? grm : srm; const auto& em = gl ? gem : sem;
                auto ri = rm.find(gid); if (ri == rm.end() || !em.count(gid)) continue;
                const int ov = (int)std::lround(rate_shown(gl ? fg : fs, ptab_row(db, gl ? GR : SR, ri->second)));   /* the shown overall, estimated */
                if (ov > 36) cands.push_back({ { gid, r, xi->second, pos }, ov, gl ? 2 : pos == 3 ? 1 : 0 });
            }
    }
    /* free ids: not used by any player table (14 bits) */
    std::vector<uint8_t> used_id(1u << 14), used_ix(1u << 14);
    for (PTab* P : { &B, &SR, &SE, &GR, &GE }) for (uint32_t r = 0; r < P->T.cnt; r++) used_id[row_get(ptab_row(db, *P, r), P->ko, P->kb) & 0x3FFF] = 1;
    for (uint32_t r = 0; r < X.T.cnt; r++) { used_ix[row_get(ptab_row(db, X, r), X.ko, X.kb) & 0x3FFF] = 1; used_id[row_get(ptab_row(db, X, r), xpo, xpb) & 0x3FFF] = 1; }
    for (uint32_t r = 0; r < U.T.cnt; r++) used_ix[row_get(ptab_row(db, U, r), uxo, uxb) & 0x3FFF] = 1;
    uint32_t nid = 1, nix = 1;
    auto take = [](std::vector<uint8_t>& u, uint32_t& c) -> uint32_t { while (c < u.size() && u[c]) c++; if (c >= u.size()) return 0; u[c] = 1; return c; };
    /* generic faces in use (head id >= 60000) */
    std::vector<uint32_t> heads;
    for (uint32_t r = 0; r < B.T.cnt; r++) { const uint32_t h = row_get(ptab_row(db, B, r), bho, bhb); if (h >= 60000) heads.push_back(h); }
    std::sort(heads.begin(), heads.end()); heads.erase(std::unique(heads.begin(), heads.end()), heads.end());
    static const char* const kLines[] = { "WPGf", "Imzy" };   /* g1 / g2 off: pack_lines then makes all lines */
    const uint32_t first = U.T.cnt;
    std::vector<int> posv;
    size_t si = 0, gi = 0;
    for (uint32_t k = 0; k < n; k++) {
        const bool goalie = k >= ns;
        const PackPlayer* p = goalie ? gk[k - ns] : sk[k];
        const Tmpl* tmp = goalie ? &tg[gi++ % tg.size()] : &ts[si++ % ts.size()];
        const uint32_t id = take(used_id, nid), ix = take(used_ix, nix);
        if (!id || !ix) break;
        uint32_t hsh = 2166136261u; for (char c : p->first + p->last) hsh = (hsh ^ (uint8_t)c) * 16777619u;
        if (p->ovr >= 0 && !cands.empty()) {
            const int want = p->ovr, cls = goalie ? 2 : p->pos == 3 ? 1 : 0;
            int best = 1 << 30; std::vector<const Cand*> near;
            for (const auto& c : cands) {
                if (c.cls != cls) continue;
                const int dd = std::abs(c.ovr - want);
                if (dd < best) { best = dd; near.clear(); }
                if (dd == best) near.push_back(&c);
            }
            if (!near.empty()) tmp = &near[hsh % near.size()]->t;
        }
        const Tmpl& tm = *tmp;
        const int pos = p->pos == 5 ? (tm.pos >= 0 && tm.pos <= 2 ? tm.pos : 0) : p->pos;
        /* bio */
        uint8_t* b = ptab_add(db, B, ptab_row(db, B, (uint32_t)ptab_find(db, B, tm.gid)), id);
        str_put(db, B.T, b, "PedH", p->first);
        str_put(db, B.T, b, "RMbQ", p->last);
        str_put(db, B.T, b, "JzFM", "");
        fput(db, B.T, b, "tRVs", (uint32_t)p->no);
        fput(db, B.T, b, "aljv", (uint32_t)pos);
        fput(db, B.T, b, "pkRG", (uint32_t)p->hand);
        fput(db, B.T, b, "QBpy", pos == 3 || pos == 4 ? 20u : 19u);    /* inches - 54: 6'2" / 6'1" */
        fput(db, B.T, b, "WZNs", pos == 3 ? 85u : pos == 4 ? 70u : 75u);   /* lb - 120: 205 / 190 / 195 */
        {   /* birth year - 1907: the age in the season being played (the 32-team option moves the calendar) */
            const std::string* born = p->age_set ? nullptr : pex(*p, "born");
            const int by = born && atoi(born->c_str()) > 1907 ? atoi(born->c_str()) : kPackBaseYear + (nhl_t32_on ? nhl_t32_k : 0) - p->age;
            fput(db, B.T, b, "dnFq", (uint32_t)std::clamp(by - 1907, 0, 255));
        }
        fput(db, B.T, b, "pLKJ", 0); fput(db, B.T, b, "iwsK", 0);
        if (p->country >= 0) { fput(db, B.T, b, "hleL", (uint32_t)p->country); fput(db, B.T, b, "IxvQ", p->country == 0 || p->country == 14 ? 0u : (uint32_t)p->country); }
        fput(db, B.T, b, "DaPp", heads.empty() ? 60000u : heads[hsh % heads.size()]);
        fput(db, B.T, b, "rnOl", 0); fput(db, B.T, b, "Nzao", 0); fput(db, B.T, b, "LcvS", 0);
        fput(db, B.T, b, "BSXd", t.slot + 1);   /* stored as team + 1 */
        fput(db, B.T, b, "NYKk", 1);
        /* ratings + gear */
        PTab& R = goalie ? GR : SR; PTab& E = goalie ? GE : SE;
        const uint32_t rg = p->like >= 0 && ptab_find(db, R, (uint32_t)p->like) >= 0 && ptab_find(db, E, (uint32_t)p->like) >= 0 ? (uint32_t)p->like : tm.gid;   /* [NHL-375] like = */
        uint8_t* rr = ptab_add(db, R, ptab_row(db, R, (uint32_t)ptab_find(db, R, rg)), id);
        if (rr && p->ovr >= 0) pack_rate(db, R.T, rr, goalie, p->ovr);
        if (rr && getenv("NHL_PACK_RATE_LOG")) {   /* [NHL-336] calibration: the skills behind a shown rating */
            std::string s;
            for (uint32_t j = 0; j < R.T.nf; j++) {
                const uint8_t* fd = &db[R.T.h + 0x28 + j * 16];
                const uint32_t o = be32(fd + 4), bb = be32(fd + 12);
                if (bb != 6) continue;
                s += std::string((const char*)fd + 8, 4) + "=" + std::to_string(row_get(rr, o, bb)) + " ";
            }
            printf("[rate] %s %s %s pos %d want %d est %ld tmpl %u: %s\n", t.abbr.c_str(), p->first.c_str(), p->last.c_str(), pos, p->ovr,
                   std::lround(rate_shown(rate_fields(db, R.T, goalie), rr)), tm.gid, s.c_str());
        }
        ptab_add(db, E, ptab_row(db, E, (uint32_t)ptab_find(db, E, rg)), id);
        /* index */
        uint8_t* x = ptab_add(db, X, ptab_row(db, X, tm.xrow), ix);
        row_put(x, xpo, xpb, id);
        /* roster row */
        uint8_t* u = ptab_add(db, U, ptab_row(db, U, tm.urow), t.slot * 40 + k);
        row_put(u, ubo, ubb, t.slot);
        row_put(u, uxo, uxb, ix);
        fput(db, U.T, u, "jZSh", goalie ? (k - ns < 2 ? 1u : 0u) : (k < sk_dressed ? 1u : 0u));
        fput(db, U.T, u, "lcCm", (uint32_t)p->role);
        fput(db, U.T, u, "tRVs", (uint32_t)p->no);   /* the roster row's own jersey number (shown + worn; tmplay46/52 had the template's) */
        for (const char* l : kLines) fput(db, U.T, u, l, 0);
        posv.push_back(pos);
    }
    pack_lines(db, U.T, first, posv);
    dressed = (int)(sk_dressed + std::min<size_t>(ng, 2));
    return (int)posv.size();
}

/* [NHL-334] Season mode for a pack league (22..31). The game turns a league id into a "season league"
 * (func_003DFDDC: 0..2 NHL, 3 AHL, 4 SHL, 5 Liiga, 6 DEL, 7 Extraliga, 8 Swiss, 9 OHL, 10 QMJHL, 11 WHL;
 * anything else -> 1 = NHL) and that into a schedule table + team count (func_003DF144); func_003DF6BC
 * reads the table's rows into 0x1C-byte games {month, day, away + base, home + base, ...}. A pack league
 * gets season league 12 + (id - 22): func_003DF144 answers with the WHL table (read, then replaced) and
 * the league's team count, and func_003DF6BC's games are replaced by the schedule made here -- no roster
 * table is added, so roster files stay as they are. Schedule: round robin (circle method, a bye when the
 * count is odd), repeated to about 68 games a team (home/away swapped every cycle), one round a date,
 * 3 Sep .. 25 Feb; months / days 0-based like the stock tables; teams = league-local index 0..n-1. */
extern "C" int nhl_more_leagues;
static int pack_league_teams(int league)
{
    int n = 0;
    for (const auto& t : g_pack_teams) if ((int)t.league == league) n++;
    return n;
}
extern "C" int nhl_pack_season_idx(int league)
{
    if (!nhl_more_leagues || league < 22 || league > 31 || pack_league_teams(league) < 2) return -1;
    return 12 + (league - 22);
}
extern "C" int nhl_pack_season_teams(int idx)
{
    return idx >= 12 && idx <= 21 ? std::min(32, pack_league_teams(22 + (idx - 12))) : 0;
}
struct PackGame { uint8_t mon, day, home, away; };
#define NHL_PACK_PART 3
#include "nhl_pack_more.inc"   /* [NHL-375] */

static const std::vector<PackGame>& pack_schedule(int idx)
{
    static std::mutex mu;
    static std::vector<PackGame> cache[10];
    static bool made[10] = {};
    std::lock_guard<std::mutex> lk(mu);
    const int s = idx - 12;
    if (made[s]) return cache[s];
    made[s] = true;
    const int n = nhl_pack_season_teams(idx);
    if (n < 2) return cache[s];
    if (pack_schedule_own(22 + s, cache[s])) {   /* [NHL-375] the pack's own */
        printf("[teams] season: league %d schedule %zu games (%d teams, about %d each)\n", 22 + s, cache[s].size(), n, (int)(cache[s].size() * 2 / n));
        fflush(stdout);
        return cache[s];
    }
    const int N = n + (n & 1), R = N - 1;
    const int cycles = std::max(2, (int)std::lround(68.0 / (n - 1)));
    const int T = R * cycles;
    static const int kLen[6] = { 30, 31, 30, 31, 31, 28 };   /* Sep .. Feb */
    static const int kMon[6] = { 8, 9, 10, 11, 0, 1 };
    std::vector<int> ring(N);
    for (int r = 0; r < T; r++) {
        const int rr = r % R, cyc = r / R;
        for (int i = 0; i < N; i++) ring[i] = i == 0 ? 0 : 1 + (i - 1 + rr) % R;   /* circle method: 0 fixed, the rest rotate */
        int d = 2 + (int)((int64_t)r * 175 / std::max(1, T - 1));   /* days after 1 Sep: 3 Sep .. 25 Feb */
        int m = 0;
        while (m < 5 && d >= kLen[m]) d -= kLen[m++];
        for (int i = 0; i < N / 2; i++) {
            int a = ring[i], b = ring[N - 1 - i];
            if (a >= n || b >= n) continue;   /* the bye */
            bool flip = (i == 0 ? (rr & 1) : (i & 1)) != 0;
            if (cyc & 1) flip = !flip;
            if (flip) std::swap(a, b);
            cache[s].push_back({ (uint8_t)kMon[m], (uint8_t)d, (uint8_t)a, (uint8_t)b });
            if (cache[s].size() >= 0x546) break;   /* the game's buffer */
        }
    }
    printf("[teams] season: league %d schedule %zu games (%d teams, %d each)\n", 22 + s, cache[s].size(), n, (int)(cache[s].size() * 2 / n));
    fflush(stdout);
    return cache[s];
}
/* [NHL-335] season length of league-local team `local` in a pack league (clinch letters); 0 = unknown */
extern "C" int nhl_pack_team_games(int league, int local)
{
    const int idx = nhl_pack_season_idx(league);
    if (idx < 0) return 0;
    int k = 0;
    for (const auto& g : pack_schedule(idx)) if (g.home == local || g.away == local) k++;
    return k;
}
/* fills the game's 0x1C-byte games at buf (room for 0x546); returns the count, -1 = not a pack league */
extern "C" int nhl_pack_season_fill(int idx, uint32_t buf, uint32_t base, uint32_t w10, uint32_t w14)
{
    if (idx < 12 || idx > 21 || !buf) return -1;
    const auto& g = pack_schedule(idx);
    if (g.empty()) return -1;
    auto put = [](uint32_t a, uint32_t v) { uint8_t* p = vm_base + a; p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; };
    for (size_t k = 0; k < g.size(); k++) {
        const uint32_t e = buf + (uint32_t)k * 0x1C;
        put(e + 0x00, g[k].mon); put(e + 0x04, g[k].day);
        put(e + 0x08, g[k].away + base); put(e + 0x0C, g[k].home + base);
        put(e + 0x10, w10); put(e + 0x14, w14); put(e + 0x18, 0);
    }
    return (int)g.size();
}

/* [NHL-335] the pack teams' leaguegroup / conferencegroup / divisiongroup (lBIi / uTwO / KMGC) = their
 * pack groups (they were the source team's: AHL, DEL ...). Rows whose art abbreviation is not the
 * team's are left alone. Returns how many rows changed. */
static int pack_set_groups(std::vector<uint8_t>& db, uint32_t dbsize)
{
    TabRef T;
    uint32_t go = 0, gb = 0, co = 0, cb = 0, dvo = 0, dvb = 0, rbo = 0, rbb = 0;
    if (!tab_ref(db, dbsize, "ttOk", T) || !tab_field(db, T, "lBIi", go, gb) || !tab_field(db, T, "uTwO", co, cb) ||
        !tab_field(db, T, "KMGC", dvo, dvb) || !tab_field(db, T, "RPbr", rbo, rbb)) return 0;
    const uint32_t cnt = ((uint32_t)db[T.h + 0x16] << 8) | db[T.h + 0x17];
    int changed = 0;
    for (const auto& t : g_pack_teams) {
        if (t.g_lg < 0 || t.slot >= cnt) continue;
        uint8_t* d = &db[T.rows + (size_t)t.slot * T.recb];
        if (_strnicmp((const char*)d + rbo / 8, t.abbr.c_str(), rbb / 8) != 0) continue;
        if ((uint32_t)t.g_div >> dvb || (uint32_t)t.g_conf >> cb || (uint32_t)t.g_lg >> gb) continue;
        if (row_get(d, go, gb) == (uint32_t)t.g_lg && row_get(d, co, cb) == (uint32_t)t.g_conf && row_get(d, dvo, dvb) == (uint32_t)t.g_div) continue;
        row_put(d, go, gb, (uint32_t)t.g_lg); row_put(d, co, cb, (uint32_t)t.g_conf); row_put(d, dvo, dvb, (uint32_t)t.g_div);
        changed++;
    }
    if (changed) printf("[teams] groups: %d pack team(s) set to their league / conference / division groups\n", changed);
    return changed;
}

/* [NHL-336] A plain team's jerseys (wgjx rows, cloned from its source) name the pack's art id
 * (teamartid LQDG), so the jersey select screen asks for jersey_<n>_<pack art>_<variant>.big -- the
 * plain previews the logo tool writes -- instead of the source club's picture. Every load (saved rosters too). */
static int pack_set_jersey_art(std::vector<uint8_t>& db, uint32_t dbsize)
{
    TabRef J;
    uint32_t to = 0, tb = 0, ao = 0, ab = 0;
    if (!tab_ref(db, dbsize, "wgjx", J) || !tab_field(db, J, "gXCm", to, tb) || !tab_field(db, J, "LQDG", ao, ab)) return 0;
    int changed = 0;
    for (const auto& t : g_pack_teams) {
        if (t.plain == 0xFFFFFFFFu || t.art == 0xFFFFFFFFu || (t.art >> ab)) continue;
        for (uint32_t r = 0; r < J.cnt; r++) {
            uint8_t* row = &db[J.rows + (size_t)r * J.recb];
            if (row_get(row, to, tb) == t.slot && row_get(row, ao, ab) != t.art) { row_put(row, ao, ab, t.art); changed++; }
        }
    }
    if (changed) printf("[teams] jerseys: %d row(s) of plain teams set to their art id\n", changed);
    return changed;
}

/* [NHL-336g] A plain team's equipment (vbHh rows, cloned from its source: gloves, helmets, skates...)
 * keeps the source club's colours. Each row has 9 colour zones; every zone that is not white-ish
 * becomes the team colour, and a helmet's shell (zone 1) always does (white road helmets too: plain
 * uniforms are one colour). Only gloves (equipment 5, one row per brand) and helmets (8). Every load. */
static int pack_set_equip_colors(std::vector<uint8_t>& db, uint32_t dbsize)
{
    static const char* const kZone[9][3] = {
        {"VOaV","GCnQ","hyBI"}, {"gssT","bgZO","QIHG"}, {"nSCS","wSLP","biZH"}, {"GgVP","VowS","CQuK"}, {"JCjO","GyeT","lmIL"},
        {"wEBQ","nkQV","AUON"}, {"bCLR","gSCU","zSgM"}, {"CNbW","hNmL","GdYD"}, {"lntX","WzYK","JDiC"} };
    TabRef E;
    uint32_t to = 0, tb = 0, eo = 0, eb = 0, zo[9][3], zb[9][3];
    if (!tab_ref(db, dbsize, "vbHh", E) || !tab_field(db, E, "BSXd", to, tb) || !tab_field(db, E, "MpJj", eo, eb)) return 0;
    for (int z = 0; z < 9; z++)
        for (int c = 0; c < 3; c++)
            if (!tab_field(db, E, kZone[z][c], zo[z][c], zb[z][c])) return 0;
    int changed = 0;
    for (const auto& t : g_pack_teams) {
        if (t.plain == 0xFFFFFFFFu) continue;
        const uint32_t want[3] = { (t.plain >> 16) & 0xFF, (t.plain >> 8) & 0xFF, t.plain & 0xFF };
        for (uint32_t r = 0; r < E.cnt; r++) {
            uint8_t* row = &db[E.rows + (size_t)r * E.recb];
            if (row_get(row, to, tb) != t.slot + 1) continue;
            const uint32_t eq = row_get(row, eo, eb);
            if (eq != 5 && eq != 8) continue;   /* 5 = gloves (a row per brand), 8 = helmets */
            bool any = false;
            for (int z = 0; z < 9; z++) {
                uint32_t v[3];
                for (int c = 0; c < 3; c++) v[c] = row_get(row, zo[z][c], zb[z][c]);
                const bool light = v[0] >= 0xC0 && v[1] >= 0xC0 && v[2] >= 0xB0;
                if (light && !(eq == 8 && z == 0)) continue;
                for (int c = 0; c < 3; c++) if (v[c] != want[c]) { row_put(row, zo[z][c], zb[z][c], want[c]); any = true; }
            }
            if (any) changed++;
        }
    }
    if (changed) printf("[teams] equipment: %d row(s) of plain teams set to their colour\n", changed);
    return changed;
}

/* [NHL-374] The team slot that has the jersey <style>_<art>_<variant> (wgjx), -1 if none. */
static int tex_team_slot(const std::vector<uint8_t>& db, uint32_t dbsize, const PackEquip& e)
{
    TabRef J;
    uint32_t jt = 0, jtb = 0, js = 0, jsb = 0, jv = 0, jvb = 0, ja = 0, jab = 0;
    if (!tab_ref(db, dbsize, "wgjx", J) || !tab_field(db, J, "gXCm", jt, jtb) || !tab_field(db, J, "RLVc", js, jsb) ||
        !tab_field(db, J, "TccF", jv, jvb) || !tab_field(db, J, "LQDG", ja, jab)) return -1;
    for (uint32_t r = 0; r < J.cnt; r++) {
        const uint8_t* row = &db[J.rows + (size_t)r * J.recb];
        if ((int)row_get(row, js, jsb) == e.tex && row_get(row, ja, jab) == e.tex_art && row_get(row, jv, jvb) == e.tex_var) {
            const int slot = (int)row_get(row, jt, jtb);
            /* the log says whose jersey the id is: "[1_12_2 jersey] = FLA home jersey, Reebok era" */
            TabRef T;
            uint32_t ao = 0, ab = 0, jl = 0, jlb = 0;
            std::string abbr = "team " + std::to_string(slot);
            if (tab_ref(db, dbsize, "ttOk", T) && tab_field(db, T, "RPbr", ao, ab) && (uint32_t)slot < T.cnt) {
                const uint8_t* tr = &db[T.rows + (size_t)slot * T.recb];
                abbr.assign((const char*)tr + ao / 8, strnlen((const char*)tr + ao / 8, ab / 8));
            }
            const uint32_t loc = tab_field(db, J, "gZuU", jl, jlb) ? row_get(row, jl, jlb) : 99;
            printf("[teams] [%s] = %s %s jersey, %s era\n", e.head.c_str(), abbr.c_str(), loc < 7 ? kLocNames[loc] : "other",
                   e.tex == 1 ? "Reebok" : e.tex == 0 ? "90s" : "other");
            return slot;
        }
    }
    return -1;
}

/* [NHL-337] The equipment blocks (PackEquip) onto vbHh, every load. Order: the general blocks first,
 * the most specific last (team < era < setup < setup + era). A setup a team has a jersey for but no
 * equipment row gets one (a copy of its variant-0 row of that era) when the table has room. A zone is
 * only written where its colour differs from the setup's brand-0 row, so the zones a block repeats
 * unchanged leave the other glove brands' own colours alone. */
static int pack_equip_apply(std::vector<uint8_t>& db, uint32_t dbsize)
{
    if (g_pack_equip.empty()) return 0;
    static const char* const kZone[9][3] = {
        {"VOaV","GCnQ","hyBI"}, {"gssT","bgZO","QIHG"}, {"nSCS","wSLP","biZH"}, {"GgVP","VowS","CQuK"}, {"JCjO","GyeT","lmIL"},
        {"wEBQ","nkQV","AUON"}, {"bCLR","gSCU","zSgM"}, {"CNbW","hNmL","GdYD"}, {"lntX","WzYK","JDiC"} };
    TabRef T, E, J;
    uint32_t ao = 0, ab = 0, io = 0, ib = 0, to = 0, tb = 0, eo = 0, eb = 0, vo = 0, vb = 0, ro = 0, rb = 0, bo = 0, bb = 0, zo[9][3], zb[9][3];
    uint32_t jt = 0, jtb = 0, js = 0, jsb = 0, jv = 0, jvb = 0, jl = 0, jlb = 0;
    if (!tab_ref(db, dbsize, "ttOk", T) || !tab_field(db, T, "RPbr", ao, ab) || !tab_ref(db, dbsize, "vbHh", E) ||
        !tab_field(db, E, "qEfv", io, ib) || !tab_field(db, E, "BSXd", to, tb) || !tab_field(db, E, "MpJj", eo, eb) ||
        !tab_field(db, E, "TccF", vo, vb) || !tab_field(db, E, "RbhV", ro, rb) || !tab_field(db, E, "LWKT", bo, bb) ||
        !tab_ref(db, dbsize, "wgjx", J) || !tab_field(db, J, "gXCm", jt, jtb) || !tab_field(db, J, "RLVc", js, jsb) ||
        !tab_field(db, J, "TccF", jv, jvb) || !tab_field(db, J, "gZuU", jl, jlb)) { printf("[teams] equipment colours: tables not found\n"); return 0; }
    for (int z = 0; z < 9; z++)
        for (int c = 0; c < 3; c++)
            if (!tab_field(db, E, kZone[z][c], zo[z][c], zb[z][c])) return 0;
    auto rowp = [&](uint32_t r) { return &db[E.rows + (size_t)r * E.recb]; };
    std::vector<const PackEquip*> order;
    for (int spec = 0; spec < 4; spec++)
        for (const auto& e : g_pack_equip)
            if (((e.loc >= 0 || e.variant >= 0) ? 2 : 0) + (e.era >= 0 ? 1 : 0) == spec) order.push_back(&e);
    int set = 0, made = 0, noroom = 0;
    std::string teams;
    for (const PackEquip* e : order) {
        if (e->nwno && e->tex < 0) continue;   /* [NHL-384] its jersey could not be added (told there) */
        int slot = -1;
        if (e->tex >= 0) {   /* [NHL-374] the team that has this jersey */
            slot = tex_team_slot(db, dbsize, *e);
            if (slot < 0) { printf("[teams] pack %s: [%s]: no jersey %d_%u_%u in this roster\n", e->file.c_str(), e->head.c_str(), e->tex, e->tex_art, e->tex_var); continue; }
        }
        for (uint32_t s = 0; s < T.cnt && slot < 0; s++) {
            const uint8_t* row = &db[T.rows + (size_t)s * T.recb];
            if (_stricmp(std::string((const char*)row + ao / 8, strnlen((const char*)row + ao / 8, ab / 8)).c_str(), e->abbr.c_str()) == 0) slot = (int)s;
        }
        if (slot < 0) { printf("[teams] pack %s: [%s]: no team %s\n", e->file.c_str(), e->head.c_str(), e->abbr.c_str()); continue; }
        /* the (era, equipment variant) setups this block means */
        std::vector<std::pair<int, int>> want;
        std::vector<int> eras;
        if (e->era >= 0) eras.push_back(e->era);
        else for (uint32_t r = 0; r < E.cnt; r++) {
            const uint8_t* row = rowp(r);
            if (row_get(row, to, tb) == (uint32_t)slot + 1 && row_get(row, eo, eb) == e->eq) {
                const int er = (int)row_get(row, ro, rb);
                if (std::find(eras.begin(), eras.end(), er) == eras.end()) eras.push_back(er);
            }
        }
        for (int er : eras) {
            if (e->variant >= 0) { want.push_back({ er, e->variant }); continue; }
            if (e->loc >= 0) {   /* the jersey of that name in the era's style (era 0 Reebok = style 1, era 1 90s = style 0) */
                if (er > 1) continue;
                int found = 0;
                for (uint32_t r = 0; r < J.cnt; r++) {
                    const uint8_t* row = &db[J.rows + (size_t)r * J.recb];
                    if (row_get(row, jt, jtb) == (uint32_t)slot && (int)row_get(row, js, jsb) == (er == 0 ? 1 : 0) && (int)row_get(row, jl, jlb) == e->loc) {
                        const std::pair<int, int> p = { er, (int)row_get(row, jv, jvb) + 1 };   /* jersey variant N wears equipment N + 1 */
                        if (std::find(want.begin(), want.end(), p) == want.end()) { want.push_back(p); found++; }
                    }
                }
                if (found > 1) printf("[teams] pack %s: [%s]: %s has %d %s jerseys (%s) -- all of them set; use \"variant N\" for one\n", e->file.c_str(),
                                      e->head.c_str(), e->abbr.c_str(), found, kLocNames[e->loc], er == 0 ? "Reebok" : "90s");
                if (!found && e->era >= 0) printf("[teams] pack %s: [%s]: %s has no %s %s jersey\n", e->file.c_str(), e->head.c_str(), e->abbr.c_str(),
                                                  kLocNames[e->loc], er == 0 ? "Reebok" : "90s");
                continue;
            }
            for (uint32_t r = 0; r < E.cnt; r++) {   /* no setup: every variant of the era */
                const uint8_t* row = rowp(r);
                if (row_get(row, to, tb) == (uint32_t)slot + 1 && row_get(row, eo, eb) == e->eq && (int)row_get(row, ro, rb) == er) {
                    const std::pair<int, int> p = { er, (int)row_get(row, vo, vb) };
                    if (std::find(want.begin(), want.end(), p) == want.end()) want.push_back(p);
                }
            }
        }
        if (want.empty()) printf("[teams] pack %s: [%s]: nothing of %s matches\n", e->file.c_str(), e->head.c_str(), e->abbr.c_str());
        for (const auto& w : want) {
            std::vector<uint32_t> rs;
            int base = -1, v0 = -1, any = -1;
            for (uint32_t r = 0; r < E.cnt; r++) {
                const uint8_t* row = rowp(r);
                if (row_get(row, to, tb) != (uint32_t)slot + 1 || row_get(row, eo, eb) != e->eq || (int)row_get(row, ro, rb) != w.first) continue;
                const int var = (int)row_get(row, vo, vb), br = (int)row_get(row, bo, bb);
                if (var == w.second) { rs.push_back(r); if (br == 0 || base < 0) base = (int)r; }
                if (var == 0 && (br == 0 || v0 < 0)) v0 = (int)r;
                if (any < 0 || br == 0) any = (int)r;
            }
            if (rs.empty()) {   /* a setup without its own row (it wears the universal, variant 0): make one from it */
                const int from = v0 >= 0 ? v0 : any;
                if (from < 0) { printf("[teams] pack %s: [%s]: %s has no %s rows in that era to copy\n", e->file.c_str(), e->head.c_str(), e->abbr.c_str(), e->eq == 8 ? "helmet" : "glove"); continue; }
                bool differs = false;   /* only when a colour changes: an untouched block adds nothing */
                for (int z = 0; z < 9 && !differs; z++)
                    if (e->zone[z] != 0xFFFFFFFFu) {
                        const uint8_t* b = rowp((uint32_t)from);
                        differs = row_get(b, zo[z][0], zb[z][0]) != (e->zone[z] >> 16 & 0xFF) || row_get(b, zo[z][1], zb[z][1]) != (e->zone[z] >> 8 & 0xFF) ||
                                  row_get(b, zo[z][2], zb[z][2]) != (e->zone[z] & 0xFF);
                    }
                if (!differs) continue;
                if (E.cnt >= E.cap || (E.cnt >> ib) || ((uint32_t)w.second >> vb)) { noroom++; continue; }
                uint8_t* dst = rowp(E.cnt);
                memcpy(dst, rowp((uint32_t)from), E.recb);
                row_put(dst, vo, vb, (uint32_t)w.second);
                row_put(dst, bo, bb, 0);
                row_put(dst, io, ib, E.cnt);
                rs.push_back(E.cnt); base = (int)E.cnt;
                E.cnt++;
                put_be16(&db[E.h + 0x16], (uint16_t)E.cnt);
                made++;
            }
            for (int z = 0; z < 9; z++) {
                if (e->zone[z] == 0xFFFFFFFFu) continue;
                const uint32_t v[3] = { e->zone[z] >> 16 & 0xFF, e->zone[z] >> 8 & 0xFF, e->zone[z] & 0xFF };
                const uint8_t* b = rowp((uint32_t)base);
                if (row_get(b, zo[z][0], zb[z][0]) == v[0] && row_get(b, zo[z][1], zb[z][1]) == v[1] && row_get(b, zo[z][2], zb[z][2]) == v[2]) continue;
                for (uint32_t r : rs) { uint8_t* row = rowp(r); for (int c = 0; c < 3; c++) row_put(row, zo[z][c], zb[z][c], v[c]); }
                set += (int)rs.size();
            }
        }
        if (teams.find(" " + e->abbr + " ") == std::string::npos) teams += " " + e->abbr + " ";
    }
    if (noroom) printf("[teams] equipment colours: %d changed setup(s) have no row of their own and the equipment table is full (%u rows): not applied\n", noroom, E.cap);
    printf("[teams] equipment colours: %zu block(s), %d zone write(s), %d row(s) added (%s)\n", g_pack_equip.size(), set, made, trim(teams).c_str());
    return set + made;
}

/* [NHL-338] The jersey name blocks onto (style, art, variant) of the loaded roster's jerseys (wgjx). */
static void pack_jersey_names(const std::vector<uint8_t>& db, uint32_t dbsize)
{
    g_jersey_text.clear();
    if (g_pack_jerseys.empty()) return;
    TabRef T, J;
    uint32_t ao = 0, ab = 0, jt = 0, jtb = 0, js = 0, jsb = 0, jv = 0, jvb = 0, jl = 0, jlb = 0, ja = 0, jab = 0;
    if (!tab_ref(db, dbsize, "ttOk", T) || !tab_field(db, T, "RPbr", ao, ab) || !tab_ref(db, dbsize, "wgjx", J) ||
        !tab_field(db, J, "gXCm", jt, jtb) || !tab_field(db, J, "RLVc", js, jsb) || !tab_field(db, J, "TccF", jv, jvb) ||
        !tab_field(db, J, "gZuU", jl, jlb) || !tab_field(db, J, "LQDG", ja, jab)) { printf("[teams] jersey names: tables not found\n"); return; }
    for (const auto& e : g_pack_jerseys) {   /* file order: a later block for the same jersey wins */
        if (e.name.empty() || (e.nwno && e.tex < 0)) continue;   /* [NHL-384] only pictures; not added */
        int slot = -1;
        if (e.tex >= 0) {   /* [NHL-374] [1_12_2]: that jersey */
            if (tex_team_slot(db, dbsize, e) < 0) printf("[teams] pack %s: [%s]: no jersey %d_%u_%u in this roster\n", e.file.c_str(), e.head.c_str(), e.tex, e.tex_art, e.tex_var);
            else g_jersey_text[jersey_key((uint32_t)e.tex, e.tex_art, e.tex_var)] = e.name;
            continue;
        }
        for (uint32_t s = 0; s < T.cnt && slot < 0; s++) {
            const uint8_t* row = &db[T.rows + (size_t)s * T.recb];
            if (_stricmp(std::string((const char*)row + ao / 8, strnlen((const char*)row + ao / 8, ab / 8)).c_str(), e.abbr.c_str()) == 0) slot = (int)s;
        }
        if (slot < 0) { printf("[teams] pack %s: [%s]: no team %s\n", e.file.c_str(), e.head.c_str(), e.abbr.c_str()); continue; }
        int found = 0;
        for (uint32_t r = 0; r < J.cnt; r++) {
            const uint8_t* row = &db[J.rows + (size_t)r * J.recb];
            if (row_get(row, jt, jtb) != (uint32_t)slot) continue;
            const uint32_t style = row_get(row, js, jsb), var = row_get(row, jv, jvb);
            if (e.era >= 0 && (int)style != (e.era == 0 ? 1 : e.era == 1 ? 0 : -1)) continue;   /* era 0 Reebok = style 1, 90s = style 0 */
            if (e.loc >= 0 ? (int)row_get(row, jl, jlb) != e.loc : (int)var != e.variant - 1) continue;   /* variant: jersey N = equipment N + 1 */
            g_jersey_text[jersey_key(style, row_get(row, ja, jab), var)] = e.name;
            found++;
        }
        if (!found) printf("[teams] pack %s: [%s]: %s has no such jersey\n", e.file.c_str(), e.head.c_str(), e.abbr.c_str());
        else if (found > 1 && e.loc >= 0) printf("[teams] pack %s: [%s]: %s has %d %s jerseys -- all of them named; use \"variant N\" for one\n",
                                                  e.file.c_str(), e.head.c_str(), e.abbr.c_str(), found, kLocNames[e.loc]);
    }
    printf("[teams] jersey names: %zu block(s), %zu jersey(s) named\n", g_pack_jerseys.size(), g_jersey_text.size());
}

/* "id = text" notes in %TEMP%\NHLLegacy_t32\<file> (read once, rewritten when a text is new or changed) */
struct SeenFile { const char* file; std::map<std::string, std::string> m; bool loaded = false; };
static std::filesystem::path seen_path(const SeenFile& sf)
{
    std::error_code ec;
    const std::filesystem::path t = std::filesystem::temp_directory_path(ec);
    return ec ? std::filesystem::path() : t / "NHLLegacy_t32" / sf.file;
}
static void seen_load(SeenFile& sf)
{
    if (sf.loaded) return;
    sf.loaded = true;
    const std::filesystem::path p = seen_path(sf);
    if (FILE* f = p.empty() ? nullptr : fopen(p.string().c_str(), "rb")) {
        char line[256];
        while (fgets(line, sizeof line, f)) {
            std::string l = line;
            const size_t q = l.find(" = ");
            if (q != std::string::npos) sf.m[l.substr(0, q)] = trim(l.substr(q + 3));
        }
        fclose(f);
    }
}
static SeenFile g_team_seen = { "team_text_seen.txt" };   /* [NHL-339] the game's own team texts */

/* [NHL-339] Team blocks and pack team colours onto ttOk, every load. Only values that differ are written,
 * so an untouched block changes nothing. 1 = changed. */
static int team_edits_apply(std::vector<uint8_t>& db, uint32_t dbsize)
{
    bool pack_colours = false;
    for (const auto& t : g_pack_teams) pack_colours |= t.c1 != 0xFFFFFFFFu || t.c2 != 0xFFFFFFFFu;
    if (g_team_edits.empty() && !pack_colours) return 0;
    static const char* const kCol[2][3] = { { "AmXZ", "jeqM", "QWUE" }, { "dfLX", "mHCi", "FvEq" } };   /* colour 1 / 2: R, G, B */
    TabRef T;
    uint32_t ao = 0, ab = 0, co[2][3], cb[2][3], fo = 0, fb = 0, dvo = 0, dvb = 0;
    if (!tab_ref(db, dbsize, "ttOk", T) || !tab_field(db, T, "RPbr", ao, ab) || !tab_field(db, T, "uTwO", fo, fb) || !tab_field(db, T, "KMGC", dvo, dvb))
        { printf("[teams] team blocks: tables not found\n"); return 0; }
    for (int i = 0; i < 2; i++) for (int c = 0; c < 3; c++) if (!tab_field(db, T, kCol[i][c], co[i][c], cb[i][c])) return 0;
    const auto find = [&](const std::string& key) -> uint8_t* {
        for (uint32_t s = 0; s < T.cnt; s++) {
            uint8_t* row = &db[T.rows + (size_t)s * T.recb];
            if (edit_is(key, s, std::string((const char*)row + ao / 8, strnlen((const char*)row + ao / 8, ab / 8)))) return row;
        }
        return nullptr;
    };
    int writes = 0, teams = 0;
    static const bool verbose = getenv("NHL_TEAMS_VERBOSE") != nullptr;
    const auto put = [&](uint8_t* row, uint32_t o, uint32_t b, int v) {
        if (v >= 0 && !((uint32_t)v >> b) && row_get(row, o, b) != (uint32_t)v) {
            if (verbose) printf("[teams]   %.12s: bit %u: %u -> %d\n", (const char*)row + ao / 8, o, row_get(row, o, b), v);
            row_put(row, o, b, (uint32_t)v); writes++;
        }
    };
    const auto colour = [&](uint8_t* row, int i, uint32_t c) {
        if (c == 0xFFFFFFFFu) return;
        put(row, co[i][0], cb[i][0], (int)(c >> 16 & 0xFF)); put(row, co[i][1], cb[i][1], (int)(c >> 8 & 0xFF)); put(row, co[i][2], cb[i][2], (int)(c & 0xFF));
    };
    seen_load(g_team_seen);
    const auto text = [&](uint8_t* row, const char f[4], const std::string& v, const std::string& seen_key) {
        uint32_t o = 0, b = 0;
        if (v.empty() || !tab_field(db, T, f, o, b) || (o & 7) || (b & 7)) return;
        const auto s = g_team_seen.m.find(seen_key);   /* the game's own text, unchanged: the roster keeps its value */
        if (s != g_team_seen.m.end() && s->second == v) return;
        const char* cur = (const char*)row + o / 8;
        const std::string now(cur, strnlen(cur, b / 8));
        if (now != v.substr(0, b / 8 - 1)) { str_put(db, T, row, f, v); writes++; }
    };
    for (const auto& e : g_team_edits) {
        uint8_t* row = find(e.key);
        if (!row) { printf("[teams] pack %s: [%s]: no team %s\n", e.file.c_str(), e.head.c_str(), e.key.c_str()); continue; }
        const int w0 = writes;
        text(row, "ITNQ", e.city, "NHLCityName_" + e.key); text(row, "JkmY", e.name, "NHLTeamName_" + e.key); text(row, "nnsx", e.abbr, "NHLTeamName_Abbr3_" + e.key);
        put(row, fo, fb, e.conf); put(row, dvo, dvb, e.div);
        colour(row, 0, e.c1); colour(row, 1, e.c2);
        teams += writes > w0;
    }
    for (const auto& t : g_pack_teams) {
        if (t.c1 == 0xFFFFFFFFu && t.c2 == 0xFFFFFFFFu) continue;
        if (uint8_t* row = find(t.abbr)) { const int w0 = writes; colour(row, 0, t.c1); colour(row, 1, t.c2); teams += writes > w0; }
    }
    printf("[teams] team blocks: %zu block(s), %d team(s) changed (%d value(s))\n", g_team_edits.size(), teams, writes);
    return writes > 0;
}

static uint32_t guest_be32(uint32_t a) { const uint8_t* p = vm_base + a; return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
/* [NHL-338] Hook in func_0012F940 (the jersey's name): 1 = answered from a jersey block. */
extern "C" int nhl_jersey_name_text(uint32_t obj, uint32_t out, uint32_t size)
{
    if (g_jersey_text.empty() || !obj || !out || size < 2 || guest_be32(obj + 0x1C) == 7) return 0;
    const auto it = g_jersey_text.find(jersey_key(guest_be32(obj + 0x10), guest_be32(obj + 0x08), guest_be32(obj + 0x14)));
    if (it == g_jersey_text.end()) return 0;
    size_t n = std::min<size_t>(it->second.size(), size - 1);
    while (n && n < it->second.size() && ((unsigned char)it->second[n] & 0xC0) == 0x80) n--;   /* no cut UTF-8 character */
    memcpy(vm_base + out, it->second.data(), n);
    vm_base[out + n] = 0;
    return 1;
}
/* [NHL-338] After the game named a jersey itself: note the name in %TEMP%\NHLLegacy_t32\jersey_names_seen.txt
 * ("style_art_variant = name"), so tools/nhl_equipment_ini.py can show what the game calls each jersey. */
static void seen_note(SeenFile& sf, const std::string& id, const std::string& text)
{
    if (text.empty() || id.empty()) return;
    std::error_code ec;
    const std::filesystem::path p = seen_path(sf);
    if (p.empty()) return;
    seen_load(sf);
    auto it = sf.m.find(id);
    if (it != sf.m.end() && it->second == text) return;
    sf.m[id] = text;
    std::filesystem::create_directories(p.parent_path(), ec);
    if (FILE* f = fopen(p.string().c_str(), "wb")) {
        for (const auto& kv : sf.m) fprintf(f, "%s = %s\n", kv.first.c_str(), kv.second.c_str());
        fclose(f);
    }
}
extern "C" void nhl_jersey_name_seen(uint32_t obj, uint32_t out, uint32_t size)
{
    if (!obj || !out || size < 2) return;
    static SeenFile sf = { "jersey_names_seen.txt" };
    const char* s = (const char*)vm_base + out;
    char id[48];
    snprintf(id, sizeof id, "%u_%u_%u", guest_be32(obj + 0x10), guest_be32(obj + 0x08), guest_be32(obj + 0x14));
    seen_note(sf, id, std::string(s, strnlen(s, size - 1)));
}
/* [NHL-339] After the text database answered a team text key itself (NHLTeamName_, NHLTeamName_Abbr3_,
 * NHLCityName_, TEAMLINE1_, TEAMLINE2_): note it in team_text_seen.txt for tools/nhl_teams_ini.py. */
extern "C" void nhl_team_text_seen(uint32_t out, uint32_t key, uint32_t size)
{
    if (!out || !key || size < 2) return;
    const char* k = (const char*)vm_base + key;
    if (strncmp(k, "NHLTeamName_", 12) != 0 && strncmp(k, "NHLCityName_", 12) != 0 && strncmp(k, "TEAMLINE", 8) != 0) return;
    SeenFile& sf = g_team_seen;
    const char* s = (const char*)vm_base + out;
    seen_note(sf, std::string(k, strnlen(k, 64)), std::string(s, strnlen(s, size - 1)));
}
#define NHL_PACK_PART 4
#include "nhl_pack_more.inc"   /* [NHL-375] */

static int teampacks_apply_rows(std::vector<uint8_t>& db, uint32_t dbsize);
static int teampacks_apply(std::vector<uint8_t>& db, uint32_t dbsize)
{
    pack_sources(db, dbsize);   /* [NHL-375] */
    if (!g_pack_players.empty()) { PlayerDb P; player_db(db, dbsize, P); pack_players_prepare(db, dbsize, P); }
    const int a = teampacks_apply_rows(db, dbsize) | pack_team_fields(db, dbsize) | pack_players_fields(db, dbsize);
    const int j = pack_set_jersey_art(db, dbsize);
    const int e = pack_set_equip_colors(db, dbsize) + pack_new_jerseys(db, dbsize) + pack_equip_apply(db, dbsize);   /* the keys after the plain colour */
    static bool exported = false;
    if (!exported && !g_art_plain.empty())
        { exported = true; pack_plain_export(); }
    return (pack_set_groups(db, dbsize) > 0) | (j > 0) | (e > 0) | a;
}
static int teampacks_apply_rows(std::vector<uint8_t>& db, uint32_t dbsize)
{
    if (g_pack_teams.empty()) return 0;
    TabRef T, S;
    uint32_t ioff = 0, ibits = 0, loff = 0, lbits = 0, soff = 0, sbits = 0, aoff = 0, abits = 0;
    if (!tab_ref(db, dbsize, "ttOk", T) || !tab_field(db, T, "qEfv", ioff, ibits) || !tab_field(db, T, "jjMx", loff, lbits) ||
        !tab_ref(db, dbsize, "oYeE", S) || !tab_field(db, S, "qEfv", soff, sbits) || !tab_field(db, T, "rnOl", aoff, abits)) {
        printf("[teams] packs: team tables not found\n"); return 0;
    }
    uint32_t rboff = 0, rbbits = 0;
    tab_field(db, T, "RPbr", rboff, rbbits);
    /* in-game art of a pack art id = its source team's (nhl_teampack_art_override) */
    for (const auto& t : g_pack_teams)
        if (t.plain != 0xFFFFFFFFu && t.art == 0xFFFFFFFFu)
            printf("[teams] pack %s: %s has no art id, so it wears its source's uniforms (plain art needs `art =`)\n", t.file.c_str(), t.abbr.c_str());
    for (const auto& t : g_pack_teams)
        if (t.art != 0xFFFFFFFFu && t.src < T.cnt && t.src < 252) {
            const uint32_t sa = row_get(&db[T.rows + (size_t)t.src * T.recb], aoff, abits);
            bool have = false;
            for (auto& m : g_art_map) if (m.first == t.art) { m.second = sa; have = true; }
            if (!have && sa != t.art) g_art_map.push_back({ t.art, sa });
            /* [NHL-338] the source's jersey art ids, home / away first */
            std::vector<uint32_t> ja;
            TabRef W;
            uint32_t wt = 0, wtb = 0, wa = 0, wab = 0, wm = 0, wmb = 0;
            if (tab_ref(db, dbsize, "wgjx", W) && tab_field(db, W, "gXCm", wt, wtb) && tab_field(db, W, "LQDG", wa, wab)) {
                const bool hm = tab_field(db, W, "MSFy", wm, wmb);
                for (int pass = 0; pass < 2; pass++)
                    for (uint32_t r = 0; r < W.cnt; r++) {
                        const uint8_t* row = &db[W.rows + (size_t)r * W.recb];
                        if (row_get(row, wt, wtb) != t.src) continue;
                        if (hm && (row_get(row, wm, wmb) == 1) != (pass == 0)) continue;
                        const uint32_t a = row_get(row, wa, wab);
                        if (a != sa && a != t.art && std::find(ja.begin(), ja.end(), a) == ja.end()) ja.push_back(a);
                    }
            }
            bool hj = false;
            for (auto& m : g_art_jersey) if (m.first == t.art) { m.second = ja; hj = true; }
            if (!hj && !ja.empty()) g_art_jersey.push_back({ t.art, ja });
            if (t.plain != 0xFFFFFFFFu) {
                bool hp = false;
                for (auto& m : g_art_plain) if (m.first == t.art) { m.second = t.plain; hp = true; }
                if (!hp) g_art_plain.push_back({ t.art, t.plain });
            }
        }
    /* what to add: slots the roster does not hold yet; room check first (nothing changes when short) */
    std::vector<const PackTeam*> add;
    int kept = 0;
    uint32_t top = T.cnt, need_ro = 0, need_je = 0, need_eq = 0;
    for (const auto& t : g_pack_teams) {
        if (t.slot < T.cnt) {
            const uint8_t* row = &db[T.rows + (size_t)t.slot * T.recb];
            const std::string have((const char*)row + rboff / 8, strnlen((const char*)row + rboff / 8, rbbits / 8));
            if (_stricmp(have.c_str(), t.abbr.c_str()) == 0) kept++;
            else printf("[teams] pack %s: slot %u holds %s already, %s skipped\n", t.file.c_str(), t.slot, have.c_str(), t.abbr.c_str());
            continue;
        }
        if (t.src >= T.cnt || t.src >= 252 || (t.league >> lbits) || (t.slot >> ibits)) {
            printf("[teams] pack %s: %s (slot %u, source %u, league %u) not possible (%u teams, %u-bit leagues)\n", t.file.c_str(),
                   t.abbr.c_str(), t.slot, t.src, t.league, T.cnt, lbits);
            continue;
        }
        add.push_back(&t);
        top = std::max(top, t.slot + 1);
        need_ro += count_rows(db, dbsize, "ulGe", "BSXd", t.src);
        need_je += count_rows(db, dbsize, "wgjx", "gXCm", t.src, "MSFy", 1);   /* what clone_rows copies below (home / away), not every
                                                                                  jersey: KHL + Example on a 32-team roster asked 877+165/1000 */
        need_eq += count_rows(db, dbsize, "vbHh", "BSXd", t.src + 1);
    }
    if (add.empty()) { if (kept) printf("[teams] packs: %d team(s) already in the roster\n", kept); return 0; }
    TabRef R, J, E;
    const bool rooms = tab_ref(db, dbsize, "ulGe", R) && tab_ref(db, dbsize, "wgjx", J) && tab_ref(db, dbsize, "vbHh", E);
    if (!rooms || top > T.cap || top > S.cap || R.cnt + need_ro > R.cap || J.cnt + need_je > J.cap || E.cnt + need_eq > E.cap) {
        printf("[teams] packs: no room (teams %u/%u, roster entries %u+%u/%u, jerseys %u+%u/%u, equipment %u+%u/%u): packs not added\n",
               top, T.cap, R.cnt, need_ro, R.cap, J.cnt, need_je, J.cap, E.cnt, need_eq, E.cap);
        return 0;
    }
    const uint32_t first = T.cnt;
    for (uint32_t r = first; r < top; r++) {   /* rows up to the top slot: fillers (league 14, not offered) unless a pack team */
        const PackTeam* t = nullptr;
        for (const PackTeam* a : add) if (a->slot == r) t = a;
        const uint32_t src = t ? t->src : add.front()->src;
        uint8_t* d = &db[T.rows + (size_t)r * T.recb];
        memcpy(d, &db[T.rows + (size_t)src * T.recb], T.recb);
        row_put(d, ioff, ibits, r);
        row_put(d, loff, lbits, t ? t->league : 14);
        uint8_t* s = &db[S.rows + (size_t)r * S.recb];
        memcpy(s, &db[S.rows + (size_t)src * S.recb], S.recb);
        row_put(s, soff, sbits, r);
        if (!t) continue;
        for (const char* rv : { "LSre", "nVqS" }) { uint32_t o = 0, b = 0; if (tab_field(db, T, rv, o, b)) row_put(d, o, b, 0); }   /* no rivals */
        if (t->art != 0xFFFFFFFFu && !(t->art >> abits)) row_put(d, aoff, abits, t->art);
        str_put(db, T, d, "ITNQ", t->city.empty() ? t->name : t->city);
        str_put(db, T, d, "JkmY", t->name);
        str_put(db, T, d, "RPbr", t->abbr);
        str_put(db, T, d, "nnsx", t->shrt.empty() ? t->abbr.substr(0, 3) : t->shrt);
    }
    put_be16(&db[T.h + 0x16], (uint16_t)top);
    put_be16(&db[S.h + 0x16], (uint16_t)top);
    int ro = 0, je = 0, eq = 0, op = 0;
    for (const PackTeam* t : add) {
        std::vector<const PackPlayer*> own;
        for (const auto& p : g_pack_players) if (pack_player_of(p, *t)) own.push_back(&p);
        int dressed = 0;
        int r1 = own.empty() ? -1 : pack_players(db, dbsize, *t, own, dressed);   /* [NHL-333] the pack's own players */
        if (r1 >= 0) { printf("[teams]   %s: %d own players (%d dressed)\n", t->abbr.c_str(), r1, dressed); op += r1; }
        else r1 = clone_rows(db, dbsize, "ulGe", "BSXd", t->src, t->slot, "XWot", 40, nullptr, 0, true);   /* [NHL-333] a dressed lineup that fits the team record */
        const int j1 = clone_rows(db, dbsize, "wgjx", "gXCm", t->src, t->slot, nullptr, 0, "MSFy", 1);   /* home / away only: an alternate (Lulea's) hung the game (tmplay20) */
        const int e1 = clone_rows(db, dbsize, "vbHh", "BSXd", t->src + 1, t->slot + 1);
        ro += std::max(0, r1); je += std::max(0, j1); eq += std::max(0, e1);
    }
    printf("[teams] packs: %zu team(s) added (slots %u..%u%s), %d roster entries (%d new players), %d jerseys, %d equipment rows%s\n", add.size(),
           first, top - 1, top - first > add.size() ? ", fillers in league 14" : "", ro, op, je, eq,
           kept ? (", " + std::to_string(kept) + " already there").c_str() : "");
    return 1;
}

/* Load: team-id fields to 9 bits, team tables to the running room, the probe clone. 1 = changed. */
int nhl_teams_load(std::vector<uint8_t>& db, uint32_t& dbsize)
{
    std::vector<uint8_t> w = db;
    int widened = 0;
    if (!db_widen_fields(w, dbsize, team_depth, nullptr, &widened)) {
        printf("[roster] more teams: team fields not widened (%s)\n", nhl_roster_last_error);
        return 0;
    }
    db.swap(w);
    int resized = 0;
    for (const char* t : { "ttOk", "oYeE" }) if (db_resize_table(db, dbsize, t, nhl_team_cap)) resized++;
    if (db_resize_table(db, dbsize, "OEtS", nhl_arena_cap)) resized++;   /* [NHL-375] pack teams' own arenas */
    if (db_resize_table(db, dbsize, "vbHh", nhl_equip_cap)) resized++;
    const int probe = team_probe(db, dbsize) | teampacks_apply(db, dbsize);
    if (probe || !g_pack_teams.empty()) nhl_league_extra_mask = league_extra_mask(db, dbsize);   /* a saved pack roster too */
    printf("[roster] more teams: %d team fields 8 -> 9 bits, %d tables to room %u / %u\n", widened, resized, nhl_team_cap, nhl_equip_cap);
    return widened > 0 || resized > 0 || probe;
}

/* Save: back to 8 bits / stock rooms when no team is past 251 (else the roster keeps 9 bits). */
int nhl_teams_save(std::vector<uint8_t>& db, uint32_t& dbsize)
{
    TabRef T;
    if (tab_ref(db, dbsize, "ttOk", T) && T.cnt > kTeamStockCap) {
        printf("[roster] more teams: %u teams: saved with 9-bit team ids (needs more teams on to load)\n", T.cnt);
        return 0;
    }
    int narrowed = 0, blocked = 0, resized = 0;
    for (const auto& tf : kTeamFields) {   /* back to the byte group: the table laid out as the game does */
        const char* fn[1] = { tf[1] };
        narrowed += db_set_widths(db, dbsize, tf[0], fn, &kTeamStockBits, 1, &blocked);
    }
    for (const char* t : { "ttOk", "oYeE" }) if (db_resize_table(db, dbsize, t, kTeamStockCap)) resized++;
    if (db_resize_table(db, dbsize, "vbHh", kEquipStockCap)) resized++;
    if (db_resize_table(db, dbsize, "OEtS", kArenaStockCap)) resized++;
    printf("[roster] more teams: %d team fields back to 8 bits%s, %d tables to stock room\n", narrowed, blocked ? " (some blocked)" : "", resized);
    return narrowed > 0 || resized > 0;
}

/* Every DB checksum of an unpacked DB matches (the rules in the file header). */
static int db_verify(const std::vector<uint8_t>& db, uint32_t dbsize)
{
    int ok = 1;
    if (be32(&db[0x14]) != crc_msb(&db[0], 0x14)) { ok = 0; fprintf(stderr, "  DB header crc differs\n"); }
    const uint32_t ntab = be32(&db[0x10]), base = 0x18 + ntab * 8;
    std::vector<uint32_t> st(ntab);
    for (uint32_t t = 0; t < ntab; t++) st[t] = base + be32(&db[0x18 + t * 8 + 4]);
    std::vector<uint32_t> s2 = st; std::sort(s2.begin(), s2.end());
    for (uint32_t k = 0; k < ntab; k++) {
        const uint32_t cur = s2[k];
        const uint32_t want = k == 0 ? crc_msb(&db[0x18], base - 0x18) : crc_msb(&db[s2[k - 1] + 0x28], cur - (s2[k - 1] + 0x28));
        if (be32(&db[cur]) != want) { ok = 0; fprintf(stderr, "  chain crc of table @0x%X differs\n", cur); }
        if (be32(&db[cur + 0x24]) != crc_msb(&db[cur + 4], 0x20)) { ok = 0; fprintf(stderr, "  header crc of table @0x%X differs\n", cur); }
    }
    if (be32(&db[dbsize - 4]) != crc_msb(&db[s2[ntab - 1] + 0x28], dbsize - 4 - (s2[ntab - 1] + 0x28))) { ok = 0; fprintf(stderr, "  final crc differs\n"); }
    return ok;
}
extern "C" int nhl_db_verify(const uint8_t* p, size_t n)
{
    if (n < 0x20 || p[0] != 'D' || p[1] != 'B' || be32(p + 8) > n) return 0;
    return db_verify(std::vector<uint8_t>(p, p + n), be32(p + 8));
}

/* Recomputes every checksum of an unchanged roster and reports whether they all match:
 * proves the format rules above on a real file (test tool only). */
extern "C" int nhl_roster_verify(const uint8_t* f, size_t n)
{
    std::vector<uint8_t> db; uint32_t dbsize = 0;
    if (!roster_db(f, n, db, dbsize)) return 0;
    int ok = 1;
    if (be32(f + 0x10) != (uint32_t)mz_crc32(MZ_CRC32_INIT, f + 0x1C, n - 0x1C)) { ok = 0; fprintf(stderr, "  crc@0x10 differs\n"); }
    if (be32(f + 0x28) != (crc_msb(f + 0x2C, n - 0x2C) ^ 0xFFFFFFFFu)) { ok = 0; fprintf(stderr, "  crc@0x28 differs\n"); }
    if (!db_verify(db, dbsize)) ok = 0;
    return ok;
}

/* ---- in the game ---------------------------------------------------------------------- */
extern "C" uint8_t* vm_base;
extern "C" {
typedef struct cellSaveData_file_hook {   /* = cellSaveData.h */
    int (*probe)(const unsigned char* head, size_t n);
    int (*transform)(const unsigned char* in, size_t n, int writing, unsigned char** out, size_t* out_n);
    int (*multi)(const unsigned char* head, size_t n);
} cellSaveData_file_hook;
void cellSaveData_set_file_hook(const cellSaveData_file_hook* h);
}


/* EBOOT room table (1.01): 35 {table id, capacity} pairs. Entries the roster fit follows: */
static const uint32_t kRoomJersey = 0x01ACE7D8u;     /* {123, 749}  stockteamjerseys (wgjx) */
static const uint32_t kRoomSched  = 0x01ACE780u;     /* {97, 1291} nhlfutureschedule (byED), {98, 1291}
                                                        nhlschedule (ihmS); 1345 with 32 teams (nhl_t32.cpp) */
static const unsigned kStockCap = 749, kRpcs3Cap = 1000;   /* kRpcs3Cap = the RPCS3 patch's value, and ours up to #376 */
static const unsigned kMoreCap = 10000;                    /* [NHL-376] */
static const unsigned kJerseyPerPackTeam = 4;              /* 2 copied (home / away) + spare */
static const unsigned kStockSched = 1291;
static bool g_hooked = false;

static unsigned room_cap(uint32_t entry) { return be32(vm_base + entry + 4); }

static int hook_probe(const unsigned char* head, size_t n) { return nhl_roster_is_roster(head, n) || is_league_save(head, n); }
static int hook_multi(const unsigned char* head, size_t n) { return is_league_save(head, n); }

/* [NHL local patch #335] the running game's league description (nhl_t32.cpp): widens a league
 * database's fields to it. 1 = ok (widened counts the fields), 0 = not possible / not active. */
int nhl_league_save_widen(std::vector<uint8_t>& db, uint32_t dbsize, int* widened);
extern "C" int nhl_t32_on;   /* nhl_t32.cpp */

/* A league save (all parts joined) as it loads: its database widened to the fields the game now
 * uses (#332 leagues, #333/#335 team ids, 32 teams). A save written before a setting widened a
 * field otherwise reads as damaged. Same size; only the stream region and both CRCs change. */
static int league_save_load(const unsigned char* in, size_t n, unsigned char** out, size_t* out_n)
{
    const uint32_t sec = be32(in + 0x24), clen = (uint32_t)in[0x2C] | (uint32_t)in[0x2D] << 8 | (uint32_t)in[0x2E] << 16 | (uint32_t)in[0x2F] << 24;
    if (sec < 0x100 || (size_t)0x2C + sec > n || clen == 0 || clen + 4 > sec) { printf("[saves] league save: unexpected header, kept\n"); return 0; }
    if (be32(in + 0x10) != (uint32_t)mz_crc32(MZ_CRC32_INIT, in + 0x1C, n - 0x1C)) { printf("[saves] league save: file CRC differs, kept\n"); return 0; }
    std::vector<uint8_t> db((size_t)sec * 4 + 0x100000);
    mz_ulong dlen = (mz_ulong)db.size(), slen = (mz_ulong)clen;
    if (mz_uncompress2(db.data(), &dlen, in + 0x30, &slen) != MZ_OK) { printf("[saves] league save: inflate failed, kept\n"); return 0; }
    db.resize(dlen);
    if (dlen < 0x20 || db[0] != 'D' || db[1] != 'B' || be16(&db[2]) != 0x0008 || be32(&db[8]) > dlen) { printf("[saves] league save: no database, kept\n"); return 0; }
    const uint32_t dbsize = be32(&db[8]);
    /* a 30-team career (leaguestates.value 31 bits; 32 teams = 32) is not a 32-team one with narrow
     * fields: widening it loads a league the 32-team game stalls in (tmplay89, a 10-28 Be a GM autosave) */
    Layout L;
    if (nhl_t32_on && db_layout(db, dbsize, L)) {
        const int ti = db_find(db, L, "WRGI");
        if (ti >= 0) {
            const uint32_t h = L.tabs[ti].start;
            for (uint32_t k = 0; k < db[h + 0x1C]; k++)
                if (memcmp(&db[h + 0x28 + k * 16 + 8], "XfbS", 4) == 0 && be32(&db[h + 0x28 + k * 16 + 12]) < 32) {
                    printf("[saves] league save %.16s: a 30-team save; load it with 32 teams off\n", (const char*)in);
                    fflush(stdout);
                    return 0;
                }
        }
    }
    int widened = 0;
    if (!nhl_league_save_widen(db, dbsize, &widened)) {
        printf("[saves] league save %.16s: not converted (%s)\n", (const char*)in, nhl_roster_last_error);
        return 0;
    }
    if (!widened) return 0;   /* already the game's fields */
    db_fix_crcs(db, dbsize);
    std::vector<uint8_t> comp(mz_compressBound((mz_ulong)db.size()));
    mz_ulong nc = (mz_ulong)comp.size();
    if (mz_compress2(comp.data(), &nc, db.data(), (mz_ulong)db.size(), MZ_DEFAULT_COMPRESSION) != MZ_OK || (uint64_t)nc + 4 > sec) {
        printf("[saves] league save: cannot repack, kept\n"); return 0;
    }
    uint8_t* o = (uint8_t*)malloc(n);
    if (!o) return 0;
    memcpy(o, in, n);
    put_le32(o + 0x2C, (uint32_t)nc);
    memcpy(o + 0x30, comp.data(), nc);
    memset(o + 0x30 + nc, 0, (size_t)sec - 4 - nc);
    put_be32(o + 0x28, crc_msb(o + 0x2C, sec) ^ 0xFFFFFFFFu);
    put_be32(o + 0x10, (uint32_t)mz_crc32(MZ_CRC32_INIT, o + 0x1C, n - 0x1C));
    printf("[saves] league save %.16s: %d field(s) widened to the running game's, stream %u -> %u bytes\n", (const char*)in, widened, clen, (unsigned)nc);
    fflush(stdout);
    *out = o; *out_n = n;
    return 1;
}

/* [NHL local patch #404] The Winter Classic plays four teams of its own ("New York Rangers WC" ...).
 * Many mod rosters moved their players elsewhere to save room, and the game then fills the lineup with
 * blank players: rated 0, number 0, no head, blue equipment. An event team with fewer than 15 players
 * gets the players, numbers and lines of its real club (a player may be on two teams, as with the
 * national teams). Rows left in it are reused. Returns the rows written. */
static const uint32_t kEventTeams[4][2] = { { 216u, 19u }, { 217u, 21u }, { 218u, 23u }, { 219u, 29u } };   /* event slot, club slot */
static int event_teams_fill(std::vector<uint8_t>& db, uint32_t dbsize, bool test_only)
{
    TabRef T, N;
    uint32_t to = 0, tb = 0, ko = 0, kb = 0, no = 0, nb = 0, io = 0, ib = 0;
    if (!tab_ref(db, dbsize, "ulGe", T) || !tab_field(db, T, "BSXd", to, tb) || !tab_field(db, T, "XWot", ko, kb) ||
        !tab_ref(db, dbsize, "ttOk", N) || !tab_field(db, N, "JkmY", no, nb) || !tab_field(db, N, "qEfv", io, ib)) return 0;
    int total = 0;
    for (const auto& ev : kEventTeams) {
        bool named = false;   /* only where the slot still is the event team */
        for (uint32_t r = 0; r < N.cnt && !named; r++) {
            const uint8_t* row = &db[N.rows + (size_t)r * N.recb];
            if (row_get(row, io, ib) != ev[0]) continue;
            const std::string s((const char*)row + no / 8, strnlen((const char*)row + no / 8, nb / 8));
            named = s.size() > 3 && s.compare(s.size() - 3, 3, " WC") == 0;
        }
        if (!named) continue;
        std::vector<uint32_t> have, club;
        for (uint32_t r = 0; r < T.cnt; r++) {
            const uint32_t v = row_get(&db[T.rows + (size_t)r * T.recb], to, tb);
            if (v == ev[0]) have.push_back(r); else if (v == ev[1]) club.push_back(r);
        }
        if (have.size() >= 15 || club.size() < 18 || have.size() > club.size()) continue;
        if (T.cnt + club.size() - have.size() > T.cap) continue;
        if (test_only) return 1;
        for (size_t i = 0; i < club.size(); i++) {
            const uint32_t at = i < have.size() ? have[i] : T.cnt++;
            uint8_t* d = &db[T.rows + (size_t)at * T.recb];
            memcpy(d, &db[T.rows + (size_t)club[i] * T.recb], T.recb);
            row_put(d, to, tb, ev[0]);
            row_put(d, ko, kb, row_get(d, ko, kb) + (ev[0] - ev[1]) * 40u);
            total++;
        }
        printf("[roster] Winter Classic team %u had %zu players: filled from club %u (%zu)\n", ev[0], have.size(), ev[1], club.size());
    }
    if (total) put_be16(&db[T.h + 0x16], (uint16_t)T.cnt);
    return total;
}

/* load: fit the jersey and schedule tables to the running game (tables whose rows don't fit
 * are left, and the game then calls the roster damaged as before). save: jerseys back to
 * stock when they fit, so the file still loads on RPCS3 / a PS3. */
static int hook_transform(const unsigned char* in, size_t n, int writing, unsigned char** out, size_t* out_n)
{
    const char* const what = writing ? "save" : "load";
    if (is_league_save(in, n)) return writing ? 0 : league_save_load(in, n, out, out_n);   /* #335 */
    unsigned cap = 0, cnt = 0;
    if (n < 0x30 || !nhl_roster_jersey_info(in, n, &cap, &cnt)) {
        printf("[roster] %s: not resized (%s)\n", what, nhl_roster_last_error);
        return 0;
    }
    if (writing && n != (size_t)0x2C + be32(in + 0x24)) return 0;   /* only a whole file */
    bool events = false;   /* [#404] */
    if (!writing) {   /* [NHL-337] the roster as loaded, for tools/nhl_equipment_ini.py (the game plays this, not nhlng.db) */
        std::vector<uint8_t> raw; uint32_t rs = 0;
        std::error_code ec;
        const std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / "NHLLegacy_t32";
        const bool got = roster_db(in, n, raw, rs) && rs <= raw.size();
        events = got && event_teams_fill(raw, rs, true) > 0;
        if (!ec && got) {
            std::filesystem::create_directories(dir, ec);
            if (FILE* f = fopen((dir / "roster_loaded.db").string().c_str(), "wb")) { fwrite(raw.data(), 1, rs, f); fclose(f); }
            if (!nhl_roster_names) editor_lists(raw, rs);   /* [NHL-375] else below, with the names the game plays with */
        }
    }
    const char* names[3] = { "wgjx", "ihmS", "byED" };
    unsigned caps[3];
    const int k = 3;
    if (writing) {   /* back to the stock rooms where the rows fit (a 32-team calendar keeps 1345) */
        /* [NHL-376] else the RPCS3 patch's room, so rosters up to 1000 jerseys stay as before */
        caps[0] = cap > kStockCap && cnt <= kStockCap ? kStockCap : cap > kRpcs3Cap && cnt <= kRpcs3Cap ? kRpcs3Cap : cap;
        for (int i = 1; i < 3; i++) {
            unsigned c = 0, r = 0;
            nhl_roster_table_info(in, n, names[i], &c, &r);
            caps[i] = c > kStockSched && r <= kStockSched ? kStockSched : c;
        }
    } else { caps[0] = room_cap(kRoomJersey); caps[1] = room_cap(kRoomSched + 8); caps[2] = room_cap(kRoomSched); }
    if (events || (!writing && (nhl_roster_convert || nhl_roster_names || !g_pack_equip.empty() || !g_pack_jerseys.empty() || !g_team_edits.empty())) ||
        (writing && (nhl_roster_save32 || !g_jer_added.empty())) || nhl_more_leagues || nhl_more_teams || nhl_equip_more || (!writing && nhl_stock_edits)) {   /* [#330-#333] fit, league
                                                                         fields, stock team names, the season converter */
        std::vector<uint8_t> db; uint32_t dbsize = 0;
        if (!roster_db(in, n, db, dbsize)) { printf("[roster] %s: not converted (%s)\n", what, nhl_roster_last_error); return 0; }
        int changed = 0, failed = 0;
        for (int i = 0; i < k; i++) {
            if (db_resize_table(db, dbsize, names[i], caps[i])) changed = 1;
            else if (strcmp(nhl_roster_last_error, "already that size") != 0) {
                failed++;
                printf("[roster]   table %.4s -> %u: %s\n", names[i], caps[i], nhl_roster_last_error);
            }
        }
        if (writing) {
            if (pack_new_jerseys_strip(db, dbsize) > 0) changed = 1;   /* [NHL-384] added again on every load */
            if (nhl_roster_save32 && nhl_roster_save32(db, dbsize) > 0) changed = 1;   /* [#355] */
            if (nhl_more_leagues && nhl_leagues_save(db, dbsize) > 0) changed = 1;
            if (nhl_more_teams && nhl_teams_save(db, dbsize) > 0) changed = 1;
            TabRef E;   /* [NHL-377] rows past the stock room are glove / helmet blocks' own, added again on every load */
            if (nhl_equip_more && !nhl_more_teams && tab_ref(db, dbsize, "vbHh", E) && E.cap > kEquipStockCap) {
                if (E.cnt > kEquipStockCap) put_be16(&db[E.h + 0x16], (uint16_t)kEquipStockCap);
                if (db_resize_table(db, dbsize, "vbHh", kEquipStockCap)) changed = 1;
                else printf("[roster] save: equipment table kept at %u rows (%s)\n", E.cap, nhl_roster_last_error);
            }
        } else {
            if (nhl_more_leagues && nhl_leagues_load(db, dbsize) > 0) changed = 1;
            if (nhl_roster_names && nhl_roster_names(db, dbsize) > 0) changed = 1;
            if (nhl_roster_names) editor_lists(db, dbsize);
            if (nhl_roster_convert && nhl_roster_convert(db, dbsize) > 0) changed = 1;
            if (nhl_more_teams && nhl_teams_load(db, dbsize) > 0) changed = 1;   /* last: the others expect 8-bit team ids */
            else if (!nhl_more_teams) {   /* [NHL-337] glove / helmet keys without a team pack */
                if (nhl_equip_more && db_resize_table(db, dbsize, "vbHh", nhl_equip_cap)) changed = 1;   /* [NHL-377] */
                if (pack_new_jerseys(db, dbsize) > 0) changed = 1;   /* [NHL-384] */
                if (pack_equip_apply(db, dbsize) > 0) changed = 1;
                if (pack_team_fields(db, dbsize) > 0) changed = 1;   /* [NHL-377] the game's own teams: arena, sounds, pictures */
            }
            stock_edit_arts(db, dbsize);
            pack_jersey_names(db, dbsize);   /* [NHL-338] after the packs: their jerseys' art ids are final */
            if (team_edits_apply(db, dbsize) > 0) changed = 1;   /* [NHL-339] team blocks, pack team colours */
            if (events && event_teams_fill(db, dbsize, false) > 0) changed = 1;   /* [#404] */
        }
        uint8_t* o = nullptr; size_t on = 0;
        if (!changed) { printf("[roster] %s: %u jerseys, %u slots, kept\n", what, cnt, cap); return 0; }
        if (!nhlr_pack(in, db, dbsize, &o, &on)) { printf("[roster] %s: cannot pack (%s), kept\n", what, nhl_roster_last_error); return 0; }
        printf("[roster] %s: %u jerseys, slots %u -> %u, %zu -> %zu bytes%s\n", what, cnt, cap, caps[0], n, on,
               failed ? " (some tables kept, see above)" : "");
        *out = o; *out_n = on;
        return 1;
    }
    uint8_t* o = nullptr; size_t on = 0; int failed = 0;
    if (!nhl_roster_resize(in, n, names, caps, k, &o, &on, &failed)) {
        printf("[roster] %s: %u jerseys, %u slots, kept%s\n", what, cnt, cap, failed ? " (see above)" : "");
        return 0;
    }
    printf("[roster] %s: %u jerseys, slots %u -> %u, %zu -> %zu bytes%s\n", what, cnt, cap, caps[0], n, on,
           failed ? " (some tables kept, see above)" : "");
    *out = o; *out_n = on;
    return 1;
}

/* Boot: raise the jersey capacity (setting [game] jersey_cap, env NHL_JERSEY_CAP, default on)
 * and install the roster fit. NHL_SCHEDULE_ROWS=<n> (test): NHL schedule tables to n rows
 * (1345 loads Puck Peak 32-team rosters; their other changes still need the 32-team code). */
extern "C" void nhl_roster_boot(void)
{
    const char* e = getenv("NHL_JERSEY_CAP");
    const bool on = !e || *e != '0';
    const uint32_t id = be32(vm_base + kRoomJersey), cap = room_cap(kRoomJersey);
    const uint32_t s1 = be32(vm_base + kRoomSched), s2 = be32(vm_base + kRoomSched + 8);
    if (id != 123 || cap != kStockCap || s1 != 97 || s2 != 98) {
        printf("[boot] more jersey slots: unexpected room table {%u, %u} {%u, %u}, left as is\n", id, cap, s1, s2);
        return;   /* not the 1.01 program: no resizing either */
    }
    /* team packs (nhl_teampacks_boot ran first): each pack team adds its home / away jerseys, so
     * the room grows with them (KHL + Example League on a 32-team roster: 877 + 78) */
    if (on) put_be32(vm_base + kRoomJersey + 4, kMoreCap + kJerseyPerPackTeam * (unsigned)g_pack_teams.size());
    if (const char* s = getenv("NHL_SCHEDULE_ROWS")) {
        const unsigned rows = (unsigned)strtoul(s, nullptr, 10);
        if (rows >= 1291 && rows <= 4000) {
            put_be32(vm_base + kRoomSched + 4, rows); put_be32(vm_base + kRoomSched + 12, rows);
            printf("[boot] NHL schedule rows: %u (test)\n", rows);
        }
    }
    if (nhl_arena_cap > kArenaStockCap) {   /* [NHL-375] */
        if (be32(vm_base + kRoomArena) == 16 && room_cap(kRoomArena) == kArenaStockCap) put_be32(vm_base + kRoomArena + 4, nhl_arena_cap);
        else { printf("[boot] team packs: arena room table {%u, %u} not as expected, no arenas of their own\n", be32(vm_base + kRoomArena), room_cap(kRoomArena)); nhl_arena_cap = kArenaStockCap; }
    }
    if (!g_hooked) {
        static const cellSaveData_file_hook h = { hook_probe, hook_transform, hook_multi };
        cellSaveData_set_file_hook(&h);
        g_hooked = true;
    }
    printf("[boot] jersey slots: %u%s\n", room_cap(kRoomJersey), on ? " (more jersey slots on)" : "");
}
