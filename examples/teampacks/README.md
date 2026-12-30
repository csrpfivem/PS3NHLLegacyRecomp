# Team pack examples

**Making your own?** Use the Team Pack Editor: in the launcher, open MODS and press *Make a team
pack*. `Starter League/` is a small pack in the editor's format: four invented clubs, its own
schedule and a short playoff.

`KHL Proof of Concept/` is a complete team pack: a new league (id 22) with 23 KHL clubs, two
conferences, four divisions and 616 players. It plays in Play Now and in Season. How it is
built, key by key, is in the header of
[`USRDIR/teampacks/khl.ini`](KHL%20Proof%20of%20Concept/USRDIR/teampacks/khl.ini). The full
guide is [docs/TEAMPACKS.md](../../docs/TEAMPACKS.md).

**Logos are not in this repository.** Club crests are the clubs' trademarks, so the repository
has only the text files. Without logos each club gets a round badge with its short name. To add
some, put one picture per club, named after its `abbr` (`SKA.png`, `CSKA.png`, ...), in a `logos`
folder next to `khl.ini`. The game makes every size it needs from that picture.

To use the pack, drop the `KHL Proof of Concept` folder (or a zip of it) on the launcher and
enable it under MODS.

## Example League

`Example League/` is a pack made without any real club's look: league 23 with 16 invented clubs
and 320 invented players, no `source =`. The game dresses them in plain uniforms of each team's
`color` and writes those placeholder files into the mod on its first start. It can be on
together with the KHL pack.

## Existing teams: equipment colours, jersey names, team texts

These two inis are made from your own roster, so they are not here. The tools write them:
- `tools/nhl_equipment_ini.py`: glove / helmet colours of every NHL jersey setup, plus each
  jersey's select-screen name.
- `tools/nhl_teams_ini.py`: each NHL team's city, name, abbreviation, menu lines, conference,
  division and two colours.

See docs/TEAMPACKS.md section 7.
