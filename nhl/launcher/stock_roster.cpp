// The game's built-in roster as a roster save: see stock_roster.h. The DB / EB / checksum code is
// the NHL 14 port's launcher (legacy_roster.cpp), trimmed to what this needs.
#include "stock_roster.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>

#include "miniz.h"
#include "legacy_roster_layout.h"

namespace fs = std::filesystem;

namespace {

uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

// The DB's checksum: CRC-32 poly 0x04C11DB7, MSB first, init ~0, no final xor.
uint32_t crc_msb(const uint8_t* p, size_t n)
{
    static uint32_t T[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = i << 24;
            for (int k = 0; k < 8; k++) v = v & 0x80000000u ? (v << 1) ^ 0x04C11DB7u : v << 1;
            T[i] = v;
        }
        init = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = (c << 8) ^ T[((c >> 24) ^ p[i]) & 0xFF];
    return c;
}

struct Table {
    std::string name;
    size_t start = 0, rows_at = 0;
    uint32_t recb = 0, nf = 0;
    uint16_t cap = 0, cnt = 0;
};
struct Db {
    std::vector<uint8_t> d;
    uint32_t n = 0;
    std::vector<Table> t;
    std::map<std::string, size_t> by;
    const Table* find(const std::string& name) const
    {
        auto it = by.find(name);
        return it == by.end() ? nullptr : &t[it->second];
    }
};

bool parse_db(Db& db)
{
    const std::vector<uint8_t>& d = db.d;
    if (d.size() < 0x18 || d[0] != 'D' || d[1] != 'B') return false;
    db.n = be32(&d[0x10]);
    if (db.n == 0 || db.n > 4096 || 0x18 + (size_t)db.n * 8 > d.size()) return false;
    for (uint32_t i = 0; i < db.n; i++) {
        Table t;
        t.name.assign((const char*)&d[0x18 + 8 * i], 4);
        t.start = 0x18 + (size_t)db.n * 8 + be32(&d[0x1C + 8 * i]);
        if (t.start + 0x28 > d.size()) return false;
        const uint8_t* h = &d[t.start];
        t.recb = be32(h + 8);
        t.cap = be16(h + 0x14);
        t.cnt = be16(h + 0x16);
        t.nf = h[0x1C];
        t.rows_at = t.start + 0x28 + (size_t)t.nf * 16;
        if (t.cnt > t.cap || t.rows_at + (size_t)t.cap * t.recb > d.size()) return false;
        db.by[t.name] = db.t.size();
        db.t.push_back(std::move(t));
    }
    return true;
}

bool same_fields(const Db& a, const Table& ta, const Db& b, const Table& tb)
{
    return ta.nf == tb.nf && memcmp(&a.d[ta.start + 0x28], &b.d[tb.start + 0x28], (size_t)ta.nf * 16) == 0;
}

bool inflate_all(const uint8_t* src, size_t n, std::vector<uint8_t>& out, size_t guess)
{
    for (size_t cap = std::max<size_t>(guess, 1 << 20); cap <= (64u << 20); cap *= 2) {
        out.resize(cap);
        mz_ulong len = (mz_ulong)cap;
        const int r = mz_uncompress(out.data(), &len, src, (mz_ulong)n);
        if (r == MZ_OK) { out.resize(len); return true; }
        if (r != MZ_BUF_ERROR) return false;
    }
    return false;
}

// db/nhlng.db of an EB archive (stored raw in cacheboot.big)
bool read_nhlng(const std::vector<fs::path>& bigs, std::vector<uint8_t>& out)
{
    for (const fs::path& big : bigs) {
        FILE* f = _wfopen(big.c_str(), L"rb");
        if (!f) continue;
        uint8_t h[0x30];
        bool ok = fread(h, 1, sizeof h, f) == sizeof h && h[0] == 'E' && h[1] == 'B';
        if (ok) {
            const uint32_t cnt = be32(h + 4), tbl = be32(h + 12), nlen = h[20];
            std::vector<uint8_t> ents((size_t)cnt * 16), names((size_t)cnt * nlen);
            ok = cnt < (1u << 20) && nlen > 2 && _fseeki64(f, 0x30, SEEK_SET) == 0 && fread(ents.data(), 1, ents.size(), f) == ents.size() &&
                 _fseeki64(f, tbl, SEEK_SET) == 0 && fread(names.data(), 1, names.size(), f) == names.size();
            for (uint32_t i = 0; ok && i < cnt; i++) {
                const char* nm = (const char*)&names[(size_t)i * nlen + 2];   // u16 folder index, then the file name
                std::string s(nm, strnlen(nm, nlen - 2));
                for (char& c : s) c = (char)tolower((unsigned char)c);
                if (s != "nhlng.db") continue;
                out.resize(be32(&ents[(size_t)i * 16 + 8]));
                const bool got = _fseeki64(f, (int64_t)be32(&ents[(size_t)i * 16]) * 16, SEEK_SET) == 0 &&
                                 fread(out.data(), 1, out.size(), f) == out.size();
                fclose(f);
                if (got && out.size() > 2 && out[0] == 'D' && out[1] == 'B') return true;
                f = nullptr;
                break;
            }
        }
        if (f) fclose(f);
    }
    return false;
}

}  // namespace

