"""Fast-timing include profile for the *generated game code* only.

The pinned framework charges every recompiled instruction with a Beetle-exact
R3000A model (load-delay interlocks, I-cache fills, mult/div and GTE stalls)
and calls a debug hook at every basic block. That keeps the game at PS1 CPU
speed, which is what held races at ~20 fps. This profile is used only when
compiling generated game/overlay translation units (-DRR_FAST_TIMING=1 with a
patched copy of runtime/include first on the include path).

While g_rr_fast_on is set (race_timing.py psx_cycles.c recipe; on during races):
* each instruction charges 1/g_rr_fast_div guest cycle, so a frame's CPU work
  takes a small fraction of a VBlank and the game's own vblank-paced loop
  (swap at 0x8001B700, wait at 0x8001C408) decides the cadence;
* main-RAM loads read RAM directly; MMIO/scratchpad keep the faithful path;
* I-cache, mult/div and GTE completion stalls are not modelled.
While g_rr_fast_lean is also set (RR_PERF not 0), host cost is cut further:
* block edges skip the full interrupt check when nothing can be delivered
  (FAST_EDGE below; repeats at one PC still feed the idle-loop detector);
* main-RAM and scratchpad loads are inline; psx_cyc_step is not called;
* stores go through memory_fast.py's lean path (interrupt_edges.py).
While it is clear (menus, CD loading) the stock model runs unchanged.
In both modes the per-block debug hook runs only at the PCs the PC adapters
observe, and the PGXP value-tracking hooks run only while Texture correction
is Full (PGXP_GATED below). Devices (VBlank, timers, CD, SPU, DMA) always keep real timing.
Struct layouts are untouched, so these objects link with the normal
debug-tools runtime.
"""
import pathlib, re, shutil, sys
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import direct_calls   # calls between the game's compiled functions without the dispatcher
import wide_riders

# PCs the independent adapters observe through debug_server_cyc_observe
# (taunt_voices.cpp voice_observe: taunt-block handler 0x8001A0C0, speech request,
# voice allocation; rider_enhancements.cpp/native_ui.cpp text spans,
# native_ui.cpp frontend picture pacing at the picture player 0x800627BC and its
# per-track loop head 0x80062824; picture rectangles at 0x80062AB0/0x80062C00;
# native_ui.cpp widescreen horizon in the race overlay: window update 0x80065174,
# streamed window 0x800656A8, panorama builder 0x800645AC/0x80064834/0x80064B74,
# split-screen sprite row 0x80064ED8; the builder's panorama-decode wait bound
# 0x80064588 and its give-up path 0x800647F0).
# 120 FPS races (race_timing.py rr_hz2_observe): VBlank handler 0x8001B700, its
# fade call 0x80019990 and return points 0x8001B818/0x8001B840, race frame start
# 0x8001CD5C, physics step users 0x8008AB00 (race overlay) and 0x80012594,
# pad-counter reset 0x8001C44C/0x8001C454, RequestSwap 0x8001C3F4 (RR_FPS_TRACE).
# Demo courses (demo_courses.cpp demo_observe): the best-run split reads by race
# id in the race-init overlay 0x80060468/0x80060470 to 0x8006056C and the race
# overlay 0x80063824 to 0x80063888.
# Rider look showroom (showroom.cpp showroom_observe): the race frame start above,
# the race overlay's object draw 0x80067AC4 and its return block 0x80068438 (the
# other riders hidden), view draw 0x800C8B24 (camera),
# its HUD draw 0x800C8CD4.
# Finish line (route_test.cpp / Wanted): the race overlay's per-player done check 0x800B9574 (v0 = this
# human's done bit: race record +0x28 finished, or status +0x27 >= 248 out) feeds the end check 0x800B95AC.
# Wanted's race HUD (solo_modes.cpp hud_enter): the race HUD's entry 0x8005E848.
# Big Game's owned bike (solo_modes.cpp solo_observe): the race loader's name for the file of a bike's numbers 0x8006611C.
# Rider part colours (rider_enhancements.cpp parts_draw): DrawOTag 0x80048DB4, the view's
# riders already in the primitive ring, not yet sent.
# HUD bar colours (rider_enhancements.cpp bar_colours): the blocks of the race overlay's six reads of its bar colour
# table 0x800CC698 (player 0x80060F8C, 0x80061158, 0x8006127C; opponent 0x800618FC, 0x80061A34, 0x80061BF8).
WATCHED_PCS = [0x80022110, 0x8002578C, 0x80025DB0, 0x800670E8, 0x80068AD0, 0x800265FC, 0x8001A0C0, 0x8001AD30, 0x8001F174, 0x8001F2D4, 0x8002CDC8, 0x8002D058, 0x8002D078, 0x800627BC, 0x80062824,
               0x80062AB0, 0x80062C00, 0x80065174, 0x800656A8, 0x800645AC, 0x80064834, 0x80064B74, 0x80064ED8,
               0x80064588, 0x800647F0,
               0x8001B700, 0x80019990, 0x8001B818, 0x8001B840, 0x8001CD5C, 0x8008AB00, 0x80012594, 0x8001C44C,
               0x8001C454, 0x8001C3F4,
               0x80060468, 0x80060470, 0x8006056C, 0x80063824, 0x80063888,
               0x80067AC4, 0x80068438, 0x80068468, 0x80068C6C, 0x80068CF8, 0x800C8B24, 0x800C8CD4, 0x800B95AC, 0x800B9574,
               0x8005E848, 0x8006611C, 0x80048DB4,
               0x80060F8C, 0x80061158, 0x8006127C, 0x800618FC, 0x80061A34, 0x80061BF8,
               0x800131DC, 0x800356D4, 0x80035958, 0x80035E30, 0x80067EA0, 0x80067EC0, 0x8007B484, 0x8007B818,
               0x8008CDF4, 0x800A2630, 0x800A2448, 0x800A27B4, 0x800A25B8]   # split screen matches solo (pc_services.cpp)

# Updates (20 Dec 2026): the list is compiled into every game code unit, so one new address made every player
# compile all of the game code again. Units written by split_units name only the addresses they hold
# (RR_WATCHED, watched_here); a new hook then recompiles just the units it is in, the rest come from ccache.
_SITE = re.compile(r'cyc_observe\(0x([0-9A-Fa-f]{8})u?\)')

def watched_test(pcs):
    return ' || '.join(f'(pc) == 0x{p:08X}u' for p in pcs) or '0'

def watched_here(src):
    here = {int(m, 16) for m in _SITE.findall(src)}
    return f'#define RR_WATCHED(pc) ({watched_test([p for p in WATCHED_PCS if p in here])})\n'

def _sub(src, old, new, name):
    if src.count(old) != 1:
        raise RuntimeError(f'fast_timing/{name}: expected one match for {old[:70]!r}, found {src.count(old)}')
    return src.replace(old, new)

FAST_CORE = r'''
/* ---- RR_FAST_TIMING (RoadRashJailbreak/tools/fast_timing.py) ---- */
extern int      g_rr_fast_on;    /* race gate (psx_cycles.c) */
extern uint32_t g_rr_fast_raw;   /* instructions not yet charged */
extern uint32_t g_rr_fast_div;   /* instructions per guest cycle */
static inline __attribute__((always_inline)) void rr_fast_tick(void) {
    uint32_t r = g_rr_fast_raw + 1u;
    if (r >= g_rr_fast_div) { g_rr_fast_raw = 0u; psx_cyc_charge(1u); }
    else g_rr_fast_raw = r;
}
'''

