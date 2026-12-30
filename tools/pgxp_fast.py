"""pgxp.cpp recipe: lighter Precise-vertices shadows (PROGRESS-0.15-lowend.md, 6 Dec 2026).

Precise vertices (texture_correction=2) keeps a shadow slot for every 32-bit word of guest
RAM, and the hooked game code copies a slot on every word load and store. On a low-end PC
those hooks were about a fifth of the game thread at max settings, a third of that waiting
on memory. Three things in the framework's engine cost memory traffic without serving the
game in this build; each is changed here without changing any shadow the picture reads:

1. The slot's projection record (PGXPProjection, 16 of its 36 bytes). It is only written
   while projection tracking is on, which only the framework's native-wide projection
   correction turns on (gpu.c psx_mod_set_native_wide_projection_correction). Road Rash
   never does (pc_services.cpp apply_aspect keeps native wide off), so every record stayed
   zero and every load and store copied 16 zero bytes. Here the record is gone (36 -> 20
   bytes a slot: about 40 MB less shadow with the 8 MB RAM), projection tracking stays off
   (pgxp_set_projection_tracking ignores a request), and the projection readers report
   "none", as they did.
2. The store trace ring (pgxp_store_ring, 262,144 records of 40 bytes): every shadowed
   SW / SH / SWC2 wrote a record, plus a copy of the source shadow taken only for it. Only
   the debug server reads it, and release builds have none. Here the ring starts on its
   first read (records from then on), and nothing is recorded or copied before that.
3. The triangle trace ring (pgxp_tri_ring, 65,536 records): the same, started on its
   first read. The per-triangle counters (pgxp_note_triangle) are unchanged.
4. Live map (19 Dec 2026): one bit a slot. Nearly every hooked load and store moves a word
   without a precise position, yet read or wrote its 20-byte slot (a likely cache miss, worse
   on phones). A clear bit means the slot holds no tracked half, so those loads and stores,
   and invalidating such a word, no longer touch the slot. Every path that can give a slot a
   tracked half sets its bit (pgxp_ptr_w, the word-shadow restore, the render-pass rollback);
   a bit is cleared only together with the slot (pv_kill). A half store into an untracked word
   takes the other half from guest RAM, which is what the slot's value tracked.
"""

def _sub(src, old, new):
    if src.count(old) != 1:
        raise RuntimeError(f'pgxp_fast: expected one match for {old[:70]!r}, found {src.count(old)}')
    return src.replace(old, new)

LIVE = r'''
/* ---- RR live map (RoadRashJailbreak/tools/pgxp_fast.py) ---- */
extern "C" uint8_t *g_psx_ram;
static uint8_t s_rr_live[((size_t)PGXP_SHADOW_WORDS + PGXP_SCRATCH_WORDS + 7u) / 8u];
/* The slot's index as ck_index gives it, from the address alone; -1: no slot. */
static inline int64_t pgxp_live_index(uint32_t addr) {
    const uint32_t m = addr & 0x1FFFFFFFu;
    if (__builtin_expect(m < PSX_MAIN_RAM_WINDOW_BYTES, 1)) return (int64_t)(psx_ram_canonical_offset(m) >> 2);
    if ((m & 0xFFFFFC00u) == 0x1F800000u) return (int64_t)PGXP_SHADOW_WORDS + ((m & 0x3FCu) >> 2);
    if (!s_ram) return -1;
    const PGXPValue *pv = pgxp_ptr(addr);
    return pv ? (int64_t)(pv - s_ram) : -1;
}
static inline int pgxp_live(uint32_t addr) {
    const int64_t i = pgxp_live_index(addr);
    return i >= 0 && (s_rr_live[i >> 3] >> (i & 7) & 1);
}
static inline void pgxp_live_set(uint32_t addr) {
    const int64_t i = pgxp_live_index(addr);
    if (i >= 0) s_rr_live[i >> 3] |= (uint8_t)(1u << (i & 7));
}
static inline void pgxp_live_clear(uint32_t addr) {
    const int64_t i = pgxp_live_index(addr);
    if (i >= 0) s_rr_live[i >> 3] &= (uint8_t)~(1u << (i & 7));
}
'''

