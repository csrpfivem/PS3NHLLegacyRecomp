# NHL 13 fights

NHL Legacy still has most of the first-person fights of NHL 10 to 13 inside it, but not their animations. With
the animations of **your own NHL 13** put back, the setting **NHL 13 fights** (launcher, GAME PATCH page) brings
them back: first person, punches on the right stick, blocks, grabs, health bars and the glove drop.

The animations are EA's, so no download has them. You make the file once, from your own games.

## Set it up

You need:

- NHL 13 for the PS3 as a **decrypted game folder** (the one with `PS3_GAME` in it, as RPCS3 plays it). A disc
  image as it comes off a disc is encrypted and cannot be read.
- Your NHL Legacy game folder.
- [Python](https://www.python.org/downloads/) 3.9 or newer.

Then, in the `tools\oldfights_anim` folder (source download):

```
python make_anim.py "D:\Games\NHL 13" "D:\Games\NHL Legacy" "D:\Games\NHL Legacy Native"
```

The third folder is the one `NHLLegacy.exe` is in. It makes `oldfights\anim.cba` there. Switch on **NHL 13
fights** in the launcher and press PLAY. To go back, switch it off: no game file is changed.

Optional: a knockout sound as `oldfights\whoom.wav` (Legacy no longer has the old one). Without it the knockout
is silent.

## Controls

| | |
|---|---|
| Right stick up / down | Punch / wind up |
| Left stick | Dodge and lean |
| L2 | Block |
| Left stick down (flick) | Grab, tug |

## Known limits

- NHL Legacy only (not NHL 15 or NHL 14).
- When you block, the camera can clip into your own glove.
- The left stick turns the camera, not the fighter.
- Not tested: two people fighting each other, online, Be a Pro.

If fights look normal with the setting on, the game log says why in a line starting with `[oldfights]`.
