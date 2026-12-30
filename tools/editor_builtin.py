"""Builds the pick lists of the three games into team_pack_editor.html, so the page works on its own.
usage: editor_builtin.py <team_pack_editor.html> <lists.js> [<lists.js> ...]   (lists.js: what a game wrote into its tools folder)"""
import re, sys
html = sys.argv[1]
out = []
for p in sys.argv[2:]:
    t = open(p, encoding='utf-8').read()
    b = t[t.index('window.NHL_LISTS=') + 17:].strip().rstrip(';')
    b = re.sub(r'^\["\s*",[^\n]*\n', '', b, flags=re.M)          # empty player rows
    b = b.replace('\n', '').replace('</', '<\\/')
    out.append('"%s":%s' % (re.search(r'game:"(.*?)"', b).group(1), b))
s = open(html, 'rb').read().decode('utf-8')
nl = '\r\n' if '\r\n' in s else '\n'
a, z = '/*BUILTIN*/', '/*END*/'
i, j = s.index(a) + len(a), s.index(z)
s = s[:i] + 'window.NHL_BUILTIN={' + nl + (',' + nl).join(out) + '};' + s[j:]
open(html, 'wb').write(s.encode('utf-8'))
print('built in:', ', '.join(o[:o.index(':')] for o in out), len(s), 'bytes')
