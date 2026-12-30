"""memory.c recipe: lean guest stores while race fast timing is on, and the
I_MASK hook of the race gate.

Every generated store calls cpu->write_word/half/byte, which runs psx_write_*
(render-pass, lockstep and DS-recording dispatch) and then psx_write_*_raw with
its RAM hooks. In a 16-rider pile-up that layering costs several percent of the
emulation thread. While g_rr_fast_lean is set (race fast timing and RR_PERF not
0; race_timing.py) and none of those modes is active, rr_fast_write_* store
directly to main RAM or the scratchpad and keep every hook that guards code:

* text_guard_note_write  - game-EXE text overwrite detection (native/interp
                           switch),
* overlay_watch_note_write - overlay code pages (variant generations,
                           self-modification of a running entry),
* g_guest_store_count    - every guest store (edge fast path, statistics),
* g_rr_store_changes     - guest stores that changed memory: the idle-loop
                           detector's "no stores" evidence (STORE_CHANGES).

The kernel window (< 0x10000, dirty-page tracking and boot-scratch special
cases), the D44 probe word, mirrors outside live RAM, IsC (cache isolation),
DMA/host stores and everything that is not RAM/scratchpad take the full path.
Debugger-only rings (parity trace, card-data trace) are not fed by these fast
stores; arm them with fast timing off (Options > Frame rate: Original).
interrupt_edges.py points cpu->write_* here while fast timing is on.

Guest I_MASK writes are reported to race_timing.py (rr_fast_note_imask), which
uses stock CPU timing while the VBlank IRQ is masked.

memory.c is compiled in release mode (PSX_NO_DEBUG_TOOLS), as before.
"""

# Host bytes of a guest range that lies whole in main RAM, the scratchpad or allocated mod memory (source/mesh_fast.h).
SPAN = r'''
uint8_t *rr_guest_span(uint32_t addr, uint32_t bytes) {
    const uint32_t phys = addr & 0x1FFFFFFFu; uint32_t off;
    if (addr >= 0xC0000000u || !bytes || bytes > 0x100000u) return NULL;
    if (phys >= 0x1F800000u && phys - 0x1F800000u <= SCRATCHPAD_SIZE - bytes && bytes <= SCRATCHPAD_SIZE) return &scratchpad[phys - 0x1F800000u];
    if (mod_memory_offset(phys, bytes, &off)) return &mod_memory[off];
    if (phys < 0x10000u || phys >= 0x00800000u || phys + bytes > 0x00800000u) return NULL;
    off = psx_ram_canonical_offset(phys);
    if (psx_ram_canonical_offset(phys + bytes - 1u) != off + bytes - 1u) return NULL;
    return &ram[off];
}
'''