def patch_psx_cyc(src):
    src = _sub(src,
        "static inline void psx_cyc_step(CPUState* cpu, uint32_t reg_mask) {\n"
        "    psx_cyc_base(cpu);\n",
        FAST_CORE +
        "static inline void psx_cyc_step(CPUState* cpu, uint32_t reg_mask) {\n"
        "#ifdef RR_FAST_TIMING\n"
        "    if (__builtin_expect(g_rr_fast_on, 1)) return;   /* charged per block (psx_slice_block) */\n"
        "#endif\n"
        "    psx_cyc_base(cpu);\n", 'psx_cyc.h')
    for width, ctype in (('word', 'uint32_t'), ('half', 'uint16_t')):
        head = (f"static inline {ctype} psx_cyc_load_{width}(CPUState* cpu, uint32_t addr,\n"
                f"                                          uint32_t rt, uint32_t reg_mask) {{\n"
                f"#ifdef PSX_ENABLE_BLOCK_CYCLES\n"
                f"    uint32_t phys = addr & 0x1FFFFFFFu;\n"
                f"    if (g_ls_mode == 0 && !g_ds_recording && phys < 0x00800000u) {{\n")
        src = _sub(src, head, head +
            "#ifdef RR_FAST_TIMING\n"
            "        if (__builtin_expect(g_rr_fast_on, 1)) {\n"
            f"            {ctype} value;\n"
            "            memcpy(&value, g_psx_ram + (phys & g_psx_ram_mask), sizeof(value));\n"
            "            return value;\n"
            "        }\n"
            "#endif\n", 'psx_cyc.h')
    # Loads: a small always-inline front for main RAM and the scratchpad (the
    # stock helpers are too large to inline, so every load was a call). Other
    # addresses (MMIO, BIOS ROM, mod arenas) keep the faithful charged path.
    src = _sub(src,
        "extern uint8_t psx_cyc_load_byte(CPUState* cpu, uint32_t addr, uint32_t rt, uint32_t reg_mask);\n",
        "extern uint8_t psx_cyc_load_byte(CPUState* cpu, uint32_t addr, uint32_t rt, uint32_t reg_mask);\n"
        "#if defined(RR_FAST_TIMING) && !defined(PSX_OVERLAY_DLL_BUILD)\n"
        "extern uint8_t *g_rr_scratch;   /* scratchpad backing (race_timing.py) */\n"
        "extern int g_rr_fast_lean;      /* fast timing on and RR_PERF not 0 (race_timing.py) */\n"
        "static inline __attribute__((always_inline)) const uint8_t *rr_fast_load_ptr(uint32_t addr, uint32_t width) {\n"
        "    if (!__builtin_expect(g_rr_fast_lean, 1) || g_ls_mode != 0 || g_ds_recording) return 0;\n"
        "    uint32_t phys = addr & 0x1FFFFFFFu;\n"
        "    if (phys < 0x00800000u) return g_psx_ram + (phys & g_psx_ram_mask);\n"
        "    if (phys - 0x1F800000u <= 0x400u - width) return g_rr_scratch + (phys - 0x1F800000u);\n"
        "    return 0;\n"
        "}\n"
        "static inline __attribute__((always_inline)) uint32_t rr_fast_load_word(CPUState* cpu, uint32_t addr, uint32_t rt, uint32_t reg_mask) {\n"
        "    const uint8_t *p = rr_fast_load_ptr(addr, 4u);\n"
        "    if (__builtin_expect(p != 0, 1)) { uint32_t v; memcpy(&v, p, 4); return v; }\n"
        "    return psx_cyc_load_word(cpu, addr, rt, reg_mask);\n"
        "}\n"
        "static inline __attribute__((always_inline)) uint16_t rr_fast_load_half(CPUState* cpu, uint32_t addr, uint32_t rt, uint32_t reg_mask) {\n"
        "    const uint8_t *p = rr_fast_load_ptr(addr, 2u);\n"
        "    if (__builtin_expect(p != 0, 1)) { uint16_t v; memcpy(&v, p, 2); return v; }\n"
        "    return psx_cyc_load_half(cpu, addr, rt, reg_mask);\n"
        "}\n"
        "static inline __attribute__((always_inline)) uint8_t rr_fast_load_byte(CPUState* cpu, uint32_t addr, uint32_t rt, uint32_t reg_mask) {\n"
        "    const uint8_t *p = rr_fast_load_ptr(addr, 1u);\n"
        "    if (__builtin_expect(p != 0, 1)) return *p;\n"
        "    return psx_cyc_load_byte(cpu, addr, rt, reg_mask);\n"
        "}\n"
        "#define psx_cyc_load_word(c, a, r, m) rr_fast_load_word((c), (a), (r), (m))\n"
        "#define psx_cyc_load_half(c, a, r, m) rr_fast_load_half((c), (a), (r), (m))\n"
        "#define psx_cyc_load_byte(c, a, r, m) rr_fast_load_byte((c), (a), (r), (m))\n"
        "/* psx_cyc_step returns at once in fast mode, but it is too large to inline,\n"
        " * so test the gate here instead of paying a call per instruction. */\n"
        "#define psx_cyc_step(c, m) do { if (!__builtin_expect(g_rr_fast_lean, 1)) (psx_cyc_step)((c), (m)); } while (0)\n"
        "#endif\n", 'psx_cyc.h')
    # Block edges and function exits flush the load-charge batch; it is almost
    # always empty, so test that inline (same early-outs as psx_cyc_batch_flush).
    tail = "#define psx_cyc_step(c, m) do { if (!__builtin_expect(g_rr_fast_lean, 1)) (psx_cyc_step)((c), (m)); } while (0)\n"
    src = _sub(src, tail, tail + LEAN_CYC, 'psx_cyc.h')
    for name in ('psx_cyc_bb_defer_end', 'psx_cyc_bb_defer_flush'):
        old = {'psx_cyc_bb_defer_end':
                   "static inline void psx_cyc_bb_defer_end(void) {\n"
                   "    if (g_psx_cyc_bb_defer > 0) g_psx_cyc_bb_defer--;\n"
                   "    if (g_psx_cyc_bb_defer == 0) psx_cyc_batch_flush();\n"
                   "}\n",
               'psx_cyc_bb_defer_flush':
                   "static inline void psx_cyc_bb_defer_flush(void) { psx_cyc_batch_flush(); }\n"}[name]
        new = old.replace("psx_cyc_batch_flush();",
                          "{\n#ifdef RR_FAST_TIMING\n"
                          "        if (g_psx_cyc_batch != 0u || g_psx_cyc_local_acc != 0)\n"
                          "#endif\n"
                          "        psx_cyc_batch_flush(); }")
        src = _sub(src, old, new, 'psx_cyc.h')
    return src

