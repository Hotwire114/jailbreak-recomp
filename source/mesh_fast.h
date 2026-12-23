// Native mesh drawing (21 Dec 2026). The game draws every rider, bike, car and roadside piece through two routines in
// SLUS-01053: 0x800220A4 projects a part's corners (one RTPS each) and 0x800251E4 turns its faces into GPU packets.
// With every rider's full model that was a third of the game thread. Here the two inner loops run as PC code, with the
// same results byte for byte (packets, ordering table, projected corners, Precise-vertices shadows). Offline only: the
// loops cost no guest time here, and online every PC must run the same frame, whichever version it has.
// Included at the end of gte.cpp (runtime-CMakeLists.txt), for its projection. Called from rider_enhancements.cpp's PC
// observer at 0x80022110 (corner loop) and 0x8002578C (a part's faces). RR_MESH_NATIVE=0 turns it off; RR_MESH_CHECK=1
// (tests) runs both on every 40th call and compares guest memory.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
extern "C" {
uint8_t *rr_guest_span(uint32_t addr, uint32_t bytes);               /* memory_fast.py: RAM, scratchpad or mod memory */
uint8_t *memory_get_ram_ptr(void);
void rr_pgxp_move_word(uint32_t dst, uint32_t src, uint32_t value);  /* pgxp_fast.py: LW + SW */
void rr_pgxp_clear_word(uint32_t dst);                               /* a store with nothing tracked */
void psx_pgxp_cop2(struct CPUState *cpu, uint32_t instr, uint32_t value, uint32_t addr);
int psx_netplay_active(void);
extern uint64_t g_guest_store_count, g_rr_store_changes;
extern int g_rr_fast_lean, g_psx_render_pass_active;
}
namespace rr_mesh {
using namespace PSXRecomp::GTE;
static inline uint32_t w32(const uint8_t *p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
static inline uint32_t w16(const uint8_t *p) { uint16_t v; std::memcpy(&v, p, 2); return v; }
static inline void p32(uint8_t *p, uint32_t v) { std::memcpy(p, &v, 4); }
static inline void p16(uint8_t *p, uint32_t v) { const uint16_t h = (uint16_t)v; std::memcpy(p, &h, 2); }

static bool usable() {
    static const int on = [] { const char *e = std::getenv("RR_MESH_NATIVE"); return e && *e == '0' ? 0 : 1; }();
    return on && g_rr_fast_lean && !g_psx_render_pass_active && !psx_netplay_active() && !s_gte_replay_sandbox &&
           s_speculative_depth == 0 && !g_psx_projection_command && !s_fgsrc;
}

/* 0x80022110: t0 corner (8 bytes), t4 their end, t1 / t3 / a3 the projected XY (4), outcode (1) and MAC1-3 (16) of each.
 * A pass stores the corner before it, so all but the last corner are done here and the game's own last pass finishes. */
static bool corners(CPUState *c) {
    uint32_t *r = c->gpr;
    const uint32_t from = r[8], count = (r[12] - from) / 8u;
    if (from != r[6] || count < 4 || count > 1024 || (r[12] - from) & 7u) return false;
    const uint32_t n = count - 1;   /* done here */
    const uint8_t *in = rr_guest_span(from, 8 * n);
    uint8_t *xy = rr_guest_span(r[9], 4 * n), *code = rr_guest_span(r[11], n), *out = rr_guest_span(r[7], 16 * n);
    if (!in || !xy || !code || !out || (r[9] & 3u) || (r[7] & 3u) || (from & 3u)) return false;
    PSXRecomp::GTE::GTEState g;
    gte_import_cpu_state(&g, c);
    const bool shadows = pgxp_active() != 0;
    int32_t z = 0;
    for (uint32_t i = 0; i < n; i++) {
        int16_t v[3];
        std::memcpy(v, in + 8 * i, 6);
        PSXRecomp::GTE::gte_rtps_internal(&g, v, false, 0x0180001u);
        p32(out + 16 * i, (uint32_t)g.MAC1); p32(out + 16 * i + 4, (uint32_t)g.MAC2); p32(out + 16 * i + 8, (uint32_t)g.MAC3);
        if (shadows) for (uint32_t k = 0; k < 3; k++) rr_pgxp_clear_word(r[7] + 16 * i + 4 * k);
        z = g.MAC3;
        if (i + 1 == n) break;       /* its XY and outcode: the game's last pass */
        const uint32_t s = (uint32_t)g.SXY[2];
        p32(xy + 4 * i, s);
        if (shadows) psx_pgxp_cop2(c, 0xE92E0000u, s, r[9] + 4 * i);
        const int32_t x = (int16_t)s, y = (int16_t)(s >> 16);
        code[i] = (uint8_t)((uint32_t)(z < 0x400) << 5 | (uint32_t)(z < 0x28) << 4 | (uint32_t)(y > 0xF0) << 3 |
                            (uint32_t)(y < 0) << 2 | (uint32_t)(x > 0x180) << 1 | (uint32_t)(x < 0));
    }
    psx_ws_note_gte_project((int)n);
    pgxp_gte_op_end(1);
    gte_export_cpu_state(c, &g);
    g_guest_store_count += 5 * n; g_rr_store_changes++;
    r[8] = from + 8 * n; r[9] += 4 * (n - 1); r[11] += n - 1; r[7] += 16 * n; r[5] = r[7] + 8; r[3] = (uint32_t)z;
    return true;
}

/* 0x8002578C: s0 the part, s3 its faces (0 when done), t4 the next packet, t8 the ordering table, s7 the projected XY. */
static bool faces(CPUState *c, uint32_t *next) {
    uint32_t *r = c->gpr;
    const uint32_t count = r[19], sp = r[29], t8 = r[24], s5 = r[21], s7 = r[23];
    if (!count || count > 4096) return false;
    const uint8_t *part = rr_guest_span(r[16], 0x18), *st = rr_guest_span(sp, 0x60), *s = rr_guest_span(0x1F800000u, 0x400);
    if (!part || !st || !s || r[22] != 0x1F800000u) return false;
    const uint8_t *list = rr_guest_span(w32(part + 0x14) + 4, 20 * count);
    const uint32_t zbase = w32(st + 0x38), kind = w32(st + 0x40), gouraud = w32(st + 0x48), flat = w32(st + 0x4C);
    const uint32_t shift = (w32(st + 0x34) + 2) & 31u, light = w32(s + 0x20C) & 31u;
    const uint8_t *ram = memory_get_ram_ptr(), *cv = rr_guest_span(w32(ram + 0x5ACB8), 1);
    uint32_t at = r[12];
    uint8_t *pk = rr_guest_span(at, 0x34 * count);
    if (!list || !cv || !pk || (at & 3u)) return false;
    /* The tables these faces index: checked at their far ends first. */
    uint32_t top = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *q = list + 20 * i;
        for (uint32_t k = 0; k < 3; k++) { const uint32_t v = w16(q + 12 + 2 * k); if (v > top) top = v; }
        if (w32(q) & 0x20000000u) { const uint32_t v = w16(q + 18); if (v > top) top = v; }
        if (w16(q + 6) > 0xD7u) return false;                        /* the texture page table in the scratchpad */
    }
    const uint32_t zat = zbase + 4 * s7;                             /* +16 a corner: its depth */
    const uint8_t *xy = rr_guest_span(s7, 4 * (top + 1)), *zs = rr_guest_span(zat, 16 * top + 4);
    const uint8_t *nm = gouraud ? rr_guest_span(s5, 2 * (top + 1)) : nullptr;
    const int32_t last = (int32_t)w32(s + 0x1C), z0 = (int32_t)w32(s + 4), k0 = (int32_t)w32(s);
    uint8_t *ot = last >= 0 && last < 0x4000 ? rr_guest_span(t8, 4 * ((uint32_t)last + 1)) : nullptr;
    if (!xy || !zs || !ot || (gouraud && !nm)) return false;
    if (!rr_guest_span(w32(ram + 0x5ACB8), top + 1)) return false;
    const bool shadows = pgxp_active() != 0;
    uint32_t s4 = r[20], s1 = r[17], stores = 0;
    const auto colour = [&](uint32_t v) {
        const uint32_t l = (uint32_t)(s[(w16(nm + 2 * v) + 0x140) & 0x3FF]) >> light;
        return w32(s + ((0x20 + 4 * l) & 0x3FC)); };
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *q = list + 20 * i;
        const uint32_t f = w32(q);
        if (kind == 2) { const uint32_t k = f >> 21 & 4u; s4 = w32(st + 0x20 + k); s1 = w32(st + 0x10 + k); }
        const uint32_t v0 = w16(q + 12), v1 = w16(q + 14), v2 = w16(q + 16), v3 = w16(q + 18);
        const int32_t deep = (int32_t)(w32(zs + 16 * v0) + w32(zs + 16 * v1) + 2 * w32(zs + 16 * v2)) >> shift;
        int32_t d;
        if (z0 < 0x1000) {
            const int32_t a = k0 + (int8_t)s[(deep >> 12) > 0 ? 0x19 + ((deep >> 11) > 0) : 0x18 + ((deep >> 11) > 0)];
            const int32_t b = (a < 0 ? 0 : a) + (3 - a < 0 ? 3 - a : 0);
            d = (int32_t)w16(s + 0xE + 2 * b) + ((deep - (int32_t)(w16(s + 6 + 2 * b) + (uint32_t)z0)) >> (a & 31));
        } else d = (deep - z0) >> (k0 & 31);
        const int32_t slot = (d < 0 ? 0 : d) + (last - d < 0 ? last - d : 0);
        const uint32_t p0 = w32(xy + 4 * v0), p1 = w32(xy + 4 * v1), p2 = w32(xy + 4 * v2);
        if (!(f & 0x80000000u)) {
            const int64_t x0 = (int16_t)p0, y0 = (int16_t)(p0 >> 16), x1 = (int16_t)p1, y1 = (int16_t)(p1 >> 16),
                          x2 = (int16_t)p2, y2 = (int16_t)(p2 >> 16);
            if ((int32_t)(x0 * (y1 - y2) + x1 * (y2 - y0) + x2 * (y0 - y1)) < 0) continue;
        }
        const bool quad = f & 0x20000000u;
        if (cv[v0] & cv[v1] & cv[v2] & (quad ? cv[v3] : 0xFF) & 0xF) continue;
        const uint32_t w = w32(q + 8), uv0 = (w16(q + 4) + s1) | w32(s + 0xA0 + 4 * w16(q + 6)), uv1 = ((f & 0xFFFF) + s1) | s4;
        const uint32_t words = gouraud ? (quad ? 12u : 9u) : (quad ? 9u : 7u);
        const uint32_t p3 = quad ? w32(xy + 4 * v3) : 0;
        uint8_t *o = pk;
        const uint32_t base = at, step = gouraud ? 12 : 8;
        p32(o, w32(ot + 4 * slot) | words << 24); p32(ot + 4 * slot, base);
        /* Packet order: corners 0, 1, 3, 2 (a triangle: 0, 1, 2). */
        const uint32_t vi[4] = {v0, v1, quad ? v3 : v2, v2}, px[4] = {p0, p1, quad ? p3 : p2, p2};
        for (uint32_t k = 0; k < (quad ? 4u : 3u); k++) {
            const uint32_t t = 4 + step * k;
            if (gouraud) p32(o + t, colour(vi[k]) | (k ? 0u : quad ? 0x3C000000u : 0x34000000u));
            else if (!k) p32(o + t, flat | (quad ? 0x2C000000u : 0x24000000u));
            p32(o + t + 4, px[k]);
            if (shadows) rr_pgxp_move_word(base + t + 4, s7 + 4 * vi[k], px[k]);
        }
        p32(o + 12, uv0); p32(o + 12 + step, uv1);
        if (quad) { p16(o + 12 + 2 * step, (w >> 16) + s1); p16(o + 12 + 3 * step, w + s1); }
        else p16(o + 12 + 2 * step, w16(q + 8) + s1);
        const uint32_t size = 4 * (words + 1);
        if (shadows) {
            rr_pgxp_clear_word(base); rr_pgxp_clear_word(base + 4); rr_pgxp_clear_word(t8 + 4 * (uint32_t)slot);
            for (uint32_t t = 12; t < size; t += step) rr_pgxp_clear_word(base + t);
            if (gouraud) for (uint32_t t = 16; t < size; t += 12) rr_pgxp_clear_word(base + t);
        }
        at += size; pk += size; stores += words + 2;
    }
    g_guest_store_count += stores; if (stores) g_rr_store_changes++;
    r[20] = s4; r[17] = s1;
    *next = at;
    return true;
}

