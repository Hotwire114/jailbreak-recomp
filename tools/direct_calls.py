"""Direct calls between the game's own compiled functions (7 Dec 2026, PROGRESS-0.15-lowend.md).

The compiled game is continuation-passing: a `jal` ends the C function with cpu->pc = the
target, and the callee's `jr ra` ends with cpu->pc = the return address. So every guest call
and every return goes back to the dispatcher (OpenBIOS psx_dispatch_impl, dirty_ram_dispatch,
psx_dispatch_game_compiled): the BIOS and mod tiers, the code-unchanged checks twice, the
dispatch-entry interrupt check, an indirect call and the switch to the return block.

Here a `jal` from main-EXE code to a main-EXE function calls the target's C function directly
and, when it comes back at the return address, carries on at that block in the same C function.
Everything the dispatcher does on the way that the guest or the runtime can observe is still
done, in the same order (rr_dc_enter / rr_dc_leave below): the caller's block-cycle defer end,
the RFE escape check, the code-unchanged check, the call ring (fntrace_record), the
dispatch-entry interrupt check, the VSync HLE hook, and on the way back the same for the
return block. What the dispatcher would handle some other way is left to it: when mods take
guest calls, the BIOS hook acts on the address (fast boot: only the shell entry), a forced interpreter span or a load/store trace is armed,
an interpreted-instruction IRQ pump is due, a bail is unwinding, the target or return address
is the stop address of the innermost nested dispatch, the game has not started yet, nesting is
16 deep, or Texture correction Full switched copies, the call or the return falls back to the
dispatcher exactly where it would have taken over. g_rr_dc_on = 0 (RR_DIRECT_CALLS=0) turns it
off; RR_DC_DIAG=1 prints how often each case happened.

Used by fast_timing.py split_units (the game units) and by both CMake files
(--interp: the helpers, appended to the strict-native interpreter copy, which owns the IRQ-pump,
span and trace state they read). bios_dispatch_fast.py keeps g_rr_tramp_stop;
interrupt_edges.py saves it and g_rr_dc_depth across exception entry.
"""
import pathlib, re, sys

MAIN_TEXT = (0x80010028, 0x800521EC)
# dirty_ram_dispatch counts re-dispatches of these two (site_note): keep them on the dispatcher.
SITE_NOTE = {0x8001A954, 0x80046264}

_ROW = re.compile(r'\{0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u, (\d+)u, (\d+)u, (func_[0-9A-F]{8})\}')
_SITE = re.compile(r'^(    )psx_check_interrupts_at\(cpu, 0x([0-9A-F]{8})u\);\n'
                   r'    cpu->pc = 0x\2u; return;  /\* CPS jal -> 0x\2 \*/\n', re.M)
_LINK = re.compile(r'cpu->gpr\[31\] = 0x([0-9A-F]{8})u;  /\* jal link before delay slot \*/')
_FUNC = re.compile(r'^void (func_([0-9A-F]{8}))\(CPUState\* cpu\)\n\{\n', re.M)

def dispatch_table(path):
    """addr -> (resume pc, function) for the compiled rows the dispatcher can run."""
    rows = {}
    for m in _ROW.finditer(pathlib.Path(path).read_text(encoding='latin-1')):
        addr, resume, count, fn = int(m[1], 16), int(m[2], 16), int(m[4]), m[5]
        if count and MAIN_TEXT[0] <= addr <= MAIN_TEXT[1]: rows[addr] = (resume, fn)
    if len(rows) < 1000: raise RuntimeError('direct_calls: dispatch table not found or changed')
    return rows

