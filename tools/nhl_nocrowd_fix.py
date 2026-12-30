"""nhl_nocrowd_fix.py <port dir> <leg|n15> : [#406c] "No crowd" level 2 skips the crowd update, which is also what empties
the characters' instruction lists. A cross-fade that a combined update+draw step had started then grew the lists on every
picture until they overflowed (freeze). Let the update run while a cross-fade is in progress. Idempotent; also the hook script."""
import re, sys, os, glob
port, g = sys.argv[1], sys.argv[2]
state = {'leg': '0x02439A54u', 'n15': '0x0248A554u'}[g]
new = f'if (nhl_no_crowd(2) && !vm_read32({state})) return;   /* [NHL-NOCROWD] #406c: not during a cross-fade.'
files = [f for f in glob.glob(os.path.join(port, 'nhl', 'port', 'recompiled', 'ppu_recomp_*.cpp'))]
files += [os.path.join(port, 'tools', {'leg': 'nhl_hooks.py', 'n15': 'nhl15_hooks.py'}[g])]
n = 0
for f in files:
    b = open(f, 'rb').read()
    if b'nhl_no_crowd(2)) return;' not in b: continue
    c = b.replace(b'if (nhl_no_crowd(2)) return;   /* [NHL-NOCROWD]', new.encode())
    if c != b: open(f, 'wb').write(c); n += 1; print('patched', f)
print(n, 'file(s)')
