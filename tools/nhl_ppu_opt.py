"""#414: registers of the lifted PPU code as C locals, with whole-program knowledge of what a call can read.

usage: python -I nhl_ppu_opt.py <port dir> [--out <dir>] [--poison] [--stats]
Reads nhl\\port\\recompiled\\*.cpp and nhl_t32_funcs.cpp, writes the optimised copies to nhl\\port\\recompiled_opt.
The originals stay the source of truth: every other script keeps working on them, this one runs after all of them.

The lifter keeps every guest register in ctx (memory). Each function call passes ctx on, so the C compiler must
assume that all of it is read: every dead temporary, compare result and saved register is really stored.
What this pass knows and the compiler cannot:
  IN(F)   volatile registers whose entry value F, or something F calls, may read (fixpoint over the program)
  DEM(F)  volatile registers a caller may read after F returns: r3, r4, f1-f4 by the ABI, plus whatever a direct
          caller really reads after its call
Then, per function: r0, r3-r12, f0-f13, v0-v19, ctr, cr -> locals. Before a call only registers that were changed since and
that IN(callee) or the code after the call wants go back to ctx; after it only the live ones are loaded again. At a
return only DEM(F) is stored. r1 is a local written through. A callee-saved register the lifter keeps in `_cs_N`
becomes a local too when every way out restores it and no callee that looks at the caller's rN is called: ctx then
never changes, so its restore and the store to the guest stack go away.
A function with a line this does not understand, or that hands ctx to anything but lifted code, stays as it was, and
is taken to read every volatile register.
--poison: registers that are not written back get a junk value in ctx instead, so a mistake here shows at once."""
import sys, os, re, glob, functools, multiprocessing as mp, collections, time

V_G = [0] + list(range(3, 13)); V_F = list(range(0, 14)); V_V = list(range(0, 20))
def G(n): return 1 << n
def F(n): return 1 << (32 + n)
def CRF(n): return 1 << (64 + n)
def VR(n): return 1 << (80 + n)
CTR = 1 << 72
CRALL = 0xFF << 64
VOL = sum(G(n) for n in V_G) | sum(F(n) for n in V_F) | sum(VR(n) for n in V_V) | CTR | CRF(0) | CRF(1) | CRF(5) | CRF(6) | CRF(7)
NONV = sum(G(n) for n in range(14, 32))
CR24 = CRF(2) | CRF(3) | CRF(4)
ARGS_IND = sum(G(n) for n in range(3, 13)) | sum(F(n) for n in range(1, 14)) | sum(VR(n) for n in range(2, 14)) | CTR   # indirect call, syscall
DEM_BASE = G(3) | G(4) | F(1) | F(2) | F(3) | F(4) | VR(2) | VR(3)
ALLV = VOL
# A guess ("this call may take r3-r12") is kept apart from a real read, 112 bits up: a guess cannot reach back over an
# earlier call, which destroys these registers, so it must not make that callee hand them back.
SP = 112
def guess(m): return m << SP
def both(m): return (m | m >> SP) & ((1 << SP) - 1)
# A third kind, 224 bits up: wanted only because this function returns it. It asks for a reload after a call and is
# passed on to that callee, but is no reason to count the register as read at the entry (that fed on itself).
RT = 224
def back(m): return m << RT
def want(m): return (m | m >> RT) & ((1 << SP) - 1)
REAL = (1 << SP) - 1
def nk(k): return ~(k | k << SP | k << RT)