# Block edges: generated code calls psx_check_interrupts_at at every branch and
# return (~300k times a frame in a 16-rider pile-up). While fast timing is on and
# nothing can be delivered -- no unmasked I_STAT bit, no COP0 software
# interrupt, not in an exception handler, no deferred thread switch, no pending
# load-charge batch -- the full check only feeds the idle-loop detector and runs
# periodic host maintenance. The detector only acts on consecutive checks at the
# SAME PC with no guest store or MMIO access in between, so those repeats (and
# every 256th edge, for maintenance) still take the full path; everything else
# returns inline. interrupt_edges.py exports the two interrupts.c flags.
# LOOP_NOTE (6 Dec 2026): the idle detector (race_timing.c psx_idle_note_check)
# needs one check per loop pass at the same PC. A one-branch poll loop gets that
# from the same-PC rule above, but a wait loop with several branches never
# repeats a PC from one edge to the next, so it was only seen at the 256th-edge
# check, at a different PC each time. Road Rash's GPU packet allocator waits for
# a free buffer in such a loop (0x80021D34, six branches a pass), about 13% of
# the emulation thread at max settings. A back edge (target at or before the
# branching block: pc <= the previous edge PC) whose pass changed no memory and
# made no MMIO access now feeds the detector from the lean path itself
# (rr_idle_note_lean), not through the full check, so the check pattern, and
# with it guest timing, stays that of a skip-off run; a loop whose registers
# progress gets 31 passes of cooldown (g_rr_loop_cool). The detector's
# evidence is unchanged; the skip is exact (race_timing.py EXACT_SKIP).
# The same cooldown (29 Dec 2026) keeps a one-branch loop that only reads, and is not a wait, off the full path.
FAST_EDGE = r'''
#if defined(RR_FAST_TIMING) && !defined(PSX_OVERLAY_DLL_BUILD)
/* ---- RR fast block edge (RoadRashJailbreak/tools/fast_timing.py) ---- */
#include "cpu_state.h"
extern int      g_rr_fast_lean;                      /* race_timing.py */
extern const int *const g_rr_in_exception;           /* interrupt_edges.py */
extern const int *const g_rr_defer_switch_pending;
extern uint32_t i_stat, i_mask;
extern uint32_t g_psx_cyc_batch;
extern int      g_ls_suppress_record;
extern uint64_t g_guest_store_count, g_mmio_access_count;
extern uint32_t g_rr_edge_pc, g_rr_edge_budget;      /* race_timing.py */
extern uint64_t g_rr_edge_stores, g_rr_edge_mmio;
extern int      g_idle_skip_enabled;                 /* race_timing.c */
extern uint64_t g_rr_store_changes;                  /* memory_fast.py */
extern uint32_t g_rr_loop_pc, g_rr_loop_cool;        /* race_timing.py */
extern uint64_t g_rr_loop_changes, g_rr_loop_mmio;
extern void     rr_idle_note_lean(CPUState *cpu, uint32_t pc);   /* race_timing.py */
static inline __attribute__((always_inline)) void rr_fast_check_interrupts_at(CPUState *cpu, uint32_t pc) {
    const uint64_t stores = g_guest_store_count, mmio = g_mmio_access_count;
    int rr_loop_note = 0;
    if (pc <= g_rr_edge_pc && g_idle_skip_enabled > 0) {
        /* Loop back edge (target at or before the block that branches): if the
         * last pass changed no memory and touched no MMIO, the idle detector
         * sees this edge as one check per pass (LOOP_NOTE). */
        const uint64_t changes = g_rr_store_changes;
        if (pc == g_rr_loop_pc && changes == g_rr_loop_changes && mmio == g_rr_loop_mmio) {
            if (g_rr_loop_cool != 0u) g_rr_loop_cool--; else rr_loop_note = 1;
        }
        g_rr_loop_pc = pc; g_rr_loop_changes = changes; g_rr_loop_mmio = mmio;
    }
    if (__builtin_expect(g_rr_fast_lean, 1) && (i_stat & i_mask) == 0u &&
        (cpu->cop0[13] & cpu->cop0[12] & 0x300u) == 0u &&
        !*g_rr_in_exception && !*g_rr_defer_switch_pending &&
        g_psx_cyc_batch == 0u && g_ls_suppress_record == 0 &&
        (pc != g_rr_edge_pc || stores != g_rr_edge_stores || mmio != g_rr_edge_mmio || g_rr_loop_cool != 0u) &&
        --g_rr_edge_budget != 0u) {
        g_rr_edge_pc = pc; g_rr_edge_stores = stores; g_rr_edge_mmio = mmio;
        if (__builtin_expect(rr_loop_note, 0)) rr_idle_note_lean(cpu, pc);
        return;
    }
    g_rr_edge_budget = 256u;
    (psx_check_interrupts_at)(cpu, pc);
    g_rr_edge_pc = pc; g_rr_edge_stores = g_guest_store_count; g_rr_edge_mmio = g_mmio_access_count;
}
#define psx_check_interrupts_at(cpu, pc) rr_fast_check_interrupts_at((cpu), (pc))
/* Race-only copies (make_lean): the same edge; 1 once the race switch went off. */
extern int g_rr_lean_code;
static inline __attribute__((always_inline)) int rr_lean_edge(CPUState *cpu, uint32_t pc) {
    rr_fast_check_interrupts_at(cpu, pc);
    return __builtin_expect(!g_rr_lean_code, 0);
}
#endif
'''

def patch_interrupts(src):
    tail = "#ifdef __cplusplus\n}\n#endif\n\n#endif /* PSXRECOMP_INTERRUPTS_H */"
    return _sub(src, tail, FAST_EDGE + direct_calls.INLINE + tail, 'interrupts.h')

def patch_icache(src):
    return _sub(src,
        "void psx_icache_fetch_miss(CPUState *cpu, uint32_t addr);\n",
        "void psx_icache_fetch_miss(CPUState *cpu, uint32_t addr);\n"
        "#ifdef RR_FAST_TIMING\n"
        "extern int g_rr_fast_on;\n"
        "#define psx_icache_fetch(cpu, addr) do { if (!g_rr_fast_on) (psx_icache_fetch)((cpu), (addr)); } while (0)\n"
        "#endif\n", 'psx_icache.h')

def patch_cpu_state(src):
    src = _sub(src,
        "extern uint32_t psx_mult_latency_u(uint32_t rs);   /* MULTU (unsigned) */\n",
        "extern uint32_t psx_mult_latency_u(uint32_t rs);   /* MULTU (unsigned) */\n"
        "#ifdef RR_FAST_TIMING\n"
        "extern int g_rr_fast_on;\n"
        "#define psx_muldiv_set(cpu, latency) do { if (!g_rr_fast_on) (psx_muldiv_set)((cpu), (latency)); } while (0)\n"
        "#define psx_muldiv_stall(cpu) do { if (!g_rr_fast_on) (psx_muldiv_stall)(cpu); } while (0)\n"
        "#endif\n", 'cpu_state.h')
    src = _sub(src,
        "extern uint32_t psx_gte_cmd_latency(uint32_t cmd);  /* cost-1 for the 6-bit op  */\n",
        "extern uint32_t psx_gte_cmd_latency(uint32_t cmd);  /* cost-1 for the 6-bit op  */\n"
        "#ifdef RR_FAST_TIMING\n"
        "#define psx_gte_stall(cpu) do { if (!g_rr_fast_on) (psx_gte_stall)(cpu); } while (0)\n"
        "#define psx_gte_read(cpu, rt) do { if (!g_rr_fast_on) (psx_gte_read)((cpu), (rt)); } while (0)\n"
        "#endif\n", 'cpu_state.h')
    # Per-block charge: every compiled block leader calls psx_slice_block with
    # the block's cycle count, so fast timing accumulates that instead of
    # ticking per instruction; rr_fast_flush (race_timing.py) converts the raw
    # count to guest cycles every 64 or so.
    src = _sub(src,
        "static inline int psx_slice_block(CPUState* cpu, uint32_t block_addr, uint32_t bcyc, int side_effects) {\n"
        "    if (!g_psx_precise_slice) return 0;\n",
        "#ifdef RR_FAST_TIMING\n"
        "extern int g_rr_fast_on;\n"
        "extern uint32_t g_rr_fast_raw;\n"
        "void rr_fast_flush(void);\n"
        "#endif\n"
        "static inline int psx_slice_block(CPUState* cpu, uint32_t block_addr, uint32_t bcyc, int side_effects) {\n"
        "#ifdef RR_FAST_TIMING\n"
        "    if (__builtin_expect(g_rr_fast_on, 1) && (g_rr_fast_raw += bcyc) >= 64u) rr_fast_flush();\n"
        "#endif\n"
        "    if (!g_psx_precise_slice) return 0;\n", 'cpu_state.h')
    src = _sub(src,
        "#endif /* PSXRECOMP_CPU_STATE_H */",
        "#if defined(RR_FAST_TIMING) && !defined(PSX_NO_DEBUG_TOOLS)\n"
        "/* Per-block debug observation only where an adapter listens; every site\n"
        " * passes a constant, so all other blocks fold to nothing. */\n"
        "#ifndef RR_WATCHED   /* game code units name their own (fast_timing.py watched_here) */\n"
        f"#define RR_WATCHED(pc) ({watched_test(WATCHED_PCS)})\n"
        "#endif\n"
        "void rr_cyc_observe_watch(uint32_t pc);\n"
        "static inline void rr_cyc_observe_filter(uint32_t pc) {\n"
        "    if (RR_WATCHED(pc)) rr_cyc_observe_watch(pc);\n"
        "}\n"
        "#define debug_server_cyc_observe(pc) rr_cyc_observe_filter(pc)\n"
        "#ifndef __cplusplus\n"
        "/* A routine's entry: the crash report's list of the last 64 and the recursion guard, in line. Anything else (another\n"
        " * stack, the guard's line passed, a developer log on) takes the whole function, which sets the two bounds\n"
        " * (debug_server_release.py rr_entry_quiet). */\n"
        "extern uintptr_t g_rr_stack_line, g_rr_stack_span;\n"
        "extern uint32_t g_psx_recent_fn[64], g_psx_recent_fn_i;\n"
        "extern volatile uint32_t g_psx_last_fn_entry;\n"
        "extern void debug_server_log_call_entry(uint32_t func_addr);\n"
        "static inline __attribute__((always_inline)) void rr_fn_entry(uint32_t func_addr) {\n"
        "    char at;\n"
        "    if (__builtin_expect((uintptr_t)&at - g_rr_stack_line < g_rr_stack_span, 1)) {\n"
        "        g_psx_last_fn_entry = func_addr; g_psx_recent_fn[g_psx_recent_fn_i++ & 63u] = func_addr;\n"
        "    } else debug_server_log_call_entry(func_addr);\n"
        "}\n"
        "#define debug_server_log_call_entry(a) rr_fn_entry(a)\n"
        "#endif\n"
        "#endif\n"
        "#endif /* PSXRECOMP_CPU_STATE_H */", 'cpu_state.h')
    return src

