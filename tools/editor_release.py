"""The Team Pack Editor as it is released: without pictures from the games and without a roster's players.
The game writes both beside the page on the player's own PC (tools/team_pack_editor_art, team_pack_editor_lists.js).
usage: editor_release.py <team_pack_editor.html> <out.html>"""
import json, re, sys
s = open(sys.argv[1], 'rb').read().decode('utf-8')
a, z = '/*ART*/', '/*ENDART*/'
i, j = s.index(a) + len(a), s.index(z)
art = json.loads(s[i:j])
s = s[:i] + json.dumps({'idx': {g: {} for g in art['idx']}, 'list': []}) + s[j:]
a, z = '/*BUILTIN*/', '/*END*/'
i, j = s.index(a) + len(a), s.index(z)
b, n = re.subn(r'players:\[\[.*?\]\]|players:\[\[.*?\],\]', 'players:[]', s[i:j])
assert n == 3 and len(b) < j - i, n
s = s[:i] + b + s[j:]
open(sys.argv[2], 'wb').write(s.encode('utf-8'))
print('pictures removed:', len(art['list']), '| player lists emptied:', n, '| size:', len(s) >> 10, 'KB')