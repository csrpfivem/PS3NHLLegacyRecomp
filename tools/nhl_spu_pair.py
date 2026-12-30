"""[NHL local patch #400] Pair equal, independent 128-bit steps of the lifted SPU code into one AVX2 step.

usage: nhl_spu_pair.py <port>/spu --blocks <file> [--test <out.c>] [--write] [--min-gain 12]
  blocks file: lines "<image> <chunk hex>" (image = nhl_prog_XXXXXXXX / nhl_job_XXXXXXXX)

Run after nhl_spu_opt.py and nhl_spu_bss.py. In each listed chunk every straight run of pure steps
and quadword loads/stores is rebuilt: values are renamed (one definition each), equal steps with no
dependence on each other are merged greedily where that saves work, and the run is emitted again with
p2_ ops (runtime/spu/nhl_spu_pair.inc). A run that ends in a jump to its own start is a loop: packed
values that go round it stay packed. The original text stays in the #else branch, which every build
but the fast-float AVX2 copy uses. --test writes old and new runs as functions for a random test."""
import re, sys, os, argparse, collections

IMM = {'ai','sfi','ceqi','cgti','andhi','shli','rotmi','rotmai','roti','shlqbyi','rotqbyi','csflt','cuflt','cflts'}
REG = {'fa','fs','fm','fma','fms','fnms','a','sf','and','or','xor','andc','ceq','cgt','selb','shl','rotm','rotma','shufb'}
ONE = {'rotqmby','rotqmbybi','rotqmbi'}          # second operand: the same value for both
COMM = {'fm',     # not fa: the order decides which NaN comes out
        'fma','fms','fnms','a','and','or','xor','ceq'}
SAVE = collections.defaultdict(lambda: 1.0, fma=4, fms=4, fnms=4, fm=4, fs=2, fa=1, shufb=5, selb=2.5, shl=2, rotm=2.5,
     rotma=2.5, roti=3, csflt=14, cuflt=13, cflts=12, rotqmby=2, rotqmbybi=1.5, rotqmbi=3, LD=1.2, ST=1.0)
PURE = re.compile(r'^\s*_r(\d+) = spu_(\w+)\((.*)\);\s*$')
KST = re.compile(r'^\s*_r(\d+) = (SPU_K\([^()]*\));\s*$')
LD = re.compile(r'^\s*_r(\d+) = SPU_LS_RD\(ctx, _ls, (.*)\);\s*$')
ST = re.compile(r'^\s*SPU_LS_WR\(ctx, _ls, (.*), _r(\d+)\);\s*$')
SKIP = re.compile(r'^\s*(/\*(?!FL)[^*]*\*/\s*;?|;)?\s*$')
LAB = re.compile(r'^(loc_[0-9A-Fa-f]+):\s*;?\s*$')
BACK = re.compile(r'^\s*if \((_r(\d+)\._u32\[0\] [!=]= 0)\) goto (loc_[0-9A-Fa-f]+);\s*$')
IMPURE = {'rdch','wrch','rchcnt','indirect_branch','lookup','stop','halt'}
RG = re.compile(r'_r(\d+)')

class Node:
    __slots__ = ('i','kind','op','args','imm','addr','dst','deps')

def parse(line):
    """-> ('op', dst, op, regs, imm) | ('ld', dst, addr) | ('st', addr, src) | None"""
    m = KST.match(line)
    if m: return ('k', int(m[1]), m[2])
    m = LD.match(line)
    if m: return ('ld', int(m[1]), m[2])
    m = ST.match(line)
    if m: return ('st', m[1], int(m[2]))
    m = PURE.match(line)
    if not m or m[2] in IMPURE or 'ctx' in m[3] or '(' in m[3]: return None
    a = [x.strip() for x in m[3].split(',')] if m[3].strip() else []
    regs = []; imm = []
    for x in a:
        r = re.fullmatch(r'_r(\d+)', x)
        if r:
            if imm: return None
            regs.append(int(r[1]))
        elif '_r' in x: return None
        else: imm.append(x)
    return ('op', int(m[1]), m[2], regs, tuple(imm))

