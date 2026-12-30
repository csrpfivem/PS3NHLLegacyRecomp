"""nhl_spu_opt.py (#390): drop the register write-backs nobody reads from the lifted SPU code.

The lifter (--promote-regs) keeps SPU registers in C locals and writes EVERY register a chunk ever
assigns back to ctx->gpr before each tail transfer, call, return and channel op. Most are dead
temporaries: job 01FB9000's loop 9CC <-> A8C stored ~70 vectors per pass. This pass works on the
generated spu_recomp.c files of one port at once and rewrites each write-back to
      (registers written since the last write-back on some path)  AND  (registers live there)
from a whole-image backward liveness over chunks, tail transfers and direct calls.

Invariant it keeps: at every transfer of control and every host call, ctx->gpr holds the value of
every register that can still be read. So dispatch by pc, destroyed host frames and the
interpreter fallback see the same machine state as before, minus dead values.

Unknown code follows the SPU ABI (an indirect callee reads r2-r20 and the saved registers; its
caller takes results in r2-r12 only; r80-r127, r0, r1 always count as read). Direct calls use what
the callee and the code after the call really read. An indirect tail may go to any chunk of its
own function (switch) or to an unknown function. The stage-0 kernel images are left alone.

Second half (#391): constants. A register whose value at a chunk's entry is the same constant on
every path (shuffle masks, float constants, bit masks) is set from a literal instead of loaded, so
clang folds the generic helpers around it, and it needs no write-back in the chunk before. Unknown
entries (a function start, an address taken anywhere in the image, no direct predecessor) start
with nothing known; an indirect tail counts as an edge to every chunk of its function; r80-r127
survive a call (ABI). lqr constants are used only when they look like shuffle masks and the image
never stores to them. r1 is 16-byte aligned, so cwd & co. on the stack are literals as well.
--check: compare every literal with ctx->gpr at run time and report ([SPUOPT]).

  python nhl_spu_opt.py <port>/spu [--poison] [--stats] [--dry] [--no-const] [--check] [--merge <limit> [--merge-only=<name>+<name>...]] [--bisect <name>] [--elf <EBOOT>]
--poison: instead of dropping a write-back, write garbage (checker builds). Re-running is safe:
the sets are recomputed from the assignments, never from the write-backs found."""
import sys, re, os, glob, collections, time, struct, bisect
ALL = (1 << 128) - 1
CHECK = "--check" in sys.argv
ARGS = sum(1 << r for r in range(2, 21))   # what an unknown function may take
bit = lambda r: 1 << r
HI = sum(1 << r for r in range(80, 128)); BASE = HI | 1 | 2
FLB = re.compile(r'(?:/\*FL\*/ ?)?(?:(?:ctx->gpr\[(\d+)\] = _r\1;|SPU_OPT_POISON\(ctx, \d+\);) ?)+|/\*FL\*/ ?')
RLB = re.compile(r'(?:_r(\d+) = ctx->gpr\[\1\]; ?)+')
FN = re.compile(r'^void (\w+?_)spu_func_([0-9A-F]{8})\(spu_context\* ctx\) \{')
REG = re.compile(r'\b_r(\d+)\b'); ASG = re.compile(r'\b_r(\d+) = (?!=)')
GOTO = re.compile(r'goto loc_([0-9A-F]+);'); LAB = re.compile(r'^\s*loc_([0-9A-F]+):\s*$')
TAIL = re.compile(r'g_spu_trampoline_fn = \w+?_spu_func_([0-9A-F]{8});')
CALL = re.compile(r'\w+?_spu_func_([0-9A-F]{8})\(ctx\); SPU_CALL_DONE')
KD = re.compile(r'_r(\d+) = SPU_K\([^()]*\)')
SIMPLE = re.compile(r'^\s*_r(\d+) = (?:spu_\w+|SPU_LS_RD)\((?!ctx, (?:MFC|SPU)_)')

EXITS = re.compile(r'SPU_RET|g_spu_trampoline_fn = |SPU_CALL_DONE|spu_(?:wrch|rdch|rchcnt)\(|spu_stop|spu_halt|return;')
def put_marker(l):
    """The lifter leaves no write-back point in a chunk that assigns no register; literals and merged
    chunks need one there all the same."""
    k = l.find('int32_t _si')
    if k < 0:
        k = l.find('; { ctx->pc') + 4 if '; { ctx->pc' in l else -1
    if k < 0:
        k = len(l) - len(l.lstrip())
        if l[k:].startswith('if (') or l[k:].startswith('{ '): k = l.index('{ ', k) + 2
    return l[:k] + '/*FL*/ ' + l[k:]

class Step:
    __slots__ = ('i', 'use', 'df', 'kind', 'lab', 'tail', 'call', 'ind', 'parts', 'cond', 'ret')

def mask(it):
    m = 0
    for r in it: m |= 1 << int(r)
    return m