# Texture correction "Full" (PROGRESS-0.15-geometry-correction.md). The recompiler writes a
# PGXP_*() hook after every load, store, ALU op, mult/div and COP2 transfer of the generated
# game code; the framework expands them to calls only in its -DPSX_PGXP=1 flavour and to
# nothing otherwise. Under fast timing, hooks everywhere cost 60% of the emulation (Full could
# not hold 60 FPS) and even a not-taken test at every site cost 30%. So only the functions on
# the vertex path keep them: every function with a GTE transfer, plus every function whose
# stores carried a projected vertex when all sites were hooked (pgxp_store_ring, slots 2 and 7;
# work/claude/geo_ring.py). Each of those is compiled twice (split_vertex_path): the plain
# function, with one test of g_rr_pgxp_full (pc_services.cpp, on while Texture correction is
# Full) at its entry, and a copy NAME__rr_pgxp whose hooks are real calls. A test inside the
# hot render functions cost On 15%; this costs one branch per call. Everywhere else the hooks
# compile to nothing, as before. The interpreters call the hooks directly in every build, as
# before. Addresses are the game's own function entry points (any overlay).
PGXP_FULL_FUNCS = [
    0x8001034C, 0x80010438, 0x800104C8, 0x80010550, 0x800105CC, 0x80010600, 0x80010624, 0x8001064C, 0x800106B4, 0x800220A4,
    0x800251E4, 0x80025EE0, 0x80026960, 0x80028C78, 0x80028E8C, 0x8002926C, 0x800295AC, 0x8002B878, 0x8002BAE8, 0x8002BE14,
    0x8002C4F8, 0x8002E080, 0x8002E14C, 0x8002E388, 0x8002E468, 0x8002E698, 0x80035040, 0x800351EC, 0x8003FA40, 0x8004CEEC,
    0x8004CF74, 0x8004D154, 0x8004D184, 0x8004D1A4, 0x8004D1B4, 0x8004D1E4, 0x8005D63C, 0x80063908, 0x8006396C, 0x80063A20,
    0x80063B90, 0x800644F4, 0x80064610, 0x800647E4, 0x800649BC, 0x80064B9C, 0x80066B98, 0x80067064, 0x80067AC4, 0x80068468,
    0x8006929C, 0x80069394, 0x80069440, 0x80069618, 0x800696B8, 0x80069784, 0x8006982C, 0x80069A8C, 0x80069B8C, 0x80069C60,
    0x80069CF0, 0x80069DEC, 0x80069FF0, 0x8006A0C8, 0x8006A25C, 0x8006A390, 0x8006A518, 0x8006A630, 0x8006A8FC, 0x8006AD20,
    0x8006AD4C, 0x8006B03C, 0x8006B75C, 0x8006C770, 0x8006C888, 0x8006CE60, 0x8006D10C, 0x8006D174, 0x8006D350, 0x8006D658,
    0x8006DB5C, 0x8006DC20, 0x8006DE5C, 0x8006E008, 0x8006E3BC, 0x8006E400, 0x8006E474, 0x8006E7A4, 0x8006E894, 0x8006E8FC,
    0x8006ECDC, 0x8006EF30, 0x8006F0B8, 0x8006F4A0, 0x8006F5D0, 0x8006F764, 0x8006F9A4, 0x800706A4, 0x80071D24, 0x8007AC04,
    0x8007B840, 0x8007EA64, 0x8007EC30, 0x8007FA4C, 0x80080B10, 0x80080D1C, 0x80081D7C, 0x8008F404, 0x8008F754, 0x80091468,
    0x80096564, 0x80097BCC, 0x8009989C, 0x8009BB48, 0x800A13D4, 0x800A2A64, 0x800A3CBC, 0x800A3F14, 0x800A966C, 0x800A9868,
    0x800AC958, 0x800B1978, 0x800BC618, 0x800CA564]