std::string stock_roster_save(const std::vector<fs::path>& nhlng_bigs, std::vector<uint8_t>& out)
{
    std::vector<uint8_t> lay;
    if (!inflate_all(kNhlLegacyRosterLayoutZ, sizeof kNhlLegacyRosterLayoutZ, lay, kNhlLegacyRosterLayoutSize) ||
        lay.size() != kNhlLegacyRosterLayoutSize)
        return "internal: bad roster layout";
    Db T;
    T.d.assign(lay.begin() + 0x2C, lay.end());
    if (!parse_db(T)) return "internal: bad roster layout";
    const uint32_t dbsize = be32(&T.d[8]);
    if ((size_t)dbsize + 4 != T.d.size()) return "internal: bad roster layout size";
    Db N;
    if (!read_nhlng(nhlng_bigs, N.d) || !parse_db(N)) return "cannot read the game's built-in roster (nhlng.db in cacheboot.big)";
    std::vector<uint8_t>& db = T.d;
    for (const Table& t : T.t) {
        const Table* n = N.find(t.name);
        if (!n || n->recb != t.recb || !same_fields(T, t, N, *n) || n->cnt > t.cap)
            return "the game's built-in roster does not match the roster layout (table " + t.name + ")";
        memcpy(&db[t.rows_at], &N.d[n->rows_at], (size_t)n->cnt * t.recb);
        put16(&db[t.start + 0x16], n->cnt);
    }
    // checksums (= db_fix_crcs in the game's nhl_roster.cpp)
    std::vector<const Table*> order;
    for (const Table& t : T.t) order.push_back(&t);
    std::sort(order.begin(), order.end(), [](const Table* a, const Table* b) { return a->start < b->start; });
    for (const Table* t : order) put32(&db[t->start + 0x24], crc_msb(&db[t->start + 4], 0x20));
    put32(&db[0x14], crc_msb(&db[0], 0x14));
    const size_t base = 0x18 + (size_t)T.n * 8;
    for (size_t k = 0; k < order.size(); k++) {
        const size_t from = k == 0 ? 0x18 : order[k - 1]->start + 0x28, to = k == 0 ? base : order[k]->start;
        put32(&db[order[k]->start], crc_msb(&db[from], to - from));
    }
    const size_t last = order.back()->start + 0x28;
    put32(&db[dbsize - 4], crc_msb(&db[last], dbsize - 4 - last));

    // pack (= roster_pack): header from the layout, zlib DB, section size, checksums
    const size_t sec = (size_t)dbsize + 4;
    std::vector<uint8_t> comp(mz_compressBound((mz_ulong)sec));
    mz_ulong clen = (mz_ulong)comp.size();
    if (mz_compress2(comp.data(), &clen, db.data(), (mz_ulong)sec, 6) != MZ_OK || clen + 4 > sec)
        return "the roster does not fit the save";
    out.assign(0x2C + sec, 0);
    memcpy(out.data(), lay.data(), 0x2C);
    put32(&out[0x24], (uint32_t)sec);
    out[0x2C] = (uint8_t)clen; out[0x2D] = (uint8_t)(clen >> 8); out[0x2E] = (uint8_t)(clen >> 16); out[0x2F] = (uint8_t)(clen >> 24);
    memcpy(&out[0x30], comp.data(), clen);
    put32(&out[0x28], crc_msb(&out[0x2C], out.size() - 0x2C) ^ 0xFFFFFFFFu);
    put32(&out[0x10], (uint32_t)mz_crc32(MZ_CRC32_INIT, &out[0x1C], out.size() - 0x1C));
    return "";
}