FAST_STORES = r'''

/* ---- Road Rash fast stores (RoadRashJailbreak/tools/memory_fast.py) ---- */
extern int g_rr_fast_lean;   /* fast timing on and RR_PERF not 0 (race_timing.py) */
/* RR_BG_STATE_PHYS and rr_fast_note_bg are declared above psx_write_word (BG_DECL). */
/* Returns the RAM/scratchpad byte to write at, or NULL for the full path. */
static inline __attribute__((always_inline)) uint8_t *rr_lean_store_target(uint32_t addr, uint32_t width);
/* The rare paths are functions of their own: merged into the stores, every store saved and restored eight registers for them. */
#define RR_RARE static __attribute__((noinline))
static inline __attribute__((always_inline)) uint8_t *rr_fast_store_target(uint32_t addr, uint32_t width) {
    extern void (*g_overlay_flush_pending_cycles)(void);
    if (!g_rr_fast_lean || g_psx_render_pass_active || g_ls_mode != 0 || g_ds_recording ||
        g_dma_exec_depth > 0 || g_host_store_depth > 0 || cpu_store_isolated() ||
        addr >= 0xC0000000u || (addr & (width - 1u)))
        return NULL;
    uint32_t phys = addr & 0x1FFFFFFFu;
    if (phys >= 0x1F800000u && phys <= 0x1F800400u - width) {
        if (g_overlay_flush_pending_cycles) g_overlay_flush_pending_cycles();
        g_guest_store_count++;
        return &scratchpad[phys - 0x1F800000u];
    }
    if (phys >= 0x00800000u) return NULL;
    phys = psx_phys_addr_store(addr);
    if (phys < DIRTY_RAM_KERNEL_TRACK_BYTES || phys > RAM_SIZE - width || phys == D44_PHYS)
        return NULL;
    if (g_overlay_flush_pending_cycles) g_overlay_flush_pending_cycles();
    g_guest_store_count++;
    return &ram[phys];
}
static inline __attribute__((always_inline)) void rr_fast_note_ram(uint8_t *p, uint32_t val, uint32_t width) {
    if (p >= ram && p < ram + RAM_SIZE) {
        uint32_t phys = (uint32_t)(p - ram);
        text_guard_note_write(phys, val, (int)width);
        overlay_watch_note_write(phys, width);
    }
}
RR_RARE void rr_rare_write_word(uint32_t addr, uint32_t val) {
    uint8_t *p = rr_fast_store_target(addr, 4u);
    if (!p) { psx_write_word(addr, val); return; }
    if ((addr & 0x1FFFFFFFu) == RR_BG_STATE_PHYS) rr_fast_note_bg(val);
    rr_fast_note_ram(p, val, 4u);
    if (memcmp(p, &val, 4) != 0) g_rr_store_changes++;
    memcpy(p, &val, 4);
}
void rr_fast_write_word(uint32_t addr, uint32_t val) {
    { uint8_t *q = rr_lean_store_target(addr, 4u); uint32_t old;   /* the common store: one combined test */
      if (__builtin_expect(q != NULL, 1)) { g_guest_store_count++; memcpy(&old, q, 4); g_rr_store_changes += old != val; memcpy(q, &val, 4); return; } }
    rr_rare_write_word(addr, val);
}
RR_RARE void rr_rare_write_half(uint32_t addr, uint16_t val) {
    uint8_t *p = rr_fast_store_target(addr, 2u);
    if (!p) { psx_write_half(addr, val); return; }
    rr_fast_note_ram(p, val, 2u);
    if (memcmp(p, &val, 2) != 0) g_rr_store_changes++;
    memcpy(p, &val, 2);
}
void rr_fast_write_half(uint32_t addr, uint16_t val) {
    { uint8_t *q = rr_lean_store_target(addr, 2u); uint16_t old;   /* the common store: one combined test */
      if (__builtin_expect(q != NULL, 1)) { g_guest_store_count++; memcpy(&old, q, 2); g_rr_store_changes += old != val; memcpy(q, &val, 2); return; } }
    rr_rare_write_half(addr, val);
}
RR_RARE void rr_rare_write_byte(uint32_t addr, uint8_t val) {
    uint8_t *p = rr_fast_store_target(addr, 1u);
    if (!p) { psx_write_byte(addr, val); return; }
    rr_fast_note_ram(p, val, 1u);
    if (*p != val) g_rr_store_changes++;
    *p = val;
}
void rr_fast_write_byte(uint32_t addr, uint8_t val) {
    { uint8_t *q = rr_lean_store_target(addr, 1u); uint8_t old;   /* the common store: one combined test */
      if (__builtin_expect(q != NULL, 1)) { g_guest_store_count++; memcpy(&old, q, 1); g_rr_store_changes += old != val; memcpy(q, &val, 1); return; } }
    rr_rare_write_byte(addr, val);
}

/* Stores of the race-only copies (fast_timing.py make_lean): called directly, and the common
 * cases (scratchpad, and RAM pages that hold no code and are already marked as written) take one
 * combined test each. Everything else goes through the lean stores above. */
static inline __attribute__((always_inline)) uint8_t *rr_lean_store_target(uint32_t addr, uint32_t width) {
    extern void (*g_overlay_flush_pending_cycles)(void);
    const uint32_t phys = addr & 0x1FFFFFFFu, *const sr = sr_ptr;
    /* One number, zero when nothing is unusual (g_rr_fast_lean is 0 or 1). */
    const uint32_t odd = (uint32_t)(g_rr_fast_lean ^ 1) | (uint32_t)g_psx_render_pass_active | (uint32_t)g_ls_mode | (uint32_t)g_ds_recording |
                         (uint32_t)g_dma_exec_depth | (uint32_t)g_host_store_depth | (addr & (width - 1u));
    if (__builtin_expect(odd != 0u, 0) || !sr || (*sr & 0x10000u) || addr >= 0xC0000000u || g_overlay_flush_pending_cycles)
        return NULL;
    if (phys - 0x1F800000u <= 0x400u - width) return &scratchpad[phys - 0x1F800000u];
    if (phys >= 0x00800000u) return NULL;
    {
        const uint32_t p = psx_phys_addr_store(addr), pg = p >> DIRTY_RAM_PAGE_SHIFT, w = pg >> 5, b = 1u << (pg & 31u);
        if (p < DIRTY_RAM_KERNEL_TRACK_BYTES || p > RAM_LIVE - width || p == D44_PHYS || phys == RR_BG_STATE_PHYS) return NULL;
        if ((g_dirty_ram_exec_page_bitmap[w] | overlay_watch_bitmap[w]) & b) return NULL;
        if (text_ref_image && p < text_ref_hi && p + width > text_ref_lo && !(text_modified_bitmap[w] & b)) return NULL;
        return &ram[p];
    }
}
void rr_lean_write_word(uint32_t addr, uint32_t val) {
    uint8_t *p = rr_lean_store_target(addr, 4u); uint32_t old;
    if (__builtin_expect(!p, 0)) { rr_rare_write_word(addr, val); return; }
    g_guest_store_count++;
    memcpy(&old, p, 4); g_rr_store_changes += old != val;
    memcpy(p, &val, 4);
}
void rr_lean_write_half(uint32_t addr, uint16_t val) {
    uint8_t *p = rr_lean_store_target(addr, 2u); uint16_t old;
    if (__builtin_expect(!p, 0)) { rr_rare_write_half(addr, val); return; }
    g_guest_store_count++;
    memcpy(&old, p, 2); g_rr_store_changes += old != val;
    memcpy(p, &val, 2);
}
void rr_lean_write_byte(uint32_t addr, uint8_t val) {
    uint8_t *p = rr_lean_store_target(addr, 1u);
    if (__builtin_expect(!p, 0)) { rr_rare_write_byte(addr, val); return; }
    g_guest_store_count++;
    g_rr_store_changes += *p != val;
    *p = val;
}

/* OV_MEMO (19 Dec 2026): which compiled function is resident at an overlay address. The proof walks
 * a hash table, the entry, its variant, the code ranges, their page generations and the match cache:
 * about seven cache misses, at every overlay call and return. The answer depends only on the bytes of
 * the code ranges, and every change to them bumps a page generation, so an answer stays good while
 * the sum over the pages it spans is unchanged (generations only increase; a reset clears the memo). */
typedef struct { void *fn; uint32_t addr, first, pages, sum; } RROvMemo;
#define RR_OV_MEMO_SIZE 4096u
static RROvMemo s_rr_ov_memo[RR_OV_MEMO_SIZE];
static inline uint32_t rr_ov_memo_slot(uint32_t addr) { return ((addr >> 2) ^ (addr >> 14)) & (RR_OV_MEMO_SIZE - 1u); }
static inline uint32_t rr_ov_memo_sum(uint32_t first, uint32_t pages) {
    uint32_t sum = 0u;
    for (uint32_t i = 0; i < pages; i++) sum += overlay_page_gen[first + i];
    return sum;
}
void rr_ov_memo_clear(void) { memset(s_rr_ov_memo, 0, sizeof(s_rr_ov_memo)); }
void *rr_ov_memo_get(uint32_t addr) {
    const RROvMemo *m = &s_rr_ov_memo[rr_ov_memo_slot(addr)];
    if (m->addr != addr || !m->fn || m->sum != rr_ov_memo_sum(m->first, m->pages)) return NULL;
    return m->fn;
}
void rr_ov_memo_put(uint32_t addr, void *fn, const uint32_t *lo_len_pairs, uint32_t count) {
    uint32_t lo = 0xFFFFFFFFu, hi = 0u;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t off = 0u, len = lo_len_pairs[i * 2u + 1u];
        if (!len || !psx_ram_resolve(lo_len_pairs[i * 2u], len, &off)) return;
        if (off < lo) lo = off;
        if (off + len - 1u > hi) hi = off + len - 1u;
    }
    if (lo > hi || hi >= RAM_LIVE) return;
    lo >>= DIRTY_RAM_PAGE_SHIFT; hi >>= DIRTY_RAM_PAGE_SHIFT;
    if (hi - lo >= 8u) return;   /* spread code keeps the full proof */
    RROvMemo *m = &s_rr_ov_memo[rr_ov_memo_slot(addr)];
    m->fn = fn; m->addr = addr; m->first = lo; m->pages = hi - lo + 1u; m->sum = rr_ov_memo_sum(lo, hi - lo + 1u);
}
'''

