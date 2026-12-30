// The game's built-in roster (db/nhlng.db in the disc's cacheboot.big) as a roster save SYS-DATA,
// in NHL Legacy's roster save layout (legacy_roster_layout.h: a game-written roster save with its
// rows removed: tools\nhl15_roster_layout.py <nhl\build ... BLUS315400200\SYS-DATA> legacy_roster_layout.h).
// Not from a mod's exported roster: those can lack the DB's last 4 bytes (the closing checksum),
// which this layout needs (24-25Extras did).
//
// Why (2026-12-08, found on the NHL 14 port): the game adds pack teams / 32 teams / more leagues to
// a roster as it loads a roster SAVE (nhl_roster.cpp, nhl_t32_roster.cpp). With no roster save it
// plays nhlng.db untouched, so a player on their own roster who never saved one saw no pack
// leagues and no 32-team season. The launcher places this save then (installer.cpp
// ensure_stock_roster).
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// nhlng_bigs: cacheboot.big files to take nhlng.db from (first that has it). Returns "" or an error.
// #421: can the 32-team game convert this roster save (SYS-DATA)? The same test as the game's
// t32_convert (nhl_t32_roster.cpp): already a 32-team roster, or Coachella Valley and Henderson
// among its custom teams. 1 yes, 0 no (its slots 30 / 31 are the All-Star teams), -1 unreadable.
int roster_has_32_teams(const std::filesystem::path& sys_data);

std::string stock_roster_save(const std::vector<std::filesystem::path>& nhlng_bigs, std::vector<uint8_t>& out);
