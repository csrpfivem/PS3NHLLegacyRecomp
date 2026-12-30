EXAMPLE LEAGUE -- a team pack made without any real club's look
=================================================================

What it adds
  League 23 "Example League": 16 invented clubs in two conferences (West, East; no divisions),
  320 invented players. It plays in Play Now and in Season, and it can be on together with the
  KHL example (league 22).

How it differs from the KHL example
  The KHL teams each borrow a real club (`source =`) and wear its uniforms. These teams have no
  source, so the game:
    - copies their roster layout, arena and strategy from the built-in default club;
    - dresses them in PLAIN uniforms of their `color` (jersey, pants, socks, helmets, gloves),
      with black or white numbers, and no centre-ice logo;
    - uses the players from example_players.csv. The last column, ovr, is the overall the game
      shows; each player keeps the strengths of the player he is copied from, moved to that overall.
  The Moncton Greys have no `color` on purpose: they show the default light grey.

Files
  USRDIR/teampacks/example.ini           the league and teams (comments explain every key)
  USRDIR/teampacks/example_players.csv   the players

Making it your own
  Change names, colours and players in the two text files. For real logos, put <abbr>.png images
  in a "logos" folder next to example.ini. For real uniforms, add rendering files
  for a team's art id (USRDIR/rendering/...): each file you add replaces that plain placeholder.
  The full guide is docs/TEAMPACKS.md.

Install
  Drop this folder (or a zip of it) on the launcher and enable it under MODS.