# A reset zeroes the page generations: the memo's sums would no longer tell changes apart.
RESET_OLD = "    memset(overlay_page_gen, 0, sizeof(overlay_page_gen));\n"
RESET_NEW = RESET_OLD + "    { extern void rr_ov_memo_clear(void); rr_ov_memo_clear(); }   /* RR (memory_fast.py OV_MEMO) */\n"

IMASK_OLD = ("    i_mask = next;\n"
             "    imask_trace_record(old, i_mask, width);\n")
# Every guest I_MASK write is reported to the race gate (race_timing.py
# rr_fast_note_imask: stock CPU timing while the VBlank IRQ is masked).
IMASK_NEW = ("    i_mask = next;\n"
             "    { extern void rr_fast_note_imask(uint32_t mask); rr_fast_note_imask(i_mask); }\n"
             "    imask_trace_record(old, i_mask, width);\n")

# Guest stores to the game's background-list state word (0x8005B588: 1 = the
# next frame's sky list waits for the VBlank callback) go to race_timing.py
# rr_fast_note_bg, which uses stock CPU timing while the list is queued. The
# lean path (rr_fast_write_word) and the full path both report it; host stores
# (debugger, savestates) and DMA do not.
BG_OLD = ("void psx_write_word(uint32_t addr, uint32_t val) {\n"
          "    extern void (*g_overlay_flush_pending_cycles)(void);\n"
          "    if (g_overlay_flush_pending_cycles) g_overlay_flush_pending_cycles();\n"
          "    if (g_psx_render_pass_active) { render_pass_store(addr, val, 4); return; }\n"
          "    if (g_ls_mode == 2) { ls_write_hook(addr, 4, val); return; }\n")