PGXP_SUFFIX = '__rr_pgxp'
PGXP_GATED = r'''#elif defined(RR_FAST_TIMING) && !defined(PSX_OVERLAY_DLL_BUILD)
/* ---- RR vertex-path PGXP hooks (RoadRashJailbreak/tools/fast_timing.py) ---- */
extern int g_rr_pgxp_full;   /* Texture correction Full (pc_services.cpp) */
/* Real calls only in the NAME__rr_pgxp copies (split_vertex_path); the test folds at compile time. */
static inline __attribute__((always_inline)) int rr_pgxp_copy(const char *f, unsigned long n) {
    const unsigned long k = sizeof("@SUFFIX@") - 1u;
    if (n < k + 1u) return 0;
    for (unsigned long i = 0; i < k; i++) if (f[n - 1u - k + i] != "@SUFFIX@"[i]) return 0;
    return 1;
}
#define RR_PGXP_GATE(call)                       (rr_pgxp_copy(__func__, sizeof(__func__)) ? (call) : (void)0)
/* Memory tier only (6 Dec 2026, low-end PCs): the copies run the engine with cpu mode off
 * (pc_services.cpp apply_correction), where a projected vertex travels only through GTE
 * transfers, word / half loads and stores and register moves. Measured in a 16-rider race:
 * cpu mode off kept 99.8% of triangles precise, the same as on, at the same cost: the cost is
 * the call after every instruction. So only the move idioms keep an ALU hook; shifts, add /
 * subtract, immediates, masks (AND/OR/XOR/NOR and their immediates: 99.85% precise without
 * them, 12% less game work), LUI, compares, HI / LO moves, mult / div and byte loads / stores
 * compile to nothing (~55% of the sites, most of the calls). A register or word they change
 * keeps its old shadow, keyed by the old value: every use validates the shadow against the
 * actual value (pgxp.cpp pv_validate), so it drops out there, as the skipped reset would have
 * dropped it. Max settings, Jail Break race: game work 16 -> 9.3 ms (Linux test build).
 * The test folds at compile time. */
static inline __attribute__((always_inline)) int rr_pgxp_alu_kept(unsigned int w) {
    const unsigned int op = w >> 26, fu = w & 63u, rs = (w >> 21) & 31u, rt = (w >> 16) & 31u;
    if (op == 0u) return ((fu == 0x20u || fu == 0x21u || fu == 0x25u) && (rs == 0u || rt == 0u))   /* move idioms  */
                         || ((fu == 0x22u || fu == 0x23u) && rt == 0u);
    return (op == 0x08u || op == 0x09u) && (w & 0xFFFFu) == 0u;                                /* ADDIU rt,rs,0 */
}
static inline __attribute__((always_inline)) int rr_pgxp_mem_kept(unsigned int w) {
    const unsigned int op = w >> 26; return op != 0x20u && op != 0x24u && op != 0x28u;      /* not LB/LBU/SB */
}
#define PGXP_LOAD(instr, addr, val)              RR_PGXP_GATE(rr_pgxp_mem_kept(instr) ? psx_pgxp_load(cpu, (instr), (addr), (val)) : (void)0)
#define PGXP_STORE(instr, addr, val)             RR_PGXP_GATE(rr_pgxp_mem_kept(instr) ? psx_pgxp_store(cpu, (instr), (addr), (val)) : (void)0)
#define PGXP_ALU(instr, res, s1, s2)             RR_PGXP_GATE(rr_pgxp_alu_kept(instr) ? psx_pgxp_alu(cpu, (instr), (res), (s1), (s2)) : (void)0)
#define PGXP_MULDIV(instr, hi, lo, s1, s2)       RR_PGXP_GATE(0 ? psx_pgxp_muldiv(cpu, (instr), (hi), (lo), (s1), (s2)) : (void)0)
#define PGXP_COP2(instr, val, addr)              RR_PGXP_GATE(psx_pgxp_cop2(cpu, (instr), (val), (addr)))
#else
'''

def patch_pgxp_hooks(src):
    return _sub(src, "#else\n#define PGXP_LOAD(instr, addr, val)              ((void)0)\n",
                PGXP_GATED.replace('@SUFFIX@', PGXP_SUFFIX) +
                "#define PGXP_LOAD(instr, addr, val)              ((void)0)\n", 'pgxp_hooks.h')

# Race-only copies (19 Dec 2026, PROGRESS-0.15-lowend.md). 30 functions do 73% of the game code's own
# work in a race, and every instruction of them re-read the race switch from memory (2,500 tests in
# 0x800251E4 alone), with the stock-timing path behind each one keeping the compiler from holding
# guest registers across instructions. Each LEAN_FUNCS function (and its hooked copy) is compiled once
# more with the switch known to be on: NAME__rr_lean / NAME__rr_lean__rr_pgxp. Same instructions, same
# per-block charge, same edge checks, so guest timing is the same. The switch is tested at entry and at
# every block edge; when it goes off the copy carries on in the normal function at that block.
# 29 Dec 2026: those 36 were half of the game code's work, not 73%, in a race of 16, 48 or 100 riders (most of all with 100,
# which did not exist then). These are the routines sampled in all three, the most work for the least code first: 90%.
LEAN_FUNCS = {
    0x80010028, 0x8001005C, 0x8001034C, 0x800104C8, 0x8001064C, 0x80012524, 0x8001298C, 0x80013110, 0x800131D0, 0x800131EC,
    0x80013204, 0x80013294, 0x800138E8, 0x80015860, 0x800179D8, 0x80018E54, 0x80018FAC, 0x8001C408, 0x8001E0B4, 0x8001F874,
    0x8001FC90, 0x8001FCB0, 0x8001FD24, 0x8001FE80, 0x8001FF3C, 0x80020018, 0x80021994, 0x800220A4, 0x8002379C, 0x800237B8,
    0x80023900, 0x80023A18, 0x800243EC, 0x800251E4, 0x8002823C, 0x8002CDC8, 0x8002DE40, 0x8002DEC8, 0x8002E570, 0x8002E698,
    0x8002E704, 0x8002E810, 0x8002EAD8, 0x8002EE50, 0x8002F128, 0x80030410, 0x80030500, 0x80030530, 0x800305EC, 0x800305F0,
    0x80030E58, 0x80032D24, 0x80033198, 0x80035040, 0x800351EC, 0x800358C0, 0x80035958, 0x800363F8, 0x80036424, 0x80036438,
    0x8003662C, 0x80036800, 0x8003697C, 0x80036B14, 0x8003701C, 0x80037104, 0x80037338, 0x80037450, 0x80037538, 0x80037A30,
    0x800386DC, 0x800394F0, 0x80039A08, 0x80039A38, 0x80039C90, 0x80039CFC, 0x80039DFC, 0x80039F68, 0x8003A5F4, 0x8003A9D8,
    0x8003AE24, 0x8003AF9C, 0x8003B1C4, 0x8003B4B0, 0x8003B4CC, 0x8003B4D4, 0x8003B520, 0x8003B61C, 0x8003B8F4, 0x8003B96C,
    0x8003DCB8, 0x8003DCC4, 0x8003DDB0, 0x8003DE28, 0x8003DF54, 0x8003DFF4, 0x8003E150, 0x8003E67C, 0x8003EF34, 0x8003F408,
    0x8003F428, 0x80040AA8, 0x80040B10, 0x800410F8, 0x800411E8, 0x800413F8, 0x80041670, 0x80041700, 0x8004237C, 0x80042500,
    0x80042E7C, 0x80043C74, 0x80043C94, 0x80044934, 0x800467F4, 0x80046948, 0x8004694C, 0x80046A30, 0x80047580, 0x80047724,
    0x80047AB0, 0x80047BA0, 0x800480AC, 0x80048DB4, 0x80049A94, 0x80049B2C, 0x80049C78, 0x8004A1C4, 0x8004A444, 0x8004A4BC,
    0x8004A558, 0x8004B384, 0x8004CE14, 0x8004CF74, 0x8004D014, 0x8004D1B4, 0x8004D264, 0x8004D2A4, 0x8004EB98, 0x8004F0A8,
    0x80051C38, 0x8005BE58, 0x8005C4EC, 0x8005CB04, 0x8005D2A8, 0x8005D36C, 0x8005D63C, 0x8005E1D8, 0x8005E2BC, 0x8005E558,
    0x8005E5A4, 0x8005FA68, 0x800644F4, 0x800654B4, 0x800667C4, 0x80066A60, 0x80066A84, 0x80066B98, 0x80066EC4, 0x80067064,
    0x8006745C, 0x800674D4, 0x80067690, 0x80067770, 0x80067AC4, 0x80068468, 0x80068D50, 0x80068EB8, 0x80068FCC, 0x80069200,
    0x80069784, 0x80069CF0, 0x80069FF0, 0x8006A630, 0x8006C888, 0x8006D350, 0x8006DC20, 0x8006E474, 0x800710C0, 0x800714FC,
    0x80071548, 0x80072FB4, 0x80073874, 0x80074170, 0x80074570, 0x80074C84, 0x8007504C, 0x80075EE0, 0x80079B20, 0x8007AC04,
    0x8007F0BC, 0x8007FA4C, 0x800807F0, 0x80084E10, 0x800881B4, 0x8008AC80, 0x8008AE94, 0x8008B84C, 0x8008B99C, 0x8008BA18,
    0x8008CD88, 0x8008CFDC, 0x8008D56C, 0x8008D89C, 0x8008DBCC, 0x8008DCA0, 0x8008DD20, 0x8008DE18, 0x8008F068, 0x80090814,
    0x80093CAC, 0x80093E6C, 0x80093ED4, 0x80093F94, 0x800950E8, 0x80095410, 0x800954A0, 0x80095BF8, 0x8009AB60, 0x8009C308,
    0x8009C4FC, 0x8009F11C, 0x8009FCDC, 0x800A13C4, 0x800A4774, 0x800A8498, 0x800A8C48, 0x800A8C58, 0x800A8C68, 0x800A8C78,
    0x800A8FE8, 0x800AA140, 0x800AA34C, 0x800AB7A0, 0x800ABE78, 0x800B3AD0, 0x800B6AAC, 0x800B6B04, 0x800B6F40, 0x800B9794,
    0x800BA304, 0x800BA4CC, 0x800BA7F4, 0x800BBA18, 0x800BC1EC, 0x800BCD48, 0x800BCF6C, 0x800BD4D4, 0x800BEBA4, 0x800BF0F8,
    0x800C0BE8, 0x800C3950, 0x800C4B30, 0x800C4E18, 0x800C5078, 0x800C5168, 0x800C52A0, 0x800C5380, 0x800C569C, 0x800C89B8,
    0x800CB304}