def transform_unit(src, rows, pgxp_funcs=()):
    """Direct calls at every `jal` site in one generated main-EXE unit. pgxp_funcs: functions
    that get a Texture-correction-Full twin (fast_timing.split_vertex_path makes the twin's
    calls rr_dc_call(..., 1)). Returns (source, sites changed, sites left)."""
    out, pos, done, left = [], 0, 0, 0
    funcs = list(_FUNC.finditer(src))
    for i, fm in enumerate(funcs):
        start, end = fm.end(), funcs[i + 1].start() if i + 1 < len(funcs) else len(src)
        body, name = src[start:end], fm[1]
        if 'psx_cyc_local_begin' in body:   # leaf charge sink: never has calls; keep it simple
            continue
        pg = 0 if int(fm[2], 16) in pgxp_funcs else -1
        def repl(m):
            nonlocal done, left
            target = int(m[2], 16)
            links = _LINK.findall(body, 0, m.start())
            ra = int(links[-1], 16) if links else 0
            t, r = rows.get(target), rows.get(ra)
            if (not links or not t or not r or r != (ra, name) or target in SITE_NOTE or ra in SITE_NOTE
                    or f'block_{ra:08X}:' not in body[m.end():]):
                left += 1; return m[0]
            done += 1
            return (f'{m[1]}psx_check_interrupts_at(cpu, 0x{target:08X}u);\n'
                    f'    cpu->pc = 0x{target:08X}u;\n'
                    f'#ifdef PSX_ENABLE_BLOCK_CYCLES\n'
                    f'    if (rr_dc_call(cpu, 0x{target:08X}u, 0x{t[0]:08X}u, {t[1]}, 0x{ra:08X}u, {pg})) goto block_{ra:08X};   /* direct_calls.py */\n'
                    f'#endif\n'
                    f'    return;  /* CPS jal -> 0x{target:08X} */\n')
        new = _SITE.sub(repl, body)
        new, j = _jumps(new, rows); done += j
        if new != body:
            out.append(src[pos:start]); out.append(new); pos = end
    out.append(src[pos:])
    return ''.join(out), done, left

# ---- Overlay units (16 Dec 2026): the race overlay's calls ----
# An overlay function is ov_<band>_<crc>_<crc>_func_<addr>; a return address inside it has a
# resume wrapper of the same prefix (set cpu->pc, call the owner), and the dispatcher runs
# whichever variant psx_overlay_static_find_variant proves resident at an address. So a `jal`
# in an overlay function F calls the target directly when, at run time, the variant resident at
# the target is the one compiled with F's prefix (or the target is a main-EXE function), and
# carries on at the return block when the variant resident at the return address is F's own
# wrapper. Overlay addresses must lie above the main EXE's text (phys 0x5B800), where the
# dispatcher's only route is dirty_ram_dispatch -> psx_overlay_dispatch (no BIOS table, no
# game-text or kernel-native entry, no dispatch-entry interrupt check, no VSync hook).
OV_LO, OV_HI = 0x0005B800, 0x00200000
_OVFUNC = re.compile(r'^void ((ov_[0-9A-F]{8}_[0-9A-F]{8}_[0-9A-F]{8}_)func_([0-9A-F]{8}))\(CPUState\* cpu\)\n\{\n', re.M)
_WRAP = re.compile(r'^void (ov_\w+?_func_([0-9A-F]{8}))\(CPUState\* cpu\)\n\{\n    cpu->pc = 0x\2u;\n    (ov_\w+)\(cpu\);\n\}\n', re.M)

# Exits into another piece of a function the generator split (16 Dec 2026). A branch or jump into
# another piece ends the C function with cpu->pc = the block; an overlay piece's fallthrough is guarded
# by psx_game_text_native_ok, which is false for every overlay address, so it ends the same way. The
# dispatcher then runs the block's entry. Here, when the dispatcher would run the compiled entry, it is
# run directly (rr_dc_jump / rr_dc_jump_ov: the dispatcher's steps for that entry), and the C function
# then ends with cpu->pc as the entry left it, which the dispatcher takes from there as before.
_JUMP = re.compile(r'^( +)psx_check_interrupts_at\(cpu, 0x([0-9A-F]{8})u\);\n\1cpu->pc = 0x\2u; return;  /\* CPS (taken|not taken|j): split \*/\n', re.M)
_FALL = re.compile(r'^    if \(!psx_game_text_native_ok\(0x([0-9A-F]{8})u\)\) \{ cpu->pc = 0x\1u; return; \}  /\* stale-static guard \*/\n'
                   r'    (ov_\w+)\(cpu\); return;  /\* fallthrough to split piece \*/\n', re.M)

