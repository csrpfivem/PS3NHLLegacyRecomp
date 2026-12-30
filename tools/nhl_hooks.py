"""Re-applies the port's hand hooks to freshly lifted code in nhl/port/recompiled.

A relift (ppu_lifter.py) regenerates every ppu_recomp_*.cpp and drops anything added by hand.
This script puts the hooks the port depends on back, anchored on function/label names (which
come from guest addresses, so they survive a relift with a different chunking). Idempotent:
a hook whose marker is already present is skipped.

    python nhl_hooks.py            apply missing hooks
    python nhl_hooks.py --check    report only; exit 1 if any hook is missing

Hooks:
  VP6BRIDGE   func_00D79E90 exit -> nhl_vp6_publish (nhl_vp6_bridge.cpp): host-decoded movie
              frame over the guest's planes. Without it the movies show block corruption.
  (APTEXTFILL, the #35 type-2 fill tag, was REMOVED 11-01 by #303: it overwrote the fill's
   colour-transform add term, which carries the team-colour bars and the dark text-panel box.)
  HEAPSLACK   func_00C9DEC8 entry -> nhl_heap_slack (nhl_hle.cpp): pads large allocations so
              the game's own 24-28 byte overrun on uncompressed mod logos (LOCAL_PATCHES #237)
              does not corrupt the next heap chunk. Without it modded logos hang the game.
  REFPACK     func_016040E0 entry -> nhl_refpack_inplace (nhl_hle.cpp): in-place RefPack
              streams decoded on the host from a copy of the source, output capped
              (LOCAL_PATCHES #238). Mod streams that are not in-place safe overran the buffer.
  STEPS       func_014C80F4 entry: counts sim steps for [HZ] (LOCAL_PATCHES #269).
  EDGE        lifted SPU program 01DBF980: Edge job recon (LOCAL_PATCHES #268).
  NOCROWD     func_0156905C / func_0145AD30 entry: NHL_NO_CROWD switch (LOCAL_PATCHES #294).
  SAVEBACK    func_00FBBF18 entry: back out of the save list without the failed-load dialog
              (LOCAL_PATCHES #296).
  SKIPINTRO   func_00FB4804 (FlowBoot::Start): NHL_SKIP_INTRO switch, beq at 0x00FB4834 always
              taken (LOCAL_PATCHES #297; the data byte is written in boot_main.cpp).
  SCOREBUG    func_002AF2E0 entry, func_001716C0 after the two score texts -> nhl_scorebug.cpp: scorebug mods
              (USRDIR/scorebug.ini) get their own hide area, and shots + scorers in the score text.
  TWOLINE     func_00197698 entry -> nhl_two_line.cpp: Two-Line Pass (EA's setting 13) in the Rules lists; its text
              comes from a line in the func_000D9EEC wrapper (nhl_hooks_data.py).
  OLDFIGHTS   func_010CC134 / func_010CC088 / func_01117B90 / func_0111E280 / func_0111E3B4 entry and
              func_0017DF20 after r4 = 146 -> nhl_oldfights.cpp: NHL 10-13 style first-person fights
              ([game] old_fights). Each is a no-op while no old fight runs.

  LEAGUES     the more-leagues / more-teams / team-pack / pack-Season hooks (LOCAL_PATCHES #332-#335) and the
              jersey-name / team-text wrappers (#338, #339): 55 functions, data in nhl_hooks_data.py (written by
              nhl_hooks_gen.py). A 'wrap' entry renames the lifted function static func_X_game and puts the
              hand-written func_X before it. Each edit is applied only to
              a function whose text has the md5 the lift leaves, so these hooks need nhl_t32_extract.py to have
              run first (the 32-team switch lines are part of that text; 4 entries patch the 32-team copies in
              nhl/port/nhl_t32_funcs.cpp). Also copies nhl/port/handwritten/nhl_tid.h into recompiled/.

After a relift, also run nhl_ppu_flags.py over recompiled/ppu_recomp_*.cpp (#272) and put back
ppu_recomp.h's hand-written memory paths (#147, #261, #271); then the 32-team lift + nhl_t32_extract.py
(BUILDING.md), then this script.
"""
import hashlib
import re
import shutil
import glob
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
RECOMP = os.environ.get("NHL_RECOMP_DIR") or os.path.join(HERE, "..", "nhl", "port", "recompiled")