BG_DECL = ("#define RR_BG_STATE_PHYS 0x0005B588u   /* Road Rash background-list state (memory_fast.py) */\n"
           "extern void rr_fast_note_bg(uint32_t state);   /* race_timing.py */\n")
BG_NEW = (BG_DECL + BG_OLD +
          "    if ((addr & 0x1FFFFFFFu) == RR_BG_STATE_PHYS && g_dma_exec_depth == 0 && g_host_store_depth == 0)\n"
          "        rr_fast_note_bg(val);\n")

# text_guard_note_write compares every store inside the game EXE image with the
# reference copy of the EXE (an extra load, usually a cache miss) only to set the
# page's "modified" bit. That bit is sticky: it is set only here and by the
# restore resync, and cleared only by register/reset/restore. Once it is set the
# compare cannot change anything, so return first. Exact; the game writes its
# data pages (inside the EXE image) all the time (6 Dec 2026, line-table profile:
# the compare was about 1% of the emulation thread).
TEXT_GUARD_OLD = ("static inline void text_guard_note_write(uint32_t phys, uint32_t val, int size) {\n"
                  "    if (!text_ref_image) return;\n"
                  "    if (phys < text_ref_lo || phys + (uint32_t)size > text_ref_hi) return;\n")
# TEXT_SETTLE (29 Dec 2026): that bit never cleared again, and starting the disc's program sets it for every page of the
# program (each is loaded over what was there before). From then on every call from one routine to another compared the whole
# routine, 200 bytes on average, with the reference copy, thousands of times a frame, and pushed the game's own data out of the
# processor's cache. rr_text_settle (about once a second, race_timing.py) clears the bit of a page that is the reference again, as
# the framework itself does after a savestate; a store that changes the page sets it again. dirty_ram_text_native_ok looks 256
# bytes on: where that reaches a flagged page it still compares, and so answers as before.
# rr_text_ok remembers the routines whose pages are all settled, until any page is flagged or code is loaded.
TEXT_FLAG = """static int s_rr_text_compared = 0;
static inline void rr_text_flag(uint32_t page) {
    text_modified_bitmap[page >> 5] |= (1u << (page & 31u));
    g_rr_text_epoch++;
}
"""
TEXT_FLAG_OLD = "        text_modified_bitmap[page >> 5] |= (1u << (page & 31u));\n"
TEXT_ENTRY_OLD = """    if (!(text_modified_bitmap[page >> 5] & bit) && !dirty_ram_is_dirty(phys))
        return 1;
"""
TEXT_ENTRY_NEW = """    if (!(text_modified_bitmap[page >> 5] & bit) && !dirty_ram_is_dirty(phys)) {
        const uint32_t next = (phys + 255u) >> DIRTY_RAM_PAGE_SHIFT;   /* RR TEXT_SETTLE: the compare below reaches this far */
        if (next == page || !((text_modified_bitmap[next >> 5] >> (next & 31u)) & 1u)) return 1;
    }
"""
TEXT_CLEAN_OLD = "            if (clean) continue;\n        }\n"
RESYNC_OLD = "void dirty_ram_text_guard_resync_after_restore(void) {\n"
# Everything else dirty_ram_is_dirty goes by, where it can touch the program's pages.
TEXT_DIRTY = [
    ("static uint32_t dirty_ram_bitmap[DIRTY_RAM_BITMAP_WORDS];\n", "static uint32_t dirty_ram_bitmap[DIRTY_RAM_BITMAP_WORDS];\nuint32_t g_rr_text_epoch = 1u;   /* RR TEXT_SETTLE */\n"),
    ("    if (!(dirty_ram_bitmap[page >> 5] & bit)) g_dirty_ram_code_gen++;\n",
     "    if (!(dirty_ram_bitmap[page >> 5] & bit)) { g_dirty_ram_code_gen++; g_rr_text_epoch++; }\n"),
    ("    uint32_t first_page = phys >> DIRTY_RAM_PAGE_SHIFT;\n    uint32_t last_page = end >> DIRTY_RAM_PAGE_SHIFT;\n    for (uint32_t page = first_page; page <= last_page; page++) {\n        dirty_ram_bitmap",
     "    if (phys < text_ref_hi && end >= text_ref_lo) g_rr_text_epoch++;   /* RR TEXT_SETTLE */\n"
     "    uint32_t first_page = phys >> DIRTY_RAM_PAGE_SHIFT;\n    uint32_t last_page = end >> DIRTY_RAM_PAGE_SHIFT;\n    for (uint32_t page = first_page; page <= last_page; page++) {\n        dirty_ram_bitmap"),
    ("void dirty_ram_set_bitmap_words(const uint32_t* words, uint32_t count) {\n", "void dirty_ram_set_bitmap_words(const uint32_t* words, uint32_t count) {\n    g_rr_text_epoch++;   /* RR TEXT_SETTLE */\n"),
    ("void dirty_ram_reset_for_boot(void) {\n", "void dirty_ram_reset_for_boot(void) {\n    g_rr_text_epoch++;   /* RR TEXT_SETTLE */\n"),
    ("    text_ref_image = (uint8_t *)bytes;", "    g_rr_text_epoch++;   /* RR TEXT_SETTLE */\n    text_ref_image = (uint8_t *)bytes;")]
