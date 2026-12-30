r"""Makes oldfights\anim.cba for the "NHL 13 fights" setting (LOCAL_PATCHES #376), from your own two games.

    python make_anim.py <NHL 13 folder> <NHL Legacy folder> <output folder>

The game folders are the ones with PS3_GAME (or USRDIR) in them, as RPCS3 uses them. The output folder is the
one NHLLegacy.exe is in: the result goes to <output folder>\oldfights\anim.cba (about 28 MB, one or two minutes).
Python 3.9 or newer, nothing else to install. No game file is changed."""
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
KNOWN = '0880d68ccccaf839c6340b0dbea7dd3d60bf4a21'   # NHL 13 BLUS31003 + NHL Legacy BLUS31540


def usrdir(folder):
    for sub in ('PS3_GAME/USRDIR', 'USRDIR', ''):
        p = os.path.join(folder, *sub.split('/')) if sub else folder
        if os.path.isfile(os.path.join(p, 'data0.big')):
            return p
    sys.exit('No data0.big found in %s: is it the game folder (the one with PS3_GAME in it)?' % folder)


def anim(folder, out):
    """gamedata/anim/anim.cba out of data0.big (EA 'EB' archive v3)."""
    p = os.path.join(usrdir(folder), 'data0.big')
    with open(p, 'rb') as f:
        h = f.read(0x30)
        if h[:2] != b'EB' or h[3] != 3:
            sys.exit('%s is not readable: an encrypted disc copy? Use a decrypted game folder.' % p)
        count, _, noff, nsize = struct.unpack('>4I', h[4:20])
        flen = h[20]
        tab = f.read(count * 16)
        f.seek(noff)
        names = f.read(nsize)
        for i in range(count):
            name = re.sub(rb'^[\x00-\x20]+', b'', names[i * flen + 1:(i + 1) * flen]).split(b'\0')[0]
            if name == b'anim.cba':
                off, _, size, _ = struct.unpack('>4I', tab[i * 16:i * 16 + 16])
                f.seek(off * 16)
                data = f.read(size)
                if data[:3] != b'GD.':
                    sys.exit('anim.cba in %s has an unknown format: is it the right game?' % p)
                with open(out, 'wb') as o:
                    o.write(data)
                return
    sys.exit('No anim.cba in %s' % p)


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    old, new, dest = sys.argv[1:]
    dest = os.path.join(dest, 'oldfights')
    with tempfile.TemporaryDirectory() as t:
        a, b, c = (os.path.join(t, n) for n in ('nhl13.cba', 'legacy.cba', 'anim.cba'))
        print('Reading the animations of both games ...', flush=True)
        anim(old, a)
        anim(new, b)
        if b'Layers Controller_FGT10' not in open(a, 'rb').read():
            sys.exit('%s has no NHL 10-13 style fights in it: it has to be NHL 13.' % old)
        print('Putting the old fights into Legacy\'s animations (one or two minutes) ...', flush=True)
        r = subprocess.run([sys.executable, os.path.join(HERE, 'build_fgt.py'), c], cwd=t, env=dict(os.environ, NHL13_ANIM=a, LEGACY_ANIM=b),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace')
        if r.returncode or not os.path.isfile(c):
            print(r.stdout[-3000:])
            sys.exit('That did not work (see above). Nothing was written.')
        data = open(c, 'rb').read()
    os.makedirs(dest, exist_ok=True)
    with open(os.path.join(dest, 'anim.cba'), 'wb') as o:
        o.write(data)
    same = hashlib.sha1(data).hexdigest() == KNOWN
    print('Written: %s (%d bytes)' % (os.path.join(dest, 'anim.cba'), len(data)))
    print('It is the tested file.' if same else 'Note: not byte for byte the file the fights were tested with (another region or version of a game?).')
    print('Now switch on "NHL 13 fights" on the launcher\'s GAME PATCH page.')


if __name__ == '__main__':
    main()