class Run:
    def __init__(self, lines, loop):
        self.loop = loop; self.N = []; cur = {}; mem = []
        val = lambda r: cur.get(r, ('L', r))
        for l in lines:
            if SKIP.match(l): continue
            p = parse(l); n = Node(); n.i = len(self.N); n.imm = (); n.addr = None; n.args = []; n.deps = set(); n.dst = None
            if p[0] == 'op':
                _, d, op, regs, imm = p
                if (op in ('ori','shlqbyi','rotqbyi','ai') and len(regs) == 1 and imm == ('0',)):
                    cur[d] = val(regs[0]); continue
                n.kind = 'op'; n.op = op; n.args = [val(r) for r in regs]; n.imm = imm; n.dst = d
            elif p[0] == 'k': n.kind = 'op'; n.op = 'K:' + p[2]; n.dst = p[1]
            elif p[0] == 'ld': n.kind = 'ld'; n.op = 'LD'; n.addr = self.addr(p[2], val); n.dst = p[1]
            else: n.kind = 'st'; n.op = 'ST'; n.addr = self.addr(p[1], val); n.args = [val(p[2])]
            for v in n.args + (n.addr[1] if n.addr else []):
                if v[0] == 'N': n.deps.add(v[1])
            if n.addr:
                for m in mem:
                    if (n.kind == 'st' or m.kind == 'st') and not self.apart(n, m): n.deps.add(m.i)
                mem.append(n)
            self.N.append(n)
            if n.dst is not None: cur[n.dst] = ('N', n.i)
        self.end = cur; self.pairs = []; self.of = {}
    @staticmethod
    def addr(t, val):
        vs = []
        def f(m): vs.append(val(int(m[1]))); return '@'
        return (RG.sub(f, t), vs)
    @staticmethod
    def apart(a, b):
        f = lambda n: re.fullmatch(r'@\._u32\[0\] \+ (-?0x[0-9A-Fa-f]+|-?\d+)', n.addr[0])
        x, y = f(a), f(b)
        if not x or not y or a.addr[1] != b.addr[1]: return False
        d = abs(int(x[1], 0) - int(y[1], 0)); return 16 <= d < 0x3FFF0
    def can(self, a, b):
        x, y = self.N[a], self.N[b]
        if a == b or a in self.of or b in self.of or x.op != y.op or x.imm != y.imm or len(x.args) != len(y.args): return False
        o = x.op
        if o in ONE: return x.args[1] == y.args[1]
        return x.kind != 'op' or o in REG or o in IMM
    def order(self):
        """schedule of the merged graph, or None when merging made a cycle"""
        unit = {i: i for i in range(len(self.N))}
        for a, b in self.pairs: unit[a] = unit[b] = min(a, b)
        deps = collections.defaultdict(set); users = collections.defaultdict(set)
        for n in self.N:
            for d in n.deps:
                if unit[d] == unit[n.i]: return None
                deps[unit[n.i]].add(unit[d]); users[unit[d]].add(unit[n.i])
        import heapq
        cnt = {u: len(deps[u]) for u in set(unit.values())}; h = [u for u in cnt if not cnt[u]]; heapq.heapify(h); out = []
        while h:
            u = heapq.heappop(h); out.append(u)
            for v in users[u]:
                cnt[v] -= 1
                if not cnt[v]: heapq.heappush(h, v)
        return out if len(out) == len(cnt) else None
    def pack(self, x, y):
        if x == y: return 0.2 if x[0] == 'L' else 0.7
        if x[0] == 'N' and y[0] == 'N':
            p = self.of.get(x[1])
            if p is not None and p == self.of.get(y[1]): return 0.0 if self.pairs[p][0] == x[1] else 0.6
        if x[0] == 'L' and y[0] == 'L': return 0.4 if self.loop else 1.0
        return 1.4
    def tree(self, a, b, got, used, depth):
        """gain of merging a and b and, where it pays, what feeds them"""
        x, y = self.N[a], self.N[b]; g = SAVE[x.op]; got.append((a, b)); used |= {a, b}
        if x.op in ONE: opn = [(x.args[0], y.args[0])]
        else:
            opn = list(zip(x.args, y.args))
            if x.op in COMM and len(opn) >= 2:
                sw = [(x.args[0], y.args[1]), (x.args[1], y.args[0])]
                like = lambda l: sum((p == q) * 1.5 + (p[0] == 'N' and q[0] == 'N' and (self.of.get(p[1], -1) == self.of.get(q[1], -2) or
                                     (self.N[p[1]].op, self.N[p[1]].imm) == (self.N[q[1]].op, self.N[q[1]].imm))) for p, q in l)
                if like(sw) > like(opn[:2]): opn = sw + opn[2:]
        for p, q in opn:
            c = self.pack(p, q)
            if (p, q) in [((('N', s)), ('N', t)) for s, t in got]: continue
            if c > 0.6 and p[0] == 'N' and q[0] == 'N' and depth < 24 and p[1] not in used and q[1] not in used and self.can(p[1], q[1]):
                g2 = []; u2 = set(used); v = self.tree(p[1], q[1], g2, u2, depth + 1)
                if v > -c: g += v; got += g2; used |= u2; continue
            g -= c
        return g
    def solve(self, floor):
        bad = set(); total = 0.0
        self.uses = collections.Counter(v[1] for n in self.N for v in n.args + (n.addr[1] if n.addr else []) if v[0] == 'N')
        buck = collections.defaultdict(list)
        for n in self.N: buck[(n.op, n.imm)].append(n.i)
        while True:
            best = None
            for l in buck.values():
                for k, a in enumerate(l):
                    if a in self.of: continue
                    for b in l[k+1:k+13]:
                        if (a, b) in bad or not self.can(a, b): continue
                        got = []; g = self.tree(a, b, got, set(), 0); s = {q for t in got for q in t}
                        # values also needed on their own must be taken out again
                        ins = collections.Counter(v[1] for q in s for v in self.N[q].args if v[0] == 'N')
                        g -= sum(0.5 for q in s if self.uses[q] > ins[q])
                        if best is None or g > best[0] + 1e-9: best = (g, a, b, got)
            if best is None or best[0] < floor: break
            g, a, b, got = best; keep = len(self.pairs)
            for p in got: self.of[p[0]] = self.of[p[1]] = len(self.pairs); self.pairs.append(p)
            if self.order() is None:
                for p in got: self.of.pop(p[0], None); self.of.pop(p[1], None)
                del self.pairs[keep:]; bad.add((a, b))
            else: total += g
        return total
    def emit(self, label, cond):
        """text of the run; cond = (text with @, reg) of the loop's jump"""
        out = []; pre = {}; scal = set(); hi = {}
        def sv(v):
            if v[0] == 'L': scal.add(v[1]); return '_r%d' % v[1]
            p = self.of.get(v[1])
            if p is None: return 'v%d' % v[1]
            return 'p2_lo(w%d)' % p if self.pairs[p][0] == v[1] else 'p2_hi(w%d)' % p
        def pv(x, y):
            if x[0] == 'L' and y[0] == 'L':
                return pre.setdefault((x[1], y[1]), 'q%d_%d' % (x[1], y[1]))
            if x[0] == 'N' and y[0] == 'N':
                p = self.of.get(x[1])
                if p is not None and p == self.of.get(y[1]):
                    if x == y: return 'p2_dup(%s)' % sv(x)
                    return 'w%d' % p if self.pairs[p][0] == x[1] else 'p2_swap(w%d)' % p
            if x == y: return 'p2_dup(%s)' % sv(x)
            return 'p2_set(%s, %s)' % (sv(x), sv(y))
        def ad(n):
            it = iter(n.addr[1]); return re.sub('@', lambda m: sv(next(it)), n.addr[0])
        for u in self.order():
            p = self.of.get(u)
            if p is None:
                n = self.N[u]
                if n.kind == 'ld': out.append('const u128 v%d = SPU_LS_RD(ctx, _ls, %s);' % (u, ad(n)))
                elif n.kind == 'st': out.append('SPU_LS_WR(ctx, _ls, %s, %s);' % (ad(n), sv(n.args[0])))
                elif n.op[:2] == 'K:': out.append('const u128 v%d = %s;' % (u, n.op[2:]))
                else: out.append('const u128 v%d = spu_%s(%s);' % (u, n.op, ', '.join([sv(a) for a in n.args] + list(n.imm))))
                continue
            a, b = self.pairs[p]; x, y = self.N[a], self.N[b]
            if x.kind == 'ld': out.append('const p2 w%d = p2_ld(_ls, %s, %s);' % (p, ad(x), ad(y))); continue
            if x.kind == 'st': out.append('p2_st(_ls, %s, %s, %s);' % (ad(x), ad(y), pv(x.args[0], y.args[0]))); continue
            if x.op in ONE: t = [pv(x.args[0], y.args[0]), sv(x.args[1])]
            else:
                o = list(zip(x.args, y.args))
                if x.op in COMM and len(o) >= 2:
                    c = lambda l: sum(self.pack(*q) for q in l); sw = [(x.args[0], y.args[1]), (x.args[1], y.args[0])]
                    if c(sw) < c(o[:2]): o = sw + o[2:]
                t = [pv(*q) for q in o]
            out.append('const p2 w%d = p2_%s(%s);' % (p, x.op, ', '.join(t + list(x.imm))))
        E = self.end; f = lambda r: E.get(r, ('L', r)); head = []; tail = []
        for (a, b), q in sorted(pre.items()): head.append('p2 %s = %s;' % (q, 'p2_dup(_r%d)' % a if a == b else 'p2_set(_r%d, _r%d)' % (a, b)))
        # end of the run: everything is read before anything is written
        tmp = {}
        def fin(v):
            if v[0] == 'L': return tmp.setdefault(v[1], 't%d' % v[1])
            return sv(v)
        if self.loop:
            ct = cond[0].replace('@', fin(f(cond[1]))); keep = set(scal)
            car = []; ex = []
            for (a, b), q in sorted(pre.items()):
                if a in E or b in E:
                    x, y = f(a), f(b)
                    if x[0] == 'L' or y[0] == 'L': e = 'p2_set(%s, %s)' % (fin(x), fin(y))
                    else: s0 = set(scal); e = pv(x, y); scal.clear(); scal.update(s0)
                    car.append('const p2 n%s = %s;' % (q, e)); ex.append('%s = n%s;' % (q, q))
            for r in sorted(E): (ex if r in keep else tail).append('_r%d = %s;' % (r, fin(E[r])))
            out += ['const u128 %s = _r%d;' % (t, r) for r, t in tmp.items()] + ['const int go = %s;' % ct] + car + ex
            text = head + [label + ': ;', '{'] + out + ['if (go) goto %s;' % label] + tail + ['}']
        else:
            tail = ['_r%d = %s;' % (r, fin(E[r])) for r in sorted(E)]
            text = ['{'] + head + out + ['const u128 %s = _r%d;' % (t, r) for r, t in tmp.items()] + tail + ['}']
        return text

