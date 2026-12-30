# nhl_blend_guard.py <recompiled dir> <leg|n15|n14>
# LOCAL_PATCHES #406b - the crowd cross-fade is only added to a character's instruction list once per update.
#
# UpdateCrowdJob empties every crowd character's list (and sets its size field +0xE4 to 0). The drawing side then
# appends the cross-fade and stores the new size. When pictures are drawn while the simulation stands still (start of
# a cut-scene) the update does not run, every picture appends 97 more bytes, and after about 42 pictures the
# 4096-byte list is full. The last entry is then cut in half, is read back as stack junk, and the pose job runs wild.
# Guard: size != 0 means "already done since the last update" -> take the existing "nothing to blend" branch.
import sys, re, glob, os
d, game = sys.argv[1:3]
FN = {'leg': '010FFA70', 'n15': '01138500', 'n14': '012DD240'}[game]
TAG = '/* #406b blend guard */'
done = 0
for p in sorted(glob.glob(os.path.join(d, 'ppu_recomp_*.cpp'))):
    b = open(p, 'rb').read()
    if ('void func_%s' % FN).encode() not in b:
        continue
    t = b.decode('utf-8', 'surrogateescape')
    out = []; pos = 0
    for m in re.finditer(r'^void func_%s(_t32)?\(ppu_context\* ctx\) \{' % FN, t, re.M):
        e = re.compile(r'^\}', re.M).search(t, m.end()).start()
        body = t[m.end():e]
        if TAG in body:
            print('already done', p, m.group(0)); done += 1; continue
        # the first "count <= 0 -> skip the loop" test: signed compare of gpr[4] with 0
        q = re.search(r'^([ \t]*)if \(!\(\(int64_t\)\(\(int32_t\)ctx->gpr\[4\]\) > \(int64_t\)\(\(int64_t\)0\)\)\) goto (loc_\w+);\r?\n', body, re.M)
        if not q: sys.exit('pattern not found in ' + p)
        if 'vm_read32(ctx->gpr[30] + 0x9C)' not in body[:q.start()]: sys.exit('count load not found in ' + p)
        nl = '\r\n' if q.group(0).endswith('\r\n') else '\n'
        add = '%sif (nhl_blend_done((uint32_t)ctx->gpr[30])) goto %s; %s%s' % (q.group(1), q.group(2), TAG, nl)
        out.append((m.end() + q.end(), add)); done += 1
    if not out: continue
    for at, add in reversed(out): t = t[:at] + add + t[at:]
    first = re.search(r'^void func_%s' % FN, t, re.M).start()
    helper = ('extern "C" int printf(const char*, ...);\n'
              'static bool nhl_blend_done(uint32_t o) { ' + TAG + '\n'
              '        uint32_t c = vm_read32(o + 0x30);\n'
              '        if (!c || !vm_read32(c + 0xE4)) return false;\n'
              '        static uint32_t n; ++n;\n'
              '        if (!(n & (n - 1))) printf("[BLEND] picture without a crowd update, cross-fade not repeated (%u)\\n", n);\n'
              '        return true;\n}\n')
    t = t[:first] + helper + t[first:]
    open(p, 'wb').write(t.encode('utf-8', 'surrogateescape')); print('patched', p)
if not done: sys.exit('func_%s not found' % FN)
print('ok', done)