def _jumps(body, rows, prefix=None, defined=(), need=None):
    """body with direct jumps at its split exits; returns (body, count)."""
    n = 0
    def jump(m):
        nonlocal n
        ind, a = m[1], int(m[2], 16)
        t = rows.get(a)
        if t and a not in SITE_NOTE:
            call = f'rr_dc_jump(cpu, 0x{a:08X}u, 0x{t[0]:08X}u, {t[1]})'
            if need is not None: need.add(t[1])
        elif prefix and _ov_addr(a) and f'{prefix}func_{a:08X}' in defined:
            call = f'rr_dc_jump_ov(cpu, 0x{a:08X}u, {prefix}func_{a:08X})'
            if need is not None: need.add(f'{prefix}func_{a:08X}')
        else:
            return m[0]
        n += 1
        return (f'{ind}psx_check_interrupts_at(cpu, 0x{a:08X}u);\n{ind}cpu->pc = 0x{a:08X}u;\n'
                f'#ifdef PSX_ENABLE_BLOCK_CYCLES\n{ind}if ({call}) return;   /* direct_calls.py */\n#endif\n'
                f'{ind}return;  /* CPS {m[3]}: split */\n')
    def fall(m):
        nonlocal n
        a, fn = int(m[1], 16), m[2]
        if not (prefix and _ov_addr(a) and fn == f'{prefix}func_{a:08X}' and fn in defined): return m[0]
        if need is not None: need.add(fn)
        n += 1
        return (f'    cpu->pc = 0x{a:08X}u;   /* the stale-static guard here was always false (overlay address) */\n'
                f'#ifdef PSX_ENABLE_BLOCK_CYCLES\n    if (rr_dc_jump_ov(cpu, 0x{a:08X}u, {fn})) return;   /* direct_calls.py */\n#endif\n'
                f'    return;  /* fallthrough to split piece */\n')
    body = _JUMP.sub(jump, body)
    if prefix: body = _FALL.sub(fall, body)
    return body, n

def _ov_addr(a): return OV_LO <= (a & 0x1FFFFFFF) < OV_HI and (a & 0xE0000000) == 0x80000000

def transform_ov_unit(src, rows, pgxp_funcs=()):
    """Direct calls at the `jal` sites of one generated overlay unit. rows: the main-EXE
    dispatch table (dispatch_table). Returns (source, sites changed, sites left)."""
    defined = {m[1] for m in _OVFUNC.finditer(src)}
    owner = {m[1]: m[3] for m in _WRAP.finditer(src)}     # resume wrapper -> the function it enters
    out, pos, done, left, need = [], 0, 0, 0, set()
    funcs = list(_OVFUNC.finditer(src))
    for i, fm in enumerate(funcs):
        start, end = fm.end(), funcs[i + 1].start() if i + 1 < len(funcs) else len(src)
        body, name, prefix = src[start:end], fm[1], fm[2]
        if 'psx_cyc_local_begin' in body or name in owner: continue
        pg = 0 if int(fm[3], 16) in pgxp_funcs else -1
        def repl(m):
            nonlocal done, left
            target = int(m[2], 16)
            links = _LINK.findall(body, 0, m.start())
            ra = int(links[-1], 16) if links else 0
            wrap = f'{prefix}func_{ra:08X}'
            ok = (links and _ov_addr(ra) and owner.get(wrap) == name and f'block_{ra:08X}:' in body[m.end():])
            t_main, t_ov = rows.get(target), f'{prefix}func_{target:08X}'
            if ok and t_main and target not in SITE_NOTE:
                call = f'rr_dc_call_mo(cpu, 0x{target:08X}u, 0x{t_main[0]:08X}u, {t_main[1]}, {wrap}, 0x{ra:08X}u, {pg})'
                need.update((t_main[1], wrap))
            elif ok and _ov_addr(target) and t_ov in defined:
                call = f'rr_dc_call_ov(cpu, 0x{target:08X}u, {t_ov}, {wrap}, 0x{ra:08X}u, {pg})'
                need.update((t_ov, wrap))
            else:
                left += 1; return m[0]
            done += 1
            return (f'{m[1]}psx_check_interrupts_at(cpu, 0x{target:08X}u);\n'
                    f'    cpu->pc = 0x{target:08X}u;\n'
                    f'#ifdef PSX_ENABLE_BLOCK_CYCLES\n'
                    f'    if ({call}) goto block_{ra:08X};   /* direct_calls.py */\n'
                    f'#endif\n'
                    f'    return;  /* CPS jal -> 0x{target:08X} */\n')
        new = _SITE.sub(repl, body)
        new, j = _jumps(new, rows, prefix, defined, need); done += j
        if new != body:
            out.append(src[pos:start]); out.append(new); pos = end
    out.append(src[pos:])
    res = ''.join(out)
    if need and funcs:
        decl = ''.join(f'void {n}(CPUState *cpu);\n' for n in sorted(need))
        # before the first top-level function, so fast_timing.split_pieces repeats them in every piece
        at = re.search(r'^(?:__attribute__[^\n]*?)?void \w+\(CPUState\* cpu\)\n\{\n', res, re.M).start()
        res = res[:at] + '/* direct_calls.py: callees and resume wrappers */\n' + decl + res[at:]
    return res, done, left

