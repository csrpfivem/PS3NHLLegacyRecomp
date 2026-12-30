# Team packs: adding your own leagues and teams

A **team pack** is a mod that adds a league, its teams and its players to the game. Your roster
file is not edited: the teams are added in memory when the game loads a roster, and they are gone
when you turn the mod off.

## The easy way: the Team Pack Editor

1. In the launcher, open **MODS** and press **Make a team pack**. A page opens in your browser. It
   works without internet, and without the game: `tools/team_pack_editor.html` is one file you can put anywhere.
   Pick the game at the top.
2. **League:** type a name. That is all it needs.
3. **Teams:** press *Add team* and give each one a city, a full name and a short name. Pick a color
   and drop in a logo if you have one. You need at least two teams.
4. **Players:** optional. Without players, a team gets the roster of the team it borrows from. You
   can paste rows from Excel or Google Sheets. Click a player to set the portrait and every rating.
5. **Check** lists anything that is wrong or missing.
6. Press **Save pack (.zip)** and drop the zip on the launcher. Press **PLAY**.

Your league is in **Play Now** after Custom Teams, and in **Season** under *League Type*.

**To change a pack later:** in the launcher's **MODS** page, press **Edit team pack** under the mod. It opens in
your browser with everything filled in. Save it and drop the zip on the launcher: the mod is updated in place, and
its files that are not part of the team pack stay. In the editor itself, *Open pack...* takes a `.zip` or an `.ini`,
and *Open folder...* takes a mod's folder.

**Updating a folder instead of making a zip** (Chrome and Edge): *Update folder* writes your changes into the mod's
folder you opened, or asks for one (launcher: **MODS**, *Open mods folder*). Only the pack's own files change; the
version before is kept as `pack.ini.bak`. A mod that has no team pack yet gets one.
To make a copy instead, give it another *Mod name* on the Check page.

The pick lists of teams and arenas of all three games are built in. When the page sits in the `tools`
folder of an installed game, that game writes the lists of your own roster beside it, and those are used instead.

The editor opens packs made for older versions too.

**Your own `players.csv`:** press **Import .csv / .ini**, or drop the file on the page. Teams it names that
the pack doesn't have yet are added. *Export players.csv* on the Players page gives you the file back. The
players of the game's own teams are changed in the game's roster menu, not here.

**The game's own teams** (NHL, AHL, SHL and the others) are on the **Game teams** tab. It shows each team's
logo, center ice and center line as they are now. You can change those, the names, menu colors, conference
and division, arena and sounds, the name of each jersey, its pictures, and the helmet and glove colors that go with it.
*Add a jersey* gives a team one more: draw it, or let *Make a simple one from colors* make it.
Under *logo and rink* you change a league's logo, rink markings and ice ads: click a spot on the rink picture and choose
what goes there. Every league has its own set. No league of your own is needed.
The pictures of the game's own art, and your roster's players, appear once you have opened the editor from the launcher,
pressed **PLAY** once and reloaded the page. To see a mod's art, press *Show a mod's pictures...*
and pick its folder: they are read on your PC, remembered by the browser, and never go into a pack.

## What you can set

| | |
|---|---|
| **League** | name, logo, rink markings, ice ads (16 spots: center, blue lines, faceoff circles, goal lines, behind the nets), games per team or per opponent, season dates, a full game list of your own, playoffs (how many teams, who qualifies, best of 1 / 3 / 5 / 7) |
| **Team** | names, conference and division, logo, center-ice picture, center line, a picture of the whole ice, menu colors, jersey names, your own jersey, number, pants and sock pictures, more jerseys, helmet and glove colors, plain or borrowed uniforms, arena, arena name and capacity, the name the announcer says, goal horn, rival |
| **Player** | name, number, position, age, country, captaincy, height, weight, face, portrait, helmet, stick and other gear, no helmet, the name the commentators say, every rating |

Not possible yet:
- Be a GM, Be a Pro and the online modes with a pack league.
- More than three pack leagues at a time in Season's *League Type*. Play Now shows them all.

---

The rest of this page is the reference for people who write the files by hand.

## 1. Files

