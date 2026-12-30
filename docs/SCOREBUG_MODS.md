# Scorebug mods

A mod that replaces the scorebug (`fe/ion/game/overlays/overlay_0.big`) can ask the game for two things its own
files cannot change. Put a text file `scorebug.ini` in the mod's `USRDIR` folder, next to its other files:

```
extended_score = 1
hide_area = 0.2188 0.7854 -0.0171 0.175
```

| Line | What it does |
|---|---|
| `extended_score = 1` | The score text becomes `goals\|shots\|scorers`. Shots are shots on goal. Each scorer is the jersey number (at least 2 digits), the goals (1 digit) and a comma, at most 12 of them. `1\|7\|371,` = 1 goal, 7 shots, number 37 has 1 goal. |
| `hide_area = left right top bottom` | The scorebug hides while the puck is in this part of the screen (fractions of the width and height, 0 = left / top, 1 = right / bottom). The game's own area is `0.05 0.42 0.08 0.25`. With your own area only the puck counts, not the users' skaters. |

Leave a line out to keep the game's own behaviour. Without the file nothing changes.

`extended_score` needs a scorebug that takes the text apart. The game's own scorebug prints it as it is.

Works in NHL Legacy, NHL 15 and NHL 14. The game log has a `[scorebug]` line when the file was read.
