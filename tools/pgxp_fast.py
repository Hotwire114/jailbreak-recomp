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
"""

def _sub(src, old, new):
    if src.count(old) != 1:
        raise RuntimeError(f'pgxp_fast: expected one match for {old[:70]!r}, found {src.count(old)}')
    return src.replace(old, new)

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
    return NOTE + src

if __name__ == '__main__':
    import sys
    open(sys.argv[2], 'w', encoding='utf-8').write(extend(open(sys.argv[1], encoding='utf-8').read()))