```
<Your Mod>/USRDIR/teampacks/<Your Pack>/
  pack.ini                  the league and its teams
  players.csv               optional: players
  league.png                optional: the league's logo
  schedule.csv              optional: your own game list
  logos/<ABBR>.png          a team's logo
  center_ice/<ABBR>.png     center ice, when it should not be the logo
  center_line/<ABBR>.png    a long strip for the red line
  full_ice/<ABBR>.png       the whole rink in one picture (section 2)
  portraits/<ABBR>_<no>.png a player's picture (or <First Last>.png)
  ice/<any name>.png        pictures used by the [league] ad and ice keys
```

- Pictures can be PNG, JPG or BMP. The game makes its own files from them on each player's PC, so
  a pack holds no game files. A white background that touches the edge becomes clear.
- The older layout still works: `.ini` and `.csv` files directly in `teampacks`, with finished
  `.big` logos in `USRDIR/fe/ion/artassets`.
- After you change a file in the mods folder, press PLAY in the launcher so it is copied again.
- **Mistakes are listed in the log** (`<install>\logs\<date-time>.out.log`), in lines that start with
  `[teams] pack`. They name the team or player, the key and what is wrong.

## 2. pack.ini

```ini
[league]
name = Quick League

[team]
city       = Oslo
name       = Oslo Foxes
abbr       = OFX
conference = North
color      = #D35400
arena      = TOR

[team]
city       = Bergen
name       = Bergen Gulls
abbr       = BGL
conference = South
color      = #117A65
```

One `key = value` per line. `;` starts a comment, and so does `#` except in a color. Keys are not case
sensitive. Where a value can be "a team", use its short name (`BOS`), full name or slot number.

### `[league]`

| Key | Value |
|---|---|
| `name` | Name in the menus, up to 30 characters |
| `id` | 22-31. Leave it out and a free one is picked and remembered. |
| `source` | The team whose uniforms, gear and players the pack's teams borrow by default |
| `logo` | A picture. Not needed when it is called `league.png`. |
| `ice_lines` | `nhl`, `european`, `european trapezoid`, `white`, `swiss`, `blue`, 0-5, or a picture of **half** a rink (goal end left, blue line right; the game mirrors it). For a whole rink use `full_ice`. |
| `center_ads`, `blueline_ads`, `faceoff_ads`, `goalline_ads`, `net_ads` | The ads on the ice: `0` = none, 1-76 = one of the game's, or a picture. One spot: `center_ad1`-`4`, `blueline_ad1`-`2`, `faceoff_ad1`-`4`, `goalline_ad1`-`4`, `net_ad1`-`2` (behind the nets, empty in the games themselves). Seen from above with the benches at the top: 1 = top left, 2 = top right, 3 = bottom left, 4 = bottom right (blue lines and nets: 1 = left, 2 = right). Center spots are square, the others about 5 to 2. |
| `ice_ads` | The league whose ads fill the spots you did not set: NHL, AHL, SHL, Liiga, DEL, Extraliga, Swiss, OHL, QMJHL, WHL |
| `games` | Games per team, 2-162 |
| `games_division`, `games_conference`, `games_other` | Games against each team in the same division, the same conference, the other conference (0-20). They replace `games`. |
| `season_start`, `season_end` | Dates like `Oct 3`, from Sep 1 to Apr 15 |
| `schedule` | Your own game list, a `.csv` with the columns `date,home,away`. Not needed when it is called `schedule.csv`. |
| `playoff_teams` | 2, 4, 8 or 16. Without it: 16, or the most a smaller league can fill. |
| `playoff_format` | Who qualifies: `division`, `conference` or `league`, see section 3. Without it: what fits the groups. |
| `playoff_series` | 1, 3, 5 or 7 (best of). Season shows it as *Authentic*. |

### `[team]`