int roster_has_32_teams(const fs::path& sys_data)
{
    std::vector<uint8_t> f;
    if (FILE* fp = _wfopen(sys_data.c_str(), L"rb")) {
        fseek(fp, 0, SEEK_END);
        const long n = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        f.resize(n > 0 ? (size_t)n : 0);
        if (!f.empty() && fread(f.data(), 1, f.size(), fp) != f.size()) f.clear();
        fclose(fp);
    }
    if (f.size() < 0x32) return -1;
    const size_t clen = (size_t)f[0x2C] | (size_t)f[0x2D] << 8 | (size_t)f[0x2E] << 16 | (size_t)f[0x2F] << 24;
    Db D;
    if (clen == 0 || clen > f.size() - 0x30 || !inflate_all(&f[0x30], clen, D.d, f.size()) || !parse_db(D)) return -1;

    struct Field { uint32_t off = 0, bits = 0; };
    auto field = [&](const Table& t, const char* name) {
        for (uint32_t k = 0; k < t.nf; k++) {
            const uint8_t* p = &D.d[t.start + 0x28 + (size_t)k * 16];
            if (memcmp(p + 8, name, 4) == 0) return Field{ be32(p + 4), be32(p + 12) };
        }
        return Field{};
    };
    const Table *teams = D.find("ttOk"), *players = D.find("cPbu");
    if (!teams || !players) return -1;
    if (field(*players, "WBbd").bits >= 6) return 1;   // the 32-team game's own saves
    const Field on = field(*teams, "NYKk"), abbr = field(*teams, "nnsx"), art = field(*teams, "RPbr"), full = field(*teams, "JkmY");
    for (const Field& x : { on, abbr, art, full })
        if (x.bits == 0 || (size_t)x.off + x.bits > (size_t)teams->recb * 8) return -1;
    auto str = [&](uint32_t r, Field x) {
        const char* p = (const char*)&D.d[teams->rows_at + (size_t)r * teams->recb + x.off / 8];
        return std::string(p, strnlen(p, x.bits / 8));
    };
    bool cv = false, hn = false;
    for (uint32_t r = 222; r < std::min<uint32_t>(252, teams->cnt); r++) {
        const uint8_t* row = &D.d[teams->rows_at + (size_t)r * teams->recb];
        bool used = false;
        for (uint32_t b = on.off; b < on.off + on.bits; b++) used |= (row[b >> 3] >> (7 - (b & 7))) & 1;
        if (!used) continue;
        const std::string a = str(r, abbr), g = str(r, art), n = str(r, full);
        auto is = [&](const char* x) { return a == x || g == x; };
        auto has = [&](const char* x) { return n.find(x) != std::string::npos; };
        cv |= is("CV") || is("CVF") || is("CVB") || has("Firebirds") || has("Coachella");
        hn |= is("HEN") || is("HSK") || has("Silver Knights") || has("Henderson");
    }
    return cv && hn ? 1 : 0;
}