TEXT_SETTLE = r"""
RRTextMemo g_rr_text_memo[RR_TEXT_MEMO];
int rr_text_ok_slow(uint32_t addr) {
    extern int psx_game_text_native_ok(uint32_t addr);
    s_rr_text_compared = 0;
    if (!psx_game_text_native_ok(addr)) return 0;
    if (!s_rr_text_compared) { RRTextMemo *m = &g_rr_text_memo[(addr >> 2) & (RR_TEXT_MEMO - 1u)]; m->addr = addr; m->key = g_rr_text_epoch; }
    return 1;
}
void rr_text_settle(void) {
    static uint8_t settled[DIRTY_RAM_PAGE_COUNT];   /* a page that keeps being written is left alone after a while */
    if (!text_ref_image || text_ref_hi <= text_ref_lo || text_ref_hi > RAM_LIVE) return;
    const uint32_t size = 1u << DIRTY_RAM_PAGE_SHIFT, first = (text_ref_lo + size - 1u) >> DIRTY_RAM_PAGE_SHIFT, end = text_ref_hi >> DIRTY_RAM_PAGE_SHIFT;
    for (uint32_t p = first; p < end; p++) {
        const uint32_t bit = 1u << (p & 31u), at = p << DIRTY_RAM_PAGE_SHIFT;
        if (!(text_modified_bitmap[p >> 5] & bit) || settled[p] >= 8u || dirty_ram_is_dirty(at) ||
            memcmp(ram + at, text_ref_image + (at - text_ref_lo), size) != 0) continue;
        text_modified_bitmap[p >> 5] &= ~bit; settled[p]++;
    }
}
"""
TEXT_MEMO_DECL = """#define RR_TEXT_MEMO 4096u
typedef struct { uint32_t addr, key; } RRTextMemo;
"""
TEXT_GUARD_NEW = (TEXT_MEMO_DECL + TEXT_FLAG + TEXT_GUARD_OLD +
                  "    { uint32_t rr_pg = phys >> DIRTY_RAM_PAGE_SHIFT;   /* RR: sticky bit already set */\n"
                  "      if (text_modified_bitmap[rr_pg >> 5] & (1u << (rr_pg & 31u))) return; }\n")