LEAN = '__rr_lean'
LEAN_CYC = r'''
/* ---- RR race-only copies (RoadRashJailbreak/tools/fast_timing.py make_lean) ---- */
extern int g_rr_lean_code;   /* race_timing.py: lean timing on, no lockstep or shard recording */
extern void rr_lean_write_word(uint32_t, uint32_t);   /* memory_fast.py */
extern void rr_lean_write_half(uint32_t, uint16_t);
extern void rr_lean_write_byte(uint32_t, uint8_t);
#define RR_LEAN_LOCALS const uint8_t *const rr_l_ram = g_psx_ram; const uint8_t *const rr_l_scr = g_rr_scratch; const uint32_t rr_l_mask = g_psx_ram_mask; (void)rr_l_ram; (void)rr_l_scr; (void)rr_l_mask;
static inline __attribute__((always_inline)) const uint8_t *rr_lean_ptr(const uint8_t *ram, const uint8_t *scr, uint32_t mask,
                                                                        uint32_t addr, uint32_t width) {
    const uint32_t phys = addr & 0x1FFFFFFFu;
    if (__builtin_expect(phys < 0x00800000u, 1)) return ram + (phys & mask);
    if (__builtin_expect(phys - 0x1F800000u <= 0x400u - width, 1)) return scr + (phys - 0x1F800000u);
    return 0;
}
static inline __attribute__((always_inline)) uint32_t rr_lean_word(CPUState *cpu, const uint8_t *p, uint32_t a, uint32_t r, uint32_t m) {
    if (__builtin_expect(p != 0, 1)) { uint32_t v; memcpy(&v, p, 4); return v; }
    return psx_cyc_load_word_slow(cpu, a, r, m);
}
static inline __attribute__((always_inline)) uint16_t rr_lean_half(CPUState *cpu, const uint8_t *p, uint32_t a, uint32_t r, uint32_t m) {
    if (__builtin_expect(p != 0, 1)) { uint16_t v; memcpy(&v, p, 2); return v; }
    return psx_cyc_load_half_slow(cpu, a, r, m);
}
static inline __attribute__((always_inline)) uint8_t rr_lean_byte(CPUState *cpu, const uint8_t *p, uint32_t a, uint32_t r, uint32_t m) {
    if (__builtin_expect(p != 0, 1)) return *p;
    return (psx_cyc_load_byte)(cpu, a, r, m);
}
#define rr_lean_load_word(c, a, r, m) __extension__({ const uint32_t rr_a = (a); rr_lean_word((c), rr_lean_ptr(rr_l_ram, rr_l_scr, rr_l_mask, rr_a, 4u), rr_a, (r), (m)); })
#define rr_lean_load_half(c, a, r, m) __extension__({ const uint32_t rr_a = (a); rr_lean_half((c), rr_lean_ptr(rr_l_ram, rr_l_scr, rr_l_mask, rr_a, 2u), rr_a, (r), (m)); })
#define rr_lean_load_byte(c, a, r, m) __extension__({ const uint32_t rr_a = (a); rr_lean_byte((c), rr_lean_ptr(rr_l_ram, rr_l_scr, rr_l_mask, rr_a, 1u), rr_a, (r), (m)); })
static inline __attribute__((always_inline)) int rr_lean_slice(CPUState *cpu, uint32_t block, uint32_t bcyc, int side) {
    if ((g_rr_fast_raw += bcyc) >= 64u) rr_fast_flush();
    return __builtin_expect(g_psx_precise_slice, 0) ? psx_slice_block_impl(cpu, block, bcyc, side) : 0;
}
'''

_LEAN_DROP = re.compile(r'^    (?:psx_cyc_step|psx_icache_fetch|psx_muldiv_stall|psx_muldiv_set|psx_gte_stall|psx_gte_read)\(cpu.*\);\n', re.M)
_LEAN_EDGE = re.compile(r'psx_check_interrupts_at\(cpu, (0x[0-9A-F]{8}u)\);(\s*goto block_[0-9A-F]{8};)')

def make_lean(body, normal):
    """The race-only form of one generated body; `normal` is the function it hands over to."""
    cases = set(re.findall(r'^            case (0x[0-9A-F]{8}u): goto block_', body, re.M))
    body = _LEAN_DROP.sub('', body)
    for w in ('word', 'half', 'byte'): body = body.replace(f'psx_cyc_load_{w}(', f'rr_lean_load_{w}(')
    for w in ('word', 'half', 'byte'): body = body.replace(f'cpu->write_{w}(', f'rr_lean_write_{w}(')   # memory_fast.py
    body = body.replace('psx_slice_block(', 'rr_lean_slice(')
    body = _LEAN_EDGE.sub(lambda m: (f'if (rr_lean_edge(cpu, {m[1]})) {{ cpu->pc = {m[1]}; {normal}(cpu); return; }}' if m[1] in cases
                                     else f'(void)rr_lean_edge(cpu, {m[1]});') + m[2], body)
    if re.search(r'\bpsx_(?:cyc_step|icache_fetch|muldiv_\w+|gte_stall|gte_read)\(', body):
        raise RuntimeError(f'fast_timing/make_lean: {normal} has a timing call in a new form')
    # declared inside: split_pieces cuts right before a definition
    return f'    extern void {normal}(CPUState* cpu);\n    RR_LEAN_LOCALS\n' + body

_LEAN_DEF = re.compile(r'^(?:__attribute__[^\n]*?)?void ((\w*func_([0-9A-F]{8}))(__rr_pgxp)?)\(CPUState\* cpu\)\n\{\n', re.M)

def add_lean_copies(src):
    """A race-only copy of every LEAN_FUNCS function (plain and hooked) in one unit."""
    out, pos, n = [], 0, 0
    for m in _LEAN_DEF.finditer(src):
        if int(m[3], 16) not in LEAN_FUNCS or m.start() < pos: continue
        end = src.find('\n}\n', m.end() - 1); body = src[m.end():end + 1]
        name = m[2] + LEAN + (m[4] or '')
        hand = ''   # the plain function's own test for the hooked copy stays first
        g = re.match(r'    extern void \w+__rr_pgxp\(CPUState\* cpu\);\n[^\n]*\n', body)
        if g: hand, body = g[0], body[g.end():]
        out += [src[pos:m.start()],
                f'__attribute__((noinline, section(".text$zrrlean"))) void {name}(CPUState* cpu)\n{{\n{make_lean(body, m[1])}}}\n',
                m[0], hand, f'    extern void {name}(CPUState* cpu);\n    if (__builtin_expect(g_rr_lean_code, 1)) {{ {name}(cpu); return; }}\n',
                body, '}\n']
        pos = end + 3; n += 1
    return ''.join(out) + src[pos:], n

