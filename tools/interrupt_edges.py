"""interrupts.c recipe: support for the race fast-timing block-edge path.

Generated code calls psx_check_interrupts_at at every block edge (~300k per
frame in a 16-rider pile-up). fast_timing.py inlines a pre-check into the
generated code that skips the full call when nothing can be delivered; it needs
two interrupts.c statics, exported here read-only:

* in_exception            - handler context takes the full path,
* s_defer_switch_pending  - a deferred cooperative thread switch is honoured
                            only by the full path.

The full path (psx_check_interrupts_at) also points cpu->write_word/half/byte
at memory_fast.py's lean stores while fast timing is on, and back to the stock
psx_write_* when it is off. Only the stock pointers are swapped, so any other
store routing (lockstep, tools) is left alone.
"""

def _sub(src, old, new):
    if src.count(old) != 1:
        raise RuntimeError(f'interrupt_edges: expected one match for {old[:60]!r}, found {src.count(old)}')
    return src.replace(old, new)

def extend(src):
    src = _sub(src,
        "int psx_get_in_exception(void) { return in_exception; }\n",
        "int psx_get_in_exception(void) { return in_exception; }\n"
        "/* Road Rash fast block edges (RoadRashJailbreak/tools/interrupt_edges.py). */\n"
        "const int *const g_rr_in_exception = &in_exception;\n"
        "const int *const g_rr_defer_switch_pending = &s_defer_switch_pending;\n")
    src = _sub(src,
        "void psx_check_interrupts_at(CPUState* cpu, uint32_t resume_pc) {\n"
        "    uint32_t prev = s_compiled_interrupt_resume_pc;\n",
        "extern int g_rr_fast_lean;\n"
        "extern void psx_write_word(uint32_t, uint32_t);\n"
        "extern void psx_write_half(uint32_t, uint16_t);\n"
        "extern void psx_write_byte(uint32_t, uint8_t);\n"
        "extern void rr_fast_write_word(uint32_t, uint32_t);\n"
        "extern void rr_fast_write_half(uint32_t, uint16_t);\n"
        "extern void rr_fast_write_byte(uint32_t, uint8_t);\n"
        "/* Lean stores (memory_fast.py) while race fast timing is on. */\n"
        "static inline void rr_fast_sync_store_hooks(CPUState *cpu) {\n"
        "    if (g_rr_fast_lean) {\n"
        "        if (cpu->write_word == psx_write_word) cpu->write_word = rr_fast_write_word;\n"
        "        if (cpu->write_half == psx_write_half) cpu->write_half = rr_fast_write_half;\n"
        "        if (cpu->write_byte == psx_write_byte) cpu->write_byte = rr_fast_write_byte;\n"
        "    } else {\n"
        "        if (cpu->write_word == rr_fast_write_word) cpu->write_word = psx_write_word;\n"
        "        if (cpu->write_half == rr_fast_write_half) cpu->write_half = psx_write_half;\n"
        "        if (cpu->write_byte == rr_fast_write_byte) cpu->write_byte = psx_write_byte;\n"
        "    }\n"
        "}\n"
        "void psx_check_interrupts_at(CPUState* cpu, uint32_t resume_pc) {\n"
        "    rr_fast_sync_store_hooks(cpu);\n"
        "    uint32_t prev = s_compiled_interrupt_resume_pc;\n")
    # EXACT_SKIP (7 Dec 2026): with idle skip on, the no-IRQ fast path also
    # stamped s_last_interrupt_check_pc/cycle, which lets
    # psx_check_interrupts_dispatch_entry drop a function-entry check that a
    # skip-off run makes, so guest timing differed even where nothing was
    # skipped (a timer poll through a call, attract run frame 330). The idle
    # detector does not read the stamps: drop them, and skip on differs from
    # skip off only where a skip happens (race_timing.py EXACT_SKIP).
    src = _sub(src,
        "            s_last_interrupt_check_pc = check_pc;\n"
        "            s_last_interrupt_check_cycle = psx_get_cycle_count();\n"
        "            psx_idle_note_check(cpu, check_pc);\n",
        "            psx_idle_note_check(cpu, check_pc);   /* RR: no check stamps (interrupt_edges.py EXACT_SKIP) */\n")
    # Speed (29 Dec 2026): the common check finds nothing pending and no waiting loop. It counts itself as the full one does and
    # leaves; the full one, with its half kilobyte of stack and eight saved registers, is only entered for the rest.
    src = _sub(src, "\nvoid psx_check_interrupts(CPUState* cpu) {\n",
        "\nstatic __attribute__((noinline)) void rr_check_interrupts_full(CPUState* cpu);\n"
        "void psx_check_interrupts(CPUState* cpu) {\n"
        "#ifndef PSX_COSIM\n"
        "    extern int g_ls_suppress_record, psx_netplay_active(void), rr_idle_note_quick(uint32_t);\n"
        "    if (!g_psx_guest_time_frozen && g_psx_cyc_batch == 0u && (!g_psx_cyc_local_acc || *g_psx_cyc_local_acc == 0u) &&\n"
        "        !(in_exception | s_defer_switch_pending) && (i_stat & i_mask) == 0u && g_idle_skip_enabled > 0 &&\n"
        "        (cpu->cop0[COP0_CAUSE] & cpu->cop0[COP0_SR] & 0x0300u) == 0u && ((s_fast_maintenance + 1u) & 0x3FFFu) != 0u &&\n"
        "        !psx_netplay_active() && rr_idle_note_quick(g_dirty_safe_resume_pc ? g_dirty_safe_resume_pc : s_compiled_interrupt_resume_pc)) {\n"
        "        s_irq_path_entry++; s_irq_path_fast_none++; s_fast_maintenance++;\n"
        "        if (g_ls_suppress_record > 0) g_ls_suppress_record--;\n"
        "        return;\n"
        "    }\n"
        "#endif\n"
        "    rr_check_interrupts_full(cpu);\n"
        "}\n"
        "static __attribute__((noinline)) void rr_check_interrupts_full(CPUState* cpu) {\n")
    # Direct calls (direct_calls.py, 7 Dec 2026): a ReturnFromException longjmp unwinds past the
    # trampoline's stop-address restore (bios_dispatch_fast.py) and past direct calls in
    # progress, as it does past the dispatch depth: save both with it.
    src = _sub(src,
        "    int saved_dispatch_depth = g_psx_dispatch_depth;\n",
        "    int saved_dispatch_depth = g_psx_dispatch_depth;\n"
        "    extern uint32_t g_rr_tramp_stop, g_rr_dc_depth;   /* RR: interrupt_edges.py */\n"
        "    const uint32_t rr_saved_stop = g_rr_tramp_stop, rr_saved_dc_depth = g_rr_dc_depth;\n")
    src = _sub(src,
        "    g_psx_dispatch_depth = saved_dispatch_depth;\n",
        "    g_psx_dispatch_depth = saved_dispatch_depth;\n"
        "    g_rr_tramp_stop = rr_saved_stop; g_rr_dc_depth = rr_saved_dc_depth;   /* RR: interrupt_edges.py */\n")
    return src

if __name__ == '__main__':
    import pathlib, sys
    # latin-1 round-trips the framework's UTF-8 comments byte for byte
    pathlib.Path(sys.argv[2]).write_text(extend(pathlib.Path(sys.argv[1]).read_text(encoding='latin-1')), encoding='latin-1')
