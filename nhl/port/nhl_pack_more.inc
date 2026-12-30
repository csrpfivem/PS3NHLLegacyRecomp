/* [NHL-375] Team packs, second generation: everything a stock league / team / player has that a pack could not
 * set. Included by nhl_roster.cpp in four places (NHL_PACK_PART 1..4), so the three ports share this file.
 *
 *   part 1  what a pack says: leagues, the extra team / player keys, picture files, automatic ids
 *   part 2  art made on demand from the pack's pictures (logos, league logo, portraits, ice), nhl_pack_art.cpp
 *   part 3  Season: the league's own schedule, playoff series length; ice lines and ice spots
 *   part 4  the roster: team fields, arenas, players' faces / portraits / gear / commentary; the editor's lists
 *
 * A pack = teampacks/<name>.ini (+ .csv), its pictures in teampacks/<name>/, or everything in one folder
 * teampacks/<Name>/ (pack.ini, players.csv, schedule.csv, logos/ ...). Ids nobody has to know (league id, team
 * slot, art id, portrait ids) are picked here and remembered in <user>/gamedata/teampack_ids.txt, so rosters and
 * Season saves keep matching. */

/* ==== part 1 ======================================================================================== */
#if NHL_PACK_PART == 1
#undef NHL_PACK_PART

namespace t32 { bool eb_read(const std::string& big, const char* want, std::vector<uint8_t>& out); }   /* nhl_t32.cpp */
extern "C" uint8_t* vm_base;
bool nhl_t32_stock_db(std::vector<uint8_t>& db);   /* nhl_t32.cpp: the game's own nhlng.db */
extern "C" int nhl_t32_on, nhl_t32_k;

typedef std::filesystem::path FsPath;
/* A path as UTF-8 text, the game's code page (app.manifest); path::string() throws on names it cannot turn */
static std::string path_text(const FsPath& p) { const auto u = p.u8string(); return std::string((const char*)u.data(), u.size()); }
static FsPath g_packs_dir;   /* ...USRDIR/teampacks */
static std::string lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
static bool all_digits(const std::string& s) { return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos; }
static bool is_pic_name(const std::string& v)
{
    const size_t d = v.rfind('.');
    if (d == std::string::npos) return false;
    const std::string x = lower(v.substr(d));
    return x == ".png" || x == ".jpg" || x == ".jpeg" || x == ".bmp";
}
/* <dir>/<stem>.png / .jpg ..., "" = none */
static FsPath pic_find(const FsPath& dir, const std::string& stem)
{
    std::error_code ec;
    if (dir.empty() || stem.empty() || stem.find_first_of("<>:\"|?*") != std::string::npos) return FsPath();
    for (const char* x : { ".png", ".jpg", ".jpeg", ".bmp" }) {
        const FsPath p = dir / std::filesystem::u8path(stem + x);
        if (std::filesystem::is_regular_file(p, ec)) return p;
    }
    return FsPath();
}
/* A picture named in a pack: "logos/x.png", or "x.png" in the pack's folder or its `sub` folder */
static FsPath pic_named(const FsPath& dir, const char* sub, const std::string& v)
{
    std::error_code ec;
    if (v.find("..") != std::string::npos || v.find(':') != std::string::npos) return FsPath();   /* only the pack's own folder */
    const FsPath a = dir / std::filesystem::u8path(v), b = dir / sub / std::filesystem::u8path(v);
    if (std::filesystem::is_regular_file(a, ec)) return a;
    return std::filesystem::is_regular_file(b, ec) ? b : FsPath();
}

/* One csv line; a cell may be quoted */
static std::vector<std::string> csv_cells(const std::string& l, char sep)
{
    std::vector<std::string> c(1);
    bool q = false;
    for (size_t i = 0; i < l.size(); i++) {
        if (l[i] == '"') { if (q && i + 1 < l.size() && l[i + 1] == '"') { c.back() += '"'; i++; } else q = !q; }
        else if (l[i] == sep && !q) c.push_back("");
        else c.back() += l[i];
    }
    for (auto& x : c) x = trim(x);
    return c;
}
static const std::string* pex(const PackPlayer& p, const char* k) { for (const auto& e : p.ex) if (e.first == k && !e.second.empty()) return &e.second; return nullptr; }
/* The player's line is for this team: its abbreviation; two packs with the same one: the pack the file is in */
static bool pack_player_of(const PackPlayer& p, const PackTeam& t)
{
    if (_stricmp(p.team.c_str(), t.uabbr.c_str()) != 0) return false;
    if (p.sub.empty() || p.sub == t.sub) return true;
    for (const auto& o : g_pack_teams) if (o.sub == p.sub && _stricmp(o.uabbr.c_str(), p.team.c_str()) == 0) return false;
    return true;
}

/* One [league] block */
struct PackLeague {
    std::string file, sub, name;
    FsPath dir, logo, lines_pic, spot_pic[16], sched;
    bool stock = false;
    int uid = 0, id = 0;                                   /* the id the pack says (0 = pick one), the one it got */
    int ads = -1, lines = -1, spot[16];                    /* spots: centre 0-3, blue line 4-5, faceoff 6-9, goal line 10-13, behind the nets 14-15; -1 = as the league the ads come from */
    int games = 0, g_div = -1, g_conf = -1, g_other = -1;  /* games a team plays; against each division / conference / other team */
    int first = -1, last = -1;                             /* season days after 1 September */
    int series = -1, po_teams = -1, po_type = -1;                        /* the Season menu's values: 0..3 = best of 1 / 3 / 5 / 7 */
    PackLeague() { for (int& s : spot) s = -1; }
};
static std::vector<PackLeague> g_leagues;
/* [NHL-377] [AHL League] = the rink and logo of one of the game's own leagues (id = the game's, 0..15) */
static std::vector<PackLeague> g_stock_leagues;
static const PackLeague* stock_league_block(int id) { for (const auto& l : g_stock_leagues) if (l.id == id) return &l; return nullptr; }
extern "C" int nhl_stock_edits;   /* blocks for the game's own teams / leagues: the picture override is needed without a pack team too */
static std::vector<PackLeague*> all_leagues();
static const PackLeague* pack_league(int id) { for (const auto& l : g_leagues) if (l.id == id && l.id >= 22) return &l; return nullptr; }

/* a stock league by name, for ice_ads = (0 NHL .. 15); -1 = not one */
static int stock_league(const std::string& v)
{
    enum { J = NHL_PACK_SPOTS == 76 ? 9 : 8 };   /* [382] the juniors: 9-11 in Legacy, 8-10 in NHL 15 and 14 */
    static const struct { const char* n; int id; } k[] = { {"nhl", 0}, {"ahl", 1}, {"shl", 2}, {"liiga", 3}, {"del", 4}, {"extraliga", 5}, {"czech", 5},
        {"national league", 6}, {"swiss", 6}, {"nla", 6}, {"ohl", J}, {"qmjhl", J + 1}, {"lhjmq", J + 1}, {"whl", J + 2} };
    if (all_digits(v)) return atoi(v.c_str());
    for (const auto& e : k) if (lower(v) == e.n) return e.id;
    return -1;
}
static std::vector<PackLeague*> all_leagues() { std::vector<PackLeague*> v; for (auto& l : g_leagues) v.push_back(&l); for (auto& l : g_stock_leagues) v.push_back(&l); return v; }
/* "nhl league" -> its id, -1 = not such a header */
static int stock_league_header(const std::string& sec)
{
    const size_t n = sec.size();
    return n > 7 && sec.compare(n - 7, 7, " league") == 0 ? stock_league(trim(sec.substr(0, n - 7))) : -1;
}
/* two blocks for one league (two mods): what the later one sets wins */
static void stock_league_add(const PackLeague& n)
{
    for (auto& l : g_stock_leagues) if (l.id == n.id) {
        if (!n.logo.empty()) l.logo = n.logo;
        if (n.lines >= 0 || !n.lines_pic.empty()) { l.lines = n.lines; l.lines_pic = n.lines_pic; }
        for (int i = 0; i < 16; i++) if (n.spot[i] >= 0 || !n.spot_pic[i].empty()) { l.spot[i] = n.spot[i]; l.spot_pic[i] = n.spot_pic[i]; }
        return;
    }
    g_stock_leagues.push_back(n);
}
/* "2026-10-03", "10-03", "10/3" or "Oct 3" -> days after 1 September (1 Sep .. 15 Apr), -1 = not a date */
static const int kSeasonLen[8] = { 30, 31, 30, 31, 31, 28, 31, 30 }, kSeasonMon[8] = { 8, 9, 10, 11, 0, 1, 2, 3 };   /* Sep .. Apr */
static int season_day(const std::string& v)
{
    int y = 0, m = 0, d = 0;
    char mn[16] = "";
    if (sscanf(v.c_str(), "%d-%d-%d", &y, &m, &d) != 3 && sscanf(v.c_str(), "%d-%d", &m, &d) != 2 && sscanf(v.c_str(), "%d/%d", &m, &d) != 2) {
        m = 0;
        if (sscanf(v.c_str(), "%15[A-Za-z]%*[ .]%d", mn, &d) != 2 && sscanf(v.c_str(), "%d%*[ .]%15[A-Za-z]", &d, mn) != 2) return -1;
        static const char* const N[12] = { "jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec" };
        for (int i = 0; i < 12; i++) if (_strnicmp(mn, N[i], 3) == 0) m = i + 1;
    }
    int at = 0;
    for (int i = 0; i < 8; i++) {
        if (kSeasonMon[i] == m - 1) { at += d - 1; return d >= 1 && d <= kSeasonLen[i] && at <= 226 ? at : -1; }   /* 226 = 15 April */
        at += kSeasonLen[i];
    }
    return -1;
}

static void league_key(PackLeague& L, const std::string& k, const std::string& v, const std::string& fname)
{
    const int n = atoi(v.c_str());
    const auto bad = [&](const char* what) { printf("[teams] pack %s: [league] %s = '%s': %s\n", fname.c_str(), k.c_str(), v.c_str(), what); };
    if (v.empty()) return;
    if (L.stock && k != "logo" && k.find("_ad") == std::string::npos && k != "ice_lines") { bad("one of the game's own leagues takes logo, ice_lines and the ads on the ice"); return; }
    if (L.stock && (k == "ice_ads" || k == "iceads")) { bad("ice_ads is for a pack's league"); return; }
    /* a spot group: a number of the game's own ads (0 = nothing there), or a picture */
    const auto spots = [&](int a, int b) {
        FsPath p; int id = -1;
        if (is_pic_name(v)) { p = pic_named(L.dir, "ice", v); if (p.empty()) { bad("no such picture in the pack's folder"); return; } }
        else if (lower(v) == "none") id = 0;
        else if (all_digits(v) && (n <= NHL_PACK_SPOTS || n == 99)) id = n;
        else { printf("[teams] pack %s: ice ad numbers go from 1 to %d here (0 = none)\n", fname.c_str(), NHL_PACK_SPOTS); bad("an ice ad number or a picture"); return; }
        for (int i = a; i <= b; i++) { L.spot[i] = id; L.spot_pic[i] = p; }
    };
    if (k == "id") { if (n >= 22 && n <= 31) L.uid = n; else bad("a new league's id is 22-31 (leave it out to have one picked)"); }
    else if (k == "name") L.name = v.substr(0, 30);
    else if (k == "ice_ads" || k == "iceads") { const int s = stock_league(v); if (s >= 0 && s <= 15) L.ads = s; else bad("a stock league: NHL, AHL, SHL, Liiga, DEL, Extraliga, Swiss, OHL, QMJHL, WHL or 0-15"); }
    else if (k == "logo") { L.logo = pic_named(L.dir, "logos", v); if (L.logo.empty()) bad("no such picture in the pack's folder"); }
    else if (k == "ice_lines") {
        static const struct { const char* n; int id; } K[] = { {"nhl", 0}, {"european", 1}, {"iihf", 1}, {"european trapezoid", 2}, {"white", 3}, {"swiss", 4}, {"blue", 5} };
        if (is_pic_name(v)) { L.lines_pic = pic_named(L.dir, "ice", v); if (L.lines_pic.empty()) bad("no such picture in the pack's folder"); }
        else if (all_digits(v) && n <= 5) L.lines = n;
        else { for (const auto& e : K) if (lower(v) == e.n) L.lines = e.id; if (L.lines < 0) bad("nhl, european, european trapezoid, white, swiss, blue, 0-5 or a picture"); }
    }
    else if (k == "center_ads" || k == "centre_ads") spots(0, 3);
    else if (k == "blueline_ads") spots(4, 5);
    else if (k == "faceoff_ads") spots(6, 9);
    else if (k == "goalline_ads") spots(10, 13);
    else if (k.compare(0, 11, "goalline_ad") == 0 && k.size() == 12 && k[11] >= '1' && k[11] <= '4') spots(10 + k[11] - '1', 10 + k[11] - '1');
    else if (k == "net_ads") spots(14, 15);
    else if (k == "net_ad1" || k == "net_ad2") spots(14 + k[6] - '1', 14 + k[6] - '1');
    else if ((k.compare(0, 9, "center_ad") == 0 || k.compare(0, 9, "centre_ad") == 0) && k.size() == 10 && k[9] >= '1' && k[9] <= '4') spots(k[9] - '1', k[9] - '1');
    else if (k.compare(0, 11, "blueline_ad") == 0 && k.size() == 12 && (k[11] == '1' || k[11] == '2')) spots(4 + k[11] - '1', 4 + k[11] - '1');
    else if (k.compare(0, 10, "faceoff_ad") == 0 && k.size() == 11 && k[10] >= '1' && k[10] <= '4') spots(6 + k[10] - '1', 6 + k[10] - '1');
    else if (k == "games") { if (n >= 2 && n <= 162) L.games = n; else bad("2-162 games a team"); }
    else if (k == "games_division" || k == "games_conference" || k == "games_other") {
        if (!all_digits(v) || n > 20) bad("0-20 games against each of those teams");
        else (k == "games_division" ? L.g_div : k == "games_conference" ? L.g_conf : L.g_other) = n;
    }
    else if (k == "season_start" || k == "season_end") { const int d = season_day(v); if (d < 0) bad("a date from Sep 1 to Apr 15, like Oct 3"); else (k == "season_start" ? L.first : L.last) = d; }
    else if (k == "schedule") {
        std::error_code ec;
        const FsPath a = L.dir / std::filesystem::u8path(v), b = g_packs_dir / std::filesystem::u8path(v);
        if (v.find("..") != std::string::npos || v.find(':') != std::string::npos) bad("a file in the pack's folder");
        else if (std::filesystem::is_regular_file(a, ec)) L.sched = a;
        else if (std::filesystem::is_regular_file(b, ec)) L.sched = b;
        else bad("no such file");
    }
    else if (k == "playoff_series") {
        const std::string x = lower(v); const size_t p = x.find_first_of("1357");
        if (p == std::string::npos) bad("1, 3, 5 or 7 (best of)"); else L.series = (x[p] - '1') / 2;
    }
    else if (k == "playoff_teams") { if (n == 2 || n == 4 || n == 8 || n == 16) L.po_teams = n; else bad("2, 4, 8 or 16"); }
    else if (k == "playoff_format") {   /* the game's own bracket types */
        const std::string x = lower(v);
        if (x.compare(0, 3, "div") == 0 || x == "nhl") L.po_type = 8; else if (x.compare(0, 4, "conf") == 0) L.po_type = 1; else if (x.compare(0, 6, "league") == 0) L.po_type = 3;
        else bad("division, conference or league");
    }
    else bad("not a [league] key");
}

/* ---- [NHL-384] jerseys ---- */
struct JerArt { uint32_t s = 0, a = 0, v = 0, fs = 0, fa = 0, fv = 0; bool nw = false; JerseyPics pics; };   /* a jersey the packs draw on; nw = added, a copy of fs_fa_fv */
static std::vector<JerArt> g_jer_art;
static std::recursive_mutex g_jer_mu;
struct JerAdded { uint32_t slot, s, a, v; bool equip; };   /* the rows this load added: a save leaves them out */
static std::vector<JerAdded> g_jer_added;
static unsigned jersey_equip_room() { unsigned n = 0; for (const auto& e : g_pack_jerseys) if (e.nwno) n += 60; return n; }

/* ---- remembered ids ---- */
static std::map<std::string, int> g_pack_ids;
static bool g_pack_ids_dirty = false;
static FsPath pack_ids_path()
{
    char p[1024];
    ps3_fs_translate("/dev_hdd0/home/00000001/savedata", p, sizeof p);
    FsPath d(p);
    for (int i = 0; i < 4; i++) d = d.parent_path();   /* <user>/gamedata */
    return d / "teampack_ids.txt";
}
static void pack_ids_load()
{
    if (FILE* f = _wfopen(pack_ids_path().c_str(), L"rb")) {
        char b[1024];
        while (fgets(b, sizeof b, f)) { std::string l = trim(b); const size_t q = l.rfind(" = "); if (q != std::string::npos && l[0] != '#') g_pack_ids[l.substr(0, q)] = atoi(l.c_str() + q + 3); }
        fclose(f);
    }
}
static void pack_ids_save()
{
    if (!g_pack_ids_dirty) return;
    g_pack_ids_dirty = false;
    std::error_code ec;
    if (!std::filesystem::is_directory(pack_ids_path().parent_path(), ec)) return;
    if (FILE* f = _wfopen(pack_ids_path().c_str(), L"wb")) {
        fprintf(f, "# Ids the game picked for team packs (leagues, team slots, art, portraits). Keep this file with your saves.\n");
        for (const auto& e : g_pack_ids) fprintf(f, "%s = %d\n", e.first.c_str(), e.second);
        fclose(f);
    }
}
static int pack_id_pick(const std::string& key, int from, int to, const std::function<bool(int)>& free)
{
    const auto it = g_pack_ids.find(key);
    const int lo = std::min(from, to), hi = std::max(from, to);
    if (it != g_pack_ids.end() && it->second >= lo && it->second <= hi && free(it->second)) return it->second;
    /* an id nobody remembers first, then any free one */
    std::set<int> known;
    const std::string kind = key.substr(0, key.find('|'));
    for (const auto& e : g_pack_ids) if (e.first.compare(0, kind.size() + 1, kind + "|") == 0) known.insert(e.second);
    for (int pass = 0; pass < 2; pass++)
        for (int i = from; from <= to ? i <= to : i >= to; i += from <= to ? 1 : -1)
            if (free(i) && (pass || !known.count(i))) { g_pack_ids[key] = i; g_pack_ids_dirty = true; return i; }
    return -1;
}