# A whole-word copy (LW, then SW) and a store with nothing tracked, for the native mesh loops (source/mesh_fast.h).
MESH = r'''
/* The graphics worker's copy of a word's shadow (gpu_geometry.py rr_gw_push): its flags, 0 when nothing usable. */
extern "C" int rr_pgxp_snap(uint32_t addr, uint32_t word, int32_t *x, int32_t *y, uint16_t *z) {
    if (!g_pgxp_active || !pgxp_live(addr)) return 0;
    const PGXPValue *pv = pgxp_ptr(addr);
    if (!pv || pv->gen != s_gen || pv->value != word || (pv->flags & PGXP_F_VXY) != PGXP_F_VXY) return 0;
    *x = pv->x16; *y = pv->y16; *z = (pv->flags & PGXP_F_VZ) ? pv->z : 0;
    return pv->flags;
}
/* Whole runs of the native mesh loops (mesh_fast.h, 28 Dec 2026): the same shadows as a word at a time. */
static inline int rr_run(uint32_t addr, uint32_t words, int64_t *at) {   /* a run of slots that lie one after the other */
    const int64_t i = pgxp_live_index(addr), j = pgxp_live_index(addr + 4u * (words - 1u));
    *at = i; return i >= 0 && j == i + (int64_t)words - 1 && (i >= (int64_t)PGXP_SHADOW_WORDS || s_ram != nullptr);
}
static inline PGXPValue *rr_slot(int64_t i) { return i < (int64_t)PGXP_SHADOW_WORDS ? &s_ram[i] : &s_scratch[i - (int64_t)PGXP_SHADOW_WORDS]; }
static inline int rr_live_at(int64_t i) { return s_rr_live[i >> 3] >> (i & 7) & 1; }
static inline void rr_drop(int64_t i) { if (rr_live_at(i)) { pv_kill(rr_slot(i)); s_rr_live[i >> 3] &= (uint8_t)~(1u << (i & 7)); } }
/* 1 when both runs can be handled here: `packets` (words) and the projected corners `xy` (n words). */
extern "C" int rr_pgxp_faces_begin(uint32_t packets, uint32_t words, uint32_t xy, uint32_t n, int64_t at[2]) {
    return g_pgxp_active && s_ck_depth == 0 && rr_run(packets, words, &at[0]) && rr_run(xy, n, &at[1]);
}
/* One packet of `words` words at slot p: a corner's position every `step` words from `first`, nothing on the others. */
extern "C" void rr_pgxp_face(int64_t p, uint32_t words, uint32_t first, uint32_t step, uint32_t corners, int64_t xy, const uint32_t *v, const uint32_t *px) {
    uint32_t live; std::memcpy(&live, &s_rr_live[p >> 3], 4);
    const uint32_t sh = (uint32_t)(p & 7), mask = ((1u << words) - 1u) << sh; uint32_t set = 0, k = first;
    PGXPValue *to = rr_slot(p);
    for (uint32_t i = 0; i < corners; i++, k += step) {
        const int64_t s = xy + v[i]; PGXPValue *from = rr_slot(s);
        if (!rr_live_at(s) || from->gen != s_gen) continue;
        if (from->value != px[i]) pv_validate(from, px[i]);
        if (from->flags) { to[k] = *from; set |= 1u << (k + sh); }
    }
    for (uint32_t old = live & mask & ~set; old; old &= old - 1u) pv_kill(&to[(uint32_t)__builtin_ctz(old) - sh]);
    live = (live & ~mask) | set; std::memcpy(&s_rr_live[p >> 3], &live, 4);
}
/* Projected corners i of a part: the position GTE op + SWC2 would leave at slot at + i (gte.cpp projection, below). */
extern "C" int rr_pgxp_corners_begin(uint32_t xy, uint32_t n, int64_t *at) { return g_pgxp_active && s_ck_depth == 0 && !s_store_ring && rr_run(xy, n, at); }
extern "C" void rr_pgxp_corner(int64_t i, uint32_t packed, int32_t x16, int32_t y16, uint16_t z, const int64_t mac[3], int32_t ir1, int32_t ir2,
                               int32_t h, int32_t ofx, int32_t ofy, int32_t xn, int32_t xd) {
    int32_t ex, ey;
    if (s_preserve_projection && pgxp_project_precise(mac[0], mac[1], mac[2], 12, ir1, ir2, z, (uint32_t)h, ofx, ofy, xn, xd, &ex, &ey) &&
        pgxp_ppp_accept(ex, ey, packed)) { x16 = ex; y16 = ey; }
    s_stats.produced++;
    PGXPValue *pv = rr_slot(i);
    pv->x16 = x16; pv->y16 = y16; pv->z = z; pv->flags = (uint16_t)(PGXP_F_VXY | (z ? PGXP_F_VZ : 0)); pv->value = packed; pv->gen = s_gen;
    s_rr_live[i >> 3] |= (uint8_t)(1u << (i & 7));
}
/* MAC1-3 stored at 16 bytes a corner: nothing tracked there. */
extern "C" void rr_pgxp_clear_word(uint32_t dst);
extern "C" void rr_pgxp_clear_macs(uint32_t addr, uint32_t corners) {
    int64_t i;
    if (!g_pgxp_active || !corners) return;
    if (s_ck_depth || !rr_run(addr, 4u * corners, &i)) { for (uint32_t k = 0; k < 4u * corners; k++) if ((k & 3u) != 3u) rr_pgxp_clear_word(addr + 4u * k); return; }
    for (int64_t k = i, end = i + 4 * (int64_t)corners; k < end; ) {
        if (!(k & 7) && k + 8 <= end && !s_rr_live[k >> 3]) { k += 8; continue; }
        if (((k - i) & 3) != 3) rr_drop(k);
        k++;
    }
}
/* A run of words with nothing tracked on them. */
extern "C" void rr_pgxp_clear_run(uint32_t addr, uint32_t words) {
    int64_t i;
    if (!g_pgxp_active || !words) return;
    if (s_ck_depth || !rr_run(addr, words, &i)) { for (uint32_t k = 0; k < words; k++) rr_pgxp_clear_word(addr + 4u * k); return; }
    for (const int64_t end = i + (int64_t)words; i < end; i++) rr_drop(i);
}
/* Tests: what is tracked on a run of words. */
extern "C" uint32_t rr_pgxp_print(uint32_t addr, uint32_t words) {
    uint32_t h = 2166136261u;
    for (uint32_t k = 0; k < words; k++) {
        const uint32_t a = addr + 4u * k; const PGXPValue *pv = pgxp_live(a) ? pgxp_ptr(a) : nullptr;
        const uint32_t w[5] = { pv && pv->gen == s_gen && pv->flags, pv ? (uint32_t)pv->x16 : 0, pv ? (uint32_t)pv->y16 : 0, pv ? pv->z | (uint32_t)pv->flags << 16 : 0, pv ? pv->value : 0 };
        for (int j = 0; j < 5; j++) h = (h ^ (w[0] ? w[j] : 0u)) * 16777619u;
    }
    return h;
}
/* A snapped position as the GPU takes it (pgxp_get_precise_vertex_impl): 1 taken, 0 the whole pixels, -1 not this packet's. */
extern "C" int rr_pgxp_take(uint32_t word, int flags, int32_t ix, int32_t iy, int32_t *x, int32_t *y) {
    int why = 1;
    if (s_enabled && flags) {
        const int32_t px = field_rebase(*x, word & 0xFFFFu, ix), py = field_rebase(*y, word >> 16, iy);
        why = pgxp_accept(px, py, ix, iy, word, (uint16_t)flags);
        if (!why) { *x = px; *y = py; return 1; }
    }
    *x = ix * 65536; *y = iy * 65536;
    return why == 1 ? -1 : 0;
}
extern "C" void rr_pgxp_clear_word(uint32_t dst) {
    if (!g_pgxp_active || !pgxp_live(dst)) return;
    PGXPValue *pv = pgxp_ptr_w(dst);
    if (!pv) return;
    pv_kill(pv);
    if (s_ck_depth == 0) pgxp_live_clear(dst);
}
extern "C" void rr_pgxp_move_word(uint32_t dst, uint32_t src, uint32_t value) {
    if (!g_pgxp_active) return;
    PGXPValue *from = pgxp_live(src) ? pgxp_ptr_w(src) : nullptr;
    if (from && from->gen == s_gen) {
        pv_validate(from, value);
        if (from->flags) { if (PGXPValue *to = pgxp_ptr_w(dst)) *to = *from; return; }
    }
    rr_pgxp_clear_word(dst);
}
'''