class Chunk:
    __slots__ = ('addr', 'steps', 'labels', 'callees', 'tails', 'hook', 'i0', 'i1', 'full', 'use', 'ret', 'after', 'liveat', 'rng', 'inds', 'inj', 'decl', 'regs', 'cin', 'injm', 'hooked')

def parse(path):
    src = open(path, encoding='utf-8', errors='surrogateescape', newline='').read().split('\n')
    chunks = {}; i = 0; n = len(src)
    while i < n:
        m = FN.match(src[i])
        if not m: i += 1; continue
        c = Chunk(); c.addr = int(m[2], 16); c.i0 = i; c.steps = []; c.labels = {}; c.callees = set(); c.tails = set(); c.hook = 0
        i += 1; stub = True; c.inj = {}; c.decl = None; c.regs = 0; c.cin = None; c.rng = []; c.injm = 0; c.hooked = False
        while not src[i].startswith('}'):
            l = src[i]; s = l.strip()
            if s.startswith('u128 _r') or s.startswith('uint8_t* const _ls') or s.startswith('const uint32_t _cb') or not s or s in ('/* nop */;', ';') or s.startswith('/* branch hint'):
                if s.startswith('u128') or s.startswith('uint8_t'): stub = False
                if s.startswith('u128'):
                    c.decl = i; c.regs = mask(re.findall(r'\b_r(\d+) = ', s))
                    src[i] = KD.sub(lambda q: '_r%s = ctx->gpr[%s]' % (q[1], q[1]), l)
                i += 1; continue
            lm = LAB.match(l)
            if lm: c.labels[lm[1]] = len(c.steps); i += 1; continue
            if '/* [NHL' in s:
                c.injm = -1                                # no literals in a hooked chunk: the hook reads ctx->gpr
                tag = re.search(r'/\* \[(NHL-\w+|NHL local patch #\d+)\]', s)[1]
                if tag.startswith('NHL local'): c.hook |= mask(REG.findall(s)); i += 1; continue   # reads locals only
                if tag not in HOOKREGS: raise SystemExit('%s: list the registers hook %s reads in HOOKREGS' % (path, tag))
                c.hook |= HOOKREGS[tag]
                i += 1; continue
            st = Step(); st.i = i; st.lab = None; st.tail = st.call = None; st.ind = False; st.cond = s.startswith('if ('); st.ret = False
            if SIMPLE.match(s) and s.count(';') == 1:
                eq = s.index('='); st.df = 1 << int(s[2:eq]); st.use = mask(REG.findall(s[eq:])); st.kind = 'n'; st.parts = None
                c.steps.append(st); i += 1; continue
            if not FLB.search(s) and not GOTO.search(s) and EXITS.search(s):
                l = src[i] = put_marker(l); s = l.strip()
            t = RLB.sub('', FLB.sub('@@ ', s)); st.parts = '@@' in t or bool(FLB.search(s))
            t2 = t.replace('@@ ', '').strip()
            asg = ASG.findall(t2); st.df = mask(asg) if not st.cond else 0
            # reads: every mention that is not the left side of its assignment
            st.use = mask(REG.findall(ASG.sub('', t2)))
            g = GOTO.search(t2); tl = TAIL.search(t2); cl = CALL.search(t2)
            if '*/ spu_unsupported' in t2: st.use = 0; st.kind = 'n'; st.df = 0; st.parts = None    # data decoded as code
            elif tl: st.tail = int(tl[1], 16); c.tails.add(st.tail); st.kind = 'b' if st.cond else 'x'
            elif cl: st.call = int(cl[1], 16); c.callees.add(st.call); st.kind = 'n'
            elif g: st.lab = g[1]; st.kind = 'b' if st.cond else 'j'
            elif 'SPU_RET' in t2:
                st.ret = True; st.kind = 'b' if st.cond else 'x'
                rr = re.search(r'SPU_RET_REG\(ctx, (\d+)\)', t2); st.use |= 1 if not rr else 1 << int(rr[1])
            elif 'spu_indirect_branch(ctx); SPU_CALL_DONE' in t2: st.call = -1; st.kind = 'n'
            elif 'return;' in t2:                       # bi rN, stop, halt, iret
                st.ind = True; st.kind = 'b' if (st.cond or 'if (ctx->status != SPU_STATUS_RUNNING)' in t2 or '{ if (' in t2 or 'if ((ctx->event' in t2) else 'x'
                st.ind = 'ib' if 'g_spu_trampoline_fn = spu_indirect_branch' in t2 and not re.match(r'^ctx->pc = (0x|\(_cb)', t2) else 'stop'
                if 'spu_stop' in t2 and st.kind == 'b': st.ind = 'all'; st.use = ALL
            elif re.match(r'^(_r\d+ = )?(spu_pref_u32\()?spu_(wrch|rdch|rchcnt)\(', t2) or t2.startswith(('SPU_LS_WR(', 'spu_arch_fence', '/* fscrwr', '/* mtspr')): st.kind = 'n'
            elif t2 in (';', ''): st.kind = 'e'          # the final write-back: only reached by falling off the end
            else: raise SystemExit('%s:%d unknown line: %s' % (path, i + 1, t2[:200]))
            c.steps.append(st); i += 1
        c.i1 = i; c.full = c.use = 0; c.ret = 0; c.after = {}
        if stub: c.hook = ALL
        if c.injm: c.injm = 0; c.hooked = True
        chunks[c.addr] = c; i += 1
    return src, chunks