static thread_local int g_art_inside = 0;   /* ps3_fs_translate calls back into the art override (which locks) */
static bool usrdir_has(const std::string& rel)
{
    char p[1024];
    std::error_code ec;
    g_art_inside++;
    ps3_fs_translate(("/dev_hdd0/game/" NHL_PACK_TITLE "/USRDIR/" + rel).c_str(), p, sizeof p);
    g_art_inside--;
    return std::filesystem::is_regular_file(p, ec);
}

/* Letters for a team that gave no abbreviation: its name's words' first letters, else its first three letters */
static std::string abbr_from(const std::string& name)
{
    std::string w, a;
    bool start = true;
    for (char c : name) {
        if (isalpha((unsigned char)c)) { if (start) w += (char)toupper((unsigned char)c); a += (char)toupper((unsigned char)c); start = false; }
        else start = true;
    }
    return w.size() >= 3 ? w.substr(0, 3) : a.substr(0, 3);
}

/* After every pack file is read: leagues, teams, slots and art ids settled. A clash between two packs moves the
 * later one instead of breaking either; ids that move or are picked are remembered. */
static void packs_resolve()
{
    if (g_leagues.empty() && g_pack_teams.empty() && g_stock_leagues.empty() && g_team_edits.empty()) return;
    pack_ids_load();
    /* leagues */
    std::map<int, std::string> taken;
    for (int pass = 0; pass < 2; pass++)
        for (auto& L : g_leagues) {
            if (L.id) continue;
            const std::string who = L.name.empty() ? L.file : lower(L.name);
            for (const auto& t : taken) if (t.second == who) L.id = t.first;   /* one league over two files */
            if (L.id) continue;
            if (pass == 0) { if (L.uid && !taken.count(L.uid)) { L.id = L.uid; taken[L.id] = who; } continue; }
            L.id = pack_id_pick("league|" + who, 30, 22, [&](int i) { return !taken.count(i); });
            if (L.id < 0) { L.id = 0; printf("[teams] pack %s: no free league id for %s (22-31 all used)\n", L.file.c_str(), L.name.c_str()); continue; }
            taken[L.id] = who;
            if (L.uid) printf("[teams] pack %s: league id %d is %s's already, %s uses %d\n", L.file.c_str(), L.uid, taken[L.uid].c_str(), L.name.c_str(), L.id);
        }
    int lines = 6, spot = 77;
    std::map<std::wstring, int> spots;
    for (PackLeague* lp : all_leagues()) {
        PackLeague& L = *lp;
        if (L.id < 22 && !L.stock) continue;
        if (!L.stock) {
        if (!L.name.empty()) g_pack_league_names[L.id] = L.name;
        if (L.ads >= 0) g_pack_league_ads[L.id] = L.ads;
        }
        if (!L.stock && L.logo.empty()) for (const FsPath& d : { L.dir, L.dir / "logos" }) if (L.logo.empty()) L.logo = pic_find(d, "league");
        if (!L.stock && L.lines_pic.empty() && L.lines < 0) L.lines_pic = pic_find(L.dir / "ice", "ice_lines");
        { std::error_code ec; if (!L.stock && L.sched.empty() && L.dir != g_packs_dir && std::filesystem::is_regular_file(L.dir / "schedule.csv", ec)) L.sched = L.dir / "schedule.csv"; }
        if (!L.lines_pic.empty()) { if (lines <= 9) L.lines = lines++; else printf("[teams] pack %s: only four leagues can have their own ice lines picture\n", L.file.c_str()); }
        for (int i = 0; i < 16; i++) {
            if (L.spot_pic[i].empty()) continue;
            auto it = spots.find(L.spot_pic[i].wstring());
            if (it == spots.end()) {
                if (spot > 98) { printf("[teams] pack %s: only 22 ice spot pictures over all packs\n", L.file.c_str()); L.spot_pic[i].clear(); continue; }
                it = spots.insert({ L.spot_pic[i].wstring(), spot++ }).first;
            }
            L.spot[i] = it->second;
        }
    }
    /* teams: league, abbreviation (the key of the game's name lookups: no other team may have it) */
    std::set<std::string> keys, own_keys;
    {
        std::vector<uint8_t> db;
        TabRef T; uint32_t o = 0, b = 0;
        if (nhl_t32_stock_db(db) && db.size() > 0x20 && tab_ref(db, be32(&db[8]), "ttOk", T) && tab_field(db, T, "RPbr", o, b))
            for (uint32_t r = 0; r < T.cnt; r++) { const char* p = (const char*)&db[T.rows + (size_t)r * T.recb + o / 8]; keys.insert(lower(std::string(p, strnlen(p, b / 8)))); }
    }
    for (auto& t : g_pack_teams) {
        const PackLeague* own = t.lref >= 0 ? &g_leagues[(size_t)t.lref] : nullptr;
        if (t.league_txt.empty()) t.league = own && own->id ? (uint32_t)own->id : 22u;
        else {
            const PackLeague* f = nullptr;
            for (const auto& L : g_leagues) {
                if (L.id < 22 || L.file != t.file) continue;
                if (all_digits(t.league_txt) ? L.uid == atoi(t.league_txt.c_str()) : lower(L.name) == lower(t.league_txt)) f = &L;
            }
            if (!f && !all_digits(t.league_txt)) for (const auto& L : g_leagues) if (L.id >= 22 && lower(L.name) == lower(t.league_txt)) f = &L;
            if (f) t.league = (uint32_t)f->id;
            else if (all_digits(t.league_txt)) t.league = (uint32_t)atoi(t.league_txt.c_str());
            else { t.league = own && own->id ? (uint32_t)own->id : 22u; printf("[teams] pack %s: %s: no league called '%s', %u used\n", t.file.c_str(), t.name.c_str(), t.league_txt.c_str(), t.league); }
        }
        if (t.uabbr.empty()) { t.uabbr = !t.shrt.empty() ? t.shrt : abbr_from(t.name); printf("[teams] pack %s: %s has no abbr, %s used\n", t.file.c_str(), t.name.c_str(), t.uabbr.c_str()); }
        t.abbr = t.uabbr.substr(0, 11);
        if (t.c1 == 0xFFFFFFFFu) t.c1 = t.plain;   /* menus in the team's colour, not its template's */
        if (keys.count(lower(t.abbr)) || own_keys.count(lower(t.abbr))) {
            const std::string was = t.abbr;
            for (int k = 2; keys.count(lower(t.abbr)) || own_keys.count(lower(t.abbr)); k++) t.abbr = was.substr(0, 9) + std::to_string(k);
            if (t.shrt.empty()) t.shrt = was;
            printf("[teams] pack %s: %s: another team is %s already; the game knows this one as %s and shows %s\n", t.file.c_str(), t.name.c_str(), was.c_str(), t.abbr.c_str(), t.shrt.c_str());
        }
        own_keys.insert(lower(t.abbr));
        const FsPath d = t.dir;
        if (t.logo.empty()) t.logo = pic_find(d / "logos", t.uabbr);
        if (t.center_ice.empty()) t.center_ice = pic_find(d / "center_ice", t.uabbr);
        if (t.center_line.empty()) t.center_line = pic_find(d / "center_line", t.uabbr);
        if (t.full_ice.empty()) t.full_ice = pic_find(d / "full_ice", t.uabbr);
    }
    /* slots */
    std::set<uint32_t> slots, arts;
    for (auto& t : g_pack_teams) {
        if (!t.slot) continue;
        if (t.slot < 252 || t.slot == 255 || t.slot > 510) { printf("[teams] pack %s: %s: slot %u is not one of 252-254 / 256-510, picking one\n", t.file.c_str(), t.abbr.c_str(), t.slot); t.slot = 0; }
        else if (!slots.insert(t.slot).second) { printf("[teams] pack %s: %s: slot %u is taken by another pack team, picking one\n", t.file.c_str(), t.abbr.c_str(), t.slot); t.slot = 0; }
    }
    for (const auto& t : g_pack_teams) if (t.art != 0xFFFFFFFFu) arts.insert(t.art);
    std::vector<PackTeam> keep;
    int cline = 37;
    for (auto& t : g_pack_teams) {
        const bool picked = !t.slot;
        const std::string who = lower(t.sub.empty() ? t.file : t.sub) + "|" + lower(t.uabbr);
        if (picked) {
            const int s = pack_id_pick("slot|" + who, 252, 510, [&](int i) { return i != 255 && !slots.count((uint32_t)i); });
            if (s < 0) { printf("[teams] pack %s: no free team slot for %s\n", t.file.c_str(), t.name.c_str()); continue; }
            t.slot = (uint32_t)s; slots.insert(t.slot);
        }
        /* an old pack's team that wears its source's logos (slot + source, no art, no picture) stays that way */
        if (t.art == 0xFFFFFFFFu && (picked || !t.src_set || !t.logo.empty() || t.plain != 0xFFFFFFFFu)) {
            const int a = pack_id_pick("art|" + who, 511, 422, [&](int i) { return !arts.count((uint32_t)i) && !usrdir_has("fe/ion/artassets/teamlogos/t" + std::to_string(i) + ".big"); });
            if (a < 0) printf("[teams] pack %s: no free art id for %s (422-511 all used)\n", t.file.c_str(), t.name.c_str());
            else { t.art = (uint32_t)a; arts.insert(t.art); }
        }
        if (!t.center_line.empty()) { if (cline <= 63) t.cline = cline++; else printf("[teams] pack %s: only 27 centre line pictures over all packs\n", t.file.c_str()); }
        keep.push_back(t);
    }
    for (auto& e : g_team_edits) if (!e.center_line.empty()) { if (cline <= 63) e.cline = cline++; else printf("[teams] pack %s: only 27 centre line pictures over all packs\n", e.file.c_str()); }   /* [NHL-377] */
    g_pack_teams.swap(keep);
    pack_ids_save();
}
#endif

/* ==== part 2: pictures -> the game's files ========================================================== */
#if NHL_PACK_PART == 2
#undef NHL_PACK_PART

static std::map<int, FsPath> g_portraits;                       /* portrait art id -> picture (part 4 fills it) */
static std::vector<std::pair<std::string, EbFile>> g_eb_fe;     /* fe/ion/artassets/... of cache.big / nocache.big */

/* The game's normal path has the file: 0 = there (leave it), 1 = in USRDIR while the cache path was asked (answered), -1 = no */
static int own_file(const char* guest, const std::string& rel, char* out, size_t cap)
{
    char own[1024];
    std::error_code ec;
    g_art_inside = 1;
    ps3_fs_translate(guest, own, sizeof own);
    const bool here = std::filesystem::is_regular_file(own, ec);
    bool usrdir = false;
    if (!here && guest[5] == 'h' && guest[8] == '1') {
        ps3_fs_translate(("/dev_hdd0/game/" NHL_PACK_TITLE "/USRDIR/" + rel).c_str(), own, sizeof own);
        usrdir = std::filesystem::is_regular_file(own, ec);
    }
    g_art_inside = 0;
    if (here) return 0;
    if (usrdir) { snprintf(out, cap, "%s", own); return 1; }
    return -1;
}