# Each hook: a marker that proves it is applied, the function it lives in, and a list of
# (anchor line, text inserted after it | text inserted before it) edits within that function.
HOOKS = [
    {
        "name": "VP6BRIDGE",
        "marker": "[NHL-VP6BRIDGE]",
        "func": "void func_00D79E90(ppu_context* ctx) {",
        "before_func": 'extern "C" void nhl_vp6_publish(uint32_t, uint32_t, uint32_t);   /* [NHL-VP6BRIDGE] */',
        "edits": [
            ("void func_00D79E90(ppu_context* ctx) {",
             "        const uint32_t _nhl_desc = (uint32_t)ctx->gpr[9], _nhl_w = (uint32_t)ctx->gpr[6], _nhl_h = (uint32_t)ctx->gpr[7];   /* [NHL-VP6BRIDGE] hand-added */"),
            ("loc_00D7A060:",
             "        nhl_vp6_publish(_nhl_desc, _nhl_w, _nhl_h);   /* [NHL-VP6BRIDGE] hand-added: host-decoded frame over the guest's */"),
        ],
    },
    {
        "name": "HEAPSLACK",
        "marker": "[NHL-HEAPSLACK]",
        "func": "void func_00C9DEC8(ppu_context* ctx) {",
        "before_func": 'extern "C" void nhl_heap_slack(ppu_context* ctx);   /* [NHL-HEAPSLACK] */',
        "edits": [
            ("void func_00C9DEC8(ppu_context* ctx) {",
             "        nhl_heap_slack(ctx);   /* [NHL-HEAPSLACK] hand-added: pad large requests (r4 = size), LOCAL_PATCHES #237 */"),
        ],
    },
    {
        "name": "REFPACK",
        "marker": "[NHL-REFPACK]",
        "func": "void func_016040E0(ppu_context* ctx) {",
        "before_func": 'extern "C" int nhl_refpack_inplace(ppu_context* ctx);   /* [NHL-REFPACK] */',
        "edits": [
            ("void func_016040E0(ppu_context* ctx) {",
             "        if (nhl_refpack_inplace(ctx)) return;   /* [NHL-REFPACK] hand-added: host decode of in-place RefPack streams, LOCAL_PATCHES #238 */"),
        ],
    },
    {
        "name": "STEPS",
        "marker": "[NHL-STEPS]",
        "func": "void func_014C80F4(ppu_context* ctx) {",
        "before_func": 'extern "C" volatile long long g_game_steps;   /* [NHL-STEPS] */',
        "edits": [
            ("void func_014C80F4(ppu_context* ctx) {",
             "        __atomic_fetch_add(&g_game_steps, 1, __ATOMIC_RELAXED);   /* [NHL-STEPS] hand-added: end of one sim step in func_000148F0's loop, LOCAL_PATCHES #269 */"),
        ],
    },
    {
        "name": "NOCROWD-CULL",
        "marker": "[NHL-NOCROWD]",
        "func": "void func_0156905C(ppu_context* ctx) {",
        "before_func": 'extern "C" int nhl_no_crowd(int);   /* [NHL-NOCROWD] */',
        "edits": [
            ("void func_0156905C(ppu_context* ctx) {",
             "        if (nhl_no_crowd(1)) return;   /* [NHL-NOCROWD] hand-added: no cull job, zero visible fans, the draw loops find empty pools, LOCAL_PATCHES #294 */"),
        ],
    },
    {
        "name": "NOCROWD-ANIM",
        "marker": "[NHL-NOCROWD]",
        "func": "void func_0145AD30(ppu_context* ctx) {",
        "before_func": 'extern "C" int nhl_no_crowd(int);   /* [NHL-NOCROWD] */',
        "edits": [
            ("void func_0145AD30(ppu_context* ctx) {",
             "        if (nhl_no_crowd(2) && !vm_read32(0x02439A54u)) return;   /* [NHL-NOCROWD] #406c: not during a cross-fade. hand-added: UpdateCrowdJob body, crowd rigs stop animating, LOCAL_PATCHES #294 */"),
        ],
    },
    {
        "name": "SAVEBACK",
        "marker": "[NHL-SAVEBACK]",
        "func": "void func_00FBBF18(ppu_context* ctx) {",
        "before_func": 'extern "C" int cellSaveData_take_list_back(void);   /* [NHL-SAVEBACK] */',
        "edits": [
            ("void func_00FBBF18(ppu_context* ctx) {",
             "        if (cellSaveData_take_list_back() && (int32_t)vm_read32(ctx->gpr[3] + 0x28) == 1) { vm_write32(vm_read32(vm_read32(ctx->gpr[3] + 0x18) + 0x4C) + 0x10, 1); vm_write32(ctx->gpr[3] + 0x20, 1); return; }   /* [NHL-SAVEBACK] hand-added: backed out of the save list: answer Cancel (button 1) to the failed-load dialog without opening it, func_00FAF848 polls it next update, LOCAL_PATCHES #296 */"),
        ],
    },
    {
        "name": "SKIPINTRO",
        "marker": "[NHL-SKIPINTRO]",
        "func": "void func_00FB4804(ppu_context* ctx) {",
        "before_func": 'extern "C" int nhl_skip_intro(void);   /* [NHL-SKIPINTRO] */',
        "edits": [
            ("ctx->gpr[3] = vm_read8(ctx->gpr[3] + 0x63);",
             "        if (nhl_skip_intro()) goto loc_00FB4858;   /* [NHL-SKIPINTRO] hand-added: FlowBoot::Start's beq at 0x00FB4834 always taken (step 2, no autosave notice), Puck Peak's intro skip, LOCAL_PATCHES #297 */"),
        ],
    },
    {
        "name": "SCOREBUG-AREA",
        "marker": "[NHL-SCOREBUG]",
        "func": "void func_002AF2E0(ppu_context* ctx) {",
        "before_func": 'extern "C" int nhl_scorebug_area(ppu_context* ctx);   /* [NHL-SCOREBUG] */',
        "edits": [
            ("void func_002AF2E0(ppu_context* ctx) {",
             "        if (nhl_scorebug_area(ctx)) return;   /* [NHL-SCOREBUG] hand-added: a scorebug mod's own hide area */"),
        ],
    },
    {
        "name": "SCOREBUG-TEXT",
        "marker": "[NHL-SCOREBUG]",
        "func": "void func_001716C0(ppu_context* ctx) {",
        "before_func": 'extern "C" void nhl_scorebug_text(uint32_t, uint32_t);   /* [NHL-SCOREBUG] */',
        "edits": [
            ("ctx->lr = 0x00171B68; func_016D15B0(ctx); DRAIN_TRAMPOLINE(ctx);",
             "        nhl_scorebug_text((uint32_t)ctx->gpr[27], 0);   /* [NHL-SCOREBUG] hand-added: shots and scorers after the home score */"),
            ("ctx->lr = 0x00171B88; func_016D15B0(ctx); DRAIN_TRAMPOLINE(ctx);",
             "        nhl_scorebug_text((uint32_t)ctx->gpr[26], 1);   /* [NHL-SCOREBUG] hand-added: ... the away score */"),
        ],
    },
    {
        "name": "TWOLINE-MENU",
        "marker": "[NHL-TWOLINE]",
        "func": "void func_00197698(ppu_context* ctx) {",
        "before_func": 'extern "C" void nhl_two_line_menu(uint32_t mode, uint32_t category);   /* [NHL-TWOLINE] */',
        "edits": [
            ("void func_00197698(ppu_context* ctx) {",
             "        nhl_two_line_menu((uint32_t)ctx->gpr[4], (uint32_t)ctx->gpr[5]);   /* [NHL-TWOLINE] hand-added: Two-Line Pass in the Rules lists */"),
        ],
    },
    {
        "name": "OLDFIGHTS-SIGGET",
        "marker": "[NHL-OLDFIGHTS]",
        "func": "void func_010CC134(ppu_context* ctx) {",
        "before_func": 'extern "C" volatile int nhl_of_code; extern "C" uint64_t nhl_oldfights_sig(uint32_t lr, uint64_t r4);   /* [NHL-OLDFIGHTS] */',
        "edits": [
            ("void func_010CC134(ppu_context* ctx) {",
             "        if (nhl_of_code) ctx->gpr[4] = nhl_oldfights_sig((uint32_t)ctx->lr, ctx->gpr[4]);   /* [NHL-OLDFIGHTS] hand-added: old fight signals */"),
        ],
    },
    {
        "name": "OLDFIGHTS-SIGSET",
        "marker": "[NHL-OLDFIGHTS]",
        "func": "void func_010CC088(ppu_context* ctx) {",
        "before_func": 'extern "C" volatile int nhl_of_code, nhl_of_hold; extern "C" uint64_t nhl_oldfights_sig(uint32_t lr, uint64_t r4); '
                       'extern "C" int nhl_oldfights_drop(uint32_t lr, uint64_t* r3); extern "C" void nhl_oldfights_dropped(void);   /* [NHL-OLDFIGHTS] */',
        "edits": [
            ("void func_010CC088(ppu_context* ctx) {",
             "        if (nhl_of_hold && nhl_oldfights_drop((uint32_t)ctx->lr, &ctx->gpr[3])) { func_01117B90(ctx); DRAIN_TRAMPOLINE(ctx); nhl_oldfights_dropped(); return; }   /* [NHL-OLDFIGHTS] a held glove drop */\n"
             "        if (nhl_of_code) ctx->gpr[4] = nhl_oldfights_sig((uint32_t)ctx->lr, ctx->gpr[4]);   /* [NHL-OLDFIGHTS] hand-added: old fight signals */"),
        ],
    },
    {
        "name": "OLDFIGHTS-DROP",
        "marker": "[NHL-OLDFIGHTS]",
        "func": "void func_01117B90(ppu_context* ctx) {",
        "before_func": 'extern "C" int nhl_oldfights_hold(void);   /* [NHL-OLDFIGHTS] */',
        "edits": [
            ("void func_01117B90(ppu_context* ctx) {",
             "        if (nhl_oldfights_hold()) return;   /* [NHL-OLDFIGHTS] hand-added: gloves / stick wait for the glove-drop scene */"),
        ],
    },
    {
        "name": "OLDFIGHTS-BARVALUE",
        "marker": "[NHL-OLDFIGHTS]",
        "func": "void func_0111E280(ppu_context* ctx) {",
        "before_func": 'extern "C" volatile int nhl_of_bars; extern "C" double nhl_oldfights_bar_value(uint32_t, uint32_t);   /* [NHL-OLDFIGHTS] */',
        "edits": [
            ("void func_0111E280(ppu_context* ctx) {",
             "        if (nhl_of_bars) { ctx->fpr[1] = nhl_oldfights_bar_value((uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4]); return; }   /* [NHL-OLDFIGHTS] hand-added: health */"),
        ],
    },
    {
        "name": "OLDFIGHTS-BARNAME",
        "marker": "[NHL-OLDFIGHTS]",
        "func": "void func_0111E3B4(ppu_context* ctx) {",
        "before_func": 'extern "C" volatile int nhl_of_bars; extern "C" int64_t nhl_oldfights_bar_name(uint32_t, uint32_t);   /* [NHL-OLDFIGHTS] */',
        "edits": [
            ("void func_0111E3B4(ppu_context* ctx) {",
             "        if (nhl_of_bars) { ctx->gpr[3] = (uint64_t)nhl_oldfights_bar_name((uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4]); return; }   /* [NHL-OLDFIGHTS] hand-added: fighter names */"),
        ],
    },
    {
        "name": "OLDFIGHTS-BARS",
        "marker": "[NHL-OLDFIGHTS]",
        "func": "void func_0017DF20(ppu_context* ctx) {",
        "before_func": 'extern "C" volatile int nhl_of_bars;   /* [NHL-OLDFIGHTS] */',
        "edits": [
            ("ctx->gpr[4] = (int64_t)(int32_t)(0x92);",
             "        if (nhl_of_bars) ctx->gpr[4] = 151;   /* [NHL-OLDFIGHTS] hand-added: health bars instead of the button hints */"),
        ],
    },
]