# What the native hooks read from ctx->gpr. A hook may stand for several chunks, and a register that is a
# literal in the later ones (r102 of the Huffman loop) would otherwise not be written back for it.
HOOKREGS = {'NHL-DMALOOP': mask([3, 5, 7, 8, 9, 11, 12, 13, 14]), 'NHL-EAL3': BASE | mask(range(2, 13)), 'NHL-EDGE': BASE | mask(range(2, 13)),
            'NHL-EAL3H': BASE | mask([80, 82, 83, 84, 85, 87, 89, 90, 91, 93, 94, 95, 100, 102]),
            'NHL-CMDSCAN': BASE | mask([3, 4, 7, 8, 75, 76, 77, 78, 79, 81, 82, 83, 85, 88, 95, 96])}

ARGN = 0   # ARGS once the return set is known
def indneed(s, c, ch, full, irl):
    """What can be read after leaving through s: a stop / halt only shows its arguments; an indirect
    tail goes to a switch case inside the same function (any chunk between two call targets) or
    to an unknown function (arguments, saved registers, and what a return may read)."""
    if s.ind == 'stop': return BASE | ARGN
    if s.ind != 'ib': return ALL
    v = BASE | ARGN | irl | c.ret if full else BASE | ARGN
    for a in c.rng: v |= ch[a].full if full else ch[a].use
    return v

def live(c, ch, full, irl, indcall, want=False):
    """live-in of the chunk; full: returns read what callers need, else only r0 (callee summary)."""
    st = c.steps; n = len(st); L = [0] * (n + 1); L[n] = ALL if (n == 0 or st[-1].kind not in 'xj') else 0
    get = (lambda t: (ch[t].full if full else ch[t].use) if t in ch else ALL)
    retl = c.ret | BASE | irl if full else 1
    loop = bool(c.labels); aft = {}
    while True:
        chg = False
        for i in range(n - 1, -1, -1):
            s = st[i]; k = s.kind
            if k == 'e': v = ALL if i + 1 == n and not (i and st[i - 1].kind in 'xj') else 0
            else:
                v = L[i + 1] if k in 'nb' else 0
                if k == 'j': v = L[c.labels[s.lab]] if s.lab in c.labels else ALL
                elif k == 'b' and s.lab: v |= L[c.labels[s.lab]] if s.lab in c.labels else ALL
                if s.call is not None:
                    aft[i] = v
                    # an unknown callee may clobber r2-r79 (ABI): older values there are dead before it
                    v = (v & BASE) | indcall if s.call == -1 else v | (ch[s.call].use if s.call in ch else ALL)
                if s.tail is not None: v |= get(s.tail)
                if s.ret: v |= retl
                if s.ind: v |= indneed(s, c, ch, full, irl)
                v = (v & ~s.df) | s.use
            if v != L[i]: L[i] = v; chg = True
        if not loop or not chg: break
    if want: c.liveat = L; c.after = aft
    return ((L[0] & ~(0 if CHECK else c.injm) if n else ALL) | c.hook), aft

def solve(ch, irl, indcall):
    preds = collections.defaultdict(set); callers = collections.defaultdict(set)
    for a, c in ch.items():
        for t in c.tails: preds[t].add(a)
        for t in c.callees: callers[t].add(a)
    order = sorted(ch, reverse=True)
    for a, c in ch.items():
        for x in c.rng: preds[x].add(a)
    def run(full, seed):
        from collections import deque
        q = deque(seed); inq = set(seed)
        while q:
            a = q.popleft(); inq.discard(a); c = ch[a]
            v, aft = live(c, ch, full, irl, indcall)
            old = c.full if full else c.use
            if v != old:
                if full: c.full = v
                else: c.use = v
                for p in preds[a] | (callers[a] if not full else set()):
                    if p not in inq: q.append(p); inq.add(p)
            if full:
                for i, m in aft.items():
                    t = c.steps[i].call
                    if t in ch: push_ret(t, m, q, inq)
    def push_ret(t, m, q, inq):
        stack = [t]
        while stack:
            x = stack.pop(); d = ch.get(x)
            if d is None or not (m & ~d.ret): continue
            d.ret |= m
            if x not in inq: q.append(x); inq.add(x)
            stack += list(d.tails) + (list(d.rng) if any(s.ind == 'ib' for s in d.steps) else [])
    run(False, order); run(True, order)