static const EbFile* eb_fe_find(const std::string& name)
{
    static int state = 0;
    if (!state) {
        state = 1;
        g_eb_bigs.reserve(8);
        eb_index_add("/dev_bdvd/PS3_GAME/USRDIR/cache.big", "fe/ion/artassets/", g_eb_fe);
        eb_index_add("/dev_bdvd/PS3_GAME/USRDIR/nocache.big", "fe/ion/artassets/", g_eb_fe);
        std::sort(g_eb_fe.begin(), g_eb_fe.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        printf("[teams] pack pictures: %zu menu art files indexed\n", g_eb_fe.size());
    }
    auto it = std::lower_bound(g_eb_fe.begin(), g_eb_fe.end(), name, [](const auto& a, const std::string& b) { return a.first < b; });
    return it != g_eb_fe.end() && (it->first == name || (name.back() == '*' && it->first.compare(0, name.size() - 1, name, 0, name.size() - 1) == 0)) ? &it->second : nullptr;
}
static bool eb_load(const EbFile* e, std::vector<uint8_t>& b)
{
    if (!e) return false;
    b.resize(e->size);
    FILE* f = fopen(e->big->c_str(), "rb");
    const bool ok = f && _fseeki64(f, (long long)e->off, SEEK_SET) == 0 && fread(b.data(), 1, b.size(), f) == b.size();
    if (f) fclose(f);
    return ok;
}

struct ArtJob { enum Kind { Crest, Pill, Calendar, Reflect, Wide, League, LeagueWide, Portrait, CenterIce, Strip, Stretch, Spot, Preview, CopyBig, FullIce } kind = Crest;
                double frac = 0.68; std::string tmpl, text, from, to; FsPath pic; uint32_t rgb = 0; bool own_rgb = false;
                bool over = false; /* [NHL-377] a picture for one of the game's own teams: wins over the file that is there */ };
/* [NHL-377] The picture a [BOS Team] block gives the game's team with this art id; the last block that has one wins */
static const TeamEdit* art_edit(uint32_t art, FsPath TeamEdit::* pic)
{
    for (size_t i = g_team_edits.size(); i-- > 0; ) if (g_team_edits[i].art == art && !(g_team_edits[i].*pic).empty()) return &g_team_edits[i];
    return nullptr;
}

/* [NHL-377] A team's picture of the whole ice (full_ice). The game asks for the home team's centre ice first and for the
 * rink's own file after it: that one is then given with the logo's piece stretched over the rink. */
static FsPath full_ice_of(uint32_t art)
{
    for (const auto& t : g_pack_teams) if (t.art == art) return t.full_ice;
    const TeamEdit* e = art_edit(art, &TeamEdit::full_ice);
    return e ? e->full_ice : FsPath();
}
static bool g_full_ice = false;
/* [NHL-378] The game's own memory only has room for a 1024 x 2048 picture of the ice, which looks soft. A sharp copy (up to
 * 4096 x 8192, by the picture's size) is made beside it and stays on the PC's side: when the renderer meets a texture with
 * exactly the small one's pixels it uses the sharp one. NHL_ICE_HD=0 = off. */
struct IceHd { std::vector<uint8_t> small_, big; uint32_t w = 0, h = 0, levels = 0; };
static std::shared_ptr<IceHd> g_ice_hd, g_ice_hd_used; static std::mutex g_ice_hd_mu;
extern "C" const uint8_t* (*g_tex_hd_hook)(const uint8_t* src, uint32_t w, uint32_t h, uint32_t fmt, uint32_t* W, uint32_t* H, uint32_t* levels);   /* rsx_d3d12_backend.c */
static const uint8_t* ice_hd_of(const uint8_t* src, uint32_t w, uint32_t h, uint32_t fmt, uint32_t* W, uint32_t* H, uint32_t* levels)
{
    if (w != 1024 || h != 2048 || (fmt & 0x9F) != 0x87) return nullptr;
    std::lock_guard<std::mutex> lk(g_ice_hd_mu);
    if (!g_ice_hd || memcmp(src, g_ice_hd->small_.data(), g_ice_hd->small_.size()) != 0) return nullptr;
    g_ice_hd_used = g_ice_hd;   /* the renderer reads it right after this */
    *W = g_ice_hd->w; *H = g_ice_hd->h; *levels = g_ice_hd->levels;
    static const IceHd* told = nullptr;
    if (told != g_ice_hd.get()) { told = g_ice_hd.get(); printf("[teams] full_ice: sharp picture on (%u x %u)\n", *W, *H); }
    return g_ice_hd->big.data();
}
static void ice_hd_set(const FsPath& host, const FsPath& pic)
{
    static const bool off = [] { const char* e = getenv("NHL_ICE_HD"); return e && *e == '0'; }();
    static FsPath have;
    if (off) return;
    { std::lock_guard<std::mutex> lk(g_ice_hd_mu); if (g_ice_hd && have == host) return; g_ice_hd.reset(); g_ice_hd_used.reset(); }
    const auto rd = [](const FsPath& p, std::vector<uint8_t>& b) {
        std::error_code ec; const auto n = std::filesystem::file_size(p, ec);
        if (ec || n > (64u << 20)) return false;
        b.resize((size_t)n); FILE* f = _wfopen(p.c_str(), L"rb"); const bool ok = f && fread(b.data(), 1, b.size(), f) == b.size(); if (f) fclose(f); return ok;
    };
    const auto t0 = std::chrono::steady_clock::now();
    auto hd = std::make_shared<IceHd>();
    std::vector<uint8_t> f; int w = 0, h = 0;
    if (!rd(host, f) || !pa_rw4_pixels(f, hd->small_, w, h) || w != 1024 || h != 2048) return;
    const FsPath file = host.parent_path() / "ice_hd1.bin";
    const auto chain = [](uint32_t W) { size_t n = 0; for (uint32_t a = W, b = W * 2; ; a = std::max(1u, a / 2), b = std::max(1u, b / 2)) { n += (size_t)((a + 3) / 4) * ((b + 3) / 4) * 16; if (a == 1 && b == 1) break; } return n; };
    bool made = false;
    if (rd(file, hd->big) && (hd->big.size() == chain(2048) || hd->big.size() == chain(4096))) hd->w = hd->big.size() == chain(2048) ? 2048 : 4096;
    else {
        PaImg im;
        if (!pa_load(pic, im)) return;
        const int len = std::max(im.w, im.h);
        if (len <= 1200) return;   /* the small one has all of it */
        hd->w = len <= 4096 ? 2048 : 4096;
        im = pa_full_ice(im, (int)hd->w);
        pa_dxt3_chain(im, hd->big);
        FILE* o = _wfopen(file.c_str(), L"wb");
        bool ok = o && fwrite(hd->big.data(), 1, hd->big.size(), o) == hd->big.size();
        if (o) ok = fclose(o) == 0 && ok;
        std::error_code ec; if (!ok) std::filesystem::remove(file, ec);
        made = true;
    }
    hd->h = hd->w * 2;
    for (uint32_t a = hd->w; a >= 4; a /= 2) hd->levels++;
    printf("[teams] full_ice: sharp picture %s, %u x %u, %lld ms\n", made ? "made" : "read", hd->w, hd->h, (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    std::lock_guard<std::mutex> lk(g_ice_hd_mu);
    g_ice_hd = hd; have = host;
    g_tex_hd_hook = &ice_hd_of;
}
static int full_ice_mesh(const char* guest, char* out, size_t cap)
{
    std::string rel = lower(strstr(guest, "/rendering/stadium/ice_") + 1);
    const std::string nm = rel.substr(rel.rfind('/') + 1);
    if (!g_full_ice || (nm != "ice_nhl_container_0.rpsgl" && nm != "ice_nhl_full_lm_container_0.rpsgl" && nm != "ice_intl_container_0.rpsgl")) return 0;
    const int own = own_file(guest, rel, out, cap);   /* a mod's rink file stays */
    if (own >= 0) return own;
    eb_index_locked();
    std::error_code ec;
    const EbFile* e = eb_find(rel);
    const FsPath tmp = std::filesystem::temp_directory_path(ec);
    if (!e || ec) return 0;
    const FsPath host = tmp / NHL_PACK_TEMP / "made" / ("mesh4_" + std::to_string(e->off) + "_" + std::to_string(e->size)) / nm;
    if (!std::filesystem::is_regular_file(host, ec)) {
        std::vector<uint8_t> b, o;
        if (!eb_load(e, b) || !pa_ice_mesh(b, nm.compare(0, 8, "ice_intl") == 0, o)) { printf("[teams] full_ice: the rink's file %s is not as expected\n", nm.c_str()); return 0; }
        std::filesystem::create_directories(host.parent_path(), ec);
        FILE* f = _wfopen(host.c_str(), L"wb");
        bool ok = f && fwrite(o.data(), 1, o.size(), f) == o.size();
        if (f) ok = fclose(f) == 0 && ok;
        if (!ok) { std::filesystem::remove(host, ec); return 0; }
    }
    printf("[teams] full_ice: whole rink picture on\n");
    snprintf(out, cap, "%s", path_text(host).c_str());
    return 1;
}

/* What a file the game asks for is made from; false = not a pack's */
static bool art_job(const std::string& rel, ArtJob& J)
{
    unsigned n = 0, a = 0, v = 0; int e = 0;
    const size_t sl = rel.rfind('/') + 1;
    const std::string name = rel.substr(sl);
    const char* nm = name.c_str();
    if (rel.compare(0, 17, "fe/ion/artassets/") == 0) {
        const std::string dir = rel.substr(17, sl - 18);
        static const struct { const char* dir; char p; ArtJob::Kind k; double f; } K[] = { {"teamlogos", 't', ArtJob::Crest, .68}, {"teamlogossmall", 's', ArtJob::Pill, 0}, {"teamlogosreflection", 'r', ArtJob::Reflect, 0},
            {"teamlogoswide", 'w', ArtJob::Wide, 0}, {"teamlogoscalendar", 'c', ArtJob::Calendar, 0}, {"teamlogosdynasty", 'd', ArtJob::Crest, .72} };
        for (const auto& k : K) {
            if (dir != k.dir) continue;
            if (nm[0] != k.p || sscanf(nm + 1, "%u.big%n", &n, &e) != 1 || !e) return false;
            for (const auto& t : g_pack_teams) if (t.art == n) {
                J.kind = k.k; J.frac = k.f; J.pic = t.logo; J.text = t.shrt.empty() ? t.uabbr : t.shrt;
                J.rgb = t.c1 != 0xFFFFFFFFu ? t.c1 : t.plain != 0xFFFFFFFFu ? t.plain : 0x2A4A7Au;
                J.own_rgb = t.c1 != 0xFFFFFFFFu || t.plain != 0xFFFFFFFFu;
                J.tmpl = "fe/ion/artassets/" + dir + "/" + k.p + "2.big";
                return true;
            }
            if (const TeamEdit* t = art_edit(n, &TeamEdit::logo)) {
                J.kind = k.k; J.frac = k.f; J.pic = t->logo; J.over = true;
                J.own_rgb = t->c1 != 0xFFFFFFFFu; if (J.own_rgb) J.rgb = t->c1;
                J.tmpl = "fe/ion/artassets/" + dir + "/" + k.p + "2.big";
                return true;
            }
            return false;
        }
        if (dir.find("leaguelogos") != std::string::npos) {
            if (sscanf(nm, "l%u.big%n", &n, &e) != 1 || !e) return false;
            const PackLeague* L = n < 22 ? stock_league_block((int)n) : pack_league((int)n);
            if (!L || L->logo.empty()) return false;
            J.over = L->stock;
            const bool wide = dir == "leaguelogoswide";
            J.kind = wide ? ArtJob::LeagueWide : ArtJob::League; J.frac = dir == "leaguelogosbig" ? .72 : .92; J.pic = L->logo;
            J.tmpl = "fe/ion/artassets/" + dir + "/l5.big";
            return true;
        }
        if (dir.compare(0, 11, "playerheads") == 0) {
            if (sscanf(nm, "p%u.big%n", &n, &e) != 1 || !e) return false;
            const auto it = g_portraits.find((int)n);
            if (it == g_portraits.end()) return false;
            J.kind = ArtJob::Portrait; J.pic = it->second; J.tmpl = "fe/ion/artassets/" + dir + "/p*";
            return true;
        }
        if (dir == "jerseys") {
            if (sscanf(nm, "jersey_%u_%u_%u.big%n", &n, &a, &v, &e) != 3 || !e) return false;
            for (const auto& t : g_pack_teams) if (t.art == a) {
                if (t.plain != 0xFFFFFFFFu) { J.kind = ArtJob::Preview; J.rgb = t.plain; J.tmpl = "fe/ion/artassets/jerseys/jersey_0_2_0.big"; return true; }
                for (const auto& m : g_art_map) if (m.first == a) {   /* a source's uniforms: its own preview */
                    J.kind = ArtJob::CopyBig;
                    std::vector<uint32_t> ids = { m.second };
                    for (const auto& j : g_art_jersey) if (j.first == a) ids.insert(ids.end(), j.second.begin(), j.second.end());
                    for (uint32_t id : ids) { J.tmpl = "fe/ion/artassets/jerseys/jersey_" + std::to_string(n) + "_" + std::to_string(id) + "_" + std::to_string(v) + ".big"; if (eb_fe_find(J.tmpl)) return true; }
                }
                return false;
            }
        }
        return false;
    }
    if (rel.compare(0, 21, "rendering/icesurface/") != 0) return false;
    const std::string ice = "rendering/icesurface/";
    if (sscanf(nm, "centerlogo_%u_cm.rpsgl%n", &n, &e) == 1 && e) {
        if (const FsPath full = full_ice_of(n); !full.empty()) {   /* [NHL-377] */
            eb_index_locked();
            J.pic = full; J.kind = ArtJob::FullIce; J.over = true; J.to = std::to_string(n);
            for (const char* f : { J.to.c_str(), "2", "28", "180" })
                if (strlen(f) == J.to.size() && eb_find(ice + "centerlogo_" + f + "_cm.rpsgl")) { J.from = f; J.tmpl = ice + "centerlogo_" + f + "_cm.rpsgl"; return true; }
            return false;
        }
        for (const auto& t : g_pack_teams) if (t.art == n) {
            J.pic = t.center_ice.empty() ? t.logo : t.center_ice;
            J.kind = ArtJob::CenterIce; J.tmpl = ice + "centerlogo_180_cm.rpsgl"; J.from = "180"; J.to = std::to_string(n);
            return !J.pic.empty() && J.to.size() == 3;
        }
        if (const TeamEdit* t = art_edit(n, &TeamEdit::center_ice)) {   /* its own file with the picture swapped, else one with as many digits */
            eb_index_locked();
            J.pic = t->center_ice; J.kind = ArtJob::CenterIce; J.over = true; J.to = std::to_string(n);
            for (const char* f : { J.to.c_str(), "2", "28", "180" })
                if (strlen(f) == J.to.size() && eb_find(ice + "centerlogo_" + f + "_cm.rpsgl")) { J.from = f; J.tmpl = ice + "centerlogo_" + f + "_cm.rpsgl"; return true; }
        }
        return false;
    }
    e = 0;
    if (sscanf(nm, "ice_cline_%u_cm.rpsgl%n", &n, &e) == 1 && e) {
        for (const auto& t : g_pack_teams) if (t.cline == (int)n) { J.kind = ArtJob::Strip; J.pic = t.center_line; J.tmpl = ice + "ice_cline_31_cm.rpsgl"; J.from = "31"; J.to = std::to_string(n); return true; }
        for (const auto& t : g_team_edits) if (t.cline == (int)n) { J.kind = ArtJob::Strip; J.pic = t.center_line; J.tmpl = ice + "ice_cline_31_cm.rpsgl"; J.from = "31"; J.to = std::to_string(n); return true; }
        return false;
    }
    e = 0;
    if (sscanf(nm, "ice_lines_%u_cm.rpsgl%n", &n, &e) == 1 && e) {
        for (const PackLeague* lp : all_leagues()) if (const PackLeague& L = *lp; !L.lines_pic.empty() && L.lines == (int)n) { J.kind = ArtJob::Stretch; J.pic = L.lines_pic; J.tmpl = ice + "ice_lines_0_cm.rpsgl"; J.from = "0"; J.to = std::to_string(n); return true; }
        return false;
    }
    e = 0;
    if (sscanf(nm, "ice_hotspot_%u_%u_cm.rpsgl%n", &a, &n, &e) == 2 && e && a <= 1) {
        for (const PackLeague* lp : all_leagues()) for (int i = 0; i < 16; i++) if (const PackLeague& L = *lp; !L.spot_pic[i].empty() && L.spot[i] == (int)n) {
            J.kind = ArtJob::Spot; J.pic = L.spot_pic[i]; J.tmpl = ice + "ice_hotspot_" + std::to_string(a) + "_16_cm.rpsgl"; J.from = "16"; J.to = std::to_string(n); return true;
        }
    }
    return false;
}

/* no bigger than the game's own largest file of the folder (its buffers are sized for those): fewer colours until it fits */
static bool pack_big_fit(const std::string& dir, const std::vector<uint8_t>& tmpl, PaImg c, std::vector<uint8_t>& out)
{
    uint32_t most = 0;
    for (const auto& f : g_eb_fe) if (f.first.compare(0, dir.size(), dir) == 0) most = std::max(most, f.second.size);
    for (int m = 0; m < 5; m++) {
        if (m) for (size_t i = 0; i < c.px.size(); i++) c.px[i] &= (i & 3) == 3 && m < 3 ? 0xF8 : (uint8_t)(0xFF << (m + 1));
        if (!pa_big_make(tmpl, c, out)) return false;
        if (!most || out.size() <= most) return true;
    }
    printf("[teams] pack art: a file for %s is %zu bytes, the game's largest is %u\n", dir.c_str(), out.size(), most);
    return true;
}

static bool art_make(const ArtJob& J, std::vector<uint8_t>& out)
{
    std::vector<uint8_t> tmpl;
    const bool rw = !J.from.empty();
    if (!eb_load(rw ? eb_find(J.tmpl) : eb_fe_find(J.tmpl), tmpl)) return false;
    if (J.kind == ArtJob::CopyBig) { out.swap(tmpl); return true; }
    int W = 0, H = 0;
    if (!(rw ? pa_rw4_size(tmpl, W, H) : pa_big_size(tmpl, W, H))) return false;
    PaImg im, c;
    const bool crest = J.kind == ArtJob::Crest || J.kind == ArtJob::Pill || J.kind == ArtJob::Calendar || J.kind == ArtJob::Reflect || J.kind == ArtJob::Wide || J.kind == ArtJob::League || J.kind == ArtJob::LeagueWide ||
                       J.kind == ArtJob::CenterIce || J.kind == ArtJob::Portrait;
    if (J.kind == ArtJob::Preview) {
        std::vector<PaImg> st(4);
        const char* const N[4] = { "0_2_0", "0_2_1", "0_10_0", "0_10_1" };
        std::vector<uint8_t> b;
        for (int i = 0; i < 4; i++) if (!eb_load(eb_fe_find(std::string("fe/ion/artassets/jerseys/jersey_") + N[i] + ".big"), b) || !pa_big_read(b, st[(size_t)i])) return false;
        c = pa_jersey_preview(st, J.rgb);
    } else {
        im = J.pic.empty() ? pa_placeholder(J.text, J.rgb) : crest ? pa_load_crest(J.pic) : PaImg();
        if (!crest && !pa_load(J.pic, im)) return false;
        if (!im.ok()) return false;
        switch (J.kind) {
        case ArtJob::Wide: c = pa_backdrop(im, W, H); break;
        case ArtJob::LeagueWide: c = pa_crest(im, W, H, .88); for (size_t i = 3; i < c.px.size(); i += 4) c.px[i] = (uint8_t)(c.px[i] / 2); break;
        case ArtJob::Portrait: c = pa_portrait(im, W, H); break;
        case ArtJob::CenterIce: c = pa_center_ice(im, W, H); break;
        case ArtJob::FullIce: c = pa_full_ice(im); break;
        case ArtJob::Strip: c = pa_strip(im, W, H); break;
        case ArtJob::Stretch: c = pa_stretch(im, W, H); break;
        case ArtJob::Spot: c = W == H ? pa_crest(im, W, H, .94) : pa_stretch(pa_crest(im, W * 5 / 4, H, .94), W, H); break;
        case ArtJob::Pill: c = pa_pill(im, W, H, J.own_rgb || J.pic.empty() ? J.rgb : pa_main_colour(im)); break;
        case ArtJob::Calendar: c = pa_calendar(im, W, H); break;
        case ArtJob::Reflect: c = pa_reflection(im, W, H); break;
        default: c = pa_crest(im, W, H, J.frac); break;
        }
    }
    if (!c.ok()) return false;
    if (J.kind == ArtJob::FullIce && !pa_rw4_tall(tmpl)) return false;
    if (rw) return pa_rw4_make(tmpl, c, J.from, J.to, out);
    return pack_big_fit(J.tmpl.substr(0, J.tmpl.rfind('/') + 1), tmpl, c, out);
}

/* A file made from a pack's picture, 1 = `out` holds it. Made once, kept in %TEMP%\NHLLegacy_teampacks\made. */
static int pack_gen_override(const char* guest, char* out, size_t cap)
{
    if (g_pack_teams.empty() && g_leagues.empty() && g_stock_leagues.empty() && g_team_edits.empty()) return 0;
    if (strncmp(guest, "/dev_hdd0/game/" NHL_PACK_TITLE "/USRDIR/", 23 + sizeof(NHL_PACK_TITLE) - 1) != 0 && strncmp(guest, "/dev_hdd1/", 10) != 0) return 0;
    const char* r = strstr(guest, "/fe/ion/artassets/");
    if (!r) r = strstr(guest, "/rendering/icesurface/");
    if (!r && strstr(guest, "/rendering/stadium/ice_")) { std::lock_guard<std::mutex> lk(g_art_mu); return full_ice_mesh(guest, out, cap); }
    if (!r) return 0;
    const std::string rel(r + 1);
    std::lock_guard<std::mutex> lk(g_art_mu);
    ArtJob J;
    { unsigned n = 0; if (sscanf(rel.c_str(), "rendering/icesurface/centerlogo_%u_", &n) == 1) { g_full_ice = !full_ice_of(n).empty(); if (!g_full_ice) { std::lock_guard<std::mutex> l2(g_ice_hd_mu); g_ice_hd.reset(); g_ice_hd_used.reset(); } } }
    if (!art_job(rel, J)) return 0;
    if (!J.over) { const int own = own_file(guest, rel, out, cap); if (own >= 0) return own; }
    eb_index_locked();
    std::error_code ec;
    std::string key = "8|" + rel + "|" + J.tmpl + "|" + J.text + "|" + std::to_string(J.rgb) + "|" + std::to_string((int)J.kind);
    if (!J.pic.empty()) {
        const std::wstring w = J.pic.wstring();
        key.append((const char*)w.data(), w.size() * sizeof(wchar_t));
        key += "|" + std::to_string((unsigned long long)std::filesystem::file_size(J.pic, ec)) + "|" +
               std::to_string((long long)std::filesystem::last_write_time(J.pic, ec).time_since_epoch().count());
    }
    const FsPath tmp = std::filesystem::temp_directory_path(ec);
    if (ec) return 0;
    char hs[24]; snprintf(hs, sizeof hs, "%016llX", (unsigned long long)fnv64((const uint8_t*)key.data(), key.size()));
    const FsPath host = tmp / NHL_PACK_TEMP / "made" / hs / rel.substr(rel.rfind('/') + 1);
    if (!std::filesystem::is_regular_file(host, ec)) {
        std::vector<uint8_t> b;
        if (!art_make(J, b)) {
            static std::set<std::string> told;
            if (told.insert(rel).second) printf("[teams] pack art: %s could not be made%s%s\n", rel.c_str(), J.pic.empty() ? "" : " from ", J.pic.empty() ? "" : path_text(J.pic.filename()).c_str());
            return 0;
        }
        std::filesystem::create_directories(host.parent_path(), ec);
        FILE* f = _wfopen(host.c_str(), L"wb");
        bool ok = f && fwrite(b.data(), 1, b.size(), f) == b.size();
        if (f) ok = fclose(f) == 0 && ok;
        if (!ok) { std::filesystem::remove(host, ec); return 0; }
        printf("[teams] pack art: %s made (%zu KB)\n", rel.c_str(), b.size() / 1024);
    }
    if (J.kind == ArtJob::FullIce) ice_hd_set(host, J.pic);   /* [NHL-378] */
    snprintf(out, cap, "%s", path_text(host).c_str());
    for (char* c = out; *c; c++) if (*c == '\\') *c = '/';
    return 1;
}

/* ---- [NHL-384] jersey files ----
 * A jersey <style>_<art>_<variant> is six files: its textures (cloth, numbers), the name's mask, pants, socks, the decal and
 * the picture on the select screen. The ones a pack has a picture for are made from the file the jersey has (a mod's, else
 * the game's); a new jersey's are the copied jersey's under its own name. */
static thread_local int g_jer_plain = 0;   /* the jersey's own file is wanted, without the pack's pictures */
static bool jer_read(const FsPath& p, std::vector<uint8_t>& b)
{
    std::error_code ec;
    const auto n = std::filesystem::file_size(p, ec);
    if (ec || n < 64 || n > (128u << 20)) return false;
    b.resize((size_t)n);
    FILE* f = _wfopen(p.c_str(), L"rb");
    const bool ok = f && fread(b.data(), 1, b.size(), f) == b.size();
    if (f) fclose(f);
    return ok;
}
static std::string jer_stamp(const FsPath& p)
{
    std::error_code ec;
    return path_text(p) + "|" + std::to_string((unsigned long long)std::filesystem::file_size(p, ec)) + "|" + std::to_string((long long)std::filesystem::last_write_time(p, ec).time_since_epoch().count());
}
extern "C" int nhl_teampack_art_override(const char* guest, char* out, size_t cap);
static int jersey_art_override(const char* guest, char* out, size_t cap)
{
    if (g_jer_plain || g_jer_art.empty()) return 0;
    if (strncmp(guest, "/dev_hdd0/game/" NHL_PACK_TITLE "/USRDIR/", 23 + sizeof(NHL_PACK_TITLE) - 1) != 0 && strncmp(guest, "/dev_hdd1/", 10) != 0) return 0;
    static const struct { const char *dir, *pre, *suf; bool art_first; int pics[4]; const char* tex[4]; } K[] = {
        { "/fe/ion/artassets/jerseys/", "jersey_", ".big", false, { JP_PREVIEW, -1, -1, -1 }, {} },
        { "/rendering/jersey/", "texlib_", ".rpsgl", false, { JP_JERSEY, JP_NUMBERS, JP_NORMAL, JP_SHINE }, { "jersey_", "font_", "jersey_", "jersey_" } },
        { "/rendering/jersey/", "name_", "_cm.rpsgl", false, { -1, -1, -1, -1 }, {} },
        { "/rendering/pant/", "texlib_", ".rpsgl", false, { JP_PANTS, -1, -1, -1 }, { "pant_" } },
        { "/rendering/sock/", "sock_", "_cm.rpsgl", false, { JP_SOCKS, -1, -1, -1 }, { "sock_" } },
        { "/rendering/logo/", "texlib_", ".rpsgl", true, { -1, -1, -1, -1 }, {} } };
    for (const auto& k : K) {
        const char* r = strstr(guest, k.dir);
        if (!r) continue;
        const char* nm = r + strlen(k.dir);
        const size_t pl = strlen(k.pre);
        unsigned x = 0, y = 0, v = 0; int e = 0;
        if (strncmp(nm, k.pre, pl) != 0 || sscanf(nm + pl, "%u_%u_%u%n", &x, &y, &v, &e) != 3 || !e || strcmp(nm + pl + e, k.suf) != 0) continue;
        const uint32_t s = k.art_first ? y : x, a = k.art_first ? x : y;
        std::lock_guard<std::recursive_mutex> lk(g_jer_mu);
        const JerArt* J = nullptr;
        for (const auto& j : g_jer_art) if (j.s == s && j.a == a && j.v == v) J = &j;
        if (!J) return 0;
        bool pics = false;
        for (const int p : k.pics) pics |= p >= 0 && !J->pics.p[p].empty();
        if (!J->nw && !pics) return 0;
        const auto id = [&](uint32_t S, uint32_t A, uint32_t V) { return k.art_first ? std::to_string(A) + "_" + std::to_string(S) + "_" + std::to_string(V) : std::to_string(S) + "_" + std::to_string(A) + "_" + std::to_string(V); };
        const std::string from = id(J->fs, J->fa, J->fv), to = id(s, a, v), dir = k.dir + 1, srel = dir + k.pre + from + k.suf;
        /* the file it starts from */
        const std::string sg = "/dev_hdd0/game/" NHL_PACK_TITLE "/USRDIR/" + srel;
        char host[1024] = "";
        std::vector<uint8_t> b;
        std::string key = "J4|" + dir + k.pre + to + "|" + srel + "|";
        std::error_code ec;
        if (!J->nw) g_jer_plain++;
        const int made = nhl_teampack_art_override(sg.c_str(), host, sizeof host);
        if (!J->nw) g_jer_plain--;
        if (!made) { g_art_inside++; ps3_fs_translate(sg.c_str(), host, sizeof host); g_art_inside--; }
        const FsPath hp = std::filesystem::u8path(host);
        const EbFile* eb = nullptr;
        if (std::filesystem::is_regular_file(hp, ec) && std::filesystem::file_size(hp, ec) >= 64) key += jer_stamp(hp);
        else {
            std::lock_guard<std::mutex> l2(g_art_mu);
            eb_index_locked();
            eb = dir[0] == 'f' ? eb_fe_find(srel) : eb_find(srel);
            if (!eb) {
                static std::set<std::string> told;
                if (told.insert(srel).second) printf("[teams] jersey %s: there is no %s to start from\n", to.c_str(), srel.c_str());
                return 0;
            }
            key += std::to_string(eb->off) + "|" + std::to_string(eb->size);
        }
        for (const int p : k.pics) if (p >= 0 && !J->pics.p[p].empty()) key += "|" + std::to_string(p) + jer_stamp(J->pics.p[p]);
        if (J->pics.keep) key += "|keep";
        const FsPath tmp = std::filesystem::temp_directory_path(ec);
        if (ec) return 0;
        char hs[24]; snprintf(hs, sizeof hs, "%016llX", (unsigned long long)fnv64((const uint8_t*)key.data(), key.size()));
        const FsPath file = tmp / NHL_PACK_TEMP / "made" / hs / (k.pre + to + k.suf);
        if (!std::filesystem::is_regular_file(file, ec)) {
            if (!(eb ? eb_load(eb, b) : jer_read(hp, b))) return 0;
            const auto t0 = std::chrono::steady_clock::now();
            std::vector<uint8_t> o;
            std::string bad;
            if (dir[0] == 'f') {
                int W = 0, H = 0; PaImg im;
                if (J->pics.p[JP_PREVIEW].empty()) o = b;
                else if (!pa_big_size(b, W, H) || !pa_load(J->pics.p[JP_PREVIEW], im) || !pack_big_fit(dir, b, pa_crest(im, W, H, 1.0), o)) bad = path_text(J->pics.p[JP_PREVIEW].filename());
            } else {
                if (!pa_unchunk(b, o)) bad = srel;
                for (int i = 0; i < 4 && bad.empty(); i++) {
                    if (k.pics[i] < 0 || J->pics.p[k.pics[i]].empty()) continue;
                    const int p = k.pics[i];
                    PaImg im;
                    if (!pa_load(J->pics.p[p], im) || !pa_rw4_put(o, k.tex[i], p == JP_NORMAL ? "_nm." : p == JP_SHINE ? "_sm." : "_cm.", im, p == JP_JERSEY ? 2048 : 1024)) bad = path_text(J->pics.p[p].filename());
                    else if (!J->pics.keep && (p == JP_JERSEY || p == JP_NUMBERS || p == JP_PANTS)) pa_rw4_flat(o, k.tex[i]);   /* the pictures for these come after it */
                }
                if (bad.empty() && J->nw && !pa_rw4_rename(o, to)) bad = srel;
            }
            if (!bad.empty()) {
                static std::set<std::string> told;
                if (told.insert(to + bad).second) printf("[teams] jersey %s: %s could not be used\n", to.c_str(), bad.c_str());
                return 0;
            }
            std::filesystem::create_directories(file.parent_path(), ec);
            FILE* f = _wfopen(file.c_str(), L"wb");
            bool ok = f && fwrite(o.data(), 1, o.size(), f) == o.size();
            if (f) ok = fclose(f) == 0 && ok;
            if (!ok) { std::filesystem::remove(file, ec); return 0; }
            printf("[teams] jersey %s: %s%s%s made%s (%zu KB, %lld ms)\n", to.c_str(), (dir + k.pre).c_str(), to.c_str(), k.suf, pics ? " with the pack's pictures" : "", o.size() / 1024, (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
        }
        snprintf(out, cap, "%s", path_text(file).c_str());
        for (char* c = out; *c; c++) if (*c == '\\') *c = '/';
        return 1;
    }
    return 0;
}
#endif

/* ==== part 3: Season and the rink =================================================================== */
#if NHL_PACK_PART == 3
#undef NHL_PACK_PART

static void season_date(int day, uint8_t& mon, uint8_t& d) { int m = 0; while (m < 7 && day >= kSeasonLen[m]) day -= kSeasonLen[m++]; mon = (uint8_t)kSeasonMon[m]; d = (uint8_t)day; }
static const size_t kPackMaxGames = 0x546;   /* the game's schedule buffer */

/* date,home,away (abbreviations); a header line names other orders */
static bool pack_schedule_file(const PackLeague& L, const std::vector<const PackTeam*>& ts, std::vector<std::pair<int, PackGame>>& out)
{
    FILE* f = _wfopen(L.sched.c_str(), L"rb");
    if (!f) return false;
    char buf[1024]; int cd = 0, ch = 1, ca = 2, line = 0, bad = 0;
    std::set<std::pair<int, int>> busy;
    while (fgets(buf, sizeof buf, f)) {
        line++;
        std::string l = buf;
        if (l.compare(0, 3, "\xEF\xBB\xBF") == 0) l.erase(0, 3);
        l = trim(l);
        if (l.empty() || l[0] == '#') continue;
        const std::vector<std::string> c = csv_cells(l, l.find(',') == std::string::npos ? ';' : ',');
        bool head = false;
        for (size_t i = 0; i < c.size(); i++) { const std::string x = lower(c[i]); if (x == "date") { cd = (int)i; head = true; } else if (x == "home") { ch = (int)i; head = true; } else if (x == "away" || x == "visitor") { ca = (int)i; head = true; } }
        if (head) continue;
        const auto team = [&](int k) { for (size_t i = 0; i < ts.size(); i++) if (k < (int)c.size() && (_stricmp(ts[i]->uabbr.c_str(), c[(size_t)k].c_str()) == 0 || _stricmp(ts[i]->name.c_str(), c[(size_t)k].c_str()) == 0)) return (int)i; return -1; };
        const int d = cd < (int)c.size() ? season_day(c[(size_t)cd]) : -1, h = team(ch), a = team(ca);
        const char* why = d < 0 ? "the date is not one from Sep 1 to Apr 15" : h < 0 ? "no such home team in this league" : a < 0 ? "no such away team in this league" : h == a ? "a team against itself" :
                          busy.count({ d, h }) || busy.count({ d, a }) ? "one of the teams plays twice that day" : out.size() >= kPackMaxGames ? "more than 1350 games" : nullptr;
        if (why) { if (bad++ < 8) printf("[teams] season: %s line %d: %s -- skipped\n", path_text(L.sched.filename()).c_str(), line, why); continue; }
        busy.insert({ d, h }); busy.insert({ d, a });
        PackGame g = { 0, 0, (uint8_t)h, (uint8_t)a }; season_date(d, g.mon, g.day);
        out.push_back({ d, g });
    }
    fclose(f);
    std::stable_sort(out.begin(), out.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    printf("[teams] season: %s: %zu games%s\n", path_text(L.sched.filename()).c_str(), out.size(), bad ? (", " + std::to_string(bad) + " lines skipped").c_str() : "");
    return !out.empty();
}

/* A schedule from the league's games keys. false = the pack sets none of them (the round robin then). */
static bool pack_schedule_own(int league, std::vector<PackGame>& out)
{
    const PackLeague* L = pack_league(league);
    if (!L) return false;
    std::vector<const PackTeam*> ts;
    for (const auto& t : g_pack_teams) if ((int)t.league == league && ts.size() < 32) ts.push_back(&t);
    const int n = (int)ts.size();
    std::vector<std::pair<int, PackGame>> gs;
    if (n < 2) return false;
    if (!L->sched.empty() && pack_schedule_file(*L, ts, gs)) { for (const auto& g : gs) out.push_back(g.second); return true; }
    const bool by_group = L->g_div >= 0 || L->g_conf >= 0 || L->g_other >= 0;
    if (!by_group && !L->games && L->first < 0 && L->last < 0) return false;
    /* how often each pair meets */
    std::vector<int> cnt((size_t)n * n, 0);
    const auto rel = [&](int i, int j) { return ts[i]->g_conf != ts[j]->g_conf ? 2 : ts[i]->g_div != ts[j]->g_div || ts[i]->g_div == ts[i]->g_conf ? 1 : 0; };   /* 0 same division, 1 conference, 2 other */
    const auto set = [&](int i, int j, int v) { cnt[(size_t)i * n + j] = cnt[(size_t)j * n + i] = v; };
    const auto total = [&] { size_t s = 0; for (int v : cnt) s += (size_t)v; return s / 2; };
    if (by_group) {
        int w[3] = { L->g_div, L->g_conf, L->g_other };
        bool divs = false; for (const PackTeam* t : ts) divs |= t->g_div != t->g_conf;
        if (w[1] < 0) w[1] = w[0] >= 0 && (w[2] < 0 || !divs) ? w[0] : std::max(2, w[2]);   /* no divisions: the conference is one */
        if (w[0] < 0) w[0] = w[1];
        if (w[2] < 0) w[2] = std::min(2, w[1]);
        for (;;) {
            for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) set(i, j, w[rel(i, j)]);
            if (total() <= kPackMaxGames) break;
            int* m = std::max_element(w, w + 3); (*m)--;
            printf("[teams] season: league %d: more than 1350 games, one fewer against each %s team\n", league, m == w ? "division" : m == w + 1 ? "conference" : "other");
        }
    } else {
        int N = L->games ? L->games : 68;
        while ((size_t)N * n / 2 > kPackMaxGames) N--;
        if ((N & 1) && (n & 1)) N--;   /* an odd number of teams cannot all play an odd number of games */
        if (L->games && N != L->games) printf("[teams] season: league %d: %d games a team (not %d: %d teams, 1350 games at most)\n", league, N, L->games, n);
        const int q = N / (n - 1); int r = N % (n - 1);
        for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) set(i, j, q);
        /* the rest: neighbours in a ring ordered by conference and division, so rivals meet more often */
        std::vector<int> ring((size_t)n);
        for (int i = 0; i < n; i++) ring[(size_t)i] = i;
        std::stable_sort(ring.begin(), ring.end(), [&](int a, int b) { return std::make_pair(ts[a]->g_conf, ts[a]->g_div) < std::make_pair(ts[b]->g_conf, ts[b]->g_div); });
        const auto more = [&](int a, int b) { set(a, b, cnt[(size_t)a * n + b] + 1); };
        for (int k = 1; r >= 2; k++, r -= 2) for (int i = 0; i < n; i++) more(ring[(size_t)i], ring[(size_t)((i + k) % n)]);
        if (r == 1) for (int i = 0; i < n / 2; i++) more(ring[(size_t)i], ring[(size_t)(i + n / 2)]);
    }
    /* home and away as even as possible */
    struct G { int h, a; };
    std::vector<G> games;
    std::vector<int> homes((size_t)n, 0), left((size_t)n, 0);
    for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) {
        const int c = cnt[(size_t)i * n + j];
        for (int k = 0; k < c / 2; k++) { games.push_back({ i, j }); games.push_back({ j, i }); }
        if (c & 1) { const bool ih = homes[(size_t)i] != homes[(size_t)j] ? homes[(size_t)i] < homes[(size_t)j] : ((i + j) & 1) != 0; homes[(size_t)(ih ? i : j)]++; homes[(size_t)(ih ? j : i)]--; games.push_back(ih ? G{ i, j } : G{ j, i }); }
        left[(size_t)i] += c; left[(size_t)j] += c;
    }
    if (games.empty()) return false;
    uint32_t rnd = 0x1234567u + (uint32_t)n * 977u;
    for (size_t i = games.size() - 1; i > 0; i--) { rnd = rnd * 1664525u + 1013904223u; std::swap(games[i], games[(rnd >> 8) % (i + 1)]); }
    /* days: the games spread evenly; a day takes the games of the teams with most left to play, no team twice a day,
     * and rather not two days in a row */
    int d0 = L->first >= 0 ? L->first : 2, d1 = L->last >= 0 ? L->last : 208;   /* 3 Sep .. 28 Mar */
    const int most = *std::max_element(left.begin(), left.end());
    if (d1 - d0 + 1 < most + most / 6) { d1 = std::min(226, d0 + most + most / 6); if (d1 - d0 + 1 < most) d0 = std::max(0, d1 - most - most / 6); printf("[teams] season: league %d: not enough days for %d games, the dates were widened\n", league, most); }
    const int D = d1 - d0 + 1;
    std::vector<int> last_day((size_t)n, -9);
    std::vector<uint8_t> done(games.size(), 0);
    size_t placed = 0;
    for (int d = 0; d < 227 - d0 && placed < games.size(); d++) {
        const size_t want = d >= D ? games.size() : (games.size() * (size_t)(d + 1) + (size_t)D - 1) / (size_t)D;
        for (int rest = 0; rest < 2 && placed < want; rest++)
            while (placed < want) {
                int best = -1, bs = -1;
                for (size_t g = 0; g < games.size(); g++) {
                    if (done[g]) continue;
                    const int h = games[g].h, a = games[g].a, lh = last_day[(size_t)h], la = last_day[(size_t)a];
                    if (lh == d || la == d || (!rest && (lh == d - 1 || la == d - 1))) continue;
                    const int s = std::max(left[(size_t)h], left[(size_t)a]) * 64 + left[(size_t)h] + left[(size_t)a];
                    if (s > bs) { bs = s; best = (int)g; }
                }
                if (best < 0) break;
                const G g = games[(size_t)best];
                done[(size_t)best] = 1; placed++; left[(size_t)g.h]--; left[(size_t)g.a]--; last_day[(size_t)g.h] = last_day[(size_t)g.a] = d;
                PackGame pg = { 0, 0, (uint8_t)g.h, (uint8_t)g.a }; season_date(d0 + d, pg.mon, pg.day);
                out.push_back(pg);
            }
    }
    if (placed < games.size()) printf("[teams] season: league %d: %zu games did not fit in the calendar\n", league, games.size() - placed);
    return !out.empty();
}

/* A pack league's playoffs: how many teams (16 / 8 / 4 / 2) and the game's bracket type: 8 = the NHL's (16 teams, top 3
 * a division + 2 wildcards a conference), 1 = each conference's best, 3 = the league's best. The game's default (8 / 16)
 * never ends a playoff round in a smaller league, so a small league gets the largest bracket it fills. */
extern "C" int nhl_pack_bracket(int league, int* type_out)
{
    const PackLeague* L = pack_league(league);
    if (!L) { *type_out = 8; return 16; }
    int n = 0; std::map<int, int> conf; std::map<std::pair<int, int>, int> div; bool divs = false;
    for (const auto& t : g_pack_teams) if ((int)t.league == league) { n++; conf[(int)t.g_conf]++; div[{ (int)t.g_conf, (int)t.g_div }]++; divs |= t.g_div != t.g_conf; }
    int teams = L->po_teams > 0 ? L->po_teams : 16, least_conf = 99, least_div = 99;
    while (teams > 2 && teams > n) teams /= 2;
    for (const auto& c : conf) least_conf = std::min(least_conf, c.second);
    for (const auto& c : div) least_div = std::min(least_div, c.second);
    const bool conf_ok = conf.size() == 2 && least_conf >= teams / 2, div_ok = conf_ok && divs && div.size() == 4 && teams == 16 && least_div >= 3;
    int type = L->po_type >= 0 ? L->po_type : div_ok ? 8 : conf_ok ? 1 : 3;
    if (type == 8 && !div_ok) type = conf_ok ? 1 : 3;
    if (type == 1 && !conf_ok) type = 3;
    if (teams == 2 && conf_ok) type = 1;                 /* the league bracket has no final-only form */
    if (teams == 2 && !conf_ok && n >= 4) teams = 4;
    *type_out = type;
    return teams;
}
/* Exit of func_00232294 (a Season's default settings). Option words: +0x90 = playoff teams, +0x60 = bracket type, +0x24 =
 * series length (0..3 = best of 1 / 3 / 5 / 7), +0x6C..+0x7C = each round's (the menu shows "Authentic" when they
 * differ); the player can still change them in the menu. */
extern "C" void nhl_pack_season_defaults(uint32_t opt, uint32_t league)
{
    const PackLeague* L = opt ? pack_league((int)league) : nullptr;
    if (!L) return;
    int type = 8;
    const int teams = nhl_pack_bracket((int)league, &type);
    const auto opt_set = [&](uint32_t o, int v) { uint8_t* p = vm_base + opt + o; p[0] = p[1] = p[2] = 0; p[3] = (uint8_t)v; };
    opt_set(0x90, teams); opt_set(0x60, type);
    const auto tname = [](int x) { return x == 8 ? "division" : x == 1 ? "conference" : "league"; };
    printf("[teams] season: league %u: playoffs with %d teams, by %s\n", league, teams, tname(type));
    if (L->po_teams > teams) printf("[teams] season: league %u: playoff_teams = %d is more than the league has\n", league, L->po_teams);
    if (L->po_type >= 0 && L->po_type != type) printf("[teams] season: league %u: playoff_format = %s doesn't fit its groups or playoff_teams\n", league, tname(L->po_type));
    if (L->series < 0) return;
    for (uint32_t o : { 0x24u, 0x6Cu, 0x70u, 0x74u, 0x78u, 0x7Cu }) { uint8_t* p = vm_base + opt + o; p[0] = p[1] = p[2] = 0; p[3] = (uint8_t)L->series; }
    printf("[teams] season: league %u: playoffs best of %d\n", league, L->series * 2 + 1);
}
/* Legacy func_0026E688 (first playoff round), bracket type 3 (the league's best): the qualifiers' list { group, n, ids*, -,
 * sublists, sublist**, - } comes split by conference, the games pair it as a whole (i against n-1-i) and the winners are
 * picked inside each half, so both teams of one series went on. Writes the ids as one list at `out` and returns how many
 * (0 = leave it): one list a conference is crossed over (A1 B1 A2 B2: A1-B2, B1-A2). */
extern "C" uint32_t nhl_pack_flat(uint32_t league, uint32_t type, uint32_t list, uint32_t out)
{
    if (type != 3 || !list || !pack_league((int)league)) return 0;
    const auto rd = [](uint32_t a) { const uint8_t* p = vm_base + a; return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; };
    std::vector<std::vector<uint32_t>> part;
    const std::function<void(uint32_t, std::vector<uint32_t>&, int)> take = [&](uint32_t l, std::vector<uint32_t>& v, int depth) {
        const uint32_t n = rd(l + 4), ids = rd(l + 8), ns = rd(l + 0x10), sub = rd(l + 0x14);
        for (uint32_t i = 0; ids && i < n && i < 16; i++) v.push_back(rd(ids + i * 4));
        for (uint32_t i = 0; sub && depth < 3 && i < ns && i < 8; i++) if (const uint32_t s = rd(sub + i * 4)) take(s, v, depth + 1);
    };
    const uint32_t ns = rd(list + 0x10), sub = rd(list + 0x14);
    if (!ns || ns > 8 || !sub) return 0;
    for (uint32_t i = 0; i < ns; i++) if (const uint32_t s = rd(sub + i * 4)) { part.emplace_back(); take(s, part.back(), 1); }
    std::vector<uint32_t> v;
    for (size_t k = 0; k < 16; k++) for (const auto& c : part) if (k < c.size() && v.size() < 16) v.push_back(c[k]);
    if (v.size() < 2) return 0;
    for (size_t i = 0; i < v.size(); i++) { uint8_t* p = vm_base + out + i * 4; p[0] = (uint8_t)(v[i] >> 24); p[1] = (uint8_t)(v[i] >> 16); p[2] = (uint8_t)(v[i] >> 8); p[3] = (uint8_t)v[i]; }
    return (uint32_t)v.size();
}
/* The rink: func_0021CB40 (r4 ice struct, r6 league) writes the ad of each spot at struct + 0xC..0x1B (4 centre, 2
 * blue line, 4 faceoff, 4 goal line, 2 behind the nets); func_015A27C4 asks for ice_lines_<n>. The league of the last call is the home team's. */
static int g_ice_league = 0;
extern "C" void nhl_pack_ice_spots(uint32_t ice, uint32_t league)
{
    g_ice_league = (int)league;
    const PackLeague* L = !ice ? nullptr : league < 22 ? stock_league_block((int)league) : pack_league((int)league);
    if (L) for (int i = 0; i < 16; i++) if (L->spot[i] >= 0) vm_base[ice + 0xC + (uint32_t)i] = (uint8_t)L->spot[i];
    /* [383] The game leaves the two net slots at "none" (-1), so nothing is ever drawn there; 75 and 76 are their ads'
     * places right after goal line 4's. Only when a pack fills one of them. */
    const bool net = L && (L->spot[14] >= 0 || L->spot[15] >= 0);
    for (uint32_t i = 0; i < 2; i++) put_be32(vm_base + NHL_PACK_ICE_SLOTS + (17 + i) * 4, net ? 75 + i : 0xFFFFFFFFu);
}
extern "C" uint32_t nhl_pack_ice_lines(uint32_t n)
{
    const PackLeague* L = g_ice_league < 22 ? stock_league_block(g_ice_league) : pack_league(g_ice_league);
    return L && L->lines >= 0 ? (uint32_t)L->lines : n;
}
/* The number in the league logo's file name (l<code>.big): its own when the pack has a logo, else 5 (custom teams') */
extern "C" int nhl_teampack_league_code(unsigned id) { const PackLeague* L = pack_league((int)id); return L && !L->logo.empty() ? (int)id : 5; }
#endif

/* ==== part 4: the roster ============================================================================ */
#if NHL_PACK_PART == 4
#undef NHL_PACK_PART

/* ---- [NHL-384] pictures of jerseys and new jerseys, every roster load ----
 * A new jersey is one more row of the jersey table: a copy of one the team has, with a variant (0 to 30: the field has 5 bits, and its
 * helmets and gloves are number + 1; the menu index has 5 bits too, 32 jerseys a team) that no jersey and no file has. Its helmets and gloves are equipment variant N + 1 like any other. */
static int pack_new_jerseys(std::vector<uint8_t>& db, uint32_t dbsize)
{
    std::lock_guard<std::recursive_mutex> lk(g_jer_mu);
    g_jer_art.clear(); g_jer_added.clear();
    bool any = false;
    for (const auto& e : g_pack_jerseys) any |= e.nwno || e.pics.any();
    if (!any) return 0;
    TabRef T, J, E;
    uint32_t ao, ab, to, tb, so, sb, vo, vb, fo, fb, aro, arb, lo, lb, dfo, dfb, sho, shb, ixo, ixb, lko, lkb;
    if (!tab_ref(db, dbsize, "ttOk", T) || !tab_field(db, T, "RPbr", ao, ab) || !tab_ref(db, dbsize, "wgjx", J) || !tab_field(db, J, "gXCm", to, tb) ||
        !tab_field(db, J, "RLVc", so, sb) || !tab_field(db, J, "TccF", vo, vb) || !tab_field(db, J, "XOdd", fo, fb) || !tab_field(db, J, "LQDG", aro, arb) || !tab_field(db, J, "gZuU", lo, lb) ||
        !tab_field(db, J, "MSFy", dfo, dfb) || !tab_field(db, J, "rhgU", sho, shb) || !tab_field(db, J, "xnYt", ixo, ixb) || !tab_field(db, J, "PnIv", lko, lkb)) { printf("[teams] jerseys: tables not found\n"); return 0; }
    const auto row = [&](uint32_t r) { return &db[J.rows + (size_t)r * J.recb]; };
    const auto slot_of = [&](const std::string& key) {
        for (const auto& t : g_pack_teams) if (_stricmp(t.uabbr.c_str(), key.c_str()) == 0) return (int)t.slot;
        for (uint32_t s = 0; s < T.cnt; s++) {
            const char* p = (const char*)&db[T.rows + (size_t)s * T.recb] + ao / 8;
            if (edit_is(key, s, std::string(p, strnlen(p, ab / 8)))) return (int)s;
        }
        return -1;
    };
    const auto draw = [](uint32_t s, uint32_t a, uint32_t v, const JerseyPics& p) {   /* a later block's pictures win */
        for (auto& j : g_jer_art) if (j.s == s && j.a == a && j.v == v) { for (int i = 0; i < JP_N; i++) if (!p.p[i].empty()) j.pics.p[i] = p.p[i]; j.pics.keep |= p.keep; return; }
        JerArt j; j.s = j.fs = s; j.a = j.fa = a; j.v = j.fv = v; j.pics = p; g_jer_art.push_back(j);
    };
    const uint32_t had = J.cnt;
    int drawn = 0;
    for (const auto& e : g_pack_jerseys) {   /* pictures on jerseys that are there */
        if (e.nwno || !e.pics.any()) continue;
        const int slot = e.tex >= 0 ? -1 : slot_of(e.abbr);
        int hit = 0;
        for (uint32_t r = 0; r < had; r++) {
            const uint8_t* q = row(r);
            const uint32_t s = row_get(q, so, sb), a = row_get(q, aro, arb), v = row_get(q, vo, vb);
            if (e.tex >= 0 ? (int)s != e.tex || a != e.tex_art || v != e.tex_var
                           : (int)row_get(q, to, tb) != slot || (e.era >= 0 && s != (e.era == 0 ? 1u : 0u)) || (e.loc >= 0 ? (int)row_get(q, lo, lb) != e.loc : (int)v != e.variant - 1)) continue;
            if (!hit++) drawn++;
            draw(s, a, v, e.pics);
        }
        if (!hit) printf("[teams] pack %s: [%s]: the pictures are for a jersey this roster does not have\n", e.file.c_str(), e.head.c_str());
    }
    if (g_pack_ids.empty()) pack_ids_load();
    uint32_t eto = 0, etb = 0, evo = 0, evb = 0, ero = 0, erb = 0, eio = 0, eib = 0;
    const bool eq = tab_ref(db, dbsize, "vbHh", E) && tab_field(db, E, "BSXd", eto, etb) && tab_field(db, E, "TccF", evo, evb) && tab_field(db, E, "RbhV", ero, erb) && tab_field(db, E, "qEfv", eio, eib);
    int added = 0;
    for (auto& e : g_pack_jerseys) {
        if (!e.nwno) continue;
        const auto no = [&](const char* why) { printf("[teams] pack %s: [%s]: %s -- not added\n", e.file.c_str(), e.head.c_str(), why); };
        const auto same = [&](PackEquip& x, int s, uint32_t a, uint32_t v) {   /* the blocks of this jersey */
            if (x.nwno != e.nwno || x.file != e.file || _stricmp(x.abbr.c_str(), e.abbr.c_str()) != 0) return;
            x.tex = s; x.tex_art = a; x.tex_var = v; x.era = s == 1 ? 0 : 1; x.variant = (int)v + 1;
        };
        for (auto& x : g_pack_equip) same(x, -1, 0, 0);
        e.tex = -1;
        const int slot = slot_of(e.abbr);
        if (slot < 0) { no("no such team"); continue; }
        unsigned cs = 0, ca = 0, cv = 0;
        const bool named = !e.copy.empty();
        if (named && sscanf(e.copy.c_str() + (e.copy.compare(0, 7, "jersey_") == 0 ? 7 : 0), "%u_%u_%u", &cs, &ca, &cv) != 3) { no("copy = is a jersey id like 1_12_0"); continue; }
        int src = -1, score = -1, own_art = -1;
        uint32_t next = 0;
        for (uint32_t r = 0; r < had; r++) {
            const uint8_t* q = row(r);
            const bool mine = (int)row_get(q, to, tb) == slot;
            const uint32_t s = row_get(q, so, sb);
            if (mine && s == 1 && own_art < 0) own_art = (int)row_get(q, aro, arb);
            int c = -1;
            if (named) { if (s == cs && row_get(q, aro, arb) == ca && row_get(q, vo, vb) == cv) c = mine ? 2 : 1; }
            else if (mine) c = (s == 1 ? 4 : 0) + (row_get(q, dfo, dfb) ? 2 : 0) + ((int)row_get(q, lo, lb) == (e.ntype == 1 ? 1 : 0) ? 1 : 0);
            if (c > score) { score = c; src = (int)r; }
        }
        for (uint32_t r = 0; r < J.cnt; r++) if ((int)row_get(row(r), to, tb) == slot) next = std::max(next, row_get(row(r), ixo, ixb) + 1);
        if (src < 0) { no(named ? "the jersey to copy is not in this roster" : "the team has no jersey to copy"); continue; }
        const uint32_t fs = row_get(row((uint32_t)src), so, sb), fa = row_get(row((uint32_t)src), aro, arb), fv = row_get(row((uint32_t)src), vo, vb);
        const uint32_t art = (int)row_get(row((uint32_t)src), to, tb) == slot || own_art < 0 ? fa : (uint32_t)own_art;   /* another team's jersey, under this team's id */
        if (J.cnt >= J.cap) { no("the roster has no room for more jerseys"); continue; }
        if (next >> ixb) { no("the team has 32 jerseys, the most the roster can hold"); continue; }
        const int v = pack_id_pick("jersey_" + std::to_string(fs) + "_" + std::to_string(art) + "|" + e.file + "|" + lower(e.abbr) + "|" + std::to_string(e.nwno), 0, std::min<int>((1 << vb) - 1, eq ? (1 << evb) - 2 : 30), [&](int i) {
            for (uint32_t r = 0; r < J.cnt; r++) if (row_get(row(r), so, sb) == fs && row_get(row(r), aro, arb) == art && row_get(row(r), vo, vb) == (uint32_t)i) return false;
            const std::string rel = "rendering/jersey/texlib_" + std::to_string(fs) + "_" + std::to_string(art) + "_" + std::to_string(i) + ".rpsgl";
            if (usrdir_has(rel)) return false;
            std::lock_guard<std::mutex> l2(g_art_mu);
            eb_index_locked();
            return !eb_find(rel);
        });
        if (v < 0) { no("the team has no free jersey id left (0 to 30)"); continue; }
        const uint32_t r = J.cnt++;
        put_be16(&db[J.h + 0x16], (uint16_t)J.cnt);
        uint8_t* q = row(r);
        memcpy(q, row((uint32_t)src), J.recb);
        row_put(q, to, tb, (uint32_t)slot); row_put(q, vo, vb, (uint32_t)v); row_put(q, fo, fb, (uint32_t)v); row_put(q, aro, arb, art);
        row_put(q, lo, lb, e.ntype >= 0 ? (uint32_t)e.ntype : 2u); row_put(q, dfo, dfb, 0); row_put(q, lko, lkb, 0); row_put(q, ixo, ixb, next);
        if (e.light >= 0) row_put(q, sho, shb, (uint32_t)e.light);
        JerArt ja; ja.s = fs; ja.a = art; ja.v = (uint32_t)v; ja.fs = fs; ja.fa = fa; ja.fv = fv; ja.nw = true; ja.pics = e.pics;
        g_jer_art.push_back(ja);
        bool eqr = false;
        if (eq) {   /* the copied jersey's own helmets and gloves, when it has any */
            const uint32_t team = row_get(row((uint32_t)src), to, tb) + 1, er = fs == 1 ? 0u : 1u, n0 = E.cnt;
            const auto erow = [&](uint32_t i) { return &db[E.rows + (size_t)i * E.recb]; };
            for (uint32_t i = 0; i < n0; i++) eqr |= row_get(erow(i), eto, etb) == (uint32_t)slot + 1 && row_get(erow(i), ero, erb) == er && row_get(erow(i), evo, evb) == (uint32_t)v + 1;
            if (!eqr) for (uint32_t i = 0; i < n0 && E.cnt < E.cap && !(E.cnt >> eib) && !((uint32_t)(v + 1) >> evb); i++) {
                if (row_get(erow(i), eto, etb) != team || row_get(erow(i), ero, erb) != er || row_get(erow(i), evo, evb) != fv + 1) continue;
                uint8_t* d = erow(E.cnt);
                memcpy(d, erow(i), E.recb);
                row_put(d, eto, etb, (uint32_t)slot + 1); row_put(d, evo, evb, (uint32_t)v + 1); row_put(d, eio, eib, E.cnt);
                E.cnt++;
            }
            put_be16(&db[E.h + 0x16], (uint16_t)E.cnt);
        }
        g_jer_added.push_back({ (uint32_t)slot, fs, art, (uint32_t)v, !eqr });
        same(e, (int)fs, art, (uint32_t)v);
        for (auto& x : g_pack_equip) same(x, (int)fs, art, (uint32_t)v);
        added++;
        printf("[teams] new jersey: %s \"%s\" = %u_%u_%d, a copy of %u_%u_%u%s\n", e.abbr.c_str(), e.name.c_str(), fs, art, v, fs, fa, fv, e.pics.any() ? " with its own pictures" : "");
    }
    pack_ids_save();
    printf("[teams] jerseys: %d added, pictures on %d (table: %u of %u rows)\n", added, drawn, J.cnt, J.cap);
    return added;
}
/* A saved roster keeps none of the added rows: it stays good without the pack, and the next load adds them again */
static int pack_new_jerseys_strip(std::vector<uint8_t>& db, uint32_t dbsize)
{
    if (g_jer_added.empty()) return 0;
    TabRef J, E;
    uint32_t to = 0, tb = 0, so = 0, sb = 0, vo = 0, vb = 0, ao = 0, ab = 0, io = 0, ib = 0;
    int gone = 0;
    const auto drop = [&](TabRef& R, uint32_t r) {
        uint8_t* p = &db[R.rows + (size_t)r * R.recb];
        memmove(p, p + R.recb, (size_t)(R.cnt - r - 1) * R.recb);
        memset(&db[R.rows + (size_t)(R.cnt - 1) * R.recb], 0, R.recb);
        R.cnt--; put_be16(&db[R.h + 0x16], (uint16_t)R.cnt); gone++;
    };
    if (tab_ref(db, dbsize, "wgjx", J) && tab_field(db, J, "gXCm", to, tb) && tab_field(db, J, "RLVc", so, sb) && tab_field(db, J, "TccF", vo, vb) && tab_field(db, J, "LQDG", ao, ab))
        for (uint32_t r = J.cnt; r-- > 0; ) {
            const uint8_t* q = &db[J.rows + (size_t)r * J.recb];
            for (const auto& a : g_jer_added) if (row_get(q, to, tb) == a.slot && row_get(q, so, sb) == a.s && row_get(q, vo, vb) == a.v && row_get(q, ao, ab) == a.a) { drop(J, r); break; }
        }
    const int jn = gone;
    if (tab_ref(db, dbsize, "vbHh", E) && tab_field(db, E, "BSXd", to, tb) && tab_field(db, E, "RbhV", so, sb) && tab_field(db, E, "TccF", vo, vb) && tab_field(db, E, "qEfv", io, ib))
        for (uint32_t r = E.cnt; r-- > 0; ) {
            const uint8_t* q = &db[E.rows + (size_t)r * E.recb];
            for (const auto& a : g_jer_added) if (a.equip && row_get(q, to, tb) == a.slot + 1 && row_get(q, so, sb) == (a.s == 1 ? 0u : 1u) && row_get(q, vo, vb) == a.v + 1) {
                drop(E, r);
                for (uint32_t k = r; k < E.cnt; k++) { uint8_t* p = &db[E.rows + (size_t)k * E.recb]; if (row_get(p, io, ib) == k + 1) row_put(p, io, ib, k); }
                break;
            }
        }
    if (gone) printf("[teams] save: %d added jersey(s) and %d of their helmet / glove rows left out (the pack adds them again)\n", jn, gone - jn);
    return gone;
}


/* The game's own names of the roster's fields (db/nhlng-meta.xml): a pack may use any of them as a key */
struct MetaField { char s[5]; int low; bool str; };
static const std::map<std::string, MetaField>& meta_fields(const char* table)
{
    static std::map<std::string, std::map<std::string, MetaField>> M;
    static bool made = false;
    if (!made) {
        made = true;
        char big[1200];
        std::vector<uint8_t> x;
        ps3_fs_translate("/dev_bdvd/PS3_GAME/USRDIR/cacheboot.big", big, sizeof big);
        if (t32::eb_read(big, "db/nhlng-meta.xml", x)) {
            const std::string s(x.begin(), x.end());
            const auto attr = [&](size_t a, size_t e, const char* k) -> std::string {
                const std::string w = std::string(" ") + k + "=\"";
                const size_t p = s.find(w, a);
                if (p == std::string::npos || p >= e) return "";
                const size_t q = s.find('"', p + w.size());
                return q == std::string::npos ? "" : s.substr(p + w.size(), q - p - w.size());
            };
            std::string tab;
            for (size_t p = 0; (p = s.find('<', p)) != std::string::npos; p++) {
                const size_t e = s.find('>', p);
                if (e == std::string::npos) break;
                if (s.compare(p, 7, "<table ") == 0) tab = attr(p, e, "shortname");
                else if (s.compare(p, 7, "<field ") == 0) {
                    const std::string sn = attr(p, e, "shortname");
                    if (sn.size() != 4) continue;
                    MetaField f = {}; memcpy(f.s, sn.data(), 4); f.low = atoi(attr(p, e, "rangelow").c_str()); f.str = attr(p, e, "type") == "FIELDTYPE_STRING";
                    M[tab][attr(p, e, "name")] = f;
                }
            }
        }
        if (M.empty()) printf("[teams] packs: the game's field names were not found; only the numbered basics work\n");
    }
    return M[table];
}

/* one table row + its field names */
struct RowRef {
    std::vector<uint8_t>* db = nullptr; TabRef T; const std::map<std::string, MetaField>* m = nullptr; uint8_t* row = nullptr;
    bool field(const std::string& n, uint32_t& o, uint32_t& b, int& low, bool& str) const
    {
        const auto it = m->find(n);
        if (!row || it == m->end() || !tab_field(*db, T, it->second.s, o, b)) return false;
        low = it->second.low; str = it->second.str; return true;
    }
    bool has(const std::string& n) const { return m && m->count(n) != 0; }
    int get(const std::string& n) const { uint32_t o = 0, b = 0; int low = 0; bool s = false; return field(n, o, b, low, s) && !s ? (int)row_get(row, o, b) + low : -1; }
    /* 1 = changed, 0 = the same, -1 = does not fit */
    int put(const std::string& n, int v) const
    {
        uint32_t o = 0, b = 0; int low = 0; bool s = false;
        if (!field(n, o, b, low, s) || s) return -1;
        const int64_t r = (int64_t)v - low;
        if (r < 0 || (b < 32 && (r >> b))) return -1;
        if (row_get(row, o, b) == (uint32_t)r) return 0;
        row_put(row, o, b, (uint32_t)r); return 1;
    }
    int put(const std::string& n, const std::string& v) const
    {
        uint32_t o = 0, b = 0; int low = 0; bool s = false;
        if (!field(n, o, b, low, s)) return -1;
        if (!s) return all_digits(v) || (v.size() > 1 && v[0] == '-' && all_digits(v.substr(1))) ? put(n, atoi(v.c_str())) : -1;
        if ((o & 7) || (b & 7)) return -1;
        std::string now((const char*)row + o / 8, strnlen((const char*)row + o / 8, b / 8)), want = v.substr(0, b / 8 - 1);
        if (now == want) return 0;
        str_put(*db, T, row, m->find(n)->second.s, want); return 1;
    }
};
static bool row_ref(std::vector<uint8_t>& db, uint32_t dbsize, const char* table, RowRef& R) { R.db = &db; R.m = &meta_fields(table); R.row = nullptr; return tab_ref(db, dbsize, table, R.T); }
static uint8_t* row_at(const RowRef& R, uint32_t r) { return &(*R.db)[R.T.rows + (size_t)r * R.T.recb]; }

static const uint32_t kArenaStockCap = NHL_PACK_ARENA_CAP;
static const uint32_t kRoomArena = NHL_PACK_ROOM_ARENA;   /* EBOOT room table: {16, 192 / 183 / 182} exhibitionarena */
extern "C" unsigned nhl_arena_cap = kArenaStockCap;

/* key in a [team] block -> the roster's field; "a:" = the arena's */
static const char* const kTeamKeys[][2] = {
    { "pbp", "audioid" }, { "coach", "coachheadid" }, { "pants", "pantsstyle" }, { "socks", "sockstyle" }, { "helmet", "helmetbrand" }, { "visor", "itechvisorcolor" },
    { "rival", "rivalteam" }, { "rival2", "rivalteam2" }, { "farm_team", "ahlaffiliate" }, { "arena_name", "a:arenaname" }, { "arena_city", "a:cityname" },
    { "capacity", "a:maxattendance" }, { "attendance", "a:avgattendance" }, { "goal_horn", "a:goalhorn" }, { "period_horn", "a:periodhorn" }, { "chant", "a:chantaudioid" },
    { "power_ring", "a:powerring" }, { "boards", "a:stanchion" }, { "arena_look", "a:arenaartid" }, { "arena_type", "a:arenatype" }, { "center_line", "a:centerline" },
    { "arena_audio", "a:arenaaudioid" }, { "city_audio", "a:cityaudioid" } };
static const std::set<std::string> kArenaFields = { "arenatype", "bouncemap", "maxattendance", "centericelogo", "chantaudioid", "periodhorn", "stanchion", "cityaudioid", "puck", "cityname",
    "arenaartid", "avgattendance", "centerline", "arenaname", "arenaaudioid", "powerring", "goalhorn" };
/* set by the pack itself, never through a key */
static const std::set<std::string> kTeamFixed = { "index", "artid", "artabbr", "fullname", "shortname", "abbrname", "league", "leaguegroup", "conferencegroup", "divisiongroup", "active" };

/* A team by slot number, abbreviation or full name; -1 = none */
static int team_by(const RowRef& T, const std::string& v)
{
    if (all_digits(v)) { const int n = atoi(v.c_str()); return n < (int)T.T.cnt ? n : -1; }
    for (const auto& t : g_pack_teams) if (_stricmp(t.uabbr.c_str(), v.c_str()) == 0 && t.slot < T.T.cnt) return (int)t.slot;
    for (const char* f : { "artabbr", "abbrname", "fullname" }) {
        const auto it = T.m->find(f); uint32_t o = 0, b = 0;
        if (it == T.m->end() || !tab_field(*T.db, T.T, it->second.s, o, b)) continue;
        for (uint32_t r = 0; r < T.T.cnt; r++) { const char* p = (const char*)row_at(T, r) + o / 8; if (_stricmp(std::string(p, strnlen(p, b / 8)).c_str(), v.c_str()) == 0) return (int)r; }
    }
    return -1;
}

/* source = BOS (a team's abbreviation) -> its slot, before the teams are added */
static void pack_sources(std::vector<uint8_t>& db, uint32_t dbsize)
{
    RowRef T;
    if (!row_ref(db, dbsize, "ttOk", T)) return;
    for (auto& t : g_pack_teams) {
        if (t.src_txt.empty()) continue;
        const int s = team_by(T, t.src_txt);
        if (s >= 0 && s < 252) t.src = (uint32_t)s;
        else { printf("[teams] pack %s: %s: source = %s is no team of this roster, the default is used\n", t.file.c_str(), t.abbr.c_str(), t.src_txt.c_str()); t.src = kPackDefaultSource; if (t.plain == 0xFFFFFFFFu) t.plain = kPackPlainDefault; }
    }
}

/* Every load, teams just added and teams a saved roster holds alike: the [team] block's other keys */
static int pack_team_fields(std::vector<uint8_t>& db, uint32_t dbsize)
{
    RowRef T, A, S;
    if ((g_pack_teams.empty() && g_team_edits.empty()) || !row_ref(db, dbsize, "ttOk", T) || !row_ref(db, dbsize, "OEtS", A) || !row_ref(db, dbsize, "oYeE", S)) return 0;
    int writes = 0, arenas = 0, touched = 0;
    /* [NHL-377] the game's own teams take the same keys, in a [BOS Team] block */
    std::vector<PackTeam> all = g_pack_teams;
    const size_t packs = all.size();
    for (const auto& e : g_team_edits) {
        PackTeam t;
        for (uint32_t r = 0; r < std::min<uint32_t>(T.T.cnt, 252) && t.abbr.empty(); r++) {
            uint32_t o = 0, b = 0;
            if (!tab_field(db, T.T, "RPbr", o, b)) break;
            const char* p = (const char*)row_at(T, r) + o / 8;
            if (edit_is(e.key, r, std::string(p, strnlen(p, b / 8)))) { t.slot = r; t.abbr = e.key; }
        }
        if (t.abbr.empty()) continue;   /* team_edits_apply says so */
        t.file = e.file; t.ex = e.ex; t.cline = e.cline; t.center_ice = e.center_ice;
        all.push_back(t);
    }
    for (size_t ti = 0; ti < all.size(); ti++) {
        const PackTeam& t = all[ti];
        const bool stock = ti >= packs;
        if ((t.ex.empty() && t.cline < 0 && t.center_ice.empty() && t.logo.empty()) || t.slot >= T.T.cnt) continue;
        T.row = row_at(T, t.slot); S.row = t.slot < S.T.cnt ? row_at(S, t.slot) : nullptr;
        uint32_t ko = 0, kb = 0;
        if (!tab_field(db, T.T, "RPbr", ko, kb) || _stricmp(std::string((const char*)T.row + ko / 8, strnlen((const char*)T.row + ko / 8, kb / 8)).c_str(), t.abbr.c_str()) != 0) continue;   /* another team's slot */
        const int w0 = writes;
        const auto bad = [&](const std::string& k, const std::string& v, const char* why) { printf("[teams] pack %s: %s: %s = '%s' %s\n", t.file.c_str(), t.abbr.c_str(), k.c_str(), v.c_str(), why); };
        std::vector<std::pair<std::string, std::string>> ar;   /* arena fields */
        int arena_from = -1;
        for (const auto& kv : t.ex) {
            const std::string& k = kv.first; const std::string& v = kv.second;
            if (v.empty()) continue;
            if (k == "arena" || k == "arenaid") {
                if (all_digits(v)) arena_from = atoi(v.c_str());
                else {
                    const int o = team_by(T, v);
                    if (o >= 0 && o != (int)t.slot) { RowRef X = T; X.row = row_at(T, (uint32_t)o); arena_from = X.get("arenaid"); }
                    else for (uint32_t r = 0; r < A.T.cnt && arena_from < 0; r++) {   /* an arena's name */
                        const auto it = A.m->find("arenaname"); uint32_t ao = 0, ab = 0;
                        if (it != A.m->end() && tab_field(db, A.T, it->second.s, ao, ab)) { const char* p = (const char*)row_at(A, r) + ao / 8; if (_stricmp(std::string(p, strnlen(p, ab / 8)).c_str(), v.c_str()) == 0) arena_from = (int)r; }
                    }
                }
                if (arena_from < 0 || arena_from >= (int)A.T.cnt) { bad(k, v, "is no team, arena name or arena number of this roster"); arena_from = -1; }
                continue;
            }
            std::string f = k;
            for (const auto& a : kTeamKeys) if (k == a[0]) f = a[1];
            bool in_arena = f.compare(0, 2, "a:") == 0;
            if (in_arena) f = f.substr(2);
            else if (kArenaFields.count(f)) in_arena = true;
            if (in_arena) { ar.push_back({ f, v }); continue; }
            RowRef* R = T.has(f) && !kTeamFixed.count(f) ? &T : S.has(f) && f != "index" ? &S : nullptr;
            if (!R) { bad(k, v, "-- not a [team] key"); continue; }
            if (f == "audioid" && lower(v) == "none") { writes += T.put("audioid", 0) > 0; writes += T.put("audioid2", 4095) > 0; continue; }
            if (R->put(f, v) >= 0) { writes++; if (f == "audioid") T.put("audioid2", 4095); continue; }   /* a number (or text) */
            const int o = all_digits(v) ? -1 : team_by(T, v);   /* the same as another team's */
            if (o < 0) { bad(k, v, "is no team or number that fits"); continue; }
            if (f == "rivalteam" || f == "rivalteam2" ) { writes += T.put(f, o) > 0; continue; }
            RowRef X = *R;
            if (R == &S && (uint32_t)o >= S.T.cnt) continue;
            X.row = row_at(X, (uint32_t)o);
            writes += R->put(f, X.get(f)) > 0;
            if (f == "audioid") writes += T.put("audioid2", X.get("audioid2")) > 0;
        }
        if (t.cline >= 0) { for (auto it = ar.begin(); it != ar.end(); ) it = it->first == "centerline" ? ar.erase(it) : it + 1; ar.push_back({ "centerline", std::to_string(t.cline) }); }
        /* the arena: details of its own need a row of its own (index = row, NHL_PACK_ARENAS stock arenas) */
        int cur = T.get("arenaid"), users = 0;
        for (uint32_t r = 0; r < T.T.cnt; r++) { RowRef X = T; X.row = row_at(T, r); users += X.get("arenaid") == cur; }
        /* a centre-ice logo of the arena's own hides the team's */
        if (!t.center_ice.empty() || !t.logo.empty()) {
            const int look = arena_from >= 0 ? arena_from : cur;
            if (look >= 0 && look < (int)A.T.cnt) { A.row = row_at(A, (uint32_t)look); if (A.get("centericelogo") > 0) ar.push_back({ "centericelogo", "0" }); }
        }
        if (ar.empty()) { if (arena_from >= 0) writes += T.put("arenaid", arena_from) > 0; }
        else {
            /* a team of the game that has its arena to itself keeps the row (nothing to add) */
            const bool own = cur < (int)A.T.cnt && users == 1 && (cur >= NHL_PACK_ARENAS || (stock && arena_from < 0));
            const int from = arena_from >= 0 ? arena_from : cur;
            uint32_t at = (uint32_t)cur;
            if (from < 0 || from >= (int)A.T.cnt) continue;
            if (!own) {
                if (A.T.cnt >= A.T.cap || A.T.cnt > 254) { printf("[teams] pack %s: %s: no room for another arena (%u)\n", t.file.c_str(), t.abbr.c_str(), A.T.cap); continue; }
                at = A.T.cnt++;
                put_be16(&db[A.T.h + 0x16], (uint16_t)A.T.cnt);
                arenas++;
            }
            if ((int)at != from) memcpy(row_at(A, at), row_at(A, (uint32_t)from), A.T.recb);
            A.row = row_at(A, at);
            A.put("index", (int)at); T.put("arenaid", (int)at);
            for (const auto& kv : ar) {
                if (A.put(kv.first, kv.second) >= 0) continue;
                const int o = all_digits(kv.second) ? -1 : team_by(T, kv.second);
                RowRef X = T, Y = A;
                if (o >= 0) X.row = row_at(T, (uint32_t)o);
                const int oa = o >= 0 ? X.get("arenaid") : -1;
                if (oa < 0 || oa >= (int)A.T.cnt) { bad(kv.first, kv.second, "is no team or number that fits"); continue; }
                Y.row = row_at(A, (uint32_t)oa);
                A.put(kv.first, Y.get(kv.first));
            }
            writes++;
        }
        touched += writes > w0;
    }
    if (touched) printf("[teams] packs: %d team(s) with their own settings, %d new arena(s) (%u / %u)\n", touched, arenas, A.T.cnt, A.T.cap);
    return writes > 0;
}

/* ---- players ---- */
static std::string norm_name(const std::string& a, const std::string& b)
{
    std::string s = lower(trim(a) + " " + trim(b)), o;
    for (char c : s) if (c != '.' && c != '\'' && c != '-') o += c; else if (c == '-') o += ' ';
    return trim(o);
}
/* The roster's players by name (not the packs' own) and the tables their data sits in */
struct PlayerDb {
    RowRef B, SR, SE, GR, GE;
    std::unordered_map<uint32_t, uint32_t> b, sr, se, gr, ge;                      /* player id -> row */
    std::unordered_map<std::string, std::vector<uint32_t>> name, last;             /* -> player ids */
    bool ok = false;
};
static uint32_t raw_field(const RowRef& R, uint32_t r, const char f[4]) { uint32_t o = 0, b = 0; return tab_field(*R.db, R.T, f, o, b) ? row_get(row_at(R, r), o, b) : 0; }
static std::string raw_text(const RowRef& R, uint32_t r, const char f[4]) { uint32_t o = 0, b = 0; if (!tab_field(*R.db, R.T, f, o, b)) return ""; const char* p = (const char*)row_at(R, r) + o / 8; return std::string(p, strnlen(p, b / 8)); }
static void player_db(std::vector<uint8_t>& db, uint32_t dbsize, PlayerDb& P)
{
    P = PlayerDb();
    if (!row_ref(db, dbsize, "cPbu", P.B) || !row_ref(db, dbsize, "yvSd", P.SR) || !row_ref(db, dbsize, "ajmx", P.SE) || !row_ref(db, dbsize, "yuHm", P.GR) || !row_ref(db, dbsize, "lVMf", P.GE)) return;
    const auto map = [](const RowRef& R, std::unordered_map<uint32_t, uint32_t>& m) { for (uint32_t r = 0; r < R.T.cnt; r++) m[raw_field(R, r, "zIBw")] = r; };
    map(P.B, P.b); map(P.SR, P.sr); map(P.SE, P.se); map(P.GR, P.gr); map(P.GE, P.ge);
    for (uint32_t r = 0; r < P.B.T.cnt; r++) {
        if (raw_field(P.B, r, "BSXd") > 252) continue;   /* a pack team's (stored as team + 1) */
        const uint32_t id = raw_field(P.B, r, "zIBw");
        const std::string f = raw_text(P.B, r, "PedH"), l = raw_text(P.B, r, "RMbQ");
        auto& v = P.name[norm_name(f, l)];
        /* namesakes: the one with a portrait first */
        if (raw_field(P.B, r, "LcvS")) v.insert(v.begin(), id); else v.push_back(id);
        P.last[norm_name("", l)].push_back(id);
    }
    P.ok = true;
}
/* "Sidney Crosby" -> player id, -1 = none */
static int64_t player_by(const PlayerDb& P, const std::string& v)
{
    const auto it = P.name.find(norm_name(v, ""));
    if (it != P.name.end()) return it->second.front();
    const auto l = P.last.find(norm_name("", v));
    return l != P.last.end() && l->second.size() == 1 ? (int64_t)l->second.front() : -1;
}

/* before the rosters are built: `like` fills an empty position, shooting side, country */
static void pack_players_prepare(std::vector<uint8_t>& db, uint32_t dbsize, const PlayerDb& P)
{
    (void)db; (void)dbsize;
    for (auto& p : g_pack_players) {
        const std::string* like = pex(p, "like");
        p.like = -1;
        if (!like || !P.ok) continue;
        const int64_t g = player_by(P, *like);
        if (g < 0) { printf("[teams] pack %s: %s %s: like = '%s' is no player of this roster\n", p.file.c_str(), p.first.c_str(), p.last.c_str(), like->c_str()); continue; }
        const uint32_t r = P.b.at((uint32_t)g);
        p.like = g;
        if (p.no_pos) p.pos = (int)raw_field(P.B, r, "aljv");
        if (p.no_hand) p.hand = (int)raw_field(P.B, r, "pkRG");
        if (p.country < 0) p.country = (int)raw_field(P.B, r, "hleL");
        if ((p.pos == 4) != (raw_field(P.B, r, "aljv") == 4)) printf("[teams] pack %s: %s %s: %s plays another kind of position, only the face is taken\n", p.file.c_str(), p.first.c_str(), p.last.c_str(), like->c_str());
    }
}

/* the game's list of recorded surnames (stock nhlng.db): surname -> commentary id */
static uint32_t surname_audio(const std::string& last)
{
    static std::unordered_map<std::string, uint32_t> m;
    static bool made = false;
    if (!made) {
        made = true;
        std::vector<uint8_t> db;
        RowRef N;
        if (nhl_t32_stock_db(db) && db.size() > 0x20 && row_ref(db, be32(&db[8]), "ewGB", N))
            for (uint32_t r = 0; r < N.T.cnt; r++) if (!raw_field(N, r, "iEzo") && raw_field(N, r, "Nzao")) m.insert({ norm_name("", raw_text(N, r, "syIv")), raw_field(N, r, "Nzao") });
        printf("[teams] packs: %zu surnames recorded by the commentators\n", m.size());
    }
    const auto it = m.find(norm_name("", last));
    return it == m.end() ? 0 : it->second;
}

/* column in the players file -> field; g = goalie gear, s = skater gear, b = both, p = the player's bio */
static const struct { const char* k; char where; const char* f; } kPlayerKeys[] = {
    { "helmet", 's', "helmetbrand" }, { "visor", 's', "visortype" }, { "visor_color", 's', "visorcolor" }, { "visor_colour", 's', "visorcolor" }, { "gloves", 's', "gloves" }, { "stick", 'b', "stick" },
    { "skates", 's', "skatebrand" }, { "pants", 's', "pantsbrand" }, { "tape", 'b', "sticktapecolor" }, { "stick_curve", 's', "stickcurve" }, { "stick_flex", 's', "stickflex" }, { "jersey_tuck", 'b', "jerseytuck" },
    { "mask", 'g', "maskid" }, { "mask_type", 'g', "masktype" }, { "pads", 'g', "pads" }, { "blocker", 'g', "blocker" }, { "trapper", 'g', "trapper" }, { "catcher", 'g', "trapper" },
    { "skin", 'p', "skincolor" }, { "eyes", 'p', "eyecolorcode" } };

static int player_extra(PlayerDb& P, const PackPlayer& p, const PackTeam& t, uint32_t gid)
{
    const auto bi = P.b.find(gid);
    if (bi == P.b.end()) return 0;
    RowRef B = P.B; B.row = row_at(B, bi->second);
    const bool goalie = B.get("position") == 4;
    RowRef R = goalie ? P.GR : P.SR, E = goalie ? P.GE : P.SE;
    const auto& rm = goalie ? P.gr : P.sr; const auto& em = goalie ? P.ge : P.se;
    if (!rm.count(gid) || !em.count(gid)) return 0;
    R.row = row_at(R, rm.at(gid)); E.row = row_at(E, em.at(gid));
    int w = 0;
    const auto bad = [&](const std::string& k, const std::string& v, const char* why) { printf("[teams] pack %s: %s %s: %s = '%s' %s\n", p.file.c_str(), p.first.c_str(), p.last.c_str(), k.c_str(), v.c_str(), why); };
    const auto bio_of = [&](uint32_t id) { RowRef X = P.B; X.row = row_at(X, P.b.at(id)); return X; };
    const auto copy = [&](const RowRef& X, std::initializer_list<const char*> fs) { for (const char* f : fs) w += B.put(f, X.get(f)) > 0; };
    /* as another player */
    if (p.like >= 0) {
        const RowRef X = bio_of((uint32_t)p.like);
        copy(X, { "headid", "skincolor", "eyecolorcode", "artid", "hasportrait", "audioid", "height", "weight" });
        if (em.count((uint32_t)p.like)) {   /* the same gear (its row keeps this player's id: the key) */
            const uint8_t* s = row_at(E, em.at((uint32_t)p.like));
            if (memcmp(E.row, s, E.T.recb) != 0) { memcpy(E.row, s, E.T.recb); fput(*E.db, E.T, E.row, "zIBw", gid); w++; }
        }
    }
    /* the face: a head number, or a player's */
    if (const std::string* v = pex(p, "face")) {
        if (all_digits(*v)) {
            const int h = atoi(v->c_str());
            if (h < 60000 && !eb_find("rendering/player/player_" + *v + ".rpsgl")) bad("face", *v, "is no head of the game");
            else {
                w += B.put("headid", h) > 0;
                for (uint32_t r = 0; r < P.B.T.cnt; r++) { RowRef X = P.B; X.row = row_at(X, r); if (X.get("headid") == h && X.row != B.row) { copy(X, { "skincolor", "eyecolorcode" }); break; } }   /* its skin */
            }
        } else { const int64_t g = player_by(P, *v); if (g < 0) bad("face", *v, "is no player of this roster"); else copy(bio_of((uint32_t)g), { "headid", "skincolor", "eyecolorcode" }); }
    }
    /* the portrait: a picture (named, or portraits/<ABBR>_<no> / <First Last>), an art id, a player's */
    FsPath pic;
    const std::string* pv = pex(p, "portrait");
    if (pv && is_pic_name(*pv)) { pic = pic_named(t.dir, "portraits", *pv); if (pic.empty()) bad("portrait", *pv, "is not in the pack's folder"); }
    if (!pv) for (const std::string& s : { t.uabbr + "_" + std::to_string(p.no), p.first + " " + p.last, p.first + "_" + p.last }) if (pic.empty()) pic = pic_find(t.dir / "portraits", s);
    if (!pic.empty()) {
        /* art ids no stock portrait has (the folders hold 0..12000); the picture follows the player */
        const int id = pack_id_pick("portrait|" + lower(t.sub.empty() ? t.file : t.sub) + "|" + lower(t.uabbr) + "|" + norm_name(p.first, p.last), 11999, 4001, [&](int i) {
            const auto it = g_portraits.find(i);
            if (it != g_portraits.end()) return it->second == pic;
            const std::string f = std::string(i > 8000 ? "p8001_12000" : "p4001_8000") + "/p" + std::to_string(i) + ".big";
            return !eb_fe_find("fe/ion/artassets/playerheads/" + f) && !eb_fe_find("fe/ion/artassets/playerheadssmall/" + f) && !usrdir_has("fe/ion/artassets/playerheads/" + f);
        });
        if (id > 0) { g_portraits[id] = pic; w += B.put("artid", id) > 0; w += B.put("hasportrait", 1) > 0; }
    } else if (pv && lower(*pv) == "none") { w += B.put("artid", 0) > 0; w += B.put("hasportrait", 0) > 0; }
    else if (pv && all_digits(*pv)) { if (B.put("artid", *pv) < 0) bad("portrait", *pv, "does not fit"); else { B.put("hasportrait", 1); w++; } }
    else if (pv && !is_pic_name(*pv)) { const int64_t g = player_by(P, *pv); if (g < 0) bad("portrait", *pv, "is no player of this roster"); else copy(bio_of((uint32_t)g), { "artid", "hasportrait" }); }
    /* the name the commentators say: the surname when they recorded it */
    const std::string* cv = pex(p, "commentary");
    if (cv && lower(*cv) == "none") w += B.put("audioid", 0) > 0;
    else if (cv && all_digits(*cv)) { if (B.put("audioid", *cv) < 0) bad("commentary", *cv, "does not fit"); else w++; }
    else if (cv || (p.like < 0 && B.get("audioid") == 0)) {
        const std::string who = cv && lower(*cv) != "auto" ? *cv : p.first + " " + p.last, sur = cv && lower(*cv) != "auto" ? *cv : p.last;
        const auto full = P.name.find(norm_name(who, ""));
        uint32_t a = 0;
        if (full != P.name.end()) a = (uint32_t)std::max(0, bio_of(full->second.front()).get("audioid"));   /* the real player */
        if (!a) a = surname_audio(sur);
        if (a) w += B.put("audioid", (int)a) > 0;
        else if (cv && lower(*cv) != "auto") bad("commentary", *cv, "is no name the commentators recorded");
    }
    if (const std::string* v = pex(p, "helmetless")) if (!goalie && (lower(*v) == "yes" || *v == "1" || lower(*v) == "true")) w += E.put("helmetbrand", 99) > 0;
    bool skills = false;
    for (const auto& kv : p.ex) {
        std::string k = kv.first; const std::string& v = kv.second;
        if (v.empty() || k == "like" || k == "face" || k == "portrait" || k == "commentary" || k == "helmetless") continue;
        if (k == "height") {   /* 6'2, 6-2, 74 (inches) or 188 (cm) */
            int f = 0, i = 0;
            int in = sscanf(v.c_str(), "%d%*[^0-9]%d", &f, &i) == 2 ? f * 12 + i : f >= 100 ? (int)std::lround(f / 2.54) : f < 9 ? f * 12 : f;
            if (B.put("height", in - 54) < 0) bad(k, v, "is no height (6'2 or 188)"); else w++;
            continue;
        }
        if (k == "weight") {   /* pounds, or "90 kg" */
            int n = atoi(v.c_str()); if (lower(v).find("kg") != std::string::npos) n = (int)std::lround(n * 2.20462);
            if (B.put("weight", n - 120) < 0) bad(k, v, "is no weight (205 or 93 kg)"); else w++;
            continue;
        }
        if (k == "born") {
            int y = 0, m = 0, d = 0;
            if (sscanf(v.c_str(), "%d-%d-%d", &y, &m, &d) == 3 && y > 1907 && m >= 1 && m <= 12 && d >= 1 && d <= 31) { B.put("month", m - 1); B.put("day", d - 1); w++; }   /* the year: pack_players */
            else bad(k, v, "is no date (1997-01-13)");
            continue;
        }
        char where = 0; const char* f = nullptr;
        for (const auto& e : kPlayerKeys) if (k == e.k) { where = e.where; f = e.f; }
        if ((where == 's' && goalie) || (where == 'g' && !goalie)) continue;   /* a column for the other kind of player */
        if (f && where != 'p') {
            if (k == "helmet" && (lower(v) == "none" || lower(v) == "no")) { w += E.put("helmetbrand", 99) > 0; continue; }
            if (all_digits(v)) { if (E.put(f, v) < 0) bad(k, v, "does not fit"); else w++; continue; }
            const int64_t g = player_by(P, v);   /* as that player's */
            if (g < 0 || !em.count((uint32_t)g)) { bad(k, v, "is no number and no player of this roster"); continue; }
            RowRef X = E; X.row = row_at(E, em.at((uint32_t)g));
            for (const auto& mf : *E.m)   /* pads: with their colours (padszone1color_r ...) */
                if (mf.first == f || (where == 'g' && mf.first.compare(0, strlen(f), f) == 0 && mf.first.find("zone") != std::string::npos)) w += E.put(mf.first, X.get(mf.first)) > 0;
            continue;
        }
        if (f) k = f;
        /* a skill (speed, wristshotpower ...: shown 36-99) or any field name of the game's own tables */
        if (R.has("c_" + k) && k.find("potential") == std::string::npos && k != "fighting") {
            const int n = atoi(v.c_str());
            if (!all_digits(v) || R.put("c_" + k, n - 36) < 0) bad(k, v, "is no rating (36-99)"); else { w++; skills = true; }
        } else if (R.has("c_" + k)) { const int n = atoi(v.c_str()); if (R.put("c_" + k, k == "potential" ? n - 36 : n) < 0) bad(k, v, "does not fit"); else w++; }
        else {
            static const std::set<std::string> fixed = { "game_id", "team", "firstname", "lastname", "jersey", "position", "active" };
            const RowRef* X = fixed.count(k) ? nullptr : B.has(k) ? &B : E.has(k) ? &E : R.has(k) ? &R : nullptr;
            const bool other = !X && (P.SE.has(k) || P.GE.has(k) || P.SR.has(k) || P.GR.has(k) || P.SR.has("c_" + k) || P.GR.has("c_" + k));
            if (other) continue;
            if (!X) { static std::set<std::string> told; if (told.insert(p.file + k).second) printf("[teams] pack %s: '%s' is not a column the game knows\n", p.file.c_str(), k.c_str()); }
            else if (X->put(k, v) < 0) bad(k, v, "does not fit");
            else w++;
        }
    }
    if (skills && p.ovr < 0) R.put("c_overall", std::clamp((int)std::lround(rate_shown(rate_fields(*R.db, R.T, goalie), R.row)) - 36, 0, 63));
    return w;
}

/* Every load: the players of each pack team, found by name on its roster, get what their line says */
static int pack_players_fields(std::vector<uint8_t>& db, uint32_t dbsize)
{
    if (g_pack_players.empty()) return 0;
    PlayerDb P;
    player_db(db, dbsize, P);
    TabRef U, X;
    uint32_t to = 0, tb = 0, xo = 0, xb = 0, io = 0, ib = 0, po = 0, pb = 0;
    if (!P.ok || !tab_ref(db, dbsize, "ulGe", U) || !tab_field(db, U, "BSXd", to, tb) || !tab_field(db, U, "TWSX", xo, xb) ||
        !tab_ref(db, dbsize, "caBZ", X) || !tab_field(db, X, "qEfv", io, ib) || !tab_field(db, X, "qFky", po, pb)) return 0;
    { std::lock_guard<std::mutex> lk(g_art_mu); eb_index_locked(); }
    std::unordered_map<uint32_t, uint32_t> gid;
    for (uint32_t r = 0; r < X.cnt; r++) { const uint8_t* row = &db[X.rows + (size_t)r * X.recb]; gid[row_get(row, io, ib)] = row_get(row, po, pb); }
    std::map<uint32_t, std::map<std::string, uint32_t>> on;   /* slot -> name -> player id */
    for (uint32_t r = 0; r < U.cnt; r++) {
        const uint8_t* row = &db[U.rows + (size_t)r * U.recb];
        const uint32_t slot = row_get(row, to, tb);
        if (slot < 252) continue;
        const auto g = gid.find(row_get(row, xo, xb));
        if (g == gid.end() || !P.b.count(g->second)) continue;
        const uint32_t b = P.b[g->second];
        on[slot][norm_name(raw_text(P.B, b, "PedH"), raw_text(P.B, b, "RMbQ"))] = g->second;
    }
    int changed = 0, n = 0;
    std::lock_guard<std::mutex> lk(g_art_mu);   /* the portraits' map and the archive index */
    for (const auto& t : g_pack_teams) {
        const auto o = on.find(t.slot);
        if (o == on.end()) continue;
        for (const auto& p : g_pack_players) {
            if (!pack_player_of(p, t)) continue;
            const auto it = o->second.find(norm_name(p.first, p.last));
            if (it == o->second.end()) continue;
            const int w = player_extra(P, p, t, it->second);
            changed += w; n += w > 0;
        }
    }
    pack_ids_save();
    if (n) printf("[teams] packs: %d player(s) given their face / portrait / gear / commentary, %zu portrait picture(s)\n", n, g_portraits.size());
    return changed > 0;
}

/* ---- [NHL-377] the game's own teams and leagues ---- */
/* The art ids of the teams that have a [BOS Team] block */
static void stock_edit_arts(std::vector<uint8_t>& db, uint32_t dbsize)
{
    RowRef T;
    uint32_t o = 0, b = 0;
    if (g_team_edits.empty() || !row_ref(db, dbsize, "ttOk", T) || !tab_field(db, T.T, "RPbr", o, b)) return;
    std::lock_guard<std::mutex> lk(g_art_mu);
    for (auto& e : g_team_edits)
        for (uint32_t r = 0; r < T.T.cnt; r++) {
            T.row = row_at(T, r);
            const char* p = (const char*)T.row + o / 8;
            if (!edit_is(e.key, r, std::string(p, strnlen(p, b / 8)))) continue;
            if (T.get("artid") >= 0) e.art = (uint32_t)T.get("artid");
            break;
        }
}

static std::string js_text(const std::string& s) { std::string o; for (char c : s) { if (c == '"' || c == '\\') o += '\\'; if ((unsigned char)c >= 32) o += c; } return o; }
static std::string ref_text(const RowRef& R, const char* n)
{
    const auto it = R.m->find(n); uint32_t o = 0, b = 0;
    if (it == R.m->end() || !R.row || !tab_field(*R.db, R.T, it->second.s, o, b)) return "";
    const char* p = (const char*)R.row + o / 8; return std::string(p, strnlen(p, b / 8));
}
static SeenFile g_jersey_seen = { "jersey_names_seen.txt" };

/* What the editor shows for a team that is in the game: its texts, groups, colours, arena, and each jersey with the
 * helmet and gloves worn with it. info:{BOS:{city,short,..,j:["1_2_0",where,"name",helmet zones,glove zones]}} */
static void editor_info(FILE* f, std::vector<uint8_t>& db, uint32_t dbsize)
{
    static const char* const kZone[9][3] = {
        {"VOaV","GCnQ","hyBI"}, {"gssT","bgZO","QIHG"}, {"nSCS","wSLP","biZH"}, {"GgVP","VowS","CQuK"}, {"JCjO","GyeT","lmIL"},
        {"wEBQ","nkQV","AUON"}, {"bCLR","gSCU","zSgM"}, {"CNbW","hNmL","GdYD"}, {"lntX","WzYK","JDiC"} };
    static const char* const kCol[2][3] = { { "AmXZ", "jeqM", "QWUE" }, { "dfLX", "mHCi", "FvEq" } };
    RowRef T, A;
    TabRef J, E;
    struct F { uint32_t o = 0, b = 0; } jt, js, jv, jl, ja, et, ee, ev, er, eb, z[9][3];
    const auto fld = [&](const TabRef& t, const char* n, F& x) { return tab_field(db, t, n, x.o, x.b); };
    bool ok = row_ref(db, dbsize, "ttOk", T) && row_ref(db, dbsize, "OEtS", A) && tab_ref(db, dbsize, "wgjx", J) && tab_ref(db, dbsize, "vbHh", E) &&
              fld(J, "gXCm", jt) && fld(J, "RLVc", js) && fld(J, "TccF", jv) && fld(J, "gZuU", jl) && fld(J, "LQDG", ja) &&
              fld(E, "BSXd", et) && fld(E, "MpJj", ee) && fld(E, "TccF", ev) && fld(E, "RbhV", er) && fld(E, "LWKT", eb);
    for (int i = 0; ok && i < 27; i++) ok = fld(E, kZone[i / 3][i % 3], z[i / 3][i % 3]);
    fprintf(f, "info:{");
    if (ok) {
        const auto val = [&](const uint8_t* row, const F& x) { return row_get(row, x.o, x.b); };
        std::map<uint64_t, std::pair<uint32_t, uint32_t>> eq;   /* team, item, era, variant -> brand, row (the first brand's colours) */
        const auto key = [](uint32_t team, uint32_t item, uint32_t era, uint32_t var) { return (uint64_t)team << 40 | (uint64_t)item << 32 | (uint64_t)era << 16 | var; };
        for (uint32_t r = 0; r < E.cnt; r++) {
            const uint8_t* row = &db[E.rows + (size_t)r * E.recb];
            const uint32_t item = val(row, ee);
            if (item != 5 && item != 8) continue;
            const uint64_t k = key(val(row, et), item, val(row, er), val(row, ev));
            const auto it = eq.find(k);
            if (it == eq.end() || val(row, eb) < it->second.first) eq[k] = { val(row, eb), r };
        }
        const auto zones = [&](uint32_t team, uint32_t item, uint32_t era, uint32_t var) {
            auto it = eq.find(key(team, item, era, var));
            if (it == eq.end()) it = eq.find(key(team, item, era, 0));
            std::string s; char h[8];
            if (it != eq.end()) for (int i = 0; i < (item == 8 ? 3 : 9); i++) {
                const uint8_t* row = &db[E.rows + (size_t)it->second.second * E.recb];
                snprintf(h, sizeof h, "%02X%02X%02X", val(row, z[i][0]) & 255, val(row, z[i][1]) & 255, val(row, z[i][2]) & 255); s += h;
            }
            return s;
        };
        std::map<uint32_t, std::vector<uint32_t>> own;
        for (uint32_t r = 0; r < J.cnt; r++) own[val(&db[J.rows + (size_t)r * J.recb], jt)].push_back(r);
        seen_load(g_team_seen); seen_load(g_jersey_seen);
        std::set<std::string> known;   /* a short name's later teams: CHI@52 */
        const auto seen = [](const SeenFile& s, const std::string& k) { const auto it = s.m.find(k); return it == s.m.end() ? std::string() : js_text(it->second); };
        for (uint32_t r = 0; r < std::min<uint32_t>(T.T.cnt, 252); r++) {
            T.row = row_at(T, r);
            const std::string ab = ref_text(T, "artabbr");
            if (ab.empty()) continue;
            const std::string name_key = known.insert(lower(ab)).second ? ab : ab + "@" + std::to_string(r);
            const int ar = T.get("arenaid");
            A.row = ar >= 0 && ar < (int)A.T.cnt ? row_at(A, (uint32_t)ar) : nullptr;
            uint32_t col[2] = {};
            for (int i = 0; i < 2; i++) for (int c = 0; c < 3; c++) { uint32_t o = 0, b = 0; if (tab_field(db, T.T, kCol[i][c], o, b)) col[i] = col[i] << 8 | (row_get(T.row, o, b) & 255); }
            fprintf(f, "\"%s\":{city:\"%s\",short:\"%s\",line1:\"%s\",line2:\"%s\",conf:%d,div:%d,c1:\"#%06X\",c2:\"#%06X\",arena:\"%s\",arena_city:\"%s\",cap:%d,cline:%d,j:[", js_text(name_key).c_str(),
                    js_text(ref_text(T, "shortname")).c_str(), js_text(ref_text(T, "abbrname")).c_str(), seen(g_team_seen, "TEAMLINE1_" + ab).c_str(), seen(g_team_seen, "TEAMLINE2_" + ab).c_str(),
                    T.get("conferencegroup"), T.get("divisiongroup"), col[0], col[1], A.row ? js_text(ref_text(A, "arenaname")).c_str() : "", A.row ? js_text(ref_text(A, "cityname")).c_str() : "",
                    A.row ? A.get("maxattendance") : 0, A.row ? A.get("centerline") : -1);
            for (uint32_t jr : own[r]) {
                const uint8_t* row = &db[J.rows + (size_t)jr * J.recb];
                const uint32_t st = val(row, js), var = val(row, jv);
                char id[48]; snprintf(id, sizeof id, "%u_%u_%u", st, val(row, ja), var);
                const uint32_t era = st == 1 ? 0 : st == 0 ? 1 : st;
                fprintf(f, "[\"%s\",%u,\"%s\",\"%s\",\"%s\"],", id, val(row, jl), seen(g_jersey_seen, id).c_str(), zones(r + 1, 8, era, var + 1).c_str(), zones(r + 1, 5, era, var + 1).c_str());
            }
            fprintf(f, "]},\n");
        }
    }
    fprintf(f, "}");
}

/* The pictures behind those teams (logo, centre ice, jerseys) and the rink's own ads and lines, as small PNGs in
 * <install>/tools/team_pack_editor_art: made on the player's PC from their game and mods, never part of a pack. Only
 * what is new or changed is made, in the background. */
static void editor_pictures(const FsPath& tools, std::vector<uint8_t>& db, uint32_t dbsize)
{
    struct Pic { std::string rel, name; int most; };
    std::vector<Pic> todo;
    RowRef T;
    TabRef J;
    std::set<uint32_t> arts;
    uint32_t so = 0, sb = 0, vo = 0, vb = 0, ao = 0, ab = 0;
    if (!row_ref(db, dbsize, "ttOk", T)) return;
    for (uint32_t r = 0; r < std::min<uint32_t>(T.T.cnt, 252); r++) { T.row = row_at(T, r); if (T.get("artid") >= 0) arts.insert((uint32_t)T.get("artid")); }
    for (uint32_t a : arts) {
        todo.push_back({ "fe/ion/artassets/teamlogos/t" + std::to_string(a) + ".big", "logo_" + std::to_string(a), 128 });
        todo.push_back({ "rendering/icesurface/centerlogo_" + std::to_string(a) + "_cm.rpsgl", "center_" + std::to_string(a), 256 });
    }
    for (int i = 0; i <= 15; i++) todo.push_back({ "fe/ion/artassets/leaguelogosbig/l" + std::to_string(i) + ".big", "league_" + std::to_string(i), 128 });
    for (int i = 0; i <= NHL_PACK_SPOTS; i++) todo.push_back({ "rendering/icesurface/ice_hotspot_1_" + std::to_string(i) + "_cm.rpsgl", "ad_" + std::to_string(i), 160 });
    for (int i = 0; i <= 36; i++) todo.push_back({ "rendering/icesurface/ice_cline_" + std::to_string(i) + "_cm.rpsgl", "line_" + std::to_string(i), 256 });
    if (tab_ref(db, dbsize, "wgjx", J) && tab_field(db, J, "RLVc", so, sb) && tab_field(db, J, "TccF", vo, vb) && tab_field(db, J, "LQDG", ao, ab))
        for (uint32_t r = 0; r < J.cnt; r++) {
            const uint8_t* row = &db[J.rows + (size_t)r * J.recb];
            const std::string id = std::to_string(row_get(row, so, sb)) + "_" + std::to_string(row_get(row, ao, ab)) + "_" + std::to_string(row_get(row, vo, vb));
            todo.push_back({ "fe/ion/artassets/jerseys/jersey_" + id + ".big", "jersey_" + id, 160 });
        }
    std::thread([tools, todo]() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
        const auto t0 = std::chrono::steady_clock::now();
        const FsPath out = tools / "team_pack_editor_art", list = out / "made.txt";
        std::error_code ec;
        std::filesystem::create_directories(out, ec);
        std::map<std::string, std::string> had, now;
        if (FILE* f = _wfopen(list.c_str(), L"rb")) {
            char line[256];
            while (fgets(line, sizeof line, f)) { const std::string l = trim(line); const size_t p = l.find(' '); if (p != std::string::npos) had[l.substr(0, p)] = l.substr(p + 1); }
            fclose(f);
        }
        int made = 0, bad = 0;
        std::set<std::string> done;
        for (const auto& p : todo) {
            if (!done.insert(p.name).second) continue;
            /* a mod's file, else the game's */
            char own[1024];
            g_art_inside = 1;
            ps3_fs_translate(("/dev_hdd0/game/" NHL_PACK_TITLE "/USRDIR/" + p.rel).c_str(), own, sizeof own);
            g_art_inside = 0;
            const bool loose = std::filesystem::is_regular_file(std::filesystem::u8path(own), ec);
            EbFile e = {}; bool have = false;
            std::string id;
            if (loose) id = "m" + std::to_string((unsigned long long)std::filesystem::file_size(std::filesystem::u8path(own), ec)) + "_" + std::to_string((long long)std::filesystem::last_write_time(std::filesystem::u8path(own), ec).time_since_epoch().count());
            else {
                std::lock_guard<std::mutex> lk(g_art_mu);
                eb_index_locked();
                if (const EbFile* x = p.rel[0] == 'r' ? eb_find(p.rel) : eb_fe_find(p.rel)) { e = *x; have = true; id = "g" + std::to_string(x->off) + "_" + std::to_string(x->size); }
            }
            const FsPath png = out / (p.name + ".png");
            if (!loose && !have) { std::filesystem::remove(png, ec); continue; }
            const auto h = had.find(p.name);
            if (h != had.end() && h->second == id && std::filesystem::is_regular_file(png, ec)) { now[p.name] = id; continue; }
            std::vector<uint8_t> b;
            if (loose) { if (FILE* f = fopen(own, "rb")) { fseek(f, 0, SEEK_END); b.resize((size_t)ftell(f)); fseek(f, 0, SEEK_SET); b.resize(fread(b.data(), 1, b.size(), f)); fclose(f); } }
            else if (!eb_load(&e, b)) b.clear();
            PaImg im;
            if (b.empty() || !pa_any_read(b, im) || !pa_save_png(png, p.name[0] == 'l' && p.name[1] == 'i' && im.h > im.w ? pa_lying(im) : pa_shrink(im, p.most))) { bad++; continue; }
            now[p.name] = id; made++;
        }
        if (FILE* f = _wfopen(list.c_str(), L"wb")) { for (const auto& kv : now) fprintf(f, "%s %s\n", kv.first.c_str(), kv.second.c_str()); fclose(f); }
        if (made || bad) printf("[teams] editor pictures: %d made, %d could not be read, %.1f s\n", made, bad, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    }).detach();
}

/* The pick lists of the Team Pack Editor (<install>/tools/team_pack_editor.html): this roster's teams, arenas and
 * players, written beside it on the player's own PC. */
static void editor_lists(std::vector<uint8_t>& db, uint32_t dbsize)
{
    static bool done = false;
    if (done) return;
    done = true;
    char gm[1024];
    std::error_code ec;
    ps3_fs_translate("/dev_hdd0/game", gm, sizeof gm);
    FsPath dir = FsPath(gm).parent_path().parent_path().parent_path() / "tools";   /* <install>/data/hdd0/game */
    if (!std::filesystem::is_regular_file(dir / "team_pack_editor.html", ec)) dir = FsPath(gm).parent_path().parent_path() / "tools";   /* hdd0 beside the exe */
    if (!std::filesystem::is_regular_file(dir / "team_pack_editor.html", ec)) return;
    RowRef T, A, P;
    if (!row_ref(db, dbsize, "ttOk", T) || !row_ref(db, dbsize, "OEtS", A) || !row_ref(db, dbsize, "cPbu", P)) return;
    FILE* f = _wfopen((dir / "team_pack_editor_lists.js").c_str(), L"wb");
    if (!f) return;
    const auto js = [](const std::string& s) { std::string o; for (char c : s) { if (c == '"' || c == '\\') o += '\\'; if ((unsigned char)c >= 32) o += c; } return o; };
    const auto txt = [&](const RowRef& R, const char* n) { const auto it = R.m->find(n); uint32_t o = 0, b = 0; if (it == R.m->end() || !tab_field(db, R.T, it->second.s, o, b)) return std::string(); const char* p = (const char*)R.row + o / 8; return std::string(p, strnlen(p, b / 8)); };
    fprintf(f, "// Written by the game from the roster it loaded: pick lists for team_pack_editor.html\nwindow.NHL_LISTS={game:\"%s\",teams:[", NHL_PACK_GAME);
    std::set<std::string> pack;
    for (const auto& t : g_pack_teams) pack.insert(lower(t.abbr));
    for (uint32_t r = 0; r < std::min<uint32_t>(T.T.cnt, 252); r++) {
        T.row = row_at(T, r);
        if (txt(T, "artabbr").empty()) continue;
        fprintf(f, "[%u,\"%s\",\"%s\",%d,%d,%d,%d],\n", r, js(txt(T, "artabbr")).c_str(), js(txt(T, "fullname")).c_str(), T.get("league"), T.get("arenaid"), T.get("audioid"), T.get("artid"));
    }
    fprintf(f, "],arenas:[");
    for (uint32_t r = 0; r < std::min<uint32_t>(A.T.cnt, NHL_PACK_ARENAS); r++) { A.row = row_at(A, r); fprintf(f, "[%u,\"%s\",\"%s\",%d],\n", r, js(txt(A, "arenaname")).c_str(), js(txt(A, "cityname")).c_str(), A.get("centerline")); }
    /* ratings as the game shows them (36-99): two digits each, in the order of sk / gk */
    static const char* const SKN[] = { "speed", "acceleration", "agility", "balance", "endurance", "durability", "wristshotpower", "wristaccuracy", "slapshotpower", "slapaccuracy", "passing", "puckcontrol", "deking", "handeye", "offawareness", "poise", "discipline", "defawareness", "stickchecking", "shotblocking", "faceoffs", "strength", "bodychecking", "aggression", "fightingskill", "potential" };
    static const char* const GKN[] = { "gsh", "gsl", "ssh", "ssl", "5hole", "positioning", "speed", "agility", "vision", "consistency", "poise", "endurance", "durability", "breakaway", "reboundcontrol", "shotrecover", "pokecheck", "passing", "puckplayfrequency", "aggression", "potential" };
    PlayerDb R;
    player_db(db, dbsize, R);
    fprintf(f, "],sk:[");
    for (const char* n : SKN) fprintf(f, "\"%s\",", n);
    fprintf(f, "],gk:[");
    for (const char* n : GKN) fprintf(f, "\"%s\",", n);
    fprintf(f, "],players:[");
    for (uint32_t r = 0; r < P.T.cnt; r++) {
        P.row = row_at(P, r);
        if (raw_field(P, r, "BSXd") > 252) continue;
        const uint32_t gid = raw_field(P, r, "zIBw");
        const bool goalie = P.get("position") == 4;
        std::string rt;
        const auto& rm = goalie ? R.gr : R.sr;
        const auto ri = rm.find(gid);
        if (R.ok && ri != rm.end()) {
            RowRef X = goalie ? R.GR : R.SR; X.row = row_at(X, ri->second);
            const auto add = [&](const char* n) { rt += std::to_string(36 + std::clamp(X.get(std::string("c_") + n), 0, 63)); };
            if (goalie) for (const char* n : GKN) add(n); else for (const char* n : SKN) add(n);
        }
        fprintf(f, "[\"%s\",%d,%d,%d,%d,\"%s\"],\n", js(txt(P, "firstname") + " " + txt(P, "lastname")).c_str(), P.get("position"), P.get("headid"), P.get("hasportrait") > 0 ? P.get("artid") : 0, P.get("team"), rt.c_str());
    }
    fprintf(f, "],\n");
    editor_info(f, db, dbsize);
    fprintf(f, "};\n");
    fclose(f);
    editor_pictures(dir, db, dbsize);
}
#endif
