// Native mesh drawing (21 Dec 2026). The game draws every rider, bike, car and roadside piece through two routines in
// SLUS-01053: 0x800220A4 projects a part's corners (one RTPS each) and 0x800251E4 turns its faces into GPU packets.
// With every rider's full model that was a third of the game thread. Here the two inner loops run as PC code, with the
// same results byte for byte (packets, ordering table, projected corners, Precise-vertices shadows). Offline only: the
// loops cost no guest time here, and online every PC must run the same frame, whichever version it has.
// Included at the end of gte.cpp (runtime-CMakeLists.txt), for its projection. Called from rider_enhancements.cpp's PC
// observer at 0x80022110 (corner loop) and 0x8002578C (a part's faces). RR_MESH_NATIVE=0 turns it off; RR_MESH_CHECK=1
// (tests) runs both on every 499th call and compares guest memory.
// Since 28 Dec 2026 also what a rider needs around those two: the limbs' matrices with all their corners (0x800670E8), the
// light on each normal (0x80068AD0) and the shadow on the road (0x800265FC). RR_MESH_LIMBS=0 (tests): without these three.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
extern "C" {
uint8_t *rr_guest_span(uint32_t addr, uint32_t bytes);               /* memory_fast.py: RAM, scratchpad or mod memory */
uint8_t *memory_get_ram_ptr(void);
void rr_pgxp_move_word(uint32_t dst, uint32_t src, uint32_t value);  /* pgxp_fast.py: LW + SW */
void rr_pgxp_clear_word(uint32_t dst);                               /* a store with nothing tracked */
int rr_pgxp_faces_begin(uint32_t packets, uint32_t words, uint32_t xy, uint32_t n, int64_t at[2]);   /* pgxp_fast.py: whole runs */
void rr_pgxp_face(int64_t p, uint32_t words, uint32_t first, uint32_t step, uint32_t corners, int64_t xy, const uint32_t *v, const uint32_t *px);
int rr_pgxp_corners_begin(uint32_t xy, uint32_t n, int64_t *at);
void rr_pgxp_corner(int64_t i, uint32_t packed, int32_t x16, int32_t y16, uint16_t z, const int64_t mac[3], int32_t ir1, int32_t ir2,
                    int32_t h, int32_t ofx, int32_t ofy, int32_t xn, int32_t xd);
void rr_pgxp_clear_macs(uint32_t addr, uint32_t corners);
void rr_pgxp_clear_run(uint32_t addr, uint32_t words);
int pgxp_cpu_mode(void);
uint32_t rr_pgxp_print(uint32_t addr, uint32_t words);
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

static inline uint8_t outcode(uint32_t s, int32_t z) {
    const int32_t x = (int16_t)s, y = (int16_t)(s >> 16);
    return (uint8_t)((uint32_t)(z < 0x400) << 5 | (uint32_t)(z < 0x28) << 4 | (uint32_t)(y > 0xF0) << 3 |
                     (uint32_t)(y < 0) << 2 | (uint32_t)(x > 0x180) << 1 | (uint32_t)(x < 0));
}
/* The projection (gte_rtps_internal, sf 1, lm 0) with everything that stays the same worked out once. `on` 0 when something
 * unusual is set: the general one is used then. */
struct Lens { bool on, squash, cache, shadows; int32_t xn, xd, h, ofx, ofy; };
struct Pose { int32_t m[3][3]; int64_t t[3]; };
static Lens lens(const PSXRecomp::GTE::GTEState &g, bool shadows) {
    Lens l{};
    if (s_render_rotate || s_render_view[0] || s_render_view[1] || s_render_view[2] || s_render_pose.projection || s_ws_suppress || s_ws_dome_on ||
        s_dome_probe_on || ws_dome_call_matches() || (shadows && pgxp_projection_tracking())) return l;
    l.squash = s_ws_xnum != s_ws_xden && !gpu_ws_present_native_43(); l.cache = s_geom_enabled && s_geom_cache && pgxp_position_fallback();
    l.xn = l.squash ? s_ws_xnum : 1; l.xd = l.squash ? s_ws_xden : 1; l.h = gte_h_scaled(&g); l.ofx = g.OFX; l.ofy = g.OFY; l.shadows = shadows; l.on = true;
    return l;
}
static bool pose(Pose &p, const int16_t rt[9], const int32_t tr[3]) {
    for (int k = 0; k < 3; k++) { if (tr[k] > 0x3FFFFFFF || tr[k] < -0x3FFFFFFF) return false; p.t[k] = (int64_t)tr[k] * 4096; }   /* no 44-bit overflow possible */
    for (int i = 0; i < 9; i++) p.m[i / 3][i % 3] = rt[i];
    return true;
}
/* One corner: its position on screen; its MACs and depth; what is known exactly goes to shadow slot `at`. */
static inline uint32_t project(const Lens &l, const Pose &p, const int16_t v[3], int32_t m[3], uint16_t &z, int64_t at) {
    const int64_t kLim = (int64_t)4096 << 16;
    int64_t mac[3]; uint32_t none = 0;
    for (int k = 0; k < 3; k++) { mac[k] = p.t[k] + (int64_t)p.m[k][0] * v[0] + (int64_t)p.m[k][1] * v[1] + (int64_t)p.m[k][2] * v[2]; m[k] = (int32_t)(mac[k] >> 12); }
    const int32_t ir1 = m[0] < -0x8000 ? -0x8000 : m[0] > 0x7FFF ? 0x7FFF : m[0], ir2 = m[1] < -0x8000 ? -0x8000 : m[1] > 0x7FFF ? 0x7FFF : m[1];
    z = (uint16_t)(m[2] < 0 ? 0 : m[2] > 0xFFFF ? 0xFFFF : m[2]);
    const int64_t q = gte_divide((uint16_t)l.h, z, none);
    int64_t xt = (int64_t)ir1 * q;
    if (l.squash) xt = xt * l.xn / l.xd;
    const int64_t sx16 = l.ofx + xt, sy16 = l.ofy + (int64_t)ir2 * q, sx = sx16 >> 16, sy = sy16 >> 16;
    const int32_t px = sx < -0x400 ? -0x400 : sx > 0x3FF ? 0x3FF : (int32_t)sx, py = sy < -0x400 ? -0x400 : sy > 0x3FF ? 0x3FF : (int32_t)sy;
    const uint32_t s = (uint32_t)py << 16 | ((uint32_t)px & 0xFFFFu);
    if (l.shadows)
        rr_pgxp_corner(at, s, (int32_t)(sx16 < -kLim ? -kLim : sx16 > kLim - 1 ? kLim - 1 : sx16), (int32_t)(sy16 < -kLim ? -kLim : sy16 > kLim - 1 ? kLim - 1 : sy16),
                       z, mac, ir1, ir2, l.h, l.ofx, l.ofy, l.xn, l.xd);
    if (l.cache) geom_note(s, sx16, sy16);
    return s;
}
/* Corners 0..n-1 of a part. false: nothing done. */
static bool corners_run(const Lens &l, const Pose &p, const uint8_t *in, uint32_t n, uint8_t *xy, uint8_t *code, uint8_t *out, uint32_t xyat) {
    int64_t at = 0;
    if (!l.on || (l.shadows && !rr_pgxp_corners_begin(xyat, n, &at))) return false;
    for (uint32_t i = 0; i < n; i++) {
        int16_t v[3]; int32_t m[3]; uint16_t z;
        std::memcpy(v, in + 8 * i, 6);
        const uint32_t s = project(l, p, v, m, z, at + i);
        std::memcpy(out + 16 * i, m, 12); p32(xy + 4 * i, s); code[i] = outcode(s, m[2]);
    }
    return true;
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
    static const int runs = [] { const char *e = std::getenv("RR_MESH_RUNS"); return e && *e == '0' ? 0 : 1; }();   /* 0: a corner at a time (tests) */
    /* The last few take the general way: the state they leave (the FIFOs, the flags) is the GTE's. */
    Pose p; uint32_t ran = 0;
    if (runs && n > 4 && pose(p, &g.RT[0][0], g.TR) && corners_run(lens(g, shadows), p, in, n - 4, xy, code, out, r[9])) ran = n - 4;
    if (shadows) rr_pgxp_clear_macs(r[7], n);
    for (uint32_t i = ran; i < n; i++) {
        int16_t v[3];
        std::memcpy(v, in + 8 * i, 6);
        PSXRecomp::GTE::gte_rtps_internal(&g, v, false, 0x0180001u);
        p32(out + 16 * i, (uint32_t)g.MAC1); p32(out + 16 * i + 4, (uint32_t)g.MAC2); p32(out + 16 * i + 8, (uint32_t)g.MAC3);
        z = g.MAC3;
        if (i + 1 == n) break;       /* its XY and outcode: the game's last pass */
        const uint32_t s = (uint32_t)g.SXY[2];
        p32(xy + 4 * i, s);
        if (shadows) psx_pgxp_cop2(c, 0xE92E0000u, s, r[9] + 4 * i);
        code[i] = outcode(s, z);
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
    static const int runs = [] { const char *e = std::getenv("RR_MESH_RUNS"); return e && *e == '0' ? 0 : 1; }();
    int64_t run[2]; const bool whole = shadows && runs && rr_pgxp_faces_begin(at, 13 * count, s7, top + 1, run);
    const uint32_t first = at;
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
            if (shadows && !whole) rr_pgxp_move_word(base + t + 4, s7 + 4 * vi[k], px[k]);
        }
        p32(o + 12, uv0); p32(o + 12 + step, uv1);
        if (quad) { p16(o + 12 + 2 * step, (w >> 16) + s1); p16(o + 12 + 3 * step, w + s1); }
        else p16(o + 12 + 2 * step, w16(q + 8) + s1);
        const uint32_t size = 4 * (words + 1);
        if (whole) { rr_pgxp_face(run[0] + ((base - first) >> 2), words + 1, 2, step >> 2, quad ? 4 : 3, run[1], vi, px); rr_pgxp_clear_word(t8 + 4 * (uint32_t)slot); }
        else if (shadows) {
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

static uint8_t *scr(uint8_t *s, uint32_t a, uint32_t bytes) { return (a & ~0x3FFu) == 0x1F800000u && !(a & 3u) && (a & 0x3FFu) + bytes <= 0x400u ? s + (a & 0x3FFu) : nullptr; }
/* 0x800670E8: a model's limbs. The script (s3) is one word a limb: which matrix it hangs from, which part turns it, which
 * corner it sits on. Each limb: its matrix (the parent's x its own) and all its corners (0x800220A4). Every limb but the last
 * is done here; the game does that one and what follows it, from the registers it would have. */
static bool limbs(CPUState *c) {
    uint32_t *r = c->gpr;
    uint8_t *s = rr_guest_span(0x1F800000u, 0x400); const uint8_t *ram = memory_get_ram_ptr();
    const uint8_t *who = rr_guest_span(r[30], 64);
    if (!s || !who || r[18] != 0x1F8002BCu || (r[19] & 3u) || (r[30] & 3u)) return false;
    const uint32_t outs = w32(ram + 0x5ACB0), xys = w32(ram + 0x5ACB4), codes = w32(ram + 0x5ACB8), parts = r[23], from = r[19];
    const uint8_t *kind = rr_guest_span(w32(who), 40);
    if (!kind || ((outs | xys | parts | r[21]) & 3u)) return false;
    const uint32_t mesh = w32(kind + 36);
    PSXRecomp::GTE::GTEState g; gte_import_cpu_state(&g, c);
    const bool shadows = pgxp_active() != 0; const Lens l = lens(g, shadows);
    if (!l.on) return false;
    uint32_t s3 = r[19], s4 = r[20], s5 = r[21], s6 = r[22], total = 0, cost = 0;
    for (int guard = 0; guard < 256; guard++) {
        const uint8_t *sw = rr_guest_span(s3, 8), *own = rr_guest_span(s5, 4);
        if (!sw || !own || (int32_t)s4 <= 0) break;
        const uint32_t w = w32(sw), next = w32(sw + 4);
        const uint8_t *mine = rr_guest_span(w32(own), 20);
        if (!mine) break;
        const uint32_t base = w32(mine + 16), n = w16(mine + 14); uint32_t s0 = base, mark = 0;
        if (s4 <= 1) {                                                  /* the last of its group: does another one follow? */
            if ((next & 3u) == 3u) { s0 = next >> 13 & 31u; mark = 1; }
            if (s6 <= 1 || (int32_t)s0 <= 0) break;
        }
        /* Everything this limb reads and writes, before anything is written. */
        const uint32_t top = w32(s + 0x2BC), m1 = top + ((w & 3u) << 5), m2 = m1 + (w << 3 & 0x60u), to = m2 - (w >> 3 & 0x60u), m3 = m2 - (w << 1 & 0x60u), end = m3 - (w >> 1 & 0x60u);
        uint8_t *h1 = scr(s, m1, 32), *h2 = scr(s, m2, 20), *hp = scr(s, m2 - 32, 20), *ht = scr(s, to, 20), *h3 = scr(s, m3, 32), *he = scr(s, end, 32);
        const uint8_t *joint = rr_guest_span(parts + 24 * (w >> 13 & 31u), 4), *turn = rr_guest_span(parts + 24 * (w >> 23 & 31u) + 4, 20);
        const uint8_t *hung = joint ? rr_guest_span(w32(joint), 20) : nullptr;
        const uint8_t *hang = hung ? rr_guest_span(outs + (w32(hung + 16) << 4) + (w >> 6 & 0x70u), 12) : nullptr;
        if (!h1 || !h2 || !hp || !ht || !h3 || !he || !turn || !hang || (m1 & 0x3FFu) < 0x2C0u || (to & 0x3FFu) < 0x2C0u) break;
        const uint32_t in = mesh + 8 * base + 4, xy = xys + 4 * base, code = codes + base, out = outs + 16 * base;
        const uint8_t *hin = n ? rr_guest_span(in, 8 * n) : nullptr;
        uint8_t *hxy = n ? rr_guest_span(xy, 4 * n) : nullptr, *hc = n ? rr_guest_span(code, n) : nullptr, *ho = n ? rr_guest_span(out, 16 * n) : nullptr;
        if (n && (!hin || !hxy || !hc || !ho || (in & 3u) || n > 1024)) break;
        uint8_t *child = nullptr; uint32_t childat = 0;
        if (mark && w32(who + 56) && w32(who + 60) == (next >> 18 & 31u)) { childat = w32(who + 56) + 104; if ((childat & 3u) || !(child = rr_guest_span(childat, 32))) break; }
        int32_t tr[3];
        std::memcpy(tr, m3 == m1 ? hang : h3 + 20, 12);                 /* the corners' own offset, as it will be */
        for (int k = 0; k < 3; k++) if (tr[k] > 0x3FFFFFFF || tr[k] < -0x3FFFFFFF) return total != 0 && (r[19] = s3, r[20] = s4, r[21] = s5, r[22] = s6, true);
        /* The limb's matrix: its offset, then parent x own. */
        std::memcpy(h1 + 20, hang, 12);
        std::memcpy(h2, turn, 20);
        int16_t a[9], b[9], d[9];
        std::memcpy(a, hp, 18); std::memcpy(b, h2, 18);
        for (int i = 0; i < 3; i++) for (int k = 0; k < 3; k++) {
            const int64_t v = ((int64_t)a[3 * i] * b[k] + (int64_t)a[3 * i + 1] * b[3 + k] + (int64_t)a[3 * i + 2] * b[6 + k]) >> 12;
            d[3 * i + k] = (int16_t)(v < -0x8000 ? -0x8000 : v > 0x7FFF ? 0x7FFF : v); }
        std::memcpy(ht, d, 18);
        Pose p; int16_t rt[9];
        std::memcpy(rt, h3, 18); std::memcpy(tr, h3 + 20, 12);
        if (!pose(p, rt, tr)) return false;                             /* cannot be: looked at above */
        if (n && !corners_run(l, p, hin, n, hxy, hc, ho, xy)) {         /* no shadow slots: a corner at a time */
            PSXRecomp::GTE::GTEState one = g; std::memcpy(&one.RT[0][0], rt, 18); std::memcpy(one.TR, tr, 12);
            for (uint32_t i = 0; i < n; i++) {
                int16_t v[3]; std::memcpy(v, hin + 8 * i, 6); PSXRecomp::GTE::gte_rtps_internal(&one, v, false, 0x0180001u);
                p32(ho + 16 * i, (uint32_t)one.MAC1); p32(ho + 16 * i + 4, (uint32_t)one.MAC2); p32(ho + 16 * i + 8, (uint32_t)one.MAC3);
                p32(hxy + 4 * i, one.SXY[2]); hc[i] = outcode(one.SXY[2], one.MAC3);
                if (shadows) psx_pgxp_cop2(c, 0xE92E0000u, one.SXY[2], xy + 4 * i);
            }
        }
        if (shadows) {
            if (n) rr_pgxp_clear_macs(out, n);
            rr_pgxp_clear_run(m1 + 20, 3); rr_pgxp_clear_run(m2, 5); rr_pgxp_clear_run(to, 5); rr_pgxp_clear_run(0x1F8002BCu, 1);
        }
        total += n; cost += 5 * n + 40; s3 += 4; s5 += 24; s4--;
        uint32_t now = end;
        if ((int32_t)s4 <= 0) {
            if (mark) {
                s3 += 4;
                if (child) { std::memcpy(child, he, 32); if (shadows) rr_pgxp_clear_run(childat, 8); }
                now -= next >> 1 & 0x60u;
            }
            s6--; s4 = s0;
        }
        p32(s + 0x2BC, now); r[16] = s0;
        r[19] = s3; r[20] = s4; r[21] = s5; r[22] = s6;
    }
    if (s3 == from) return false;
    psx_ws_note_gte_project((int)total); g_guest_store_count += cost; g_rr_store_changes++;
    return true;
}

/* 0x80068AD0: each of a model's normals against the light, one brightness (0-31) each at 0x1F800140. a0 the next one, a1 its
 * offset, a2 their number, a3 the last sum, t0 the light. All but the last are done here. */
static bool lights(CPUState *c) {
    uint32_t *r = c->gpr;
    const uint32_t i0 = r[4], n = r[6];
    if (n > 0x2C0u || i0 + 1u >= n || r[9] != 0x1F800000u) return false;
    uint8_t *s = rr_guest_span(0x1F800000u, 0x400), *sum = rr_guest_span(r[7], 4);
    const uint8_t *who = rr_guest_span(r[17], 4), *kind = who ? rr_guest_span(w32(who), 44) : nullptr, *l = rr_guest_span(r[8], 6);
    const uint8_t *in = kind ? rr_guest_span(w32(kind + 40) + r[5], 8 * (n - i0)) : nullptr;
    if (!s || !sum || !l || !in || r[7] != r[29] + 96u) return false;
    int16_t f[3]; std::memcpy(f, l, 6);
    int32_t was = (int32_t)w32(sum); uint32_t i = i0;
    for (; i + 1u < n; i++, in += 8) {
        int16_t v[3]; std::memcpy(v, in, 6);
        const int32_t b = was < 0 ? 0 : was >> 11;
        s[0x13F + i] = (uint8_t)(b < 32 ? b : 31);
        was = (int32_t)(uint32_t)((int64_t)f[0] * v[0] + (int64_t)f[1] * v[1] + (int64_t)f[2] * v[2]) >> 8;
    }
    p32(sum, (uint32_t)was);
    if (pgxp_active()) { const uint32_t a = (0x13Fu + i0) & ~3u; rr_pgxp_clear_run(0x1F800000u + a, ((0x13Fu + i - 1u) >> 2) - (a >> 2) + 1u); rr_pgxp_clear_run(r[7], 1); }
    r[5] += 8 * (i - i0); r[4] = i; g_guest_store_count += 2 * (i - i0); g_rr_store_changes++;
    return true;
}

/* 0x800265FC: a rider's shadow, one flat quad each. s6 how many are left, t2 their corners, s4 the model's points, s5 their
 * scale, gp+2204 the ground's. All but the last are done here. */
static bool shadow(CPUState *c) {
    uint32_t *r = c->gpr;
    const uint32_t n = r[22] - 1u, sp = r[29];
    if (r[22] < 2 || n > 512 || r[11] != 0x1F800210u || r[12] != 0x1F800000u || r[9] != 0xFFFFFFu) return false;
    uint8_t *s = rr_guest_span(0x1F800000u, 0x400), *ram = memory_get_ram_ptr(), *view = rr_guest_span(w32(ram + 0x5B470), 272), *slotat = rr_guest_span(sp + 144, 4);
    const uint8_t *q = rr_guest_span(r[10], 8 * n), *gp = rr_guest_span(r[28] + 2204, 4);
    if (!s || !view || !slotat || !q || !gp) return false;
    uint32_t at = w32(view + 268); const uint32_t ot = w32(view + 264);
    uint8_t *pk = rr_guest_span(at, 36 * n);
    const int32_t last = (int32_t)w32(s + 0x1C), z0 = (int32_t)w32(s + 4), k0 = (int32_t)w32(s), scale = (int32_t)w32(gp);
    uint8_t *hot = last >= 0 && last < 0x4000 ? rr_guest_span(ot, 4 * ((uint32_t)last + 1)) : nullptr;
    uint32_t top = 0;
    for (uint32_t i = 0; i < 4 * n; i++) { const uint32_t v = w16(q + 2 * i); if (v > top) top = v; }
    const uint8_t *points = rr_guest_span(r[20], 16 * top + 12);
    if (!pk || !hot || !points || ((at | ot) & 3u)) return false;
    PSXRecomp::GTE::GTEState g; gte_import_cpu_state(&g, c);
    const bool shadows = pgxp_active() != 0; const Lens l = lens(g, shadows); Pose p; int64_t xyat = 0, run[2] = {};
    if (!l.on || !pose(p, &g.RT[0][0], g.TR) || (shadows && (!rr_pgxp_corners_begin(0x1F800230u, 4, &xyat) || !rr_pgxp_faces_begin(at, 9 * n, 0x1F800230u, 4, run)))) return false;
    const uint32_t shift = r[21] & 31u, colour = w32(ram + 0x52348) | 0x2A000000u; uint32_t slot = 0;
    for (uint32_t i = 0; i < n; i++, q += 8, at += 36, pk += 36) {
        uint32_t px[4], sum = 0;
        for (uint32_t k = 0; k < 4; k++) {
            const uint8_t *pt = points + 16 * w16(q + 2 * k); int16_t v[3]; int32_t m[3]; uint16_t z;
            for (int j = 0; j < 3; j++) v[j] = (int16_t)(((int64_t)((int32_t)w32(pt + 4 * j) >> shift) * scale) >> 16);
            std::memcpy(s + 0x210 + 8 * k, v, 6);
            px[k] = project(l, p, v, m, z, xyat + k); sum += z;
            p32(s + 0x230 + 4 * k, px[k]);
        }
        const int32_t mac0 = (int32_t)((int64_t)g.ZSF4 * sum) >> 0; int32_t otz = (int32_t)(((int64_t)g.ZSF4 * sum) >> 12); (void)mac0;
        otz = otz < 0 ? 0 : otz > 0xFFFF ? 0xFFFF : otz;
        const int32_t deep = otz << 2; int32_t d;
        if (z0 < 0x1000) {
            const int32_t a = k0 + (int8_t)s[(deep >> 12) > 0 ? 0x19 + ((deep >> 11) > 0) : 0x18 + ((deep >> 11) > 0)];
            const int32_t b = (a < 0 ? 0 : a) + (3 - a < 0 ? 3 - a : 0);
            d = (int32_t)w16(s + 0xE + 2 * b) + ((deep - (int32_t)(w16(s + 6 + 2 * b) + (uint32_t)z0)) >> (a & 31));
        } else d = (deep - z0) >> (k0 & 31);
        slot = (uint32_t)((d < 0 ? 0 : d) + (last - d < 0 ? last - d : 0));
        static const uint32_t vi[4] = {0, 1, 3, 2}; const uint32_t pv[4] = {px[0], px[1], px[3], px[2]};
        const uint32_t old = w32(hot + 4 * slot);
        p32(pk, 0x08000000u | (old & 0xFFFFFFu)); p32(pk + 4, 0xE1000740u); p32(pk + 8, 0xE6000003u); p32(pk + 12, colour);
        for (uint32_t k = 0; k < 4; k++) p32(pk + 16 + 4 * k, pv[k]);
        p32(pk + 32, 0xE6000000u); p32(hot + 4 * slot, (old & 0xFF000000u) | (at & 0xFFFFFFu));
        if (shadows) { rr_pgxp_face(run[0] + 9 * (int64_t)i, 9, 4, 1, 4, run[1], vi, pv); rr_pgxp_clear_word(ot + 4 * slot); }
    }
    p32(slotat, slot); p32(view + 268, at);
    if (shadows) { rr_pgxp_clear_run(0x1F800210u, 8); rr_pgxp_clear_run(sp + 144, 1); rr_pgxp_clear_word(w32(ram + 0x5B470) + 268); }
    psx_ws_note_gte_project((int)(4 * n)); g_guest_store_count += 30 * n; g_rr_store_changes++;
    r[22] -= n; r[10] += 8 * n;
    return true;
}

/* ---- RR_MESH_CHECK: the native loop first, its memory kept, then the game's own on the same start. ---- */
static int key(int which) { return which == 1 ? 8 : which == 3 ? 19 : which == 4 ? 4 : 22; }   /* the register that tells how far a loop is */
struct Check { uint32_t reg[32] = {}; std::vector<uint32_t> each; std::vector<uint8_t> want, pk; uint32_t pkat = 0, print[3] = {}, a[3] = {}, w[3] = {}; uint32_t t4 = 0, z = 0, from = 0, end = 0; int on = 0; };
static Check chk;
static uint64_t chk_ok, chk_bad;
static uint32_t chk_calls;
static void check_begin(CPUState *c, int which) {
    uint8_t *ram = memory_get_ram_ptr(), *s = rr_guest_span(0x1F800000u, 0x400);
    std::vector<uint8_t> was(ram, ram + 0x200000), ws(s, s + 0x400);
    const CPUState keep = *c;
    const uint32_t *r = keep.gpr, sp = r[29], parts = which == 1 ? (r[12] - r[8]) / 8u : 0;
    std::vector<uint8_t> pw; uint8_t *pp = nullptr;
    if (which == 2 && r[19] && r[19] <= 4096 && (pp = rr_guest_span(r[12], 0x34 * r[19]))) { pw.assign(pp, pp + 0x34 * r[19]); chk.pkat = r[12]; }
    (void)sp;
    if (which >= 3) {
        chk.a[0] = 0; chk.w[0] = chk.w[1] = chk.w[2] = 0;
        if (which == 3) { chk.a[1] = w32(ram + 0x5ACB4); chk.w[1] = 1500; }
        if (which == 5) { chk.a[0] = w32(rr_guest_span(w32(ram + 0x5B470) + 268, 4)); chk.w[0] = 9 * (r[22] - 1); chk.a[1] = 0x1F800230u; chk.w[1] = 4;
            if (r[22] > 1 && r[22] < 513 && (pp = rr_guest_span(chk.a[0], 36 * (r[22] - 1)))) { pw.assign(pp, pp + 36 * (r[22] - 1)); chk.pkat = chk.a[0]; } else chk.w[0] = 0; }
    } else if (which == 1) { chk.a[0] = r[9]; chk.w[0] = parts > 2 ? parts - 2 : 0; chk.a[1] = r[7]; chk.w[1] = parts > 1 ? 4 * (parts - 1) - 1 : 0; chk.w[2] = 0; }
    else { chk.a[0] = r[12]; chk.w[0] = 0; chk.a[1] = r[23]; chk.w[1] = 64; chk.w[2] = 0; }
    uint32_t next = 0;
    const bool ok = which == 1 ? corners(c) : which == 2 ? faces(c, &next) : which == 3 ? limbs(c) : which == 4 ? lights(c) : shadow(c);
    if (ok) {
        chk.want.assign(ram, ram + 0x200000); chk.want.insert(chk.want.end(), s, s + 0x400);
        chk.pk.clear(); if (which == 5 && pp) chk.pk.assign(pp, pp + pw.size());
        if (which == 2) { chk.w[0] = (next - keep.gpr[12]) / 4; if (pp) chk.pk.assign(pp, pp + (next - keep.gpr[12])); }
        for (int k = 0; k < 3; k++) chk.print[k] = chk.w[k] ? rr_pgxp_print(chk.a[k], chk.w[k]) : 0;
        chk.each.clear(); for (uint32_t k = 0; k < chk.w[0]; k++) chk.each.push_back(rr_pgxp_print(chk.a[0] + 4 * k, 1));
        chk.t4 = next; chk.z = c->gpr[3]; chk.end = keep.gpr[12]; chk.from = c->gpr[key(which)]; std::memcpy(chk.reg, c->gpr, sizeof chk.reg); chk.on = which;
    }
    if (pp) std::memcpy(pp, pw.data(), pw.size());
    std::memcpy(ram, was.data(), 0x200000); std::memcpy(s, ws.data(), 0x400); *c = keep;
}
static void check_end(CPUState *c) {
    const uint8_t *ram = memory_get_ram_ptr(), *s = rr_guest_span(0x1F800000u, 0x400);
    const uint32_t stack = c->gpr[29] & 0x1FFFFFu; uint32_t bad = 0, first = 0;
    for (uint32_t i = 0x10000u; i < 0x200400u; i += 4) {   /* below: the kernel's, an interrupt's saves */
        const uint8_t *now = i < 0x200000u ? ram + i : s + (i - 0x200000u);
        if (std::memcmp(now, &chk.want[i], 4) && !(i - stack < 0xC8u)) { if (!bad++) first = i; }   /* its own frame: scratch */
    }
    if (chk.on == 2 && c->gpr[12] != chk.t4) bad++;
    if (chk.on >= 3) for (int k : { 4, 5, 10, 16, 19, 20, 21, 22 })
        if (c->gpr[k] != chk.reg[k] && (chk.on == 3 ? k >= 16 : chk.on == 4 ? k == 4 || k == 5 : k == 10 || k == 22)) { bad++; first = 0xBB0000u + (uint32_t)k; }
    if ((chk.on == 2 || chk.on == 5) && !chk.pk.empty()) { const uint8_t *pp = rr_guest_span(chk.pkat, (uint32_t)chk.pk.size()); if (!pp || std::memcmp(pp, chk.pk.data(), chk.pk.size())) { bad++; first = 0xAAAAAA; } }
    for (int k = 0; k < 3; k++) if (chk.w[k] && rr_pgxp_print(chk.a[k], chk.w[k]) != chk.print[k]) { bad++; first = 0xF00000u + (uint32_t)k; }
    if (chk.on == 1 && c->gpr[3] != chk.z) bad++;
    if (first >= 0xF00000u && chk_bad < 40) for (uint32_t k = 0, said = 0; k < chk.each.size() && said < 6; k++) {
        const uint32_t now = rr_pgxp_print(chk.a[0] + 4 * k, 1), none = rr_pgxp_print(0x80010000u, 1);
        if (now != chk.each[k]) { said++; std::printf("rr-mesh:   word %u of %zu at %08X = %08X: native %s, game %s\n", k, chk.each.size(), chk.a[0] + 4 * k,
            w32(rr_guest_span(chk.a[0] + 4 * k, 4)), chk.each[k] == none ? "none" : "tracked", now == none ? "none" : "tracked"); } }
    static const char *const names[] = { "", "corners", "faces", "limbs", "lights", "shadow" }; static uint32_t per[6]; per[chk.on]++;
    if (bad) { if (chk_bad++ < 60) std::printf("rr-mesh: %s differ in %u words, first %06X\n", names[chk.on], bad, first); }
    else chk_ok++;
    if (((chk_ok + chk_bad) % 200) == 0) std::printf("rr-mesh: checked, %llu same, %llu different (corners %u faces %u limbs %u lights %u shadow %u)\n", (unsigned long long)chk_ok, (unsigned long long)chk_bad, per[1], per[2], per[3], per[4], per[5]);
    std::fflush(stdout); chk.on = 0;
}
}

/* 1: the PC is one of ours. */
extern "C" int rr_mesh_observe(uint32_t pc, CPUState *c) {
    using namespace rr_mesh;
    int which;
    switch (pc) {
        case 0x80022110u: which = 1; break;
        case 0x8002578Cu: which = 2; break;
        case 0x800670E8u: which = 3; break;
        case 0x80068AD0u: which = 4; break;
        case 0x800265FCu: which = 5; break;
        case 0x80025DB0u: which = 0; break;                              /* a part's faces done (the check) */
        default: return 0;
    }
    static const int check = [] { const char *e = std::getenv("RR_MESH_CHECK"); return e && *e == '1' ? 1 : 0; }();
    static const int more = [] { const char *e = std::getenv("RR_MESH_LIMBS"); return e && *e == '0' ? 0 : 1; }();   /* 0: corners and faces only (tests) */
    if (!c || !usable()) { chk.on = 0; return 1; }
    if (which >= 3 && (!more || pgxp_cpu_mode())) return 1;
    if (check) {
        if (chk.on) { if (chk.on == 2 ? which == 0 : which == chk.on && c->gpr[key(which)] == chk.from) check_end(c); return 1; }
        if (which && (which != 1 || c->gpr[8] == c->gpr[6]) && ++chk_calls % 499 == 0) { check_begin(c, which); if (chk.on) return 1; }
    }
    uint32_t next;
    switch (which) {
        case 1: corners(c); break;
        case 2: if (c->gpr[19] && faces(c, &next)) { c->gpr[12] = next; c->gpr[19] = 0; } break;
        case 3: limbs(c); break;
        case 4: lights(c); break;
        case 5: shadow(c); break;
    }
    return 1;
}