# ---- constants (#391) ----
M32 = 0xFFFFFFFF
OP = re.compile(r'^\s*_r(\d+) = (\w+)\((.*)\);\s*$'); AR = re.compile(r'_r(\d+)$')
LQR = re.compile(r'^\s*_r(\d+) = SPU_LS_RD\(ctx, _ls, (?:\(\(_cb \+ 0x([0-9A-F]+)u\) & 0x3FFF0u\)|0x([0-9A-F]+))\);')
STQR = re.compile(r'^\s*SPU_LS_WR\(ctx, _ls, (?:\(\(_cb \+ 0x([0-9A-F]+)u\) & 0x3FFF0u\)|0x([0-9A-F]+)),')
sx = lambda v: v - (1 << 32) if v >> 31 else v
b2w = lambda b: tuple(int.from_bytes(bytes(b[i:i + 4]), 'big') for i in (0, 4, 8, 12))
w2b = lambda w: b''.join(x.to_bytes(4, 'big') for x in w)
def ins(p, n):
    b = list(range(16, 32)); p &= 16 - n; src = {1: [3], 2: [2, 3], 4: [0, 1, 2, 3], 8: list(range(8))}[n]
    b[p:p + n] = src; return b2w(b)
def shufb(a, b, c):
    s = w2b(a) + w2b(b)
    return b2w([0x80 if k >= 0xE0 else 0xFF if k >= 0xC0 else 0 if k >= 0x80 else s[k & 31] for k in w2b(c)])
W4 = lambda f: lambda a, b: tuple(f(x, y) & M32 for x, y in zip(a, b))
BIN = {'spu_a': W4(lambda x, y: x + y), 'spu_sf': W4(lambda x, y: y - x), 'spu_and': W4(lambda x, y: x & y), 'spu_or': W4(lambda x, y: x | y),
       'spu_xor': W4(lambda x, y: x ^ y), 'spu_andc': W4(lambda x, y: x & ~y), 'spu_nor': W4(lambda x, y: ~(x | y))}
IMM = {'spu_ai': lambda x, i: x + i, 'spu_andi': lambda x, i: x & i, 'spu_ori': lambda x, i: x | i, 'spu_xori': lambda x, i: x ^ i, 'spu_iohl': lambda x, i: x | (i & 0xFFFF),
       'spu_shli': lambda x, i: x << (i & 63) if (i & 63) < 32 else 0, 'spu_andbi': lambda x, i: x & ((i & 255) * 0x01010101)}
CGEN = {'spu_cbd': 1, 'spu_chd': 2, 'spu_cwd': 4, 'spu_cdd': 8}
def evalop(op, args, st, img):
    """The constant an instruction makes, 'A' (word 0 is a multiple of 16), or None."""
    a = [x.strip() for x in args.split(',')]
    try:
        if op in ('spu_il', 'spu_ila', 'spu_ilhu', 'spu_ilh'):
            v = int(a[0], 0)
            v = v if op == 'spu_il' else v & 0x3FFFF if op == 'spu_ila' else (v & 0xFFFF) << 16 if op == 'spu_ilhu' else (v & 0xFFFF) * 0x10001
            return (v & M32,) * 4
        if op == 'spu_fsmbi':
            k = int(a[0], 0); return b2w([255 if k >> (15 - i) & 1 else 0 for i in range(16)])
        m = AR.match(a[0])
        if not m: return None
        x = st.get(int(m[1]))
        if x is None: return None
        if op in IMM:
            i = int(a[1], 0)
            if x == 'A': return 'A' if op in ('spu_ai', 'spu_ori') and i % 16 == 0 or op == 'spu_shli' else None
            return tuple(IMM[op](v, i) & M32 for v in x)
        if op in ('spu_shlqbyi', 'spu_rotqbyi'):
            i = int(a[1], 0)
            if x == 'A': return 'A' if (i & (31 if op == 'spu_shlqbyi' else 15)) == 0 else None
            b = w2b(x); i &= 31
            return b2w((b + b)[i & 15:(i & 15) + 16]) if op == 'spu_rotqbyi' else b2w((b + bytes(32))[i:i + 16])
        if op in CGEN and x != 'A': return ins((x[0] + int(a[1], 0)) & 15, CGEN[op])
        if op in CGEN: return ins(int(a[1], 0), CGEN[op])
        y = st.get(int(AR.match(a[1])[1])) if len(a) > 1 and AR.match(a[1]) else None
        if op in BIN and y is not None:
            if x == 'A' or y == 'A':
                o = lambda v: v == 'A' or v[0] % 16 == 0
                return 'A' if op in ('spu_a', 'spu_sf') and o(x) and o(y) else None
            return BIN[op](x, y)
        if op == 'spu_shufb' and y is not None and x != 'A' and y != 'A':
            z = st.get(int(AR.match(a[2])[1]))
            if z is not None and z != 'A': return shufb(x, y, z)
    except (ValueError, TypeError): pass
    return None