def patch_overlay_dispatch(src):
    """overlays_static.c: rr_ov_take(addr, fn), psx_overlay_dispatch's lookup without the call."""
    anchor = 'int psx_overlay_dispatch(CPUState *cpu, uint32_t addr) {\n'
    if src.count(anchor) != 1 or 'psx_ov_entry_hits[psx_ov_found_entry]++;' not in src:
        raise RuntimeError('direct_calls: overlays_static.c dispatch changed; review rr_ov_take')
    return src.replace(anchor,
        '/* RR: the last proved answer for an address, good while no page of its code was written\n'
        ' * since (memory_fast.py OV_MEMO). Per-entry hit counts then only count the full lookups. */\n'
        'extern void *rr_ov_memo_get(uint32_t addr);\n'
        'extern void rr_ov_memo_put(uint32_t addr, void *fn, const uint32_t *lo_len_pairs, uint32_t count);\n'
        '/* RR direct_calls.py: 1 when the variant resident at addr is the one whose function is fn,\n'
        ' * counted as psx_overlay_dispatch counts a dispatch; the caller then calls fn itself. */\n'
        'int rr_ov_take(uint32_t addr, void (*fn)(CPUState *)) {\n'
        '    const PsxOvVariant *v;\n'
        '    void (*known)(CPUState *) = (void (*)(CPUState *))rr_ov_memo_get(addr);\n'
        '    if (known) { psx_ov_static_hits++; return known == fn; }\n'
        '    v = psx_overlay_static_find_variant(addr);\n'
        '    if (!v) return 0;\n'
        '    rr_ov_memo_put(addr, (void *)v->fn, v->ranges, v->count);\n'
        '    if (v->fn != fn) return 0;\n'
        '    psx_ov_static_hits++;\n'
        '    psx_ov_entry_hits[psx_ov_found_entry]++;\n'
        '    return 1;\n'
        '}\n\n' + anchor +
        '    {   void (*known)(CPUState *) = (void (*)(CPUState *))rr_ov_memo_get(addr);\n'
        '        if (known) { psx_ov_static_hits++; known(cpu); return 1; } }\n')

# The inline half: fast_timing.py adds it to interrupts.h beside the fast block edge.
INLINE = r'''
#if defined(RR_FAST_TIMING) && !defined(PSX_OVERLAY_DLL_BUILD)
/* ---- RR direct calls (RoadRashJailbreak/tools/direct_calls.py) ---- */
extern int g_rr_dc_on;
int rr_dc_enter(CPUState *cpu, uint32_t target);
int rr_dc_leave(CPUState *cpu, uint32_t ra, int pgxp);
int psx_vsync_query_hle_try(CPUState *cpu, uint32_t dispatch_addr);
/* 1: the call returned to ra and the caller carries on at its block (the dispatcher's work
 * for the call and the return done); 0: return to the dispatcher with cpu->pc as it is. */
static inline __attribute__((always_inline)) int rr_dc_call(CPUState *cpu, uint32_t target, uint32_t resume,
                                                           void (*fn)(CPUState *), uint32_t ra, int pgxp) {
    if (!__builtin_expect(g_rr_dc_on, 1) || !rr_dc_enter(cpu, target)) return 0;
    cpu->pc = resume;                                    /* psx_dispatch_game_compiled */
    if (!psx_vsync_query_hle_try(cpu, target)) fn(cpu);
    return rr_dc_leave(cpu, ra, pgxp);
}
/* Overlay callers (transform_ov_unit): the return goes to an overlay block, proved by its
 * resume wrapper; an overlay target is proved by its own function (rr_dc_enter_ov). */
int rr_dc_enter_ov(CPUState *cpu, uint32_t target, void (*fn)(CPUState *));
int rr_dc_leave_ov(CPUState *cpu, uint32_t ra, void (*wrap)(CPUState *), int pgxp);
static inline __attribute__((always_inline)) int rr_dc_call_mo(CPUState *cpu, uint32_t target, uint32_t resume,
                                                              void (*fn)(CPUState *), void (*wrap)(CPUState *),
                                                              uint32_t ra, int pgxp) {
    if (!__builtin_expect(g_rr_dc_on, 1) || !rr_dc_enter(cpu, target)) return 0;
    cpu->pc = resume;                                    /* psx_dispatch_game_compiled */
    if (!psx_vsync_query_hle_try(cpu, target)) fn(cpu);
    return rr_dc_leave_ov(cpu, ra, wrap, pgxp);
}
static inline __attribute__((always_inline)) int rr_dc_call_ov(CPUState *cpu, uint32_t target,
                                                              void (*fn)(CPUState *), void (*wrap)(CPUState *),
                                                              uint32_t ra, int pgxp) {
    if (!__builtin_expect(g_rr_dc_on, 1) || !rr_dc_enter_ov(cpu, target, fn)) return 0;
    fn(cpu);                                             /* psx_overlay_dispatch: v->fn(cpu), pc 0 */
    return rr_dc_leave_ov(cpu, ra, wrap, pgxp);
}
/* Split-piece exits (_jumps): run the entry the dispatcher would run; 1: the caller then returns with
 * cpu->pc as the entry left it, as from the dispatcher's call of it. */
void rr_dc_jumped(void);
static inline __attribute__((always_inline)) int rr_dc_jump(CPUState *cpu, uint32_t target, uint32_t resume,
                                                           void (*fn)(CPUState *)) {
    if (!__builtin_expect(g_rr_dc_on, 1) || !rr_dc_enter(cpu, target)) return 0;
    cpu->pc = resume;                                    /* psx_dispatch_game_compiled */
    if (!psx_vsync_query_hle_try(cpu, target)) fn(cpu);
    rr_dc_jumped(); return 1;
}
static inline __attribute__((always_inline)) int rr_dc_jump_ov(CPUState *cpu, uint32_t target, void (*fn)(CPUState *)) {
    if (!__builtin_expect(g_rr_dc_on, 1) || !rr_dc_enter_ov(cpu, target, fn)) return 0;
    fn(cpu);
    rr_dc_jumped(); return 1;
}
#endif
'''