| Key | Value |
|---|---|
| `city`, `name`, `abbr` | Needed. `abbr` must be unique, the game's own teams included. |
| `short` | The scoreboard name, if not the `abbr` |
| `nickname` | What Season's news calls the team. Default: the name without the city. |
| `line1`, `line2` | The small and the big menu line |
| `conference`, `division` | Season groups, see section 3 |
| `color` | Plain uniforms in this color: `#1F4E9A` or `31, 78, 154` |
| `source` | Or borrow a team's uniforms and gear. Its players come too if you add none. |
| `color1`, `color2` | Menu colors. Default: `color`. |
| `logo`, `center_ice`, `center_line`, `full_ice` | Pictures, when they are not named after the `abbr`. `center_line` also takes a team. |
| `arena` | A team whose arena to use, an arena's name or its number |
| `arena_name`, `arena_city`, `capacity` | Change what that arena is called, for this team only |
| `pbp` | The team whose name the announcer says, or `none` |
| `goal_horn`, `period_horn`, `chant`, `boards`, `power_ring`, `arena_look` | As in another team's arena, or a number |
| `arena_type` | The ice's size: `0` = NHL, `1` = wide (international). Use `1` when a European team's rink has a black gap between the ice and the boards. |
| `rival`, `rival2`, `coach`, `pants`, `socks`, `helmet`, `visor` | A team or a number |
| `slot`, `art` | The team's slot (252-510, not 255) and art number (422-511). Leave them out and free ones are picked and remembered. |

Any other field name of the game's own team, arena or strategy tables works as a key too.

### The whole ice in one picture

`full_ice/<ABBR>.png` is one picture of the rink from above, boards to boards. It is used in that team's home
games only, for a pack team or one of the game's own.

- **It covers everything painted on the ice:** center logo, center line, blue and goal lines, circles, dots,
  creases, trapezoid and all ice ads. What your picture doesn't show is gone: a white picture is blank ice.
- **It doesn't change** the boards and their ads, or the shadows, reflections and skate marks. The rules use
  the usual places, so keep the lines there.
- **Use a big picture:** the game shows up to 4096 x 8192. Around 5000 pixels long is about as sharp as the ice
  gets; 2000 is fine for the normal camera but softer close up.
- The dark line that rink drawings have around the ice (the boards) is taken out by itself. Leave it in the file:
  the game finds the edge of the rink by it. Text and credits in the picture are shown, so clean those off a copy.
- Two shapes work: the 2048 x 4096 template (*Save a blank rink to draw on* in the editor), or a rink drawing in
  its real shape. It may lie on its side, and an empty edge around it is cut off.
- If a mod has its own `rendering/stadium/ice_*_container_0.rpsgl`, that file is used as it is.

### Choosing a `source`

The pack team borrows the source club's in-game art: uniform and helmet textures, socks,
centre-ice logo and banners. The pack's own art id only covers the menu logos, unless the mod
ships its own rendering files for that art id (`USRDIR/rendering/sock/sock_0_<art>_4_cm.rpsgl`
and so on). Each file the mod ships is used; only the missing ones are borrowed.

A whole pack can share one source: put `source = <slot>` under `[league]`. Teams without their
own `source` use it.

**Plain uniforms.** A team without its own `source`, or with `color =`, doesn't wear the source
club's uniforms. The port makes plain placeholders from them instead (the team needs an `art` id):
- jersey, pants, socks, helmets, gloves and pads: one flat colour (`color`, default light grey);
- jersey numbers: black or white, whichever reads on that colour;
- centre-ice logo: none.

The normal and specular maps stay, so the cloth still has its folds. Any file the mod ships
itself for the art id is used as it is, so a mod can start plain and add real art file by file.

Use a club whose art id has three digits, like the pack's own art ids: AHL, DEL, Swiss, SHL or
Extraliga clubs, as in the example. National teams and the NHL's own clubs don't have one and
don't work as sources.

The KHL example pairs each club with a European or AHL club of similar colours (the comment
after each `source =` names it). Its players are replaced by the `.csv`; the jerseys stay the
source's.

The copied roster is a game lineup, 18 skaters and 2 goalies, plus up to 5 spare skaters and a third
goalie as reserves for injuries. If the source has no line assignments, the team gets default lines by position.


## 3. Season

**Groups.**
- Teams with the same `conference` text form a conference.
- Teams with the same `conference` and `division` text form a division inside it.
- If a conference has divisions, every one of its teams needs one. Otherwise the log says so
  and the league falls back to a single table.