/* ---- RR_MESH_CHECK: the native loop first, its memory kept, then the game's own on the same start. ---- */
struct Check { std::vector<uint8_t> want; uint32_t t4 = 0, z = 0, from = 0, end = 0; int on = 0; };
static Check chk;
static uint64_t chk_ok, chk_bad;
static uint32_t chk_calls;
static void check_begin(CPUState *c, int which) {
    uint8_t *ram = memory_get_ram_ptr(), *s = rr_guest_span(0x1F800000u, 0x400);
    std::vector<uint8_t> was(ram, ram + 0x200000), ws(s, s + 0x400);
    const CPUState keep = *c;
    uint32_t next = 0;
    const bool ok = which == 1 ? corners(c) : faces(c, &next);
    if (ok) {
        chk.want.assign(ram, ram + 0x200000); chk.want.insert(chk.want.end(), s, s + 0x400);
        chk.t4 = next; chk.z = c->gpr[3]; chk.end = keep.gpr[12]; chk.from = c->gpr[8]; chk.on = which;
    }
    std::memcpy(ram, was.data(), 0x200000); std::memcpy(s, ws.data(), 0x400); *c = keep;
}
static void check_end(CPUState *c) {
    const uint8_t *ram = memory_get_ram_ptr(), *s = rr_guest_span(0x1F800000u, 0x400);
    const uint32_t stack = c->gpr[29] & 0x1FFFFFu; uint32_t bad = 0, first = 0;
    for (uint32_t i = 0x10000u; i < 0x200400u; i += 4) {   /* below: the kernel's, an interrupt's saves */
        const uint8_t *now = i < 0x200000u ? ram + i : s + (i - 0x200000u);
        if (std::memcmp(now, &chk.want[i], 4) && !(i - stack < 0x88u)) { if (!bad++) first = i; }   /* its own frame: scratch */
    }
    if (chk.on == 2 && c->gpr[12] != chk.t4) bad++;
    if (chk.on == 1 && c->gpr[3] != chk.z) bad++;
    if (bad) { if (chk_bad++ < 12) std::printf("rr-mesh: %s differ in %u words, first %06X\n", chk.on == 1 ? "corners" : "faces", bad, first); }
    else chk_ok++;
    if (((chk_ok + chk_bad) % 200) == 0) std::printf("rr-mesh: checked, %llu same, %llu different\n", (unsigned long long)chk_ok, (unsigned long long)chk_bad);
    std::fflush(stdout); chk.on = 0;
}
}

/* 1: the PC is one of ours. */
extern "C" int rr_mesh_observe(uint32_t pc, CPUState *c) {
    using namespace rr_mesh;
    if (pc != 0x80022110u && pc != 0x8002578Cu && pc != 0x80025DB0u) return 0;
    static const int check = [] { const char *e = std::getenv("RR_MESH_CHECK"); return e && *e == '1' ? 1 : 0; }();
    if (!c || !usable()) { chk.on = 0; return 1; }
    if (check) {
        if (chk.on == 1 && pc == 0x80022110u) { if (c->gpr[8] == chk.from) check_end(c); return 1; }
        if (chk.on == 2) { if (pc == 0x80025DB0u) check_end(c); return 1; }
        if (pc != 0x80025DB0u && (pc != 0x80022110u || c->gpr[8] == c->gpr[6]) && ++chk_calls % 41 == 0) { check_begin(c, pc == 0x80022110u ? 1 : 2); if (chk.on) return 1; }
    }
    if (pc == 0x80022110u) corners(c);
    else if (pc == 0x8002578Cu && c->gpr[19]) {
        uint32_t next;
        if (faces(c, &next)) { c->gpr[12] = next; c->gpr[19] = 0; }
    }
    return 1;
}