def constants(nm, src, ch, elf, base_ea):
    """Fill c.inj {reg: words} for every chunk; returns {line: new text} for stack insert masks."""
    reloc = '_job_' in nm; ls0 = 0 if reloc else 0x80
    top = max(ch) + 0x4000; raw = elf[base_ea - 0x10000:base_ea - 0x10000 + top] if elf else b''
    words = set(struct.unpack('>%dI' % (len(raw) // 4), raw[:len(raw) & ~3])) if raw else set()
    stored = set(); ilas = set(); pre = {}
    for c in ch.values():
        L = []
        for s in c.steps:
            l = src[s.i]; m = STQR.match(l)
            if m: stored.add(int(m[1] or m[2], 16) & ~15)
            m = LQR.match(l)
            if m: L.append((int(m[1], 10), 'LQR', int(m[2] or m[3], 16) & ~15)); continue
            m = OP.match(l) if s.parts is None or s.parts is False else None
            if m and s.df:
                L.append((int(m[1]), m[2], m[3]))
                if m[2] in ('spu_ila', 'spu_il'): ilas.add(int(m[3], 0) & 0x3FFFF)
            else: L.append(None)
        pre[c.addr] = L
    def lqr(ad):
        o = ad - ls0
        if ad in stored or o < 0 or o + 16 > len(raw): return None
        b = raw[o:o + 16]
        if all(x < 0x20 or x >= 0x80 for x in b) and len(set(b)) > 2: return b2w(b)     # a shuffle mask
        return None
    preds = collections.Counter(t for c in ch.values() for t in c.tails); calls = set().union(*[c.callees for c in ch.values()])
    top_ = {1: 'A'}
    def meet(a, st):
        c = ch.get(a)
        if c is None: return False
        if c.cin is None: c.cin = dict(st); return True
        n = {k: v for k, v in c.cin.items() if st.get(k) == v}
        if len(n) != len(c.cin): c.cin = n; return True
        return False
    q = collections.deque(); inq = set()
    def add(a):
        if a in ch and a not in inq: q.append(a); inq.add(a)
    for a in ch:
        if a in calls or a in words or a in ilas or not preds[a]: ch[a].cin = dict(top_); add(a)
    def body(c, emit=None):
        st = c.steps; n = len(st); IN = [None] * (n + 1); IN[0] = c.cin; L = pre[c.addr]; work = [0]
        def m2(j, s):
            o = IN[j]
            if o is None: IN[j] = s; work.append(j)
            else:
                k = {r: v for r, v in o.items() if s.get(r) == v}
                if len(k) != len(o): IN[j] = k; work.append(j)
        while work:
            i = work.pop()
            while i < n:
                s = st[i]; cur = IN[i]; p = L[i]
                if p is not None:
                    v = lqr(p[2]) if p[1] == 'LQR' else evalop(p[1], p[2], cur, None)
                    if emit is not None and p[1] in CGEN and v and cur.get(int(AR.match(p[2].split(',')[0])[1])) == 'A': emit[i] = v
                    elif emit is not None: emit.pop(i, None)
                    if v is not None or p[0] in cur:
                        cur = dict(cur)
                        if v is None: del cur[p[0]]
                        else: cur[p[0]] = v
                    if s.df & 2 and p[0] == 1 and v is None: cur = dict(cur); cur[1] = 'A'   # the ABI keeps r1 aligned
                    j = i + 1
                else:
                    if s.df and s.tail is None and s.call is None: cur = {r: v for r, v in cur.items() if not s.df >> r & 1}
                    if s.tail is not None:
                        d = cur if not s.df else {r: v for r, v in cur.items() if not s.df >> r & 1}
                        if emit is None and meet(s.tail, d): add(s.tail)
                    if s.ind == 'ib' and emit is None:
                        for x in c.rng:
                            if meet(x, cur): add(x)
                    if s.call is not None: cur = {r: v for r, v in cur.items() if r == 1 or r >= 80 and not s.df >> r & 1}
                    if s.lab:
                        j = c.labels.get(s.lab)
                        if j is not None:
                            if s.kind == 'j': m2(j, cur); break
                            m2(j, cur)
                    if s.kind in 'xj': break
                    j = i + 1
                o = IN[j]
                if o is None: IN[j] = cur; i = j; continue
                k = {r: v for r, v in o.items() if cur.get(r) == v}
                if len(k) != len(o): IN[j] = k; i = j; continue
                break
    while True:
        while q:
            a = q.popleft(); inq.discard(a); body(ch[a])
        un = [a for a in ch if ch[a].cin is None]
        if not un: break
        ch[un[0]].cin = dict(top_); add(un[0])
    edits = {}
    for a, c in ch.items():
        em = {}; body(c, em)
        for i, v in em.items():
            m = OP.match(src[c.steps[i].i]); edits[c.steps[i].i] = (m[1], v)
        if c.decl is not None and not c.hook and not c.hooked:
            c.inj = {r: v for r, v in c.cin.items() if v != 'A' and c.regs >> r & 1}; c.injm = mask(c.inj)
    return edits
K = lambda v: 'SPU_K(0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu)' % v

def ranges(ch):
    starts = sorted(set().union(*[c.callees for c in ch.values()]) & set(ch)); adr = sorted(ch)
    for a, c in ch.items():
        if any(s.ind == 'ib' for s in c.steps):
            k = bisect.bisect_right(starts, a); lo = starts[k - 1] if k else 0; hi = starts[k] if k < len(starts) else 1 << 20
            c.rng = [x for x in adr if lo <= x < hi]

def flushes(c, ch, src, irl, indcall):
    """{step: (registers to write back, dropped ones)}: written since the last write-back AND live there."""
    L = c.liveat; st = c.steps; n = len(st)
    D = [None] * (n + 1); D[0] = c.injm; out = {}
    wr = 0
    for s in st: wr |= s.df
    chg = True
    while chg:                                        # forward: written since the last write-back
        chg = False
        for i, s in enumerate(st):
            d = D[i]
            if d is None: continue
            if s.parts:
                dd = d if s.cond else d | (s.df if ('spu_link(' in src[s.i]) else 0)
                if s.tail is not None: need = ch[s.tail].full if s.tail in ch else ALL
                elif s.ret: need = c.ret | BASE | irl
                elif s.call is not None: need = c.after[i] | (indcall if s.call == -1 else (ch[s.call].use if s.call in ch else ALL))
                elif s.ind: need = indneed(s, c, ch, True, irl)
                elif s.kind == 'e': need = ALL
                else: need = L[i + 1] & ~s.df | s.use    # channel op
                w = dd & need; out[i] = (w, dd & ~need)
                if s.cond: e = d
                elif s.call is not None: e = 0           # everything is reloaded
                else: e = (dd & ~w) | s.df
            else: e = d | s.df
            if s.call is not None: e = 0
            def push(j, e):
                nonlocal chg
                o = D[j]; v = e if o is None else o | e
                if v != o: D[j] = v; chg = True
            if s.kind in 'nb': push(i + 1, e)
            if s.lab and s.lab in c.labels: push(c.labels[s.lab], e)
    return out


# ---- merged loops (#392) ----
TAILTXT = re.compile(r'^\s*(if \(.*?\) )?(_r\d+ = spu_link\(.*?\); )?\{ .*g_spu_trampoline_fn = \w+; return; \}\s*$')
def sccs(ch):
    idx = {}; low = {}; st = []; on = set(); out = []; n = 0
    for v0 in ch:
        if v0 in idx: continue
        work = [(v0, iter(sorted(ch[v0].tails)))]; idx[v0] = low[v0] = n; n += 1; st.append(v0); on.add(v0)
        while work:
            v, it = work[-1]; pushed = False
            for w in it:
                if w not in ch: continue
                if w not in idx:
                    idx[w] = low[w] = n; n += 1; st.append(w); on.add(w); work.append((w, iter(sorted(ch[w].tails)))); pushed = True; break
                if w in on: low[v] = min(low[v], idx[w])
            if pushed: continue
            work.pop()
            if work: low[work[-1][0]] = min(low[work[-1][0]], low[v])
            if low[v] == idx[v]:
                c = []
                while True:
                    w = st.pop(); on.discard(w); c.append(w)
                    if w == v: break
                out.append(c)
    return out

def mergeable(c, src):
    if c.decl is None or not c.steps: return False
    for i, s in enumerate(c.steps):
        t = src[s.i]
        if '*/ spu_unsupported' in t or 'int_enable' in t: return False
        if s.kind == 'e' and not (i and c.steps[i - 1].kind in 'xj'): return False
        if s.tail is not None and not TAILTXT.match(FLB.sub('', t)): return False
    return True

def regions(ch, src, limit):
    """[(entry, [chunks])]: whole functions (everything a call target reaches by tail transfers) of up to
    `limit` instructions, else their loops, one copy per chunk the loop is entered at."""
    ok = {a for a, c in ch.items() if not c.hook and not c.hooked and mergeable(c, src)}
    size = {a: len(ch[a].steps) for a in ch}; calls = set().union(*[c.callees for c in ch.values()]) & set(ch); out = []; done = set()
    for e in sorted(calls & ok):
        R = [e]; seen = {e}; n = size[e]
        for a in R:
            for x in sorted(ch[a].tails):
                if x in ok and x not in seen and x not in calls: seen.add(x); R.append(x); n += size[x]
            if n > limit: break
        if n <= limit and len(R) > 1: out.append((e, R)); done.add(e); done |= {x for x in R}
    preds = collections.defaultdict(set)
    for a, c in ch.items():
        for x in c.tails: preds[x].add(a)
    for S in sccs(ch):
        S = [a for a in S if a in ok]; Z = set(S)
        if len(S) < 2 or sum(size[a] for a in S) > limit or Z <= done: continue
        for e in S:
            if preds[e] - Z or e in calls:
                if e not in {x[0] for x in out}: out.append((e, [e] + [x for x in S if x != e]))
    return out

def merged(nm, e, R, ch, src, irl, indcall, poison):
    reloc = '_job_' in nm; M = Chunk(); M.steps = []; M.labels = {}; M.callees = set(); M.tails = set(); M.hook = 0; M.injm = 0
    M.ret = 0; M.rng = set(); regs = 0; Rs = set(R); txt = []
    pcs = lambda a: 'ctx->pc = (_cb + 0x%Xu);' % a if reloc else 'ctx->pc = 0x%Xu;' % a
    def add(use, df, text, like=None):
        s = Step(); s.i = like.i if like else -1; s.use = use; s.df = df; s.kind = 'n'; s.lab = None; s.tail = s.call = None; s.ind = False; s.cond = False; s.ret = False; s.parts = False
        M.steps.append(s); txt.append(text); return s
    order = [e] + sorted(Rs - {e})
    for a in order:
        c = ch[a]; M.labels['C%X' % a] = len(M.steps); M.ret |= c.ret; M.rng |= set(c.rng); regs |= c.regs
        if any(s.call is not None or s.ind or s.parts and not s.ret and s.tail is None and s.kind != 'e' for s in c.steps): add(0, 0, pcs(a))
        if c.inj: add(0, c.injm, ' '.join('_r%d = %s;' % (r, K(v)) for r, v in sorted(c.inj.items())))
        base = {}
        for i, s in enumerate(c.steps):
            base[i] = len(M.steps)
            if s.kind == 'e': continue
            l = src[s.i].strip()
            if s.tail in Rs:
                g = TAILTXT.match(FLB.sub('', l)); d = add(s.use, s.df, (g[1] or '') + ('{ ' + g[2] + 'goto chunk_%X; }' % s.tail if g[2] else 'goto chunk_%X;' % s.tail), s)
                d.lab = 'C%X' % s.tail; d.kind = 'b' if s.kind == 'b' else 'j'; d.cond = s.cond; continue
            d = add(s.use, s.df, l, s)
            for k in ('kind', 'lab', 'tail', 'call', 'ind', 'parts', 'cond', 'ret'): setattr(d, k, getattr(s, k))
            if s.tail is not None: M.tails.add(s.tail)
            if s.call is not None and s.call >= 0: M.callees.add(s.call)
        for k, i in c.labels.items(): M.labels[k] = base.get(i, len(M.steps))
    live(M, ch, True, irl, indcall, True); out = flushes(M, ch, src, irl, indcall); L = M.liveat
    at = collections.defaultdict(list)
    for k, i in M.labels.items(): at[i].append('chunk_%s:;' % k[1:] if k[0] == 'C' and int(k[1:], 16) in Rs and len(k) < 8 else 'loc_%s:;' % k)
    used = set(re.findall(r'goto (\w+);', '\n'.join(txt)))
    nw = 0; B = []
    for i, s in enumerate(M.steps):
        for q in at[i]:
            if q[:-2] in used: B.append('    ' + q)
        l = txt[i]
        if s.parts:
            w, dead = out.get(i, (0, 0)); m = FLB.search(l); nw += bin(w).count('1')
            if not m and (w or dead): raise SystemExit('no write-back point: ' + l)
            q = ''.join('ctx->gpr[%d] = _r%d; ' % (r, r) for r in range(128) if w >> r & 1)
            if poison: q += ''.join('SPU_OPT_POISON(ctx, %d); ' % r for r in range(128) if dead >> r & 1)
            if m: l = l[:m.start()] + q + l[m.end():]
            if s.call is not None:
                rr = ' '.join('_r%d = ctx->gpr[%d];' % (r, r) for r in range(128) if (L[i + 1] & regs) >> r & 1)
                k = l.index('SPU_CALL_DONE'); k = l.index(';', k) + 1; l = l[:k] + ' ' + rr + ' }'
        B.append('        ' + l)
    for q in at[len(M.steps)]: B.append('    ' + q)
    fn = '%s_spu_func_%08X' % (nm, e); D = []
    for r in range(128):
        if regs >> r & 1: D.append('_r%d = ctx->gpr[%d]' % (r, r) if L[0] >> r & 1 else '_r%d' % r)
    H = ['void %s(spu_context* ctx) {   /* [#392] merged: %s */' % (fn, ' '.join('%X' % a for a in order)),
         '    if (__builtin_expect(!SPU_DIRECT_TAIL_OK(ctx)%s, 0)) { %s_chunk(ctx); return; }' % (' || !spu_opt_on(0x%Xu)' % e if '--bisect' in sys.argv and sys.argv[sys.argv.index('--bisect') + 1] in nm else '', fn),
         '    u128 ' + ', '.join(D) + ';'] + (['    const uint32_t _cb = ctx->code_base; (void)_cb;'] if reloc else []) + ['    uint8_t* const _ls = ctx->ls; (void)_ls;']
    return H + B + ['}', ''], nw

def main():
    args = sys.argv[1:]; root = args[0]; poison = '--poison' in args; dry = '--dry' in args
    only = [a[7:] for a in args if a.startswith('--only=')]
    t0 = time.time(); imgs = {}
    for f in sorted(glob.glob(os.path.join(root, 'nhl_*', 'spu_recomp.c'))):
        imgs[os.path.basename(os.path.dirname(f))] = (f,) + parse(f)
    print('%d images, %d chunks parsed, %.0f s' % (len(imgs), sum(len(v[2]) for v in imgs.values()), time.time() - t0), flush=True)
    for v in imgs.values(): ranges(v[2])
    EDITS = {}
    if '--no-const' not in args:
        ef = args[args.index('--elf') + 1] if '--elf' in args else os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'bin', 'EBOOT_v101.elf')
        elf = open(ef, 'rb').read(); ni = nc = 0
        for nm, (f, src, ch) in imgs.items():
            if 'jm_s0' in nm: continue
            EDITS[nm] = constants(nm, src, ch, elf, int(nm.rsplit('_', 1)[1], 16))
            ni += sum(len(c.inj) for c in ch.values()); nc += len(EDITS[nm])
        print('constants: %d chunk entries made literal, %d stack masks (%.0f s)' % (ni, nc, time.time() - t0), flush=True)
    irl = sum(1 << r for r in range(2, 13))                   # what an unknown caller may take as a result (ABI)
    global ARGN; ARGN = ARGS; indcall = BASE | ARGS                                     # only now: an argument nobody set is not a returned value
    for nm, (f, src, ch) in imgs.items(): solve(ch, irl, indcall)
    b = a2 = 0; per = {}; MT = {}
    for nm, (f, src, ch) in imgs.items():
        if 'jm_s0' in nm: continue
        n0 = n1 = 0
        for c in ch.values():
            live(c, ch, True, irl, indcall, True); st = c.steps; out = flushes(c, ch, src, irl, indcall)
            for i, s in enumerate(st):
                if not s.parts: continue
                w, dead = out.get(i, (0, 0)); l = src[s.i]; m = FLB.search(l)
                if not m: raise SystemExit('no write-back point: ' + l)
                n0 += len(re.findall(r'ctx->gpr\[\d+\] = _r', m[0])); n1 += bin(w).count('1')
                t = '/*FL*/ ' + ''.join('ctx->gpr[%d] = _r%d; ' % (r, r) for r in range(128) if w >> r & 1)
                if poison: t += ''.join('SPU_OPT_POISON(ctx, %d); ' % r for r in range(128) if dead >> r & 1)
                src[s.i] = l[:m.start()] + t + l[m.end():]
        for c in ch.values():
            if c.inj:
                src[c.decl] = re.sub(r'_r(\d+) = ctx->gpr\[\1\]', lambda m: '_r%s = %s' % (m[1], K(c.inj[int(m[1])])) if int(m[1]) in c.inj else m[0], src[c.decl])
                if '--check' in args: src[c.decl] += ' ' + ' '.join('SPU_OPT_CHECK(ctx, %d, 0x%X, %s);' % (r, c.addr, K(v)) for r, v in c.inj.items())
        lim = int(args[args.index('--merge') + 1]) if '--merge' in args else 0
        pick = [a[13:].split('+') for a in args if a.startswith('--merge-only=')]   # merging helps some programs and slows others: measured, not guessed
        if pick and nm not in pick[0]: lim = 0
        for i, (r, v) in EDITS.get(nm, {}).items(): src[i] = '        _r%s = %s;   /* %s */' % (r, K(v), src[i].strip())
        if lim:
            RG = regions(ch, src, lim); add = []; mt = MT.setdefault(nm, [0, 0]); decl = []
            for e, R in RG:
                T, nw = merged(nm, e, R, ch, src, irl, indcall, poison); add += T; mt[0] += 1; mt[1] += len(R)
                l = src[ch[e].i0]; src[ch[e].i0] = 'static ' + l.replace('(spu_context* ctx)', '_chunk(spu_context* ctx)', 1); decl.append('static void %s_spu_func_%08X_chunk(spu_context* ctx);' % (nm, e))
            if RG:
                k = next(i for i, l in enumerate(src) if FN.match(l) or l.startswith('static void nhl_')); src[k:k] = decl + ['']
                k = next(i for i, l in enumerate(src) if l.startswith('/* Function table */')); src[k:k] = add
        per[nm] = (n0, n1); b += n0; a2 += n1
        if not dry and not (only and not any(o in nm for o in only)):
            with open(f, 'w', encoding='utf-8', errors='surrogateescape', newline='') as h: h.write('\n'.join(src))
    print('write-backs in the text: %d -> %d (%.0f s)' % (b, a2, time.time() - t0))
    if MT: print('merged: %d functions from %d chunks' % (sum(v[0] for v in MT.values()), sum(v[1] for v in MT.values())))
    if '--stats' in args:
        for nm, (x, y) in sorted(per.items(), key=lambda z: z[1][1] - z[1][0])[:25]: print('  %-20s %6d -> %6d' % (nm, x, y))
if __name__ == '__main__': main()