- Without any `conference`, the league is one table.
- All packs together have room for **15 groups**, counting each league, each conference and
  each division. The KHL uses 7: the league, 2 conferences and 4 divisions.
- Per league, the limits are 8 conferences and 16 divisions.

**Schedule.** Without any of the schedule keys each team plays about 68 games between 3 September and
25 February, everyone against everyone. A season has room for 1350 games. In a list of your own, a team can play once a day.
A pack league can have up to 32 teams in Season.

**Playoffs.** 16 teams qualify, or 8, 4 or 2 when the league is smaller or `playoff_teams` says so.

| `playoff_format` | Who qualifies | Needs |
|---|---|---|
| `division` | The top 3 of each division plus the 2 best other teams in each conference (the NHL's format) | 16 playoff teams, 2 conferences with 2 divisions each |
| `conference` | The best of each conference, the same number from both | Exactly 2 conferences |
| `league` | One bracket for the whole league. With conferences: the best of each, paired across them | At least 4 playoff teams |

With 2 playoff teams the season ends in a single final between the winners of two conferences. A league
without two conferences starts at 4 playoff teams, so give it at least 4 teams.

Without the key the first one that fits the groups is used. If the format you ask for doesn't fit, the
log says so and the next one is used. The Season menu can still change all of this.

The standings show clinch letters (computed by the port, because the game's own calculation
doesn't know pack leagues):

| Letter | Meaning |
|---|---|
| X | Clinched a playoff spot |
| Y | Clinched the division |
| Z | Clinched the conference |

The champion screen still says "Stanley Cup". That is the game's own text.

Season mode is one season long, as in the stock game. A saved season keeps the teams, players and ratings
it was started with. Start a new one to see changes to a pack.

## 4. players.csv

`tools/players_template.csv` has every column below and five example players (team `TST`). Columns and cells you
don't need can be left out. In Excel, format `born` as text first, or Excel changes the date to a form the game can't read.

The first line names the columns, in any order:

```
team,no,first,last,pos,shoots,age,country,role,ovr,like,portrait,helmetless,speed,passing
OFX,9,Nils,Berg,C,L,24,Norway,C,82,,,,,
OFX,11,Ola,Dahl,,,,,,,Connor McDavid,,yes,99,90
```

| Column | Value |
|---|---|
| `team`, `no`, `first`, `last` | The team's `abbr`, the number, the name |
| `pos` | `C`, `LW`, `RW`, `D`, `G`, or `F` for any forward |
| `shoots`, `age`, `country`, `role` | `L`/`R`; age; a country's name; `C` = captain, `A` = alternate |
| `ovr` | Overall. The ratings are moved up or down to reach it. The game works out the number it shows from the ratings, so it can be a few points off. |
| `like` | Copy a player in the game: face, portrait, gear, height, weight, ratings and commentary. Columns you fill in win. |
| `face` | A player whose face to use, or a head number |
| `portrait` | A picture, a player, an art number or `none` |
| `helmetless` | `yes` = no helmet (skaters) |
| `helmet`, `visor`, `visor_color`, `gloves`, `stick`, `skates`, `pants`, `tape`, `stick_curve`, `stick_flex`, `jersey_tuck` | A player who has it, or a number |
| `mask`, `mask_type`, `pads`, `blocker`, `trapper` | The same, for goalies |
| `height`, `weight`, `born` | `6'2` or `188`; `205` or `93 kg`; `1997-01-13` |
| `commentary` | A name the commentators have recorded. Left out, the player's own surname is used when they have it. `none` = no name. |
| `skin`, `eyes` | The game's numbers |

**Ratings**, 36-99, one column each:
- Skaters: `slapaccuracy`, `slapshotpower`, `wristaccuracy`, `wristshotpower`, `deking`, `handeye`,
  `passing`, `puckcontrol`, `discipline`, `offawareness`, `poise`, `acceleration`, `agility`,
  `balance`, `endurance`, `speed`, `aggression`, `bodychecking`, `durability`, `fightingskill`,
  `strength`, `defawareness`, `faceoffs`, `shotblocking`, `stickchecking`, `potential`.
- Goalies: `gsh`, `gsl` (glove high, low), `ssh`, `ssl` (stick high, low), `5hole`, `breakaway`,
  `positioning`, `reboundcontrol`, `shotrecover`, `vision`, `consistency`, `poise`, `speed`,
  `agility`, `endurance`, `durability`, `pokecheck`, `passing`, `puckplayfrequency`, `aggression`,
  `potential`.

A rating you leave empty follows `ovr`, or the `like` player.

A team dresses 12 forwards, 6 defensemen and 2 goalies; up to 17 more skaters and 3 goalies are
reserves. Give a team two or more reserve skaters: in a Season they take the places of injured players. All packs together have room for about 1,200 new players.

## 5. Logos

One picture per team is enough: `logos/<ABBR>.png`, large and roughly square. The game makes the crest,
the small bar, the faded backdrop, the calendar day, the franchise logo and the reflection from it.
A team without a picture gets a round badge in its color with its short name.

To use finished `.big` files instead, give the team an `art` number and put them in
`USRDIR/fe/ion/artassets/` (`teamlogos/t<art>.big`, `teamlogossmall/s<art>.big`,
`teamlogoswide/w<art>.big`, `teamlogoscalendar/c<art>.big`, `teamlogosdynasty/d<art>.big`). A file
in the mod is always used before a made one. `tools/nhl_teampack_logos.py` can still make them.

## 6. Uniform files for plain teams

A team with `color` (or without a `source`) gets plain placeholder uniforms. The game makes them
from the default club's files and, at the first start with the pack on, writes them into the mod
that holds the pack (`USRDIR/rendering/...`, about 21 files per team: jersey, name plate, pants,
socks, logos, puck, banner, centre ice, goalie helmet). From then on they are your mod's files:

- **Edit or replace any of them** to make real uniforms. Edited files are never overwritten.
- **Change a team's `color`:** the files you have not edited are remade in the new colour.
- **Delete a file** (say the puck) to use the game's stock one: it stays deleted.
  `teampacks/<pack>.uniforms.txt` lists what the game wrote; delete a file's line there to get the
  placeholder back.

These files come from the game's own files, so leave them out of a pack you share (the editor's zip never has them):
the game writes them again on each player's PC.

## 7. Glove and helmet colours (any team, NHL too)

Any `teampacks/*.ini` can hold one block per setup:

```ini
[BOS Home Reebok Helmet]      ; team abbr, setup, era, item
main  = 27, 27, 27            ; R, G, B, each 0-255
strap = 27, 27, 27
logo  = 255, 255, 255

[BOS Home Reebok Gloves]
main          = 27, 27, 27
middle        = 27, 27, 27
middle piping = 255, 184, 28
wrist logo    = 255, 255, 255
```

- **Zones:** helmet `main`, `strap`, `logo`. Gloves `main`, `middle`, `middle piping`,
  `thumb piping`, `lower cuff`, `wrist main`, `wrist logo`, `thumb`, `extra piping`. Colours are
  `R, G, B` (each 0-255), or hex `RRGGBB` without `#`. A zone you leave out keeps its colour.
- **Setup:** `Universal` (equipment variant 0: what every jersey without its own row wears), the
  team's jersey name (`Home`, `Away`, `Alt`, `2006-07 Home`, `2006-07 Away`, `2006-07 2nd Home`,
  `Vintage`), or `Variant N` = jersey variant N (jersey `style_art_N`) when a team has two jerseys of
  one name or a jersey you added. Leave it out to set every setup. In the game's table jersey
  variant N wears equipment variant N + 1; the blocks take care of that.