# Generated function definitions: "void NAME(CPUState* cpu)\n{\n" ... "\n}\n" at column 0
# (bodies are indented; no static locals). NAME ends in the PS1 address.
_DEF = re.compile(r'^(?:static )?void (\w*func_([0-9A-F]{8}))\(CPUState\* cpu\)\n\{\n', re.M)

# Load hooks whose shadow is never read (6 Dec 2026, PROGRESS-0.15-lowend.md). A load hook
# (psx_pgxp_load) only sets the loaded register's shadow, from a lookup in the 20-byte-per-word
# RAM shadow table: a likely cache miss, on every hooked word / half load. When the register is
# overwritten before anything reads its shadow (in the copies' hooks with cpu mode off: a kept
# move, a word / half store, MTC2), that shadow is never used, so the hook is dropped. Only
# straight-line code is followed: any branch, jump, call, unknown instruction or the end of the
# copy keeps the hook. Address bases, branch operands, the ALU and mult / div operands whose
# hooks are compiled out, byte stores and CTC2 (control registers keep shadows only in cpu mode,
# pgxp.cpp psx_pgxp_cop2) do not read it. The register's old shadow then stays in place, keyed
# by its old value, and every use validates it against the actual value (pv_validate), as
# after the other compiled-out hooks.
# Instruction words come from the generated comments; branches and jr carry none (they latch
# _bc_/_jt_ and goto / return after the delay slot), so those, labels, calls and interrupt
# checks are barriers in the text itself.
_INSN = re.compile(r'PGXP_LOAD\(0x([0-9A-F]{8})u,|/\* 0x[0-9A-F]{8}: 0x([0-9A-F]{8}) \*/'
                   r'|(\bgoto\b|\breturn\b|\b_bc_|\b_jt_|^block_\w+:|\bfunc_\w+\(|psx_dispatch|psx_check_interrupts)', re.M)