# The idle-loop detector (race_timing.c psx_idle_note_check) skips a polling
# loop only if the loop leaves memory unchanged. It used to require zero
# stores, so a wait loop that stores the same value every pass never
# qualified: Road Rash's GPU packet allocator (0x80021C98) rewrites its
# buffer index with the value already there while it waits for a buffer,
# about 13% of the emulation thread at max settings (6 Dec 2026, line-table
# profile). g_rr_store_changes counts the stores that change memory: the lean
# stores compare the bytes, and every store through the full path counts
# (MMIO, DMA, cache-isolated, host and lockstep stores included), so the
# evidence only gets weaker for same-value RAM stores. A same-value RAM store
# leaves RAM, the code-page bits (text guard: set on the first such store;
# dirty pages: sticky) and the Precise-vertices shadow (same register
# shadow each pass) as they were, so a pass that only makes such stores is
# a fixed point like a pass with no stores.
STORE_COUNT_OLD = 'uint64_t g_guest_store_count = 0;\n'
STORE_COUNT_NEW = ('uint64_t g_guest_store_count = 0;\n'
                   'uint64_t g_rr_store_changes = 0;   /* RR: stores that changed memory (memory_fast.py) */\n')
STORE_RAW = [f'static void psx_write_{w}_raw(uint32_t addr, {t} val) {{\n    g_guest_store_count++;\n'
             for w, t in (('word', 'uint32_t'), ('half', 'uint16_t'), ('byte', 'uint8_t'))]