- **Era:** `Reebok` (modern jerseys) or `90s` (CCM / retro); leave it out for both.
  `[BOS Gloves]` sets every Boston glove; `[BOS Home Gloves]` the home gloves of both eras.
- More specific blocks win: team, then era, then setup, then setup + era.
- Every glove brand of a setup gets the colours you change. Zones you list unchanged leave each
  brand's own colours alone.
- A jersey with no row of its own wears the Universal colours; it gets its own row (a copy of
  Universal) the first time you change one of its colours.
- Pack teams take the same blocks, on top of their plain `color`.

**All NHL teams at once:** start the game once (it writes the roster it loads to
`%TEMP%\NHLLegacy_t32\roster_loaded.db`), then

```
python tools/nhl_equipment_ini.py "<mod>/USRDIR/teampacks/nhl_equipment.ini"
```

writes a block for every setup of every NHL team with that roster's current colours, the jersey
named in a comment beside each (`style_art_variant`). Edit only what you want; untouched blocks
change nothing. Run it again later: your colours and your own blocks are kept. `--all` covers every
team, not only the NHL.

### Jersey names

The name the jersey select screen shows, per jersey, the same way:

```ini
[BOS Vintage Reebok Jersey]   ; team abbr, jersey, era, "Jersey"
name = Winter Classic
```