def find_file(func_line):
    for path in sorted(glob.glob(os.path.join(RECOMP, "ppu_recomp_*.cpp"))):
        with open(path, "r", encoding="utf-8", errors="surrogateescape", newline="") as f:
            text = f.read()
        if func_line in text:
            return path, text
    return None, None


def apply_hook(hook, check_only):
    path, text = find_file(hook["func"])
    if path is None:
        print(f"  {hook['name']}: FUNCTION NOT FOUND ({hook['func']})")
        return False
    name = os.path.basename(path)
    lines = text.split("\n")
    start = next(i for i, l in enumerate(lines) if l.startswith(hook["func"]))
    end = next((i for i in range(start + 1, len(lines)) if lines[i].rstrip("\r") == "}"), len(lines))
    if any(hook["marker"] in l for l in lines[max(0, start - 1):end]):
        print(f"  {hook['name']}: present in {name}")
        return True
    if check_only:
        print(f"  {hook['name']}: MISSING (would go in {name})")
        return False
    # Edits are applied bottom-up so earlier indices stay valid.
    targets = []
    for anchor, insert in hook["edits"]:
        idx = next((i for i in range(start, end) if lines[i].strip() == anchor.strip()), None)
        if idx is None:
            print(f"  {hook['name']}: anchor '{anchor}' not found in {name}; nothing changed")
            return False
        targets.append((idx, insert))
    eol = "\r" if lines[start].endswith("\r") else ""
    for idx, insert in sorted(targets, reverse=True):
        lines.insert(idx + 1, insert + eol)
    if hook["before_func"]:
        lines.insert(start, hook["before_func"] + eol)
    with open(path, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
        f.write("\n".join(lines))
    print(f"  {hook['name']}: applied to {name}")
    return True


# Edge Geometry job recon (nhl_edge.c, LOCAL_PATCHES #268). Stage numbers = ST_* there; the
# first line of a lifted SPU function holds its register cache, so hooks go after `_ls`.
EDGE_FILE = os.path.join(HERE, "..", "nhl", "port", "spu", "nhl_prog_01DBF980", "spu_recomp.c")
EDGE_FUNC = "void nhl_prog_01DBF980_spu_func_%08X(spu_context* ctx) {"
EDGE_MARKER = "/* [NHL-EDGE] */"
# NHL_EDGE_SKIP=1: skip the work and report "nothing visible", so 0x1D0 takes Edge's own
# empty-hole path at 0x8E8. Those draws vanish; measures what the job costs the sim.
EDGE_SKIP = " if (nhl_edge_skip()) SPU_RET(ctx);"
# NHL_EDGE_DUMP=<dir> (Edge GPU step 0): regs + LS snapshot at each stage entry while a segment is dumped
def _snap(st): return "nhl_edge_snap((const void*)ctx, ctx->ls, %d); " % st
# NHL_EDGE_NATIVE=1 (#292, nhl_edge_native.c): native decompress + skin + compress
def _native(st): return " if (nhl_edge_native((void*)ctx, ctx->ls, %d)) SPU_RET(ctx);" % st
EDGE_HOOKS = {0x968: "nhl_edge_mark(1);", 0x22F0: _snap(2) + "nhl_edge_mark(2);",
              0xA048: _snap(3) + "nhl_edge_mark(3);" + EDGE_SKIP + _native(3),
              0xA0F8: _snap(4) + "nhl_edge_mark(4);" + EDGE_SKIP + _native(4), 0x7010: _snap(5) + "nhl_edge_mark(5);" + EDGE_SKIP + _native(5),
              0x5C08: _snap(6) + "nhl_edge_mark(6); if (nhl_edge_skip()) { ctx->gpr[3]._u32[0] = 0; SPU_RET(ctx); }" + _native(6),
              0x2DB0: _snap(7) + "nhl_edge_mark(7);", 0x2A00: _snap(8) + "nhl_edge_mark(8);",
              0x4C70: _snap(9) + "nhl_edge_mark(9);" + _native(9), 0x2BC0: _snap(10) + "nhl_edge_mark(10);",
              0x30B0: _snap(11) + "nhl_edge_mark(11);", 0x3398: _snap(12) + "nhl_edge_mark(12);",
              0x1D0: "nhl_edge_seg(ctx->ls, ctx->gpr[3]._u32[0]); " + _snap(0),
              0xB0F8: "nhl_edge_put(ctx->ls, ctx->gpr[3]._u32[0], ctx->gpr[4]._u32[1], ctx->gpr[5]._u32[0], ctx->gpr[0]._u32[0]);"}
EDGE_DECLS = ("void nhl_edge_mark(unsigned stage); void nhl_edge_seg(const uint8_t* ls, uint32_t lsa); "
              "void nhl_edge_put(const uint8_t* ls, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t lr); "
              "void nhl_edge_snap(const void* regs, const uint8_t* ls, unsigned stage); "
              "int nhl_edge_native(void* c, uint8_t* ls, unsigned stage); "
              "int nhl_edge_skip(void);   " + EDGE_MARKER)


def apply_edge_hooks(check_only):
    with open(EDGE_FILE, "r", encoding="utf-8", errors="surrogateescape", newline="") as f:
        lines = f.read().split("\n")
    if EDGE_DECLS in lines and all(any(c in l for l in lines) for c in EDGE_HOOKS.values()):
        print("  EDGE: present")
        return True
    if check_only:
        print("  EDGE: MISSING")
        return False
    lines = [l for l in lines if EDGE_MARKER not in l]   # an older hook set
    index = {l.rstrip("\r"): i for i, l in enumerate(lines) if l.startswith("void nhl_prog_")}
    targets = []
    for addr, call in EDGE_HOOKS.items():
        start = index.get(EDGE_FUNC % addr)
        if start is None:
            print("  EDGE: function %X not found; nothing changed" % addr)
            return False
        ls_line = next(i for i in range(start, start + 4) if "_ls = ctx->ls" in lines[i])
        targets.append((ls_line, "        " + call + "   " + EDGE_MARKER))
    for i, text in sorted(targets, reverse=True):
        lines.insert(i + 1, text)
    first = next(i for i, l in enumerate(lines) if l.startswith("void nhl_prog_"))
    lines.insert(first, EDGE_DECLS)
    with open(EDGE_FILE, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
        f.write("\n".join(lines))
    print("  EDGE: applied")
    return True


# EALayer3 decoder job recon / corpus capture (nhl_eal3.c; NEXT_STEPS "DE-EMULATION"). Stage
# numbers = ES_* there. The job is relocatable, so its functions carry `_cb` (load base).
EAL3_FILE = os.path.join(HERE, "..", "nhl", "port", "spu", "nhl_job_01DE9800", "spu_recomp.c")
EAL3_FUNC = "void nhl_job_01DE9800_spu_func_%08X(spu_context* ctx) {"
EAL3_MARKER = "/* [NHL-EAL3] */"
def _eal3(st): return "nhl_eal3_stage((const void*)ctx, ctx->ls, _cb, %d);" % st
# NHL_EAL3_NATIVE=1 (#305, nhl_eal3_native.c): native IMDCT + synthesis on the same LS buffers
def _eal3n(st): return " if (nhl_eal3_native((const void*)ctx, ctx->ls, _cb, %d)) SPU_RET(ctx);" % st
EAL3_HOOKS = {0x9E18: _eal3(1), 0x8C40: _eal3(2), 0x9FA0: _eal3(3), 0x90A8: _eal3(4) + _eal3n(4), 0xA110: _eal3(5),
              0xA998: _eal3(6) + _eal3n(6), 0xA168: _eal3(7), 0xA1AC: _eal3(8), 0xA3A8: _eal3(9)}
EAL3_DECLS = ("void nhl_eal3_stage(const void* regs, const uint8_t* ls, uint32_t code_base, unsigned stage); "
              "int nhl_eal3_native(const void* regs, uint8_t* ls, uint32_t code_base, unsigned stage);   " + EAL3_MARKER)


def apply_spu_hooks(tag, path, func_fmt, marker, hooks, decls, check_only):
    with open(path, "r", encoding="utf-8", errors="surrogateescape", newline="") as f:
        lines = f.read().split("\n")
    if decls in lines and all(any(c.replace("<pre>", "") in l for l in lines) for c in hooks.values()):
        if not tag.startswith("DMALOOP"): print("  %s: present" % tag)
        return True
    if check_only:
        print("  %s: MISSING" % tag)
        return False
    lines = [l for l in lines if marker not in l]   # an older hook set
    prefix = func_fmt.split("%")[0]
    index = {l.rstrip("\r"): i for i, l in enumerate(lines) if l.startswith(prefix)}
    targets = []
    for addr, call in hooks.items():
        start = index.get(func_fmt % addr)
        if start is None:
            print("  %s: function %X not found; nothing changed" % (tag, addr))
            return False
        if call.startswith("<pre>"):   # before the register cache is loaded (the hook edits ctx->gpr)
            targets.append((start, "        " + call[5:] + "   " + marker))
            continue
        ls_line = next(i for i in range(start, start + 4) if "_ls = ctx->ls" in lines[i])
        targets.append((ls_line, "        " + call + "   " + marker))
    for i, text in sorted(targets, reverse=True):
        lines.insert(i + 1, text)
    first = next(i for i, l in enumerate(lines) if l.startswith(prefix))
    lines.insert(first, decls)
    with open(path, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
        f.write("\n".join(lines))
    print("  %s: applied" % tag)
    return True


# Native Huffman pair loop of the EALayer3 decoder (#314, nhl/port/nhl_eal3_huff.inc): the include
# carries the code (built with the job's own helpers), the hook sits at the loop head.
EAL3H_MARKER = "/* [NHL-EAL3H] */"
EAL3H_DECLS = '#include "../../nhl_eal3_huff.inc"   ' + EAL3H_MARKER
EAL3H_HOOKS = {0x4E3C: "<pre>{ const int _hm = nhl_eal3_huff_mode(); if (_hm == 1) nhl_eal3_pairs(ctx); "
                       "else if (_hm >= 2) nhl_eal3_huff_check(ctx, ctx->gpr, ctx->ls, nhl_eal3_pair_dry); }"}


# Native table scan in eacgfx_base_command_dispatch_job (nhl_cmdscan.c, #307). Lifted names = LS address.
CMDSCAN_FILE = os.path.join(HERE, "..", "nhl", "port", "spu", "nhl_prog_01DB3300", "spu_recomp.c")
CMDSCAN_FUNC = "void nhl_prog_01DB3300_spu_func_%08X(spu_context* ctx) {"
CMDSCAN_MARKER = "/* [NHL-CMDSCAN] */"
CMDSCAN_HOOKS = {0xB36C: "<pre>nhl_cmdscan((void*)ctx, ctx->ls, 0);", 0xB348: "nhl_cmdscan((void*)ctx, ctx->ls, 1);"}
CMDSCAN_DECLS = "void nhl_cmdscan(void* regs, const uint8_t* ls, unsigned site);   " + CMDSCAN_MARKER


# Native loop for EA's chunked DMA transfer helper (#309, nhl_cmdscan.c). The same helper sits in
# 68 lifted images; DMALOOP_STEP is its lifted code, chunk for chunk, on a register file in place.
DMALOOP_MARKER = "/* [NHL-DMALOOP] */"
DMALOOP_STEP = (
    "int nhl_dma_mode(void); void nhl_dma_check(void* ctx, void* g, int (*step)(void*, void*, int)); "
    "static int nhl_dma_step(void* cv, void* gv, int live) { spu_context* ctx = (spu_context*)cv; u128* g = (u128*)gv; "
    "g[3] = spu_ori(g[9], 0); g[10] = spu_shlqbyi(g[8], 4); g[4] = spu_clgti(g[5], 3); g[6] = spu_clgti(g[5], 1); "
    "if (g[5]._u32[0] == 0) return 0; "
    "g[30] = spu_il(1); g[31] = spu_il(2); g[27] = spu_ceqi(g[4], 0); if (live) spu_wrch(ctx, MFC_LSA, g[3]); "
    "g[26] = spu_selb(g[30], g[31], g[6]); g[15] = spu_shlqbyi(g[8], 0); g[29] = spu_clgti(g[5], 7); g[28] = spu_il(4); "
    "g[25] = spu_clgti(g[5], 15); g[23] = spu_ceqi(g[29], 0); g[22] = spu_selb(g[28], g[26], g[27]); "
    "if (live) spu_wrch(ctx, MFC_EAH, g[15]); g[24] = spu_il(8); if (live) spu_wrch(ctx, MFC_EAL, g[10]); "
    "g[21] = spu_clgt(g[5], g[14]); g[18] = spu_andi(g[5], -16); g[19] = spu_ceqi(g[25], 0); "
    "g[20] = spu_selb(g[24], g[22], g[23]); g[6] = spu_ceqi(g[21], 0); g[17] = spu_selb(g[18], g[20], g[19]); "
    "g[16] = spu_il(16384); g[7] = spu_selb(g[16], g[17], g[6]); g[5] = spu_sf(g[7], g[5]); "
    "g[4] = spu_rotqmbyi(g[7], -4); g[9] = spu_a(g[9], g[7]); "
    "if (live) { spu_wrch(ctx, MFC_Size, g[7]); spu_wrch(ctx, MFC_TagID, g[12]); spu_wrch(ctx, MFC_Cmd, g[11]); } "
    "g[3] = spu_cg(g[8], g[4]); g[2] = spu_shufb(g[3], g[3], g[13]); g[2] = spu_addx(g[8], g[4], g[2]); "
    "g[8] = spu_ori(g[2], 0); return 1; }   " + DMALOOP_MARKER)
DMALOOP_CALL = ("<pre>{ const int _dm = nhl_dma_mode(); if (_dm == 1) { while (nhl_dma_step(ctx, ctx->gpr, 1)) { } SPU_RET(ctx); } "
                "if (_dm >= 2) nhl_dma_check(ctx, ctx->gpr, nhl_dma_step); }")


def apply_dmaloop_hooks(check_only):
    sys.path.insert(0, os.path.join(HERE, "..", "x360"))
    saved = sys.argv
    sys.argv = ["dmahelper_scan.py", os.path.join(HERE, "..", "bin", "EBOOT_v101.elf"), os.path.join(HERE, "..", "nhl", "port", "spu")]
    try:
        import dmahelper_scan
    finally:
        sys.argv = saved
    ok = True; done = 0
    for kind, ea, cond in dmahelper_scan.hits:
        name = "nhl_%s_%08X" % (kind, ea)
        path = os.path.join(HERE, "..", "nhl", "port", "spu", name, "spu_recomp.c")
        fmt = "void " + name + "_spu_func_%08X(spu_context* ctx) {"
        if apply_spu_hooks("DMALOOP " + name, path, fmt, DMALOOP_MARKER, {cond: DMALOOP_CALL}, DMALOOP_STEP, check_only): done += 1
        else: ok = False
    print("  DMALOOP: %d of %d images" % (done, len(dmahelper_scan.hits)))
    return ok


# League / team hooks (#332-#335), as data (nhl_hooks_data.py; see nhl_hooks_gen.py).
PORT = os.path.join(RECOMP, "..")
TID_SRC = os.path.join(PORT, "handwritten", "nhl_tid.h")
LG_HEAD = re.compile(r"^void (func_[0-9A-F]{8})(_t32)?\(ppu_context\* ctx\) \{(\s+/\*.*\*/)?$")
# [#338] An entry with 'wrap': the lifted function is renamed static func_X_game and the hand-written
# func_X (the wrapper, which calls it) goes before it, after a forward declaration.
LG_GAME = re.compile(r"^static void (func_[0-9A-F]{8})_game\(ppu_context\* ctx\) \{$")


def _md5(lines):
    return hashlib.md5("\n".join(lines).encode("latin-1")).hexdigest()


def _league_file(path, entries, check_only):
    """Applies the entries whose functions are in one file. Returns (present, applied, errors)."""
    with open(path, "r", encoding="latin-1", newline="") as f:
        text = f.read()
    eol = "\r\n" if "\r\n" in text else "\n"
    lines = text.split(eol)
    starts, games = {}, set()
    for i, l in enumerate(lines):
        g = LG_GAME.match(l)
        if g and g.group(1) in entries and "wrap" in entries[g.group(1)] and not entries[g.group(1)]["t32"]:
            starts[g.group(1)] = i   # already wrapped: the lifted body is func_X_game
            games.add(g.group(1))
            continue
        m = LG_HEAD.match(l)
        if m and m.group(1) in entries and m.group(1) not in games and bool(m.group(2)) == entries[m.group(1)]["t32"]:
            starts[m.group(1)] = i
    present = applied = errors = 0
    done = set()
    for name in sorted(starts, key=lambda k: -starts[k]):   # bottom-up: earlier indices stay valid
        e, s = entries[name], starts[name]
        end = next(i for i in range(s + 1, len(lines)) if lines[i] == "}")
        fn = lines[s:end + 1]
        wrapped = name in games
        if wrapped:
            fn[0] = f"void {name}(ppu_context* ctx) {{"
        h = _md5(fn)
        if h == e["md5"] and (wrapped or "wrap" not in e):
            done.add(name)
            continue
        tag = f"{name}{'_t32' if e['t32'] else ''}"
        if check_only:
            print(f"  LEAGUES {tag}: MISSING (would go in {os.path.basename(path)})")
            errors += 1
            continue
        if h != e["base_md5"] and h != e["md5"]:
            print(f"  LEAGUES {tag}: the lifted text is not the expected one "
                  f"(another lifter / EBOOT, or nhl_t32_extract.py not run); nothing changed in it")
            errors += 1
            continue
        if h != e["md5"]:
            for i, old, new in sorted(e["ops"], key=lambda o: -o[0]):
                assert fn[i:i + len(old)] == old, name
                fn[i:i + len(old)] = new
        assert _md5(fn) == e["md5"], name
        if "wrap" in e:
            fn[0] = f"static void {name}_game(ppu_context* ctx) {{"
            if not wrapped:
                fn = [f"static void {name}_game(ppu_context* ctx);"] + list(e["wrap"]) + fn
        lines[s:end + 1] = fn
        done.add(name)
        applied += 1
    # Declarations: each one above the FIRST hooked function of this file that needs it (a wrapped
    # function: above its forward declaration).
    starts = {}
    for i, l in enumerate(lines):
        m = LG_HEAD.match(l)
        if m and m.group(1) in done and bool(m.group(2)) == entries[m.group(1)]["t32"]:
            starts.setdefault(m.group(1), i)
    for name in done:
        if "wrap" in entries[name]:
            fwd = f"static void {name}_game(ppu_context* ctx);"
            if fwd in lines:
                starts[name] = lines.index(fwd)
    first = {}
    for name, s in starts.items():
        for d in entries[name]["decls"]:
            first[d] = min(first.get(d, s), s)
    missing = [(s, d) for d, s in first.items() if d not in lines[:s]]
    if missing and check_only:
        for s, d in missing:
            print(f"  LEAGUES {os.path.basename(path)}: declaration MISSING before line {s + 1}: {d[:70]}")
        errors += len(missing)
    elif missing:
        for s, d in sorted(missing, key=lambda x: -x[0]):   # bottom-up; same-line ones keep their order
            lines.insert(s, d)
    present = len(done) - applied
    if applied or (missing and not check_only):
        with open(path, "w", encoding="latin-1", newline="") as f:
            f.write(eol.join(lines))
    return present, applied, errors, set(starts) | done


def apply_league_hooks(check_only):
    sys.path.insert(0, HERE)
    import nhl_hooks_data
    ok = True
    tid = os.path.join(RECOMP, "nhl_tid.h")
    same = os.path.exists(tid) and open(tid, "rb").read() == open(TID_SRC, "rb").read()
    if not same:
        if check_only:
            print("  LEAGUES: recompiled/nhl_tid.h MISSING")
            ok = False
        else:
            shutil.copyfile(TID_SRC, tid)
    stock = {e["func"]: e for e in nhl_hooks_data.HOOKS if not e["t32"]}
    t32 = {e["func"]: e for e in nhl_hooks_data.HOOKS if e["t32"]}
    tot = [0, 0, 0]
    found = set()
    for path in sorted(glob.glob(os.path.join(RECOMP, "ppu_recomp_[0-9]*.cpp"))):
        with open(path, "r", encoding="latin-1", newline="") as f:
            text = f.read()
        if not any(("void %s(ppu_context* ctx) {" % k) in text for k in stock):
            continue
        p, a, er, names = _league_file(path, stock, check_only)
        tot[0] += p; tot[1] += a; tot[2] += er; found |= names
    t32_file = os.path.join(PORT, "nhl_t32_funcs.cpp")
    if t32:
        if not os.path.exists(t32_file):
            print("  LEAGUES: nhl/port/nhl_t32_funcs.cpp not found (run nhl_t32_extract.py first)")
            return False
        p, a, er, names = _league_file(t32_file, t32, check_only)
        tot[0] += p; tot[1] += a; tot[2] += er
        found |= {"t32:" + n for n in names}
    lost = [k for k in stock if k not in found] + [k + "_t32" for k in t32 if "t32:" + k not in found]
    for k in lost:
        print(f"  LEAGUES {k}: FUNCTION NOT FOUND")
    print(f"  LEAGUES: {tot[0]} present, {tot[1]} applied, {tot[2] + len(lost)} failed (of {len(nhl_hooks_data.HOOKS)})")
    return ok and tot[2] == 0 and not lost


def main():
    check_only = "--check" in sys.argv
    ok = all([apply_hook(h, check_only) for h in HOOKS]) and apply_edge_hooks(check_only)
    ok = apply_league_hooks(check_only) and ok
    ok = apply_spu_hooks("EAL3", EAL3_FILE, EAL3_FUNC, EAL3_MARKER, EAL3_HOOKS, EAL3_DECLS, check_only) and ok
    ok = apply_spu_hooks("EAL3H", EAL3_FILE, EAL3_FUNC, EAL3H_MARKER, EAL3H_HOOKS, EAL3H_DECLS, check_only) and ok
    ok = apply_spu_hooks("CMDSCAN", CMDSCAN_FILE, CMDSCAN_FUNC, CMDSCAN_MARKER, CMDSCAN_HOOKS, CMDSCAN_DECLS, check_only) and ok
    ok = apply_spu_hooks("CMDQ", CMDSCAN_FILE, CMDSCAN_FUNC, "/* [NHL-CMDQ] */", {0x4F38: "<pre>nhl_cmdq_poll(ctx->gpr[3]._u32[0] & 0xFFu);"},   # idle loop, #403
                         "void nhl_cmdq_poll(unsigned answer);   /* [NHL-CMDQ] */\n", check_only) and ok
    ok = apply_dmaloop_hooks(check_only) and ok
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