NOTE = '/* RR pgxp_fast.py: see RoadRashJailbreak/tools/pgxp_fast.py. */\n'

def extend(src):
    # 1. No projection record in the shadow slot.
    src = _sub(src,
        "    uint32_t gen;        /* valid iff == s_gen (O(1) invalidate-all)          */\n"
        "    PGXPProjection projection;\n"
        "};\n",
        "    uint32_t gen;        /* valid iff == s_gen (O(1) invalidate-all)          */\n"
        "    /* RR (pgxp_fast.py): no PGXPProjection record. Only projection tracking\n"
        "     * wrote it, and it stays off in this build. */\n"
        "};\n")
    src = _sub(src,
        "extern \"C\" void pgxp_set_projection_tracking(int enabled) {\n"
        "    if (s_projection_tracking == !!enabled) return;\n"
        "    s_projection_tracking = !!enabled;\n"
        "    pgxp_invalidate_all();\n"
        "}\n",
        "extern \"C\" void pgxp_set_projection_tracking(int enabled) {\n"
        "    (void)enabled;   /* RR (pgxp_fast.py): slots carry no projection record */\n"
        "}\n")
    src = _sub(src, "        receipt.projection = source->projection;\n", "")
    src = _sub(src, "        restored.projection = in->projection;\n", "")
    src = _sub(src,
        "    if (!g_pgxp_active || !s_projection_tracking || !projection) return;\n"
        "    s_gte[14].projection = *projection;\n"
        "    s_gte[14].flags |= PGXP_F_PROJECTION;\n"
        "    s_gte[15] = s_gte[14];\n",
        "    (void)projection;   /* RR (pgxp_fast.py): projection tracking stays off */\n")
    src = _sub(src, "    if (out) *out = pv->projection;\n", "    if (out) *out = PGXPProjection{};\n")
    # 2. The store trace ring starts on its first read.
    src = _sub(src,
        "    if (enabled && !s_store_ring)\n"
        "        s_store_ring = (PGXPStoreRecord *)std::calloc(PGXP_STORE_RING_CAP,\n"
        "                                                      sizeof(PGXPStoreRecord));\n",
        "    /* RR (pgxp_fast.py): the store ring starts on its first read (pgxp_store_ring). */\n")
    src = _sub(src,
        "extern \"C\" uint64_t pgxp_store_ring(const PGXPStoreRecord **ring, uint32_t *cap) {\n",
        "extern \"C\" uint64_t pgxp_store_ring(const PGXPStoreRecord **ring, uint32_t *cap) {\n"
        "    if (!s_store_ring && s_enabled)\n"
        "        s_store_ring = (PGXPStoreRecord *)std::calloc(PGXP_STORE_RING_CAP,\n"
        "                                                      sizeof(PGXPStoreRecord));\n")
    src = _sub(src,
        "        PGXPValue before;\n"
        "        std::memset(&before, 0, sizeof before);\n"
        "        if (src) before = *src;\n",
        "        PGXPValue before;\n"
        "        std::memset(&before, 0, sizeof before);\n"
        "        if (src && s_store_ring) before = *src;   /* only the trace record reads it */\n")
    src = _sub(src,
        "        const PGXPValue before = *src;\n",
        "        PGXPValue before{};\n"
        "        if (s_store_ring) before = *src;   /* only the trace record reads it */\n")
    # 3. The triangle trace ring starts on its first read.
    src = _sub(src,
        "static PGXPTriRecord s_tri_ring[PGXP_TRI_RING_CAP];\n",
        "static PGXPTriRecord s_tri_ring[PGXP_TRI_RING_CAP];\n"
        "static int           s_tri_ring_on = 0;   /* RR (pgxp_fast.py): set by its first read */\n")
    src = _sub(src,
        "extern \"C\" void pgxp_note_triangle_detail(const PGXPTriRecord *rec) {\n",
        "extern \"C\" void pgxp_note_triangle_detail(const PGXPTriRecord *rec) {\n"
        "    if (!s_tri_ring_on) return;\n")
    src = _sub(src,
        "    *cap = PGXP_TRI_RING_CAP;\n",
        "    *cap = PGXP_TRI_RING_CAP;\n"
        "    s_tri_ring_on = 1;\n")
    # The graphics worker (gpu_geometry.py) reads the copies that came with its words, and leaves the statistics alone.
    src = _sub(src, "    const int count = !probe;\n",
        "    int32_t wx = 0, wy = 0; uint16_t wz = 0, wf = 0;\n"
        "    const int worker = rr_gw_vertex(addr, &wx, &wy, &wz, &wf);   /* RR (pgxp_fast.py) */\n"
        "    const int count = !probe && !worker;\n")
    src = _sub(src, "    if (s_enabled && addr != 0xFFFFFFFFu) {\n        PGXPValue *pv = pgxp_ptr(addr);\n        if (pv && pv->gen == s_gen && (pv->flags & PGXP_F_VXY) != 0) {\n",
        "    if (worker) {\n"
        "        if (s_enabled && wf && addr != 0xFFFFFFFFu) { px = wx; py = wy; pz = wz; pflags = wf; have = PGXP_SRC_DATAFLOW; }\n"
        "    } else if (s_enabled && addr != 0xFFFFFFFFu) {\n        PGXPValue *pv = pgxp_ptr(addr);\n        if (pv && pv->gen == s_gen && (pv->flags & PGXP_F_VXY) != 0) {\n")
    src = _sub(src, "    const int fallback_hit = !have && s_position_fallback &&\n", "    const int fallback_hit = !have && !worker && s_position_fallback &&\n")
    src = _sub(src, "    if (!s_enabled) return 0;\n    s_stats.word_lookups++;\n",
        "    if (!s_enabled) return 0;\n"
        "    {   int32_t wx, wy; uint16_t wz, wf;   /* RR (pgxp_fast.py) */\n"
        "        if (rr_gw_vertex(addr, &wx, &wy, &wz, &wf)) {\n"
        "            if (!wf) return 0;\n"
        "            if (x16) *x16 = wx;\n            if (y16) *y16 = wy;\n            if (z) *z = wz;\n"
        "            return wz != 0;\n        }\n    }\n"
        "    s_stats.word_lookups++;\n")
    src = _sub(src, "extern \"C\" void pgxp_note_triangle(int precise) {\n",
        "extern \"C\" void pgxp_note_triangle(int precise) {\n    { int32_t a, b; uint16_t c, d; if (rr_gw_vertex(0, &a, &b, &c, &d)) return; }   /* RR (pgxp_fast.py) */\n")
    # 4. The live map.
    src = _sub(src,
        "static inline PGXPValue *pgxp_ptr_w(uint32_t addr) {\n",
        LIVE + "static inline PGXPValue *pgxp_ptr_w(uint32_t addr) {\n"
        "    pgxp_live_set(addr);\n")
    src = _sub(src, "        *e->slot = e->old;\n",
               "        *e->slot = e->old;\n"
               "        s_rr_live[e->index >> 3] |= (uint8_t)(1u << (e->index & 7u));   /* RR (pgxp_fast.py) */\n")
    src = _sub(src, "    PGXPValue *destination = pgxp_ptr(addr);\n",
               "    PGXPValue *destination = pgxp_ptr(addr);\n    pgxp_live_set(addr);   /* RR (pgxp_fast.py) */\n")
    src = _sub(src, "    PGXPValue *pv = pgxp_ptr_w(addr);       /* a render pass rolls it back */\n",
               "    if (!pgxp_live(addr)) return;           /* RR (pgxp_fast.py): nothing tracked there */\n"
               "    PGXPValue *pv = pgxp_ptr_w(addr);       /* a render pass rolls it back */\n")
    src = _sub(src,
        "extern \"C\" void psx_pgxp_load(struct CPUState *cpu, uint32_t instr,\n"
        "                              uint32_t addr, uint32_t value) {\n"
        "    (void)cpu;\n"
        "    if (!g_pgxp_active) return;\n"
        "    uint32_t rt = f_rt(instr);\n"
        "    if (rt == 0) return;\n",
        "static __attribute__((noinline)) void rr_pgxp_load_full(uint32_t instr, uint32_t addr, uint32_t value);\n"
        "extern \"C\" void psx_pgxp_load(struct CPUState *cpu, uint32_t instr,\n"
        "                              uint32_t addr, uint32_t value) {\n"
        "    (void)cpu;\n"
        "    if (!g_pgxp_active) return;\n"
        "    const uint32_t rt = f_rt(instr);\n"
        "    if (rt == 0) return;\n"
        "    /* RR (pgxp_fast.py): LW of a word with nothing tracked: the register is untracked.\n"
        "     * The same for LH / LHU with cpu mode off: the known upper half they note only serves\n"
        "     * the cpu-mode re-packing, and it made every half-word copy look tracked. */\n"
        "    {\n"
        "        const uint32_t op = f_op(instr);\n"
        "        if ((op == 0x23 || ((op == 0x21 || op == 0x25) && !s_cpu_mode)) && !pgxp_live(addr)) {\n"
        "            pv_kill(&s_gpr[rt]); sc_kill(&s_gpr_s[rt]); return;\n"
        "        }\n"
        "    }\n"
        "    rr_pgxp_load_full(instr, addr, value);\n"
        "}\n"
        "static void rr_pgxp_load_full(uint32_t instr, uint32_t addr, uint32_t value) {\n"
        "    uint32_t rt = f_rt(instr);\n")
    src = _sub(src,
        "        PGXPValue *src = pgxp_ptr(addr);\n"
        "        int hi_half = (addr >> 1) & 1;\n",
        "        PGXPValue *src = pgxp_live(addr) ? pgxp_ptr(addr) : nullptr;   /* RR (pgxp_fast.py) */\n"
        "        int hi_half = (addr >> 1) & 1;\n")
    src = _sub(src,
        "extern \"C\" void psx_pgxp_store(struct CPUState *cpu, uint32_t instr,\n"
        "                               uint32_t addr, uint32_t value) {\n"
        "    (void)cpu;\n"
        "    if (!g_pgxp_active) return;\n"
        "    PGXPValue *dst = pgxp_ptr_w(addr);\n"
        "    if (!dst) return;\n",
        "static __attribute__((noinline)) void rr_pgxp_store_full(uint32_t instr, uint32_t addr, uint32_t value);\n"
        "extern \"C\" void psx_pgxp_store(struct CPUState *cpu, uint32_t instr,\n"
        "                               uint32_t addr, uint32_t value) {\n"
        "    (void)cpu;\n"
        "    if (!g_pgxp_active) return;\n"
        "    /* RR (pgxp_fast.py): SW / SH of an untracked register to a word with nothing tracked. */\n"
        "    {\n"
        "        const uint32_t rt = f_rt(instr), op = f_op(instr);\n"
        "        const PGXPValue *s = &s_gpr[rt];\n"
        "        if ((op == 0x2B || op == 0x29) && (rt == 0 || s->gen != s_gen || s->flags == 0) &&\n"
        "            !s_cpu_mode && !s_store_ring && !pgxp_live(addr)) return;\n"
        "    }\n"
        "    rr_pgxp_store_full(instr, addr, value);\n"
        "}\n"
        "static void rr_pgxp_store_full(uint32_t instr, uint32_t addr, uint32_t value) {\n"
        "    const int was_live = pgxp_live(addr);\n"
        "    PGXPValue *dst = pgxp_ptr_w(addr);\n"
        "    if (!dst) return;\n"
        "    if (!was_live) pv_kill(dst);   /* its value was not kept current */\n")
    # An untracked word stored over a tracked one: the slot is dropped with its bit.
    src = _sub(src,
        "        note_store(0x2B, rt, src ? &before : nullptr, addr, value, dst);\n        return;\n",
        "        note_store(0x2B, rt, src ? &before : nullptr, addr, value, dst);\n"
        "        if (dst->flags == 0 && s_ck_depth == 0) { pv_kill(dst); pgxp_live_clear(addr); }   /* RR */\n"
        "        return;\n")
    src = _sub(src,
        "        if (dst->gen != s_gen) pv_reset(dst, half << (hi_half ? 16 : 0));\n",
        "        if (dst->gen != s_gen) {   /* RR (pgxp_fast.py): the other half is what guest RAM holds */\n"
        "            uint32_t word = half << (hi_half ? 16 : 0);\n"
        "            const uint32_t m = addr & 0x1FFFFFFCu;\n"
        "            if (m < PSX_MAIN_RAM_WINDOW_BYTES) std::memcpy(&word, g_psx_ram + psx_ram_canonical_offset(m), 4);\n"
        "            pv_reset(dst, word);\n"
        "        }\n")
    src = _sub(src,
        "    case 0x32: {                               /* LWC2: gte[rt] <- [addr]     */\n"
        "        PGXPValue *src = pgxp_ptr_w(addr);     /* validation may mutate it    */\n",
        "    case 0x32: {                               /* LWC2: gte[rt] <- [addr]     */\n"
        "        PGXPValue *src = pgxp_live(addr) ? pgxp_ptr_w(addr) : nullptr;   /* RR (pgxp_fast.py) */\n")
    src = _sub(src,
        "                if (src->flags & (hi_half ? PGXP_F_DY : PGXP_F_DX))\n"
        "                    dst->flags |= PGXP_F_DX;\n"
        "            }\n"
        "        }\n",
        "                if (src->flags & (hi_half ? PGXP_F_DY : PGXP_F_DX))\n"
        "                    dst->flags |= PGXP_F_DX;\n"
        "            }\n"
        "        }\n"
        "        if (!s_cpu_mode && !(dst->flags & PGXP_F_VX)) pv_kill(dst);   /* RR (pgxp_fast.py) */\n")
    src = _sub(src,
        "        note_store(0x29, rt, src, addr, half, dst);\n        return;\n",
        "        note_store(0x29, rt, src, addr, half, dst);\n"
        "        if (dst->flags == 0 && s_ck_depth == 0) { pv_kill(dst); pgxp_live_clear(addr); }   /* RR */\n"
        "        return;\n")
    # floor() is a library call on a plain x86-64 target, made for every projected vertex and every
    # precise half. All four uses are range-checked first, so a truncation and a step down is the
    # same value (19 Dec 2026). INT32_MIN is also what an out-of-range conversion gives on x86.
    src = _sub(src, "#include <cstring>\n",
        "#include <cstring>\n"
        "extern \"C\" int rr_gw_vertex(uint32_t addr, int32_t *x, int32_t *y, uint16_t *z, uint16_t *flags);   /* gpu_geometry.py */\n"
        "static inline int32_t rr_floor_i32(double v) {   /* RR (pgxp_fast.py) */\n"
        "    const int32_t i = (int32_t)v;\n"
        "    return i - (int32_t)(i != INT32_MIN && v < (double)i);\n"
        "}\n")
    src = _sub(src, "std::floor(v) != (double)half", "rr_floor_i32(v) != half")
    src = _sub(src, "(int32_t)std::floor(v * 65536.0)", "rr_floor_i32(v * 65536.0)")
    src = _sub(src, "(int32_t)std::floor(fx)", "rr_floor_i32(fx)")
    src = _sub(src, "(int32_t)std::floor(fy)", "rr_floor_i32(fy)")
    return NOTE + src + MESH

if __name__ == '__main__':
    import sys
    open(sys.argv[2], 'w', encoding='utf-8').write(extend(open(sys.argv[1], encoding='utf-8').read()))
