"""Writes tools/nhl_hooks_data.py: the league / team hooks (#332-#335) of the lifted code, as data.

    python -I tools/nhl_hooks_gen.py

Maintainer tool. It compares, function by function,
  - nhl/port/recompiled (the working tree, hooks in) with nhl/t32/baseline/recompiled (a fresh lift of the same
    EBOOT, through nhl_ppu_flags.py) plus the switch line nhl_t32_extract.py puts in each 32-team function, and
  - nhl/port/nhl_t32_funcs.cpp (the 32-team copies, hooks in) with the copies nhl_t32_extract.py writes,
and keeps the functions whose changed lines carry one of the TAGS below. Each one becomes an entry: the md5 of
the function as the lift + extract leave it, the edits (line index, old lines, new lines) and the md5 after
them; nhl_hooks.py applies an entry only to a function whose text has the first md5, so a lifter change shows
up as an error instead of a hook in the wrong place. Declarations the edits need (extern lines, nhl_tid.h)
are put before the function. Run it after changing a hook by hand in the working tree; it checks that the
data rebuilds every hooked function exactly.
"""
import glob
import hashlib
import os
import pprint
import re
import sys
import difflib

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.normpath(os.path.join(HERE, '..'))
sys.path.insert(0, HERE)
import nhl_t32_extract as X   # noqa: E402

TAGS = ('[NHL-332]', '[NHL-333]', '[NHL-334]', '[NHL-335]', '[#334]', '[NHL-338]', '[NHL-339]', '[NHL-372]', '[NHL-375]', '[NHL-376]', '[NHL-401]')
HEAD = re.compile(r'^void (func_[0-9A-F]{8})(_t32)?\(ppu_context\* ctx\) \{(\s+/\*.*\*/)?$')
# [#338] A wrapped function: the working tree has the lifted body renamed to static func_X_game, after a
# hand-written func_X (the wrapper) that calls it. The entry's 'wrap' holds the wrapper's lines.
GAME = re.compile(r'^static void (func_[0-9A-F]{8})_game\(ppu_context\* ctx\) \{$')
TID_NAMES = {'nhl_more_teams', 'nhl_tid_a', 'nhl_tid_8', 'nhl_tid_hi', 'nhl_tid_hi2'}
OUT = os.path.join(HERE, 'nhl_hooks_data.py')


def md5(lines):
    return hashlib.md5('\n'.join(lines).encode('latin-1')).hexdigest()


def parse(path, order=None, wraps=None):
    """{name: lines} of the functions in one file (\\r stripped) and the lines outside them. With an
    `order` dict: order[name] = index of the function, and the outside lines come as (line, functions
    before it). With a `wraps` dict: a wrapped function's body comes as func_X (its head renamed back)
    and wraps[name] = the wrapper's lines."""
    funcs, outside, cur = {}, [], None
    for ln in open(path, encoding='latin-1', newline='').read().split('\n'):
        ln = ln.rstrip('\r')
        g = GAME.match(ln) if wraps is not None else None
        if g and g.group(1) in funcs:
            cur = g.group(1)
            wraps[cur] = funcs[cur]
            funcs[cur] = [f'void {cur}(ppu_context* ctx) {{']
            continue
        m = HEAD.match(ln)
        if m:
            cur = m.group(1)
            funcs[cur] = [ln]
            if order is not None:
                order[cur] = len(order)
            continue
        if cur is None:
            outside.append(ln if order is None else (ln, len(order)))
            continue
        funcs[cur].append(ln)
        if ln == '}':
            cur = None
    return funcs, outside


def tagged(s):
    return any(t in s for t in TAGS)


def names(decl):
    if '#include' in decl and 'nhl_tid.h' in decl:
        return TID_NAMES
    return set(re.findall(r'\b(nhl_\w+)\b', decl))


def ops_of(pre, cur):
    return [[i1, pre[i1:i2], cur[j1:j2]] for tag, i1, i2, j1, j2 in
            difflib.SequenceMatcher(None, pre, cur, autojunk=False).get_opcodes() if tag != 'equal']


def replay(pre, ops):
    out = list(pre)
    for i, old, new in sorted(ops, key=lambda o: -o[0]):
        assert out[i:i + len(old)] == old
        out[i:i + len(old)] = new
    return out