FUNC = re.compile(r'^(?:static |extern "C" )?void (func_[0-9A-F]{8}(?:_\w+)?)\(ppu_context\* ctx\) ?\{\s*$')
OCC = re.compile(r'ctx->(?:(gpr|fpr|vr)\[(\d+)\]|(cr|ctr)\b)')
VDST = re.compile(r'\b(?:pv_|vmx_|ppu_v|ppu_lv|vm_raw_ld16|memset)\w*\(&$')
CTXUSE = re.compile(r'(?<![\w>.])ctx(?!->)\b')
CALL = re.compile(r'\b(func_[0-9A-F]{8}(?:_\w+)?)\(ctx\)')
TRAMP = re.compile(r'g_trampoline_fn = \(void\(\*\)\(void\*\)\)(func_[0-9A-F]{8}(?:_\w+)?); return;')
LABEL = re.compile(r'^\s*(loc_[0-9A-Fa-f]+):\s*(.*)$')
GOTO = re.compile(r'\bgoto (loc_[0-9A-Fa-f]+);')
CS = re.compile(r'^\s*uint64_t _cs_(\d+) = ctx->gpr\[(\d+)\];\s*$')
RST = re.compile(r'^\s*ctx->gpr\[(\d+)\] = _cs_(\d+);\s*$')
SAVE = re.compile(r'^\s*vm_write64\(ctx->gpr\[1\] \+ (0x[0-9A-F]+), ctx->gpr\[(\d+)\]\);\s*$')
OKCTX = re.compile(r'(?:func_[0-9A-F]{8}(?:_\w+)?|ps3_indirect_call|lv2_syscall|DRAIN_TRAMPOLINE)\(ctx\)')
CMT = re.compile(r'/\*.*?\*/')
CALLFORM = re.compile(r'^ctx->lr = 0x[0-9A-F]+; (func_[0-9A-F]{8}(?:_\w+)?|ps3_indirect_call)\(ctx\); DRAIN_TRAMPOLINE\(ctx\);$')
CALLFORM2 = re.compile(r'^ctx->lr = 0x[0-9A-F]+; if \((?:1|0)\) \{ (ps3_indirect_call|func_[0-9A-F]{8}(?:_\w+)?)\(ctx\); DRAIN_TRAMPOLINE\(ctx\); \}$')
T32 = re.compile(r'^if \(nhl_t32_on\) \{ (func_[0-9A-F]{8}_t32)\(ctx\); return; \}$')