def extend(src):
    if src.count(TEXT_GUARD_OLD) != 1:
        raise RuntimeError(f'memory_fast: expected one text_guard_note_write head, found {src.count(TEXT_GUARD_OLD)}')
    if src.count('text_modified_bitmap[page >> 5] |= (1u << (page & 31u));') != 1:
        raise RuntimeError('memory_fast: text_modified_bitmap is set somewhere new; review TEXT_GUARD')
    for old in (TEXT_FLAG_OLD, TEXT_ENTRY_OLD, TEXT_CLEAN_OLD, RESYNC_OLD):
        if src.count(old) != 1:
            raise RuntimeError(f'memory_fast: expected one {old!r}, found {src.count(old)}; review TEXT_SETTLE')
    src = src.replace(TEXT_FLAG_OLD, "        rr_text_flag(page);\n")
    for old, new in TEXT_DIRTY:
        if src.count(old) != 1:
            raise RuntimeError(f'memory_fast: expected one {old[:70]!r}, found {src.count(old)}; review TEXT_SETTLE')
        src = src.replace(old, new)
    if len([l for l in src.split('\n') if 'dirty_ram_bitmap[' in l and '=' in l.split('dirty_ram_bitmap[', 1)[1].replace('==', '')]) != 4:
        raise RuntimeError('memory_fast: dirty_ram_bitmap is set somewhere new; review TEXT_SETTLE')
    src = src.replace(TEXT_ENTRY_OLD, TEXT_ENTRY_NEW)
    src = src.replace(TEXT_CLEAN_OLD, "            if (clean) continue;\n        }\n        s_rr_text_compared = 1;   /* RR TEXT_SETTLE */\n")
    src = src.replace(RESYNC_OLD, RESYNC_OLD + "    g_rr_text_epoch++;   /* RR TEXT_SETTLE */\n")
    src = src.replace(TEXT_GUARD_OLD, TEXT_GUARD_NEW)
    if src.count(RESET_OLD) != 1 or len([l for l in src.split('\n') if 'overlay_page_gen[' in l and '++' not in l and 'static' not in l and 'sum +=' not in l]):
        raise RuntimeError('memory_fast: the page generations are reset or set somewhere new; review OV_MEMO')
    src = src.replace(RESET_OLD, RESET_NEW)
    if src.count(IMASK_OLD) != 1:
        raise RuntimeError(f'memory_fast: expected one I_MASK write, found {src.count(IMASK_OLD)}')
    src = src.replace(IMASK_OLD, IMASK_NEW)
    if src.count(BG_OLD) != 1:
        raise RuntimeError(f'memory_fast: expected one psx_write_word head, found {src.count(BG_OLD)}')
    src = src.replace(BG_OLD, BG_NEW)
    if src.count(STORE_COUNT_OLD) != 1:
        raise RuntimeError(f'memory_fast: expected one g_guest_store_count definition, found {src.count(STORE_COUNT_OLD)}')
    src = src.replace(STORE_COUNT_OLD, STORE_COUNT_NEW)
    for head in STORE_RAW:
        if src.count(head) != 1:
            raise RuntimeError(f'memory_fast: expected one {head.splitlines()[0]!r}, found {src.count(head)}')
        src = src.replace(head, head + '    g_rr_store_changes++;   /* RR: full-path stores count as changes */\n')
    if src.count('g_guest_store_count++;') != 3:
        raise RuntimeError('memory_fast: guest stores are counted somewhere new; review STORE_RAW')
    for needle in ('static uint8_t scratchpad[SCRATCHPAD_SIZE];', 'static uint8_t ram[RAM_SIZE];',
                   '#define D44_PHYS 0x00079D44u', 'static inline void text_guard_note_write(',
                   'static inline void overlay_watch_note_write(', 'static inline int cpu_store_isolated(void)',
                   'void psx_write_byte(uint32_t addr, uint8_t val)'):
        if src.count(needle) != 1:
            raise RuntimeError(f'memory_fast: expected one match for {needle!r}, found {src.count(needle)}')
    return src.rstrip('\n') + '\n' + FAST_STORES + SPAN + TEXT_SETTLE

if __name__ == '__main__':
    import pathlib, sys
    # latin-1 round-trips the framework's UTF-8 comments byte for byte
    pathlib.Path(sys.argv[2]).write_text(extend(pathlib.Path(sys.argv[1]).read_text(encoding='latin-1')), encoding='latin-1')