- The jersey is one of the setups above except `Universal`. `Variant N` names exactly one jersey; a
  name like `Alt` names every jersey of that name in the era.
- An empty or missing `name` keeps the game's own name. Up to 63 characters; `;` and `#` start a
  comment, so they can't be used in a name.
- Works for pack teams' jerseys too.
- The generator writes a `Jersey` block above each setup's helmet and gloves. Each time the game
  shows a jersey's own name, the port notes it in `%TEMP%\NHLLegacy_t32\jersey_names_seen.txt`, and
  the next run of the tool puts it in that block's comment (`the game calls it: ...`).

### Short form: the jersey's id

Every jersey has an id like `1_12_2`, the same numbers as its texture file
(`fe/ion/artassets/jerseys/jersey_1_12_2.big`):

| Part | Means |
|---|---|
| `1` | era: `1` = Reebok (modern), `0` = 90s (CCM / retro) |
| `12` | the team's art number |
| `2` | which of the team's jerseys |

Use it instead of team, jersey and era:

```ini
[1_12_2]          ; the jersey's name (same as [1_12_2 Jersey])
name = Reverse Retro

[1_12_2 Helmet]   ; the helmet worn with that jersey
main = 200, 16, 46

[1_12_2 Gloves]   ; the gloves worn with that jersey
main = 200, 16, 46
```

- `jersey_1_12_2` works too, the texture's file name as it is.
- The game log says whose jersey each one is: `[teams] [1_12_2] = FLA home jersey, Reebok era`.
  An id the roster doesn't have is logged and skipped.
- `tools/nhl_equipment_ini.py` writes every jersey this way, with whose jersey it is in a comment
  (`[1_12_3 Jersey]  ; FLA Home jersey, Reebok era`). Run it over a file made by an older version:
  your names and colours move to the new blocks.
- The long form (`[FLA Home Reebok Jersey]`) still works.

### Jersey pictures and new jerseys

Any jersey, of the game's own teams or a pack's, can get pictures of its own, and any team can get more jerseys. The
editor does all of this for you: *Game teams* or *Teams*, under each jersey, *Pictures*, and *Add a jersey*.

```ini
[BOS New Jersey]          ; one more jersey for Boston; the next is [BOS New Jersey 2]
name = Bear Night
type = alternate          ; home, away or alternate
shade = dark              ; dark or light; left out: like the jersey it starts from
copy = 1_1_4              ; the jersey it starts from; left out: the team's home jersey
jersey = bear.png
numbers = bear_numbers.png
pants = bear_pants.png
socks = bear_socks.png
preview = bear_menu.png

[BOS New Jersey Helmet]
main = 27, 27, 27

[1_12_2 Jersey]           ; pictures on a jersey that is there already
jersey = panthers.png
```

| Key | Picture |
|---|---|
| `jersey` | the cloth laid flat: front below, back above and upside down, sleeves left and right. Square, 2048 x 2048 is sharpest |
| `numbers` | the sheet with the letters, numbers and the C and A, on a clear background. Square, 1024 x 1024 |
| `pants` | the pants laid flat, 1024 x 1024 |
| `socks` | the socks laid flat, 1024 x 512 |
| `preview` | what the jersey menu shows, 256 x 256. The editor makes it; without it the menu shows the jersey it starts from |
| `jersey_normal`, `jersey_shine` | the relief and shine of the cloth, for experts |