def _mips_regs(w):
    """(data uses, other uses, defs) of one instruction for the copies' hooks, or None for
    anything that leaves straight-line code or is not decoded (a barrier)."""
    op, rs, rt, rd, fu = w >> 26, (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, w & 63
    if op == 0:
        if fu in (0, 2, 3): return (), (rt,), (rd,)
        if fu in (4, 6, 7): return (), (rs, rt), (rd,)
        if fu in (0x10, 0x12): return (), (), (rd,)
        if fu in (0x11, 0x13): return (), (rs,), ()
        if 0x18 <= fu <= 0x1B: return (), (rs, rt), ()
        if fu in (0x20, 0x21, 0x25) and (rs == 0 or rt == 0): return (rs, rt), (), (rd,)   # kept move
        if fu in (0x22, 0x23) and rt == 0: return (rs,), (), (rd,)                         # kept move
        if 0x20 <= fu <= 0x27 or fu in (0x2A, 0x2B): return (), (rs, rt), (rd,)
        return None
    if op in (8, 9): return ((rs,), (), (rt,)) if (w & 0xFFFF) == 0 else ((), (rs,), (rt,))   # ADDIU rt,rs,0 is a kept move
    if 0x0A <= op <= 0x0E: return (), (rs,), (rt,)
    if op == 0x0F: return (), (), (rt,)
    if op == 0x10: return ((), (), (rt,)) if rs == 0 else ((), (rt,), ()) if rs == 4 else None
    if op == 0x12:
        if rs & 0x10: return (), (), ()
        return {0: ((), (), (rt,)), 2: ((), (), (rt,)), 4: ((rt,), (), ()), 6: ((), (rt,), ())}.get(rs)
    if op in (0x20, 0x21, 0x23, 0x24, 0x25): return (), (rs,), (rt,)
    if op in (0x22, 0x26): return (rt,), (rs,), (rt,)
    if op == 0x28: return (), (rs, rt), ()
    if op in (0x29, 0x2A, 0x2B, 0x2E): return (rt,), (rs,), ()
    if op in (0x32, 0x3A): return (), (rs,), ()
    return None

def prune_load_hooks(body):
    """The hooked copy's body with unread load hooks as PGXP_LOAD_NOUSE. Returns (body, dropped)."""
    seq, pending = [], []      # instruction words in order; PGXP_LOAD offsets waiting for their comment
    for m in _INSN.finditer(body):
        if m[1]: pending.append(m.start())
        elif m[2]: seq.append((int(m[2], 16), pending)); pending = []
        else: seq.append((None, [])); pending = []   # barrier (a stray pending load keeps its hook)
    drop = []
    for i, (w, loads) in enumerate(seq):
        if w is None or not loads or (w >> 26) not in (0x21, 0x23, 0x25): continue
        rt = (w >> 16) & 31
        if rt == 0: continue
        for w2, _ in seq[i + 1:]:
            r = None if w2 is None else _mips_regs(w2)
            if r is None or rt in r[0]: break
            if rt in r[2]: drop.extend(loads); break
    if not drop: return body, 0
    out, pos = [], 0
    for at in sorted(drop):
        out.append(body[pos:at]); out.append('PGXP_LOAD_NOUSE('); pos = at + len('PGXP_LOAD(')
    out.append(body[pos:])
    return ''.join(out), len(drop)

NOUSE_DEF = ('#ifndef PGXP_LOAD_NOUSE   /* fast_timing.py prune_load_hooks */\n'
             '#define PGXP_LOAD_NOUSE(instr, addr, val) ((void)(addr))\n#endif\n')

_DC_PLAIN = re.compile(r'(rr_dc_call(?:_ov|_mo)?\(cpu, [^\n]*?u), 0\)\) goto block_')

def split_vertex_path(src, origin_dir=None):
    """Two copies of every PGXP_FULL_FUNCS function in one generated unit (see above).
    Returns (source, number of functions split). Quoted includes that exist beside the
    original unit become absolute, so the result compiles from another folder."""
    want, out, pos, n = set(PGXP_FULL_FUNCS), [], 0, 0
    for m in _DEF.finditer(src):
        if int(m[2], 16) not in want or m.start() < pos: continue
        end = src.find('\n}\n', m.end() - 1)
        body = src[m.end():end + 1]
        if end < 0 or re.search(r'^(?:static |void )', body, re.M):
            raise RuntimeError(f'fast_timing/split_vertex_path: cannot find the end of {m[1]}')
        name = m[1]
        out.append(src[pos:m.start()])
        # The hooked copy goes in its own section, after the rest of the code (COFF groups
        # .text$<name> into .text in name order), so the plain copies keep their old neighbours:
        # with the copies beside them, Texture correction On ran ~10% slower (PROGRESS-0.15-geometry-correction.md).
        # Not static, so split_pieces can put a copy and its function in different pieces (each of
        # the biggest takes minutes to compile); the function declares its copy.
        hooked, _ = prune_load_hooks(body)
        hooked = _DC_PLAIN.sub(r'\1, 1)) goto block_', hooked)   # direct_calls.py: the copy runs while Full is on
        out.append(f'__attribute__((noinline, section(".text$zrrpgxp"))) void {name}{PGXP_SUFFIX}(CPUState* cpu)\n{{\n{hooked}}}\n')
        out.append(m[0] + f'    extern void {name}{PGXP_SUFFIX}(CPUState* cpu);\n'
                   f'    if (__builtin_expect(g_rr_pgxp_full, 0)) {{ {name}{PGXP_SUFFIX}(cpu); return; }}\n' + body + '}\n')
        pos = end + 3; n += 1
    out.append(src[pos:])
    src = (NOUSE_DEF if n else '') + ''.join(out)   # at the top: split_pieces repeats only the header
    if n and origin_dir:
        origin_dir = pathlib.Path(origin_dir)
        src = re.sub(r'^#include "([^"/\\]+)"', lambda i: f'#include "{(origin_dir / i[1]).as_posix()}"'
                     if (origin_dir / i[1]).exists() else i[0], src, flags=re.M)
    return src, n

# Big units are compiled in pieces. Clang's time grows much faster than a unit's size: the
# 60 MB race overlay unit took 18 minutes of a 27 minute build on its own (and was the longest
# ThinLTO backend job), while 1-8 MB units compile at about 0.2 MB a second, and pieces build
# in parallel. A piece ends before the function that would take it over 4 MB. Smaller pieces
# did not shorten the build (one function, func_8007B840, takes 8 minutes whatever its piece)
# and 1 MB ones cost 30% more compile work in all, which matters on PCs with few jobs.
# Cuts fall only before a function definition; every piece repeats the unit's
# header (prototypes for every function in the unit, externs, stateless static helpers).
# Functions keep their names and order, so the speed profile still matches them.
PIECE_BYTES = 4 << 20
_TOP = re.compile(r'^(?:__attribute__[^\n]*?)?void (\w+)\(CPUState\* cpu\)\n\{\n', re.M)

def split_pieces(src, name):
    """[src], or the unit cut into pieces of about PIECE_BYTES."""
    if len(src) <= PIECE_BYTES * 3 // 2: return [src]
    starts = [m.start() for m in _TOP.finditer(src)]
    if len(starts) < 2: return [src]
    head = src[:starts[0]]
    if re.search(r'^static (?!(?:uint32_t|void|int) \w+\(CPUState\* cpu, )', head, re.M):
        raise RuntimeError(f'fast_timing/split_pieces: {name} has file-level static data')
    pieces, begin = [], starts[0]
    for s, end in zip(starts[1:], starts[2:] + [len(src)]):
        if end - begin > PIECE_BYTES: pieces.append(head + src[begin:s]); begin = s   # s would not fit
    pieces.append(head + src[begin:])
    return pieces

# Main-EXE units (SLUS_010.53_full_*.c) get direct calls first (direct_calls.py), so the
# vertex-path copies carry them too.
_MAIN_UNIT = re.compile(r'SLUS_010\.53_full_\d+\.c$')
_OV_UNIT = re.compile(r'overlays_static_\d+\.c$')   # overlay units: direct calls too (16 Dec 2026)

# Split screen matches solo (18 Dec 2026, pc_services.cpp "Two players drawn as one player is"): exe
# 0x80025E88 gives bikes and riders their real shadow (0x80025EE0) with one player and a flat blob
# (0x80026960) with two. Two-player races take the one-player side.
_SHADOW_TEST = 'int _bc_80025E88 = (cpu->gpr[3] != cpu->gpr[2]);'

def match_solo(src, name):
    blocks = len(re.findall(r'^block_80025E74:', src, re.M))
    if src.count(_SHADOW_TEST) != blocks:
        raise RuntimeError(f'fast_timing/match_solo: {name} has {blocks} shadow blocks, {src.count(_SHADOW_TEST)} tests')
    return src.replace(_SHADOW_TEST, 'extern int rr_two_player_match(void); int _bc_80025E88 = (cpu->gpr[3] != cpu->gpr[2]) && !rr_two_player_match();')

def split_units(out_dir, files, pieces=True, vertex=True):
    """Generated units with vertex-path functions are written split into out_dir, and big
    units are written in pieces (split_pieces, unless pieces is False); main-EXE units get
    direct calls (direct_calls.py). Returns the list to compile (other units unchanged).
    Used by build_rr.py (one unit at a time, no pieces) and runtime-CMakeLists.txt."""
    out_dir = pathlib.Path(out_dir); out_dir.mkdir(parents=True, exist_ok=True); result = []
    rows = {}
    main_units = [pathlib.Path(f) for f in files if _MAIN_UNIT.search(pathlib.Path(f).name)]
    ov_rows = direct_calls.dispatch_table(main_units[0].parent / 'SLUS_010.53_dispatch.c') if main_units else None
    wide = set()
    for f in map(pathlib.Path, files):
        src, dc = wide_riders.patch(f.read_text(encoding='latin-1'), f.name, wide)
        if _MAIN_UNIT.search(f.name):
            table = f.parent / 'SLUS_010.53_dispatch.c'
            if table not in rows: rows[table] = direct_calls.dispatch_table(table)
            src, n, _ = direct_calls.transform_unit(src, rows[table], set(PGXP_FULL_FUNCS) if vertex else ())
            src, dc = match_solo(src, f.name), dc + n
        elif ov_rows is not None and _OV_UNIT.search(f.name):
            src, n, _ = direct_calls.transform_ov_unit(src, ov_rows, set(PGXP_FULL_FUNCS) if vertex else ()); dc += n
        elif ov_rows is not None and f.name == 'overlays_static.c':
            src, dc = direct_calls.patch_overlay_dispatch(src), 1
        src, n = split_vertex_path(src, f.parent) if vertex else (src, 0)
        if vertex and (_MAIN_UNIT.search(f.name) or _OV_UNIT.search(f.name)):
            src, lean = add_lean_copies(src); dc += lean
        if _SITE.search(src): dc += 1   # always written, with its own RR_WATCHED
        parts = split_pieces(src, f.name) if pieces else [src]
        if not n and not dc and len(parts) == 1:
            result.append(f); continue
        if not n:   # the pieces compile from out_dir (split_vertex_path does this when n)
            parts = [re.sub(r'^#include "([^"/\\]+)"', lambda i: f'#include "{(f.parent / i[1]).as_posix()}"'
                            if (f.parent / i[1]).exists() else i[0], p, flags=re.M) for p in parts]
        names = [f.name] if len(parts) == 1 else [f'{f.stem}_p{i:02d}{f.suffix}' for i in range(len(parts))]
        for piece, piece_name in zip(parts, names):
            piece = watched_here(piece) + piece
            dst = out_dir / piece_name
            if not dst.exists() or dst.read_text(encoding='latin-1') != piece: dst.write_text(piece, encoding='latin-1')
            result.append(dst)
    if pieces and main_units: wide_riders.check_all(wide)
    return result

def make_include_dir(src_dir, dst_dir):
    src_dir, dst_dir = pathlib.Path(src_dir), pathlib.Path(dst_dir)
    if dst_dir.exists(): shutil.rmtree(dst_dir)
    shutil.copytree(src_dir, dst_dir)
    for name, fn in (('psx_cyc.h', patch_psx_cyc), ('psx_icache.h', patch_icache), ('cpu_state.h', patch_cpu_state),
                     ('interrupts.h', patch_interrupts), ('pgxp_hooks.h', patch_pgxp_hooks)):
        p = dst_dir / name
        p.write_text(fn(p.read_text()))
    return dst_dir

if __name__ == '__main__':
    import sys
    if sys.argv[1] == '--split':   # --split <out dir> <unit.c>...: prints the units to compile (CMake list)
        print(';'.join(p.as_posix() for p in split_units(sys.argv[2], sys.argv[3:])))
    elif sys.argv[1] == '--pieces':   # the same without the vertex-path copies
        print(';'.join(p.as_posix() for p in split_units(sys.argv[2], sys.argv[3:], vertex=False)))
    else:
        make_include_dir(sys.argv[1], sys.argv[2])