# The out-of-line half, appended to the strict-native interpreter copy (dirty_ram_interp_guarded.c).
HELPERS = r'''
/* ---- RR direct calls (RoadRashJailbreak/tools/direct_calls.py) ----
 * A generated caller F calls a main-EXE function T directly at a jal and, when T comes back at
 * the return address RA, carries on at RA's block. In a dispatcher run, between F's jal and T's
 * first block: F's C frame ends (psx_cyc_bb_defer_end), F's dirty_ram_dispatch exit (IRQ pump if
 * 4096 interpreted instructions are due), psx_rfe_escape_check, the bail / pc / stop-address
 * tests, then for T: fntrace_record, the mod and HLE tiers, dirty_ram_dispatch (game-start latch,
 * site notes, forced span, code-unchanged test, load/store trace), the dispatch-entry interrupt
 * check, the VSync HLE hook and T's C function. Back at RA the same again for T and RA. Each step
 * either has no effect here (checked by the gates) or is done below in the same order. */
int g_rr_dc_on = 1;                 /* RR_DIRECT_CALLS=0 or the A/B lane switch turns it off */
uint32_t g_rr_dc_depth = 0;         /* direct calls in progress (saved across exception entry) */
#define RR_DC_MAX_DEPTH 16u          /* C stack: each level keeps the caller's frame */
extern uint32_t g_rr_tramp_stop;    /* bios_dispatch_fast.py: innermost dispatch's stop address */
extern int g_rr_pgxp_full;
extern uint32_t g_psx_mod_guest_functions;
extern int (*g_psx_bios_hle_hook)(struct CPUState *cpu, uint32_t phys);
#include "psx_bios_image.h"         /* psx_bios_image.shell_entry_phys */
/* psx_game_text_native_ok, remembered while the routine's pages are as the disc has them (memory_fast.py TEXT_SETTLE). */
typedef struct { uint32_t addr, key; } RRTextMemo;
extern RRTextMemo g_rr_text_memo[4096]; extern uint32_t g_rr_text_epoch;
int rr_text_ok_slow(uint32_t addr);
static inline int rr_text_ok(uint32_t addr) {
    const RRTextMemo *m = &g_rr_text_memo[(addr >> 2) & 4095u];
    return __builtin_expect(m->addr == addr && m->key == g_rr_text_epoch, 1) || rr_text_ok_slow(addr);
}
extern void psx_check_interrupts_dispatch_entry(CPUState *cpu, uint32_t resume_pc);
extern int psx_vsync_query_hle_try(CPUState *cpu, uint32_t dispatch_addr);
extern void psx_rfe_escape_check(CPUState *cpu);
extern void fntrace_record(CPUState *cpu, uint32_t target);
static int s_rr_dc_init = 0, s_rr_dc_diag = 0;
/* RR_DC_DIAG=1 counts: 0 calls, 1 returns continued, 2 refused at the gates, 3 code changed,
 * 4 return fell back, 5 IRQ pump due on return; refusals by reason: 6 depth, 7 bail, 8 stop
 * address, 9 mod guest functions, 10 BIOS hook address, 11 span / trace, 12 not started, 13 pump. */
static uint64_t s_rr_dc_n[14];
/* RR_DC_DIAG=1: returns that fell back, by why (0 elsewhere, 1 proof failed, 2 other) and by caller kind
 * (main / overlay), with the most frequent places the callee left to instead of ra. */
static uint64_t s_rr_dc_fb[2][3];
static struct { uint32_t pc, ra; uint64_t n; } s_rr_dc_where[1024];
#define RR_DC_RARE static __attribute__((noinline, cold))   /* out of the calls' way */
RR_DC_RARE void rr_dc_fell(int ov, int why, uint32_t pc, uint32_t ra) {
    s_rr_dc_fb[ov][why]++;
    if (why != 0) return;
    uint32_t h = ((pc >> 2) * 2654435761u) >> 22;
    for (int k = 0; k < 8; k++, h = (h + 1) & 1023u) {
        if (s_rr_dc_where[h].n == 0) { s_rr_dc_where[h].pc = pc; s_rr_dc_where[h].ra = ra; }
        if (s_rr_dc_where[h].pc == pc) { s_rr_dc_where[h].n++; return; }
    }
}
static void rr_dc_fell_print(void) {
    fprintf(stderr, "rr-dc fell back: main elsewhere %llu proof %llu other %llu; overlay elsewhere %llu proof %llu other %llu; top:",
            (unsigned long long)s_rr_dc_fb[0][0], (unsigned long long)s_rr_dc_fb[0][1], (unsigned long long)s_rr_dc_fb[0][2],
            (unsigned long long)s_rr_dc_fb[1][0], (unsigned long long)s_rr_dc_fb[1][1], (unsigned long long)s_rr_dc_fb[1][2]);
    for (int t = 0; t < 12; t++) {
        int best = -1; for (int i = 0; i < 1024; i++) if (s_rr_dc_where[i].n && (best < 0 || s_rr_dc_where[i].n > s_rr_dc_where[best].n)) best = i;
        if (best < 0) break;
        fprintf(stderr, " %08X(ra %08X) %llu;", s_rr_dc_where[best].pc, s_rr_dc_where[best].ra, (unsigned long long)s_rr_dc_where[best].n);
        s_rr_dc_where[best].n = 0;
    }
    fprintf(stderr, "\n");
}
RR_DC_RARE void rr_dc_count(int k) {
    s_rr_dc_n[k]++;
    if (k != 0 && k != 2) return;
    const uint64_t t = s_rr_dc_n[0] + s_rr_dc_n[2];
    if (t == (1u << 16) || t == (1u << 20) || (t & 0x3FFFFFu) == 0u) {
        fprintf(stderr, "rr-dc: calls %llu, continued %llu, refused %llu, code changed %llu, fell back %llu, pump due %llu;"
                " refused by depth %llu, bail %llu, stop %llu, mods %llu, bios hook %llu, span/trace %llu, not started %llu, pump %llu\n",
                (unsigned long long)s_rr_dc_n[0], (unsigned long long)s_rr_dc_n[1], (unsigned long long)s_rr_dc_n[2],
                (unsigned long long)s_rr_dc_n[3], (unsigned long long)s_rr_dc_n[4], (unsigned long long)s_rr_dc_n[5],
                (unsigned long long)s_rr_dc_n[6], (unsigned long long)s_rr_dc_n[7], (unsigned long long)s_rr_dc_n[8],
                (unsigned long long)s_rr_dc_n[9], (unsigned long long)s_rr_dc_n[10], (unsigned long long)s_rr_dc_n[11],
                (unsigned long long)s_rr_dc_n[12], (unsigned long long)s_rr_dc_n[13]);
        if ((t & 0x3FFFFFu) == 0u) rr_dc_fell_print();
        fflush(stderr);
    }
}
/* The BIOS HLE hook (bios_hle.c bios_hle_dispatch, the only one; installed for call-HLE and for
 * fast boot's shell skip) acts on 0xA0 / 0xB0 / 0xC0 and the shell entry only: for any other
 * address it returns 0 and changes nothing. */
static inline int rr_dc_hook_quiet(uint32_t addr) {
    const uint32_t phys = addr & 0x1FFFFFFFu;
    return g_psx_bios_hle_hook == 0 || (phys > 0xC0u && phys != psx_bios_image.shell_entry_phys);
}
/* Nothing the dispatcher would do differently for this game-text address: no mod tier, no BIOS
 * hook action, no forced span or load/store trace, the game-start latch already set, no IRQ pump
 * due at a dirty_ram_dispatch exit (dirty_ram_dispatch: 4096 interpreted instructions since the last). */
static inline int rr_dc_plain(uint32_t addr) {
    return g_psx_mod_guest_functions == 0u && rr_dc_hook_quiet(addr) && s_span_hi == 0u &&
           s_lsf_frame_hi == 0u && fntrace_is_game_started() &&
           g_dirty_ram_insns_run - s_last_dirty_irq_pump_insns < 4096u;
}
RR_DC_RARE int rr_dc_reason(uint32_t target) {   /* diagnostics only */
    if (g_rr_dc_depth >= RR_DC_MAX_DEPTH) return 6;
    if (g_psx_call_bail) return 7;
    if (target == g_rr_tramp_stop) return 8;
    if (g_psx_mod_guest_functions) return 9;
    if (!rr_dc_hook_quiet(target)) return 10;
    if (s_span_hi || s_lsf_frame_hi) return 11;
    if (!fntrace_is_game_started()) return 12;
    return 13;
}
static inline void rr_dc_defer_end(void) {   /* psx_cyc_bb_defer_end (fast-include psx_cyc.h, RR_FAST_TIMING): the caller's frame ending */
    if (g_psx_cyc_bb_defer > 0) g_psx_cyc_bb_defer--;
    if (g_psx_cyc_bb_defer == 0 && (g_psx_cyc_batch != 0u || g_psx_cyc_local_acc != 0)) psx_cyc_batch_flush();
}
/* The dispatcher's call record (fntrace.c). Once the game has started (rr_dc_plain) it only fills
 * developer rings, at every direct call and return: off unless RR_FN_TRACE=1 (19 Dec 2026). */
static int s_rr_dc_trace = 0;
static inline void rr_dc_note(CPUState *cpu, uint32_t target) { if (__builtin_expect(s_rr_dc_trace, 0)) fntrace_record(cpu, target); }
RR_DC_RARE int rr_dc_start(void) {   /* the first call: settings */
    const char *e = getenv("RR_DIRECT_CALLS"), *d = getenv("RR_DC_DIAG");
    if (e && *e == '0') g_rr_dc_on = 0;
    s_rr_dc_diag = d && *d == '1'; s_rr_dc_init = 1;
    { const char *f = getenv("RR_FN_TRACE"), *l = getenv("PSX_FNTRACE_ALL"); s_rr_dc_trace = (f && *f == '1') || (l && *l && *l != '0') || getenv("PSX_FNTRACE_ARM"); }
    return g_rr_dc_on;
}
int rr_dc_enter(CPUState *cpu, uint32_t target) {
    if (__builtin_expect(!s_rr_dc_init, 0) && !rr_dc_start()) return 0;
    if (g_rr_dc_depth >= RR_DC_MAX_DEPTH || g_psx_call_bail || target == g_rr_tramp_stop || !rr_dc_plain(target)) {
        if (s_rr_dc_diag) { s_rr_dc_n[rr_dc_reason(target)]++; rr_dc_count(2); }
        return 0;
    }
    rr_dc_defer_end();
    psx_rfe_escape_check(cpu);              /* may unwind to the exception entry, as there */
    if (!rr_text_ok(target)) {              /* the dispatcher interprets the live bytes */
        g_psx_cyc_bb_defer++;               /* the caller's frame ends on the dispatcher's way */
        if (s_rr_dc_diag) rr_dc_count(3);
        return 0;
    }
    cpu->pc = 0u;                           /* the trampoline clears it before each dispatch */
    rr_dc_note(cpu, target);
    psx_check_interrupts_dispatch_entry(cpu, target);
    g_rr_dc_depth++;
    if (s_rr_dc_diag) rr_dc_count(0);
    return 1;
}
int rr_dc_leave(CPUState *cpu, uint32_t ra, int pgxp) {
    int go = 0;
    g_rr_dc_depth--;
    if (!rr_dc_plain(ra)) {                 /* e.g. the IRQ pump: the caller's exit does it */
        if (s_rr_dc_diag) rr_dc_count(5);
    } else {
        psx_rfe_escape_check(cpu);
        if (cpu->pc == ra && ra != g_rr_tramp_stop && !g_psx_call_bail &&
            (pgxp < 0 || pgxp == (g_rr_pgxp_full != 0)) && rr_text_ok(ra)) {
            cpu->pc = 0u;
            rr_dc_note(cpu, ra);
            psx_check_interrupts_dispatch_entry(cpu, ra);
            cpu->pc = ra;
            if (!psx_vsync_query_hle_try(cpu, ra)) { cpu->pc = 0u; go = 1; }
        }
        if (s_rr_dc_diag && !go) rr_dc_fell(0, cpu->pc != ra ? 0 : 2, cpu->pc, ra);
        if (s_rr_dc_diag) rr_dc_count(go ? 1 : 4);
    }
    g_psx_cyc_bb_defer++;   /* the return block's frame begins, or the caller's ends on the way out */
    return go;
}
/* Overlay addresses (transform_ov_unit): the dispatcher reaches them only through
 * dirty_ram_dispatch -> psx_overlay_dispatch, which runs the proved variant's function with
 * cpu->pc 0 and does no dispatch-entry interrupt check and no VSync hook. rr_ov_take
 * (overlays_static.c) is that proof with its counters. */
extern int rr_ov_take(uint32_t addr, void (*fn)(CPUState *));
/* After a split-piece jump: the entry's frame is over; the caller's frame ends on its way out. */
void rr_dc_jumped(void) { g_rr_dc_depth--; g_psx_cyc_bb_defer++; }
int rr_dc_enter_ov(CPUState *cpu, uint32_t target, void (*fn)(CPUState *)) {
    if (__builtin_expect(!s_rr_dc_init, 0) && !rr_dc_start()) return 0;
    if (g_rr_dc_depth >= RR_DC_MAX_DEPTH || g_psx_call_bail || target == g_rr_tramp_stop || !rr_dc_plain(target)) {
        if (s_rr_dc_diag) { s_rr_dc_n[rr_dc_reason(target)]++; rr_dc_count(2); }
        return 0;
    }
    rr_dc_defer_end();
    psx_rfe_escape_check(cpu);              /* may unwind to the exception entry, as there */
    if (!rr_ov_take(target, fn)) {           /* another occupant, or none: the dispatcher decides */
        g_psx_cyc_bb_defer++;
        if (s_rr_dc_diag) rr_dc_count(3);
        return 0;
    }
    cpu->pc = 0u;                           /* the trampoline clears it before each dispatch */
    rr_dc_note(cpu, target);
    g_rr_dc_depth++;
    if (s_rr_dc_diag) rr_dc_count(0);
    return 1;
}
int rr_dc_leave_ov(CPUState *cpu, uint32_t ra, void (*wrap)(CPUState *), int pgxp) {
    int go = 0;
    g_rr_dc_depth--;
    if (!rr_dc_plain(ra)) {
        if (s_rr_dc_diag) rr_dc_count(5);
    } else {
        psx_rfe_escape_check(cpu);
        if (cpu->pc == ra && ra != g_rr_tramp_stop && !g_psx_call_bail &&
            (pgxp < 0 || pgxp == (g_rr_pgxp_full != 0)) && rr_ov_take(ra, wrap)) {
            cpu->pc = 0u;
            rr_dc_note(cpu, ra);
            go = 1;                         /* the wrapper's work: cpu->pc = ra, the owner's switch */
        }
        if (s_rr_dc_diag && !go) rr_dc_fell(1, cpu->pc != ra ? 0 : (cpu->pc == ra && !g_psx_call_bail && ra != g_rr_tramp_stop ? 1 : 2), cpu->pc, ra);
        if (s_rr_dc_diag) rr_dc_count(go ? 1 : 4);
    }
    g_psx_cyc_bb_defer++;   /* the return block's frame begins, or the caller's ends on the way out */
    return go;
}
'''

def patch_interp(src):
    for need in ('static uint64_t s_last_dirty_irq_pump_insns', 'static uint32_t s_span_lo, s_span_hi;',
                 'static uint32_t s_lsf_frame_lo = 0, s_lsf_frame_hi = 0;', '#include "fntrace.h"',
                 'if (gap >= 4096u) {'):
        if need not in src: raise RuntimeError(f'direct_calls: interpreter changed ({need}); review the helpers')
    return src + HELPERS

if __name__ == '__main__':
    if sys.argv[1] == '--interp':   # --interp <dirty_ram_interp_guarded.c> <output.c>
        src = pathlib.Path(sys.argv[2]).read_text(encoding='utf-8')
        pathlib.Path(sys.argv[3]).write_bytes(patch_interp(src).encode('utf-8'))
    else:
        raise SystemExit('usage: direct_calls.py --interp <in.c> <out.c>')