- Pictures lie in the pack's folder or in its `jerseys` folder. What has no picture looks like the jersey it starts from.
- With a picture of your own, the old relief of crest, stripes and numbers is smoothed out, so it doesn't show through.
  `stitching = keep` leaves it, for a picture with the crest and stripes in the same place.
- To get a jersey to draw on, press *Save one to draw on* in the editor.
- A team can have 32 jerseys, its own included. That is the most the game's roster can count; pack teams have two of their own.
- New jerseys are never written into a saved roster. They come back each time the pack is on, and are gone without it.

### Existing teams: names, conference, colours

Any `teampacks/*.ini` can change a team that is already in the roster, an NHL team for example:

```ini
[BOS Team]                    ; BOS = the team's key (its art abbreviation)
city       = Boston
name       = Boston Bruins
abbr       = BOS              ; the abbreviation the game shows
line1      = BOSTON           ; menu lines, small / big
line2      = BRUINS
conference = Eastern          ; Eastern / Western
division   = Atlantic         ; Atlantic / Metropolitan / Central / Pacific
color1     = 221, 155, 38     ; the team colours, R, G, B (0-255)
color2     = 35, 31, 32
```

- The key in the header never changes: the team's logos and art are found by it. `abbr` only
  changes what the game shows.
- A text left empty, or left out, keeps the game's own text. A value equal to the roster's
  changes nothing.
- Conference and division also accept the game's numbers (Western 1, Eastern 2; Pacific 3,
  Central 4, Atlantic 5, Metropolitan 6). Moving a team changes its standings and playoff group; a
  Season started before keeps its schedule.
- Pack teams set their colours in `[team]` with `color1` / `color2` (section 2).
- Pictures: `logo`, `center_ice`, `center_line` and `full_ice`, or files called `logos/BOS.png`,
  `center_ice/BOS.png` and so on.
- Arena and sound keys work as in `[team]`: `arena`, `arena_name`, `arena_city`, `capacity`, `goal_horn`,
  `period_horn`, `chant`, `boards`, `power_ring`, `arena_look`, `arena_type`, `pbp`, `rival`, `coach`.
- Some teams share a key, like the All-Star or Winter Classic versions of an NHL team. `BOS` is the first one in the roster;
  the others are written with their roster row, `[NYR@216 Team]`. The editor does this for you.
  They show the same names as the first one.

**A league's logo and rink:**

```ini
[NHL League]                  ; NHL, AHL, SHL, Liiga, DEL, Extraliga, Swiss, OHL, QMJHL, WHL
logo       = nhl.png
ice_lines  = european
center_ads = 5
```

It takes `logo`, `ice_lines` and the ad keys of `[league]`.

**All NHL teams at once:** `python tools/nhl_teams_ini.py "<mod>/USRDIR/teampacks/nhl_teams.ini"`
(start the game once first). Conference, division and colours come from the roster the game
loaded last. The texts come from what the game has shown: the port notes each team text in
`%TEMP%\NHLLegacy_t32\team_text_seen.txt` as menus show it. A text the game hasn't shown yet
stays empty, with the roster's value in the comment. Browse the team menus and run the tool
again to fill them; your own values are kept.

## 8. Saves and compatibility

- A roster saved with a pack on contains the pack teams, and when loaded with the pack on, they
  are kept as saved. Load that roster with the pack on, and keep a copy of any roster you also
  use without the pack.
- Changes to the game's own teams (names, colors, arena, gloves, helmets) are also written into a roster you save
  in the game, and stay there when the pack is off. Keep a copy of your roster from before.
- Season saves of a pack league need the pack on to load.
- 32-team saves (Puck Peak's 32-team patch, launcher **GAME PATCH** page) load only with
  32 teams on, and saves made without it load only with it off.
- Pack rosters are not RPCS3 or PS3 compatible: slots past 251 and league ids past 15 need this
  port.

---

How it works inside: LOCAL_PATCHES #332-#337, #375 and #377. The code is in `nhl/port/nhl_roster.cpp`,
`nhl_pack_more.inc` and `nhl_pack_art.cpp` (packs), `nhl_groups.cpp` (Season groups) and
`nhl_t32.cpp` (league tables), plus the hooks that `tools/nhl_hooks.py` puts into the lifted code.