def split(body):
    """(start, end, label|None, back-jump match|None) of the straight runs in a chunk's lines"""
    i = 0; n = len(body); refs = collections.Counter(re.findall(r'goto (loc_[0-9A-Fa-f]+)', '\n'.join(body)))
    while i < n:
        m = LAB.match(body[i]); j = i + 1 if m else i; k = j
        while k < n and (SKIP.match(body[k]) or parse(body[k])): k += 1
        if k > j:
            b = BACK.match(body[k]) if k < n else None
            if m and b and b[3] == m[1] and refs[m[1]] == 1: yield i, k + 1, m[1], b; i = k + 1; continue
            yield j, k, None, None
        i = max(k, i + 1) if k > j else i + 1

def main():
    ap = argparse.ArgumentParser(); ap.add_argument('spu'); ap.add_argument('--blocks', required=True); ap.add_argument('--test')
    ap.add_argument('--write', action='store_true'); ap.add_argument('--min-gain', type=float, default=12); ap.add_argument('--floor', type=float, default=1.0)
    A = ap.parse_args(); todo = collections.defaultdict(list); T = []; done = 0
    for l in open(A.blocks):
        if l.strip() and l[0] != '#': a, b = l.split()[:2]; todo[a].append(b.upper())
    for img, chunks in todo.items():
        path = os.path.join(A.spu, img, 'spu_recomp.c'); src = open(path, newline='').read(); nl = '\r\n' if '\r\n' in src else '\n'
        if 'NHL_SPU_PAIR' in src: sys.exit('%s is already paired: start from the unpaired files' % path)
        L = src.replace('\r\n', '\n').split('\n'); edits = []
        for c in chunks:
            s = next((i for i, l in enumerate(L) if re.match(r'(static )?void %s_spu_func_%s(_chunk)?\(spu_context\* ctx\) \{' % (img, c), l)), None)
            if s is None: print(img, c, 'not found'); continue
            e = s
            while L[e] != '}': e += 1
            for a, b, lab, bk in split(L[s:e]):
                if a + s <= s: continue
                run = L[s+a:s+b]; core = run[1:-1] if lab else run
                if len(core) < 12 or len(core) > 420: continue
                R = Run(core, bool(lab)); g = R.solve(A.floor); n = len(R.N)
                print('%s %s %-5s steps %4d pairs %4d gain %6.1f%s' % (img, c, 'loop' if lab else 'run', n, len(R.pairs), g, '' if g >= A.min_gain else '  (left)'))
                if g < A.min_gain: continue
                new = R.emit(lab, (bk[1].replace('_r%s' % bk[2], '@'), int(bk[2])) if lab else None)
                edits.append((s + a, s + b, new)); T.append((img, c, lab, run, new)); done += 1
        for a, b, new in sorted(edits, reverse=True):
            L[a:b] = ['#if NHL_SPU_PAIR_ON'] + new + ['#else'] + L[a:b] + ['#endif']
        if A.write and edits:
            k = max(i for i, l in enumerate(L[:400]) if l.startswith('#include')) + 1
            L[k:k] = ['#include "nhl_spu_pair.inc"', '#if defined(NHL_SPU_PAIR_OK) && (!defined(NHL_SPU_PAIR) || NHL_SPU_PAIR)', '#define NHL_SPU_PAIR_ON 1', '#else', '#define NHL_SPU_PAIR_ON 0', '#endif']
            open(path, 'w', newline='').write(nl.join(L))
    print('runs rebuilt', done)
    if A.test:
        o = ['/* generated by nhl_spu_pair.py --test */', '#include "spu_context.h"', '#include "spu_helpers.h"', '#include "nhl_spu_pair.inc"', 'extern int g_lim;']
        for k, (img, c, lab, run, new) in enumerate(T):
            regs = sorted({int(r) for r in RG.findall('\n'.join(run))})
            for nm, body in (('old', run), ('new', new)):
                o.append('__attribute__((noinline)) void t_%s_%d(spu_context* ctx) {' % (nm, k)); o.append('uint8_t* const _ls = ctx->ls; int lim = g_lim; const uint32_t _cb = 0x4000u; (void)lim; (void)_cb;')
                o.append('u128 ' + ', '.join('_r%d = ctx->gpr[%d]' % (r, r) for r in regs) + ';')
                for l in body: o.append(re.sub(r'if \((.*)\) goto', r'if ((\1) && --lim > 0) goto', l) if 'goto' in l else l)
                o += ['ctx->gpr[%d] = _r%d;' % (r, r) for r in regs]; o.append('}')
        o.append('typedef void (*tfn)(spu_context*); const struct { const char* n; tfn a, b; int loop; } g_t[] = {')
        o += ['{"%s %s %s", t_old_%d, t_new_%d, %d},' % (i, c, 'loop' if l else 'run', k, k, bool(l)) for k, (i, c, l, _, _) in enumerate(T)]
        o.append('}; const int g_tn = %d;' % len(T)); open(A.test, 'w').write('\n'.join(o) + '\n')
main()