def entry(name, t32, pre, cur, decl_pool, wrap=None):
    ops = ops_of(pre, cur)
    added = '\n'.join([l for o in ops for l in o[2]] + (wrap or []))
    used = set(re.findall(r'\b(nhl_\w+)\b', added))
    decls = [d for d in decl_pool if names(d) & used]
    assert replay(pre, ops) == cur, name
    e = {'func': name, 't32': t32, 'base_md5': md5(pre), 'md5': md5(cur), 'decls': decls, 'ops': ops}
    if wrap:
        e['wrap'] = wrap
    return e


def main():
    base, _, _ = X.tree(os.path.join(X.T32, 'baseline', 'recompiled'))
    pat, _, _ = X.tree(os.path.join(X.T32, 'patched', 'recompiled'))
    t32 = sorted(k for k in pat if base.get(k) != pat[k])
    t32set = set(t32)
    entries, untagged = [], []
    # the stock functions
    for p in sorted(glob.glob(os.path.join(X.RECOMP, 'ppu_recomp_[0-9]*.cpp'))):
        order, wraps = {}, {}
        funcs, outside = parse(p, order, wraps)
        for k, cur in funcs.items():
            # the declarations the working tree has above this function (what it compiles with)
            pool = [l for l, at in outside if at <= order[k] and tagged(l) and '[NHL-T32]' not in l]
            pre = list(base[k])
            if k in t32set:
                pre.insert(1, f'    if (nhl_t32_on) {{ {k}_t32(ctx); return; }}   /* [NHL-T32] 32 teams (Puck Peak) */')
            wrap = wraps.get(k)
            if cur == pre and not wrap:
                continue
            new = [l for o in ops_of(pre, cur) for l in o[2]] + (wrap or [])
            if not any(tagged(l) for l in new):
                continue   # an old diagnostic probe (or a hook nhl_hooks.py's HOOKS list already covers)
            untagged += [(k, l) for l in new if not tagged(l) and l not in (wrap or [])]
            entries.append(entry(k, False, pre, cur, pool, wrap))
    # the 32-team copies
    order = {}
    funcs, outside = parse(os.path.join(X.PORT, 'nhl_t32_funcs.cpp'), order)
    for k in t32:
        pool = [l for l, at in outside if at <= order[k] and tagged(l)]
        pre = X.year_rewrite(k, pat[k])
        pre[0] = pre[0].replace(f'void {k}(', f'void {k}_t32(')
        cur = funcs.get(k)
        if cur is None:
            sys.exit(f'{k}_t32 missing from nhl_t32_funcs.cpp')
        if cur == pre:
            continue
        new = [l for o in ops_of(pre, cur) for l in o[2]]
        untagged += [(k + '_t32', l) for l in new if not tagged(l)]
        entries.append(entry(k, True, pre, cur, pool))
    head = ('"""Generated by tools/nhl_hooks_gen.py -- do not edit by hand (edit the working tree, run the generator).\n\n'
            'The league / team hooks of the lifted code (LOCAL_PATCHES #332-#335), applied by nhl_hooks.py: per function the md5\n'
            'of its text as the lift (+ nhl_ppu_flags.py, + nhl_t32_extract.py) leaves it, the edits as (line index, old lines,\n'
            'new lines) and the md5 after them. t32 = the function\'s 32-team copy in nhl/port/nhl_t32_funcs.cpp.\n'
            'wrap (#338, #339) = a hand-written func_X put before the lifted one, which is renamed static func_X_game.\n"""\n')
    with open(OUT, 'w', encoding='latin-1', newline='\n') as f:
        f.write(head + 'HOOKS = ' + pprint.pformat(entries, width=160, sort_dicts=False) + '\n')
    print(f'{len(entries)} entries ({sum(e["t32"] for e in entries)} in 32-team copies), '
          f'{sum(len(e["ops"]) for e in entries)} edits -> {os.path.relpath(OUT, WORK)}')
    for k, l in untagged:
        print(f'  untagged line in {k}: {l.strip()[:120]}')


if __name__ == '__main__':
    main()