@functools.lru_cache(maxsize=1 << 18)
def info(s):
    """statement (comments gone) -> (exposed reads, kills, may-writes, ok)"""
    rd = kill = may = 0; cond = False; ok = True
    parts = s.split(';')
    for p in parts:
        if re.search(r'\b(for|while|do|switch)\b', p): cond = True
        r = w = mw = 0
        spans = []
        for m in OCC.finditer(p):
            a, b = m.start(), m.end(); pre, post = p[:a], p[b:]
            if m.group(1) == 'vr':
                n = int(m.group(2))
                if n > 19: continue
                bit = VR(n)
                if VDST.search(pre):
                    if 'memset' in pre and not post.rstrip().endswith(', 16)'): return 0, 0, 0, False
                    w |= bit
                elif re.search(r'(, |\(const uint8_t\*\))&$', pre): r |= bit
                elif pre.endswith('=(uint8_t*)&'): r |= bit; mw |= bit
                else: return 0, 0, 0, False
            elif m.group(1):
                n = int(m.group(2)); bit = G(n) if m.group(1) == 'gpr' else F(n)
                if re.match(r' = ', post):
                    if '?' in pre: return 0, 0, 0, False
                    w |= bit
                elif re.match(r' [-+*/&|^]= ', post): r |= bit; w |= bit
                elif re.match(r' ?(<<|>>)= ', post) or re.match(r'\+\+|--', post) or re.search(r'(\+\+|--)$', pre): return 0, 0, 0, False
                elif pre.endswith('&') and not pre.endswith('&&') and not re.search(r'[\w)\]] ?&$', pre):
                    if pre.endswith('memcpy(&'):
                        if post.rstrip().endswith(', 8)'): w |= bit
                        else: return 0, 0, 0, False
                    elif re.search(r'memcpy\(&?\w+, &$', pre): r |= bit
                    else: return 0, 0, 0, False
                else: r |= bit
            elif m.group(3) == 'ctr':
                if re.match(r' = ', post): w |= CTR
                elif pre.endswith('--'): r |= CTR; w |= CTR
                elif re.match(r' ?[-+*/&|^]= |\+\+|--', post): return 0, 0, 0, False
                else: r |= CTR
            else:
                spans.append((a, b, pre, post))
        if spans:   # the condition register, by field
            q = p
            m = re.search(r'ctx->cr = \(ctx->cr & ~\((0xF|1)u << (?:(\d+)|\((\d+) - (\d+)\))\)\)', q)
            m2 = re.search(r'ctx->cr = \(ctx->cr & ~(0x[0-9A-Fa-f]+)u\)', q)
            if m:
                sh = int(m.group(2)) if m.group(2) else int(m.group(3)) - int(m.group(4))
                f = 7 - sh // 4
                if m.group(1) == '0xF' and sh % 4 == 0: w |= CRF(f)
                else: r |= CRF(f); w |= CRF(f)
                q = q[:m.start()] + q[m.end():]
            elif m2:
                mask = int(m2.group(1), 16)
                for f in range(8):
                    x = mask >> (28 - f * 4) & 15
                    if x == 15: w |= CRF(f)
                    elif x: r |= CRF(f); w |= CRF(f)
                q = q[:m2.start()] + q[m2.end():]
            elif re.search(r'ctx->cr = ', q):
                w |= CRALL; r |= CRALL; q = re.sub(r'ctx->cr = ', '', q, count=1)
            def rb(k):
                nonlocal r
                sh = int(k.group(1)) if k.group(1) else int(k.group(2)) - int(k.group(3))
                r |= CRF(7 - sh // 4) if 0 <= sh < 32 else CRALL
                return ''
            q = re.sub(r'\(ctx->cr >> (?:(\d+)|\((\d+) - (\d+)\))\) & 1\b', rb, q)
            if re.search(r'ctx->cr\b', q):
                if re.search(r'ctx->cr ?(=|[-+*/&|^]=)(?!=)', q): return 0, 0, 0, False
                r |= CRALL
        rd |= r & ~kill
        may |= w | mw
        if not cond: kill |= w
        if re.search(r'\bif \(', p): cond = True
    return rd, kill, may, ok

def parse_file(path):
    """-> (functions, bodies); a function: name, ok, nodes [(use, kill, may, kind, target, succ, line)], cs set"""
    L = open(path, encoding='latin-1', newline='').read().split('\n')
    out = []; i = 0; N = len(L)
    while i < N:
        m = FUNC.match(L[i].rstrip('\r'))
        if not m: i += 1; continue
        name = m.group(1); a = i + 1; j = a
        while j < N and not L[j].startswith('}'): j += 1
        out.append(parse_func(name, L, a, j)); i = j + 1
    return path, out

def parse_func(name, L, a, b):
    nodes = []; lab = {}; ok = True; why = ''; cs = 0; head = True; slots = collections.Counter(); used = 0
    for i in range(a, b):
        raw = L[i].rstrip('\r')
        m = LABEL.match(raw)
        if m:
            lab[m.group(1)] = len(nodes); raw = m.group(2)
            head = False
        s = CMT.sub('', raw).strip()
        if not s or s == ';': continue
        m = CS.match(raw)
        if m:
            if not head or m.group(1) != m.group(2): ok = False; why = why or 'cs'
            else: cs |= G(int(m.group(1)))
            nodes.append((0, 0, 0, 'cs', int(m.group(1)), (), i)); continue
        head = False
        m = RST.match(raw)
        if m:
            nodes.append((0, 0, 0, 'rst' if m.group(1) == m.group(2) else 'bad', int(m.group(1)), (), i)); continue
        for k in re.findall(r'ctx->gpr\[1\] \+ (0x[0-9A-F]+)', s): slots[k] += 1
        m = SAVE.match(raw)
        if m and 14 <= int(m.group(2)) <= 31:
            nodes.append((G(1), 0, 0, 'save', (m.group(1), int(m.group(2))), (), i)); continue
        kind = ''; tgt = None; handed = False; succ = GOTO.findall(s)
        m = CALLFORM.match(s) or CALLFORM2.match(s)
        if m: kind = 'call'; tgt = m.group(1)
        elif s == 'lv2_syscall(ctx);': kind = 'call'; tgt = 'lv2_syscall'
        elif T32.match(s): kind = 't32'; tgt = T32.match(s).group(1)
        elif TRAMP.search(s): kind = 'tramp' if s.startswith('{') else 'ctramp'; tgt = TRAMP.search(s).group(1)
        elif re.search(r'\breturn;', s): kind = 'ret' if s == 'return;' else 'cret'
        elif succ: kind = 'goto' if re.match(r'^goto loc_\w+;$', s) else 'cgoto'
        if CTXUSE.search(OKCTX.sub('', s)) or (kind not in ('call', 't32') and CALL.search(s)) or (not kind and 'ps3_indirect_call' in s) \
           or (kind in ('ret', 'cret', 'tramp', 'ctramp', 'cgoto') and 'ps3_indirect_call' in s):
            ok = False; why = why or 'ctx passed: ' + s[:70]; kind = 'opaque' if kind in ('', 'call') else kind; handed = True
        if len(succ) > 1 or '#' == s[0]: ok = False; why = why or 'shape: ' + s[:70]
        if kind in ('call', 't32'): u = k = w = 0
        else:
            u, k, w, good = info(s)
            if not good: ok = False; why = why or 'stmt: ' + s[:90]; u = ALLV; k = 0; w = ALLV | NONV
        if handed: u |= guess(ALLV)   # whatever its shape
        if kind == 'cret' and not re.match(r'^if \(.*\) return;$', s): ok = False; why = why or 'ret: ' + s[:70]
        nodes.append((u, k, w, kind, tgt, tuple(succ), i))
    for n in nodes:
        for g in n[5]:
            if g not in lab: return (name, False, 'label', [(ALLV, 0, ALLV | NONV, 'opaque', None, (), a)], 0, (), a, b)
    nodes = [n[:5] + (tuple(lab[g] for g in n[5]),) + n[6:] for n in nodes]
    single = tuple(k for k, v in slots.items() if v == 1)
    return (name, ok, why, nodes, cs, single, a, b)

END = ('ret', 'tramp', 'goto')
def liveness(nodes, IN, dem, passdem):
    """live-before per node. dem: volatile registers wanted at a return. passdem(callee, live after) is told what callers want"""
    n = len(nodes); dem0 = dem; dem = back(dem); live = [0] * (n + 1); live[n] = dem
    changed = True; first = True
    loops = any(t <= i for i, x in enumerate(nodes) for t in x[5])
    while changed:
        changed = False
        for i in range(n - 1, -1, -1):
            u, k, w, kind, tgt, succ, _ = nodes[i]
            if kind == 'call':
                o = want(live[i + 1]); v = (o & NONV) | (live[i + 1] & REAL & ~VOL) | IN(tgt)
                passdem(tgt, o & VOL)
            elif kind == '': v = u | (live[i + 1] & nk(k))
            elif kind == 'goto': v = live[succ[0]]
            elif kind == 'cgoto': v = u | ((live[i + 1] | live[succ[0]]) & nk(k))
            elif kind == 'ret': v = dem
            elif kind == 'cret': v = u | ((dem | live[i + 1]) & nk(k))
            elif kind == 'tramp': v = IN(tgt); passdem(tgt, dem0)
            elif kind == 'ctramp': v = u | ((IN(tgt) | live[i + 1]) & nk(k)); passdem(tgt, dem0)
            elif kind == 't32': v = IN(tgt) | live[i + 1]; passdem(tgt, dem0)
            elif kind == 'opaque': v = guess(ALLV) | live[i + 1] | u
            elif kind == 'rst': v = live[i + 1] & ~G(tgt)
            elif kind == 'bad': v = ALLV | live[i + 1] | NONV
            elif kind == 'save': v = live[i + 1] | u | G(tgt[1])
            else: v = live[i + 1]
            if v != live[i]:
                live[i] = v; changed = True
        if not loops: break
    return live

def forward(nodes, dirty0=0):
    """may-dirty volatile registers, and saved registers that differ from their entry value, before each node"""
    n = len(nodes); D = [0] * (n + 1); D[0] = dirty0; seen = [False] * (n + 1); seen[0] = True; work = [0]
    while work:
        i = work.pop()
        while i < n:
            u, k, w, kind, tgt, succ, _ = nodes[i]; d = D[i]
            if kind == 'call': d &= ~VOL
            elif kind == 'rst': d &= ~G(tgt)
            elif kind == 'bad': d |= G(tgt)
            elif kind == 'opaque': d = d | w
            else: d |= w
            for t in succ:
                if not seen[t] or d & ~D[t]: D[t] |= d; seen[t] = True; work.append(t)
            if kind in END: break
            i += 1
            if i <= n:
                if seen[i] and not d & ~D[i]: break
                D[i] |= d; seen[i] = True
    return D, seen

def names(mask):
    for n in range(32):
        if mask >> n & 1: yield 'g%d' % n, 'ctx->gpr[%d]' % n
        if mask >> (32 + n) & 1: yield 'f%d' % n, 'ctx->fpr[%d]' % n
        if n < 20 and mask >> (80 + n) & 1: yield 'v%d' % n, '*(__m128i_u*)&ctx->vr[%d]' % n
    if mask & CTR: yield 'ctr_', 'ctx->ctr'
    if mask & CRALL: yield 'cr_', 'ctx->cr'

def put(mask): return ''.join('%s = %s; ' % (c, l) for l, c in names(mask))
def get(mask): return ''.join('%s = %s; ' % (l, c) for l, c in names(mask))
def junk(mask):
    s = ''
    for n in range(32):
        if mask >> n & 1: s += 'ctx->gpr[%d] = 0xDEAD0000BAD00%03Xull; ' % (n, n)
        if mask >> (32 + n) & 1: s += 'ctx->fpr[%d] = 1.2345e33; ' % n
        if n < 20 and mask >> (80 + n) & 1: s += 'memset(&ctx->vr[%d], 0x5D, 16); ' % n
    return s

def emit(L, fn, IN, DEM, SAFE, poison):
    """rewrites the body in place"""
    name, ok, why, nodes, cs, single, a, b = fn
    dem = DEM & VOL
    own = 0; wr = 0
    for u, k, w, kind, *_ in nodes: own |= u | w; wr |= w
    prom = VOL & (own | CRALL)
    crok = not (wr & CR24)
    prom &= ~(CRALL if not crok else 0)
    # callee-saved ones
    D, seen = forward(nodes)
    N = cs & SAFE
    for i, x in enumerate(nodes):
        if seen[i] and x[3] in ('ret', 'cret', 'tramp', 'ctramp'): N &= ~D[i]
        if x[3] == 't32' and D[i] & NONV: N = 0
    if seen[len(nodes)]: N &= ~D[len(nodes)]
    ret = dem & wr
    live = liveness(nodes, IN, ret, lambda t, m: None)
    usescr = crok and bool(own & CRALL)
    P = (prom & ~CRALL) | (CRALL if usescr else 0)
    r1 = any('ctx->gpr[1]' in L[x[6]] for x in nodes)
    decl = [n for n, _ in names(P & ~CRALL)] ; g = [x for x in decl if x[0] == 'g']; f = [x for x in decl if x[0] == 'f']; v = [x for x in decl if x[0] == 'v']
    out = '    '
    if r1: g.append('g1')
    if 'ctr_' in decl: g.append('ctr_')
    if g: out += 'uint64_t ' + ', '.join(g) + '; '
    if f: out += 'double ' + ', '.join(f) + '; '
    if v: out += '__m128i ' + ', '.join(v) + '; '
    if usescr: out += 'uint32_t cr_; '
    first = (both(live[0]) | want(live[0])) & P
    e = get(first & ~CRALL) + ('cr_ = ctx->cr; ' if usescr else '') + ('g1 = ctx->gpr[1]; ' if r1 else '')
    for n in range(14, 32):
        if N >> n & 1: out += 'uint64_t g%d; ' % n; e += 'g%d = ctx->gpr[%d]; ' % (n, n)
    out += e
    def sub(m):
        if m.group(1):
            n = int(m.group(2))
            if m.group(1) == 'gpr':
                if n == 1 or (P | N) >> n & 1: return 'g%d' % n
            elif m.group(1) == 'vr':
                if n < 20 and P >> (80 + n) & 1: return 'v%d' % n
            elif P >> (32 + n) & 1: return 'f%d' % n
            return m.group(0)
        if m.group(3) == 'ctr': return 'ctr_' if P & CTR else m.group(0)
        return 'cr_' if usescr else m.group(0)
    gone = 0
    def crfix(m): return (m & ~CRALL) | (CRALL if m & CRALL else 0)
    for i, (u, k, w, kind, tgt, succ, ln) in enumerate(nodes):
        t = L[ln]
        lm = re.match(r'^(\s*loc_[0-9A-Fa-f]+:)(.*)$', t, re.S); pre = ''
        if lm: pre, t = lm.group(1) + ' ', lm.group(2)
        d = D[i] & P if seen[i] else P & VOL
        if kind == 'cs':
            if N >> tgt & 1: L[ln] = pre + ';'; gone += 1
            continue
        if kind == 'rst':
            if N >> tgt & 1: L[ln] = pre + ';'; gone += 1
            continue
        if kind == 'save' and N >> tgt[1] & 1 and tgt[0] in single and seen[i] and not D[i] >> tgt[1] & 1:
            L[ln] = pre + ';'; gone += 1; continue
        if kind == 'call':
            o = want(live[i + 1]) & VOL
            fl = crfix(d & (both(IN(tgt)) | o)); rl = crfix(o & P)
            pz = junk(VOL & P & ~(both(IN(tgt)) | o)) if poison else ''
            t = '        ' + pz + put(fl) + t.strip() + ' ' + get(rl) + ('g1 = ctx->gpr[1];' if r1 else '')
        elif kind == 't32':
            t = '        ' + put(crfix(d & both(IN(tgt)))) + t.strip()
        elif kind == 'ret':
            t = '        ' + (junk(VOL & P & ~dem) if poison else '') + put(crfix(d & ret)) + t.strip()
        elif kind == 'cret':
            t2 = OCC.sub(sub, t); x = put(crfix((d | w) & ret & P))
            t = re.sub(r'\) return;', lambda m: ') { ' + x + 'return; }', t2, count=1) if x else t2
        elif kind in ('tramp', 'ctramp'):
            t2 = OCC.sub(sub, t); x = put(crfix((d | w) & (both(IN(tgt)) | ret) & P))
            t = t2.replace('{ g_trampoline_fn', '{ ' + x + 'g_trampoline_fn', 1)
        else:
            t2 = OCC.sub(sub, t)
            if w & G(1) and r1: t2 = t2.rstrip() + ' ctx->gpr[1] = g1;'
            t = t2
        L[ln] = pre + t.lstrip() if pre else t
    # falling off the end is a return as well
    L[b] = ('    ' + put(crfix(D[len(nodes)] & ret & P)) if seen[len(nodes)] else '') + L[b]
    L[a] = out + '\n' + L[a]
    return bin(N).count('1'), gone

_G = {}
def w_init(IN, DEM, SAFE, poison, outdir): _G.update(IN=IN, DEM=DEM, SAFE=SAFE, poison=poison, out=outdir)
def w_emit(path):
    IN = _G['IN']; L = open(path, encoding='latin-1', newline='').read().replace('\r\n', '\n').split('\n')
    _, fs = parse_file(path)
    def inof(t): return IN.get(t, guess(ARGS_IND) if t in ('ps3_indirect_call', 'lv2_syscall') else guess(ALLV))
    done = kept = regs = gone = 0
    for fn in fs:
        if not fn[1]: kept += 1; continue
        r, g = emit(L, fn, inof, _G['DEM'].get(fn[0], DEM_BASE), _G['SAFE'].get(fn[0], 0), _G['poison']); done += 1; regs += r; gone += g
    t = '\n'.join(L); o = os.path.join(_G['out'], os.path.basename(path))
    if not os.path.exists(o) or open(o, encoding='latin-1', newline='').read() != t:
        open(o, 'w', encoding='latin-1', newline='').write(t)
    return done, kept, regs, gone

def main():
    P = sys.argv[1].rstrip('\\/'); src = P + r'\nhl\port\recompiled'; poison = '--poison' in sys.argv
    out = sys.argv[sys.argv.index('--out') + 1] if '--out' in sys.argv else P + r'\nhl\port\recompiled_opt'
    files = sorted(glob.glob(src + r'\ppu_recomp*.cpp')); t32 = P + r'\nhl\port\nhl_t32_funcs.cpp'
    if os.path.exists(t32): files.append(t32)
    t0 = time.time(); FS = {}; dup = set()
    with mp.Pool() as pool:
        for path, fs in pool.imap_unordered(parse_file, files):
            for f in fs:
                if f[0] in FS: dup.add(f[0])
                FS[f[0]] = f
    if dup: print('defined twice (weak copies?):', len(dup), sorted(dup)[:5])
    bad = collections.Counter(re.sub(r'[0-9A-F]{4,}|\d+', '#', f[2]) for f in FS.values() if not f[1])
    print('functions %d, left alone %d (%.0f s)' % (len(FS), sum(not f[1] for f in FS.values()), time.time() - t0))
    if '--stats' in sys.argv: [print('   ', v, k) for k, v in bad.most_common(40)]
    # IN, DEM, and which saved registers a function looks at or leaves changed
    IN = {f: 0 for f in FS}; DEM = {f: DEM_BASE for f in FS}; DEMX = collections.Counter(); wrs = {}
    callers = collections.defaultdict(set); indx = collections.Counter(); sysx = collections.Counter()
    for f, fn in FS.items():
        w = 0
        for x in fn[3]:
            w |= x[2]
            if x[3] in ('call', 'tramp', 'ctramp', 't32'): callers[x[4]].add(f)
        wrs[f] = w
    # the calls that go nowhere known read everything
    def inof(t):
        v = IN.get(t)
        return v if v is not None else (guess(ARGS_IND) if t in ('ps3_indirect_call', 'lv2_syscall') else guess(ALLV))
    order = list(FS); work = collections.deque(order); inq = set(order); it = 0
    # a clean function keeps its saves out of IN: decide that first (forward pass once)
    CLEAN = {}; MOD = {}
    for f, fn in FS.items():
        nodes = fn[3]; D, seen = forward(nodes); m = 0
        for i, x in enumerate(nodes):
            if x[3] in ('ret', 'cret', 'tramp', 'ctramp') and seen[i]: m |= D[i] & NONV
            if x[3] == 't32': m |= D[i] & NONV
            if x[3] == 'opaque': pass
        if seen[len(nodes)]: m |= D[len(nodes)] & NONV
        MOD[f] = m; CLEAN[f] = fn[4] & ~m
    while work:
        f = work.popleft(); inq.discard(f); it += 1; fn = FS[f]; nd = []
        def pd(t, m, f=f):
            if t in DEM:
                if m & ~DEM[t]: DEM[t] |= m; nd.append(t)
            elif t == 'ps3_indirect_call' and m & ~DEM_BASE & ~CRALL: indx[f] = m & ~DEM_BASE
        # a clean save is not a read
        nodes = fn[3]; cl = CLEAN[f]
        if cl:
            D, _ = (FWD[f] if f in FWD else FWD.setdefault(f, forward(nodes)))
            nodes = [(x[0], 0, 0, 'cs', 0, (), x[6]) if x[3] == 'save' and cl >> x[4][1] & 1 and not D[i] >> x[4][1] & 1 else x for i, x in enumerate(nodes)]
            FN2[f] = nodes
        live = liveness(nodes, inof, DEM[f] & wrs[f] & VOL, pd)
        v = live[0] & ((1 << RT) - 1)
        if v & ~IN[f]:
            IN[f] |= v
            for c in callers[f]:
                if c not in inq: inq.add(c); work.append(c)
        for t in nd:
            if t not in inq: inq.add(t); work.append(t)
        if it % 200000 == 0: print('   fixpoint', it, len(work), '%.0f s' % (time.time() - t0), flush=True)
    # changes to saved registers travel up through tail calls and plain calls
    work = collections.deque(f for f in FS if MOD[f])
    while work:
        f = work.popleft()
        for c in callers[f]:
            m = MOD[f] & ~CLEAN[c]
            if m & ~MOD[c]: MOD[c] |= m; work.append(c)
    SAFE = {}
    for f, fn in FS.items():
        s = CLEAN[f]
        if s:
            for x in fn[3]:
                if x[3] in ('call', 'tramp', 'ctramp', 't32') and x[4] in FS: s &= ~(IN[x[4]] | MOD[x[4]])
        SAFE[f] = s
    print('fixpoint: %d steps, %.0f s' % (it, time.time() - t0))
    nin = [bin(both(v) & VOL).count('1') for v in IN.values()]; print('registers a call may read: %.1f on average of %d' % (sum(nin) / len(nin), bin(VOL).count('1')))
    print('saved registers kept in locals: %d of %d' % (sum(bin(v).count('1') for v in SAFE.values()), sum(bin(f[4]).count('1') for f in FS.values())))
    print('functions reading more than the results after an indirect call:', len(indx))
    if '--stats' in sys.argv:
        for f, m in list(indx.items())[:12]: print('   ', f, [n for n, _ in names(m)])
        x = collections.Counter(n for v in DEM.values() for n, _ in names(v & ~DEM_BASE)); print('    wanted after direct calls, beyond the results:', x.most_common(30))
        x = collections.Counter(n for v in IN.values() for n, _ in names(v & NONV)); print('    callee-saved registers read from the caller:', x.most_common(20))
    os.makedirs(out, exist_ok=True)
    tot = [0] * 4
    with mp.Pool(initializer=w_init, initargs=(IN, DEM, SAFE, poison, out)) as pool:
        for r in pool.imap_unordered(w_emit, files): tot = [x + y for x, y in zip(tot, r)]
    import shutil
    keep = {os.path.basename(f) for f in files}
    for f in glob.glob(out + r'\*.cpp'):
        if os.path.basename(f) not in keep: os.remove(f)
    print('rewritten %d, left alone %d, saved registers in locals %d, lines gone %d (%.0f s)' % (*tot, time.time() - t0))
FWD = {}; FN2 = {}
if __name__ == '__main__': main()
