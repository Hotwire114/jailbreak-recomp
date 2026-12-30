/* poly_fast.h (28 Dec 2026): the short way of a textured world polygon, from the draw list to the vertex buffer.
 *
 * A race of 100 riders draws some 16,000 polygons a frame. Each one went from the graphics worker to the render thread as
 * four or five records a triangle (exact position, perspective, depth, the triangle), and both sides asked the same questions
 * again for every triangle and corner: about 15 ms a frame on each of the two threads. A polygon whose every corner carries its
 * exact position and depth is road, scenery, bike or rider, never the HUD, text, a sprite or the sky. It now travels as one
 * record (RrPoly) and is written to the batch in one go, with the same result as the long way: RR_POLY_FAST=2 (tests)
 * builds both and compares every vertex; RR_POLY_FAST=0 keeps the long way.
 *
 * Included in parts: RR_POLY_BATCH and RR_POLY_RENDER in the GL renderer (gpu_presentation.py), RR_POLY_WORKER in gpu.c
 * (gpu_geometry.py). */
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#ifndef RR_POLY_COMMON
#define RR_POLY_COMMON
typedef struct {
    int32_t fx[4], fy[4];      /* exact position, 16.16, drawing offset added */
    int16_t x[4], y[4];        /* the whole-pixel position */
    uint16_t z[4];
    uint32_t c[4];
    uint8_t u[4], v[4];
    uint16_t cx, cy, tp;
    int8_t semi;               /* blend mode, -1 opaque */
    uint8_t corners, skip;     /* skip: bit per triangle the GPU rejects */
    uint8_t raw, zshift;       /* zshift 0xFF: no depth */
    uint8_t exact;             /* bit per triangle: exact positions (or depth) in use */
} RrPoly;
#endif

#ifdef RR_POLY_BATCH
#undef RR_POLY_BATCH
/* Two textured batches stay open (29 Dec 2026). Bikes, riders and road are drawn with the depth test, shadows and smoke without it, and
 * a race draws them in turns from far to near: with 100 riders the kind changed 500 times a frame, and every change was a batch
 * of its own, some 45 calls to the graphics driver. s_tb is the later batch, s_ta the earlier one, of the other kind. A polygon
 * of s_ta's kind still joins it when it touches nothing in s_tb: the picture is the same and 500 batches are 75. What s_tb covers is
 * kept in cells of 8 by 4 pixels of the drawing area; what lies outside counts as its edge. */
#define RR_TB_ROWS 128
volatile int rr_tb_two = 1;   /* tests set it to 0 */
static float s_ta_mem[TEXBATCH_MAXV * TEXV], *s_ta = s_ta_mem;
static int s_ta_n, s_ta_depth;
static uint64_t s_tb_cells[RR_TB_ROWS];
static inline int rr_tb_cell(float at, int shift, int last) {
    const int c = at > 0.0f ? (at < 4096.0f ? (int)at >> shift : last) : 0;
    return c < last ? c : last;
}
/* The cells of one built triangle: its columns, and its first and last row. Half a pixel to spare. */
static inline uint64_t rr_tb_box(const float *v, int *r0, int *r1) {
    float x0 = v[0], x1 = v[0], y0 = v[1], y1 = v[1];
    for (int i = 1; i < 3; i++) {
        const float x = v[i * TEXV], y = v[i * TEXV + 1];
        x0 = x < x0 ? x : x0; x1 = x > x1 ? x : x1; y0 = y < y0 ? y : y0; y1 = y > y1 ? y : y1;
    }
    const float ax = (float)s_area_x1, ay = (float)s_area_y1;
    const int a = rr_tb_cell(x0 - ax - 0.5f, 3, 63), b = rr_tb_cell(x1 - ax + 0.5f, 3, 63);
    *r0 = rr_tb_cell(y0 - ay - 0.5f, 2, RR_TB_ROWS - 1); *r1 = rr_tb_cell(y1 - ay + 0.5f, 2, RR_TB_ROWS - 1);
    return (~0ull >> (63 - (b - a))) << a;
}
static void rr_tb_draw_earlier(void);
/* Where the next triangle is built: at the end of the batch of its kind (s_tb is open, or empty with its kind set). */
static inline float *rr_tb_slot(int depth) {
    if (depth == s_tb_depth) return &s_tb[s_tb_n * TEXV];
    if (s_ta_n + 3 > TEXBATCH_MAXV) { s_batch_reason[6]++; rr_tb_draw_earlier(); }
    return &s_ta[s_ta_n * TEXV];
}
/* The triangle built at v counts: it stays in the earlier batch if it touches nothing of the later one, else it opens a batch after it. */
static inline void rr_tb_add(float *v, int depth) {
    int r0, r1; const uint64_t m = rr_tb_box(v, &r0, &r1);
    if (depth != s_tb_depth) {
        uint64_t hit = 0;
        for (int r = r0; r <= r1; r++) hit |= s_tb_cells[r] & m;
        if (!hit) { s_ta_depth = depth; s_ta_n += 3; return; }
        if (s_ta_n) { s_batch_reason[7]++; rr_tb_draw_earlier(); memmove(s_ta, v, sizeof(float) * 3 * TEXV); }
        float *const t = s_tb; s_tb = s_ta; s_ta = t;
        s_ta_n = s_tb_n; s_ta_depth = s_tb_depth; s_tb_n = 0; s_tb_depth = depth;
    }
    if (s_tb_n == 0) memset(s_tb_cells, 0, sizeof s_tb_cells);
    for (int r = r0; r <= r1; r++) s_tb_cells[r] |= m;
    s_tb_n += 3;
}
#endif

#ifdef RR_POLY_RENDER
static float rr_poly_depth(uint16_t z, int up) {   /* gpu_geometry.py rr_depth_unit */
    const float f = (float)((uint32_t)z << up);
    return f <= 24000.0f ? f : 24000.0f + (f - 24000.0f) * 0.125f;
}
static const uint8_t rr_poly_tri[2][3] = { { 0, 1, 2 }, { 2, 1, 3 } };
/* What every vertex of the polygon shares (gpu_textured_triangle's layout). */
static void rr_poly_shared(const RrPoly *p, float *t, int filter) {
    memset(t, 0, sizeof(float) * TEXV);
    t[7] = 1.0f;
    t[8] = (float)((p->tp & 0xF) * 64); t[9] = (float)(((p->tp >> 4) & 1) * 256);
    t[10] = (float)p->cx; t[11] = (float)p->cy;
    const int depth = (p->tp >> 7) & 3;
    t[12] = (float)(depth > 2 ? 2 : depth); t[13] = (float)p->raw;
    t[18] = p->semi >= 0 ? (float)(p->semi + 1) : 0.0f;
    t[20] = (float)(s_tw_mask_x | (s_tw_mask_y << 5) | (s_tw_off_x << 10) | (s_tw_off_y << 15));
    t[26] = (float)filter;
}
/* The state one triangle is drawn under (glb_set_precise/perspective/depth_triangle). */
static void rr_poly_state(const RrPoly *p, int k) {
    const uint8_t *ix = rr_poly_tri[k];
    s_rr_rect = s_rr_tri = s_rr_text = 0;
    s_pc_valid = p->exact >> k & 1;
    float q[3], m = 0.0f;
    for (int i = 0; i < 3; i++) {
        s_pc_x[i] = (float)p->fx[ix[i]] / 65536.0f; s_pc_y[i] = (float)p->fy[ix[i]] / 65536.0f;
        q[i] = 1.0f / (float)p->z[ix[i]]; if (q[i] > m) m = q[i];
        s_pz[i] = p->zshift == 0xFF ? 0.0f : rr_poly_depth(p->z[ix[i]], p->zshift);
    }
    s_pq_valid = 1; s_pz_valid = p->zshift != 0xFF;
    for (int i = 0; i < 3; i++) s_pq[i] = q[i] / m;
}
/* One triangle's three vertices; its depth mode is returned. */
static int rr_poly_build(const RrPoly *p, int k, const float *shared, float *out) {
    const uint8_t *ix = rr_poly_tri[k];
    const int tdmode = pgxp_tri_depth_mode(p->semi);
    int us[3], vs[3], lim[4];
    for (int i = 0; i < 3; i++) { us[i] = p->u[ix[i]]; vs[i] = p->v[ix[i]]; }
    psx_uv_tri_world_limits(us, vs, lim);
    for (int i = 0; i < 3; i++) {
        float *v = out + i * TEXV; const uint32_t c = p->c[ix[i]];
        memcpy(v, shared, sizeof(float) * TEXV);
        v[0] = s_pc_valid ? s_pc_x[i] : (float)p->x[ix[i]];
        v[1] = s_pc_valid ? s_pc_y[i] : (float)p->y[ix[i]];
        v[2] = (float)us[i]; v[3] = (float)vs[i];
        v[4] = (float)(c & 0xFFu) / 255.0f; v[5] = (float)(c >> 8 & 0xFFu) / 255.0f; v[6] = (float)(c >> 16 & 0xFFu) / 255.0f;
        v[14] = (float)lim[0]; v[15] = (float)lim[1]; v[16] = (float)lim[2]; v[17] = (float)lim[3];
        v[19] = s_pq[i];
    }
    if (pgxp_tri_is_3d()) {
        float z[3] = { s_pz[0], s_pz[1], s_pz[2] };
        if (tdmode == 1 && s_pgxp_seam) {
            float x[3], y[3], B[3][3];
            for (int i = 0; i < 3; i++) { x[i] = out[i * TEXV]; y[i] = out[i * TEXV + 1]; }
            if (seam_expand(x, y, pgxp_seam_width(), B)) {
                float q[3] = { s_pq[0], s_pq[1], s_pq[2] };
                seam_attr(B, out + 2, TEXV, 2, q);
                seam_attr(B, out + 4, TEXV, 3, s_pgxp_cpersp ? q : NULL);
                seam_q(B, q);
                seam_sz(B, z);
                for (int i = 0; i < 3; i++) { out[i * TEXV + 19] = q[i]; out[i * TEXV] = x[i]; out[i * TEXV + 1] = y[i]; }
            }
        }
        for (int i = 0; i < 3; i++) { const float code = pgxp_vertex_code(z[i]); if (code > 0.0f) out[i * TEXV + 7] = -code; }
    }
    return tdmode;
}
/* RR_POLY_FAST=2: the triangles built the short way, waiting for the long way's. */
static struct { float v[3 * TEXV]; int depth, filter; } s_rr_pchk[16];
static int s_rr_pchk_n, s_rr_pchk_at;
static uint64_t s_rr_pchk_same, s_rr_pchk_other;
static void rr_poly_compare(const float *v, int depth, int filter) {
    if (s_rr_pchk_at >= s_rr_pchk_n) return;
    const int k = s_rr_pchk_at++; int bad = depth != s_rr_pchk[k].depth || filter != s_rr_pchk[k].filter ? 1000 : -1;
    for (int i = 0; i < 3 * TEXV && bad < 0; i++) if (v[i] != s_rr_pchk[k].v[i] && !(fabsf(v[i] - s_rr_pchk[k].v[i]) <= 1e-6f * fabsf(v[i]))) bad = i;
    if (bad < 0) s_rr_pchk_same++;
    else if (s_rr_pchk_other++ < 24u) {
        fprintf(stderr, "rr-poly: triangle %d differs at %d,%d: long %g short %g; depth %d/%d filter %d/%d\n", k, bad / TEXV, bad % TEXV,
                bad < 3 * TEXV ? v[bad] : 0.0f, bad < 3 * TEXV ? s_rr_pchk[k].v[bad] : 0.0f, depth, s_rr_pchk[k].depth, filter, s_rr_pchk[k].filter); fflush(stderr);
    }
    static uint32_t said; const uint32_t m = (uint32_t)((s_rr_pchk_same + s_rr_pchk_other) / 500000u);
    if (m != said) { said = m; fprintf(stderr, "rr-poly: %llu triangles the same, %llu not\n", (unsigned long long)s_rr_pchk_same, (unsigned long long)s_rr_pchk_other); fflush(stderr); }
}
extern volatile int rr_sky_tp, rr_sky_clut;
static void rr_poly_exec(const RrPoly *p, int check) {
    const int tris = p->corners == 4 ? 2 : 1, depth = (p->tp >> 7) & 3;
    const int filter = s_tex_filter | (s_tex_lod ? 16 : 0);
    float shared[TEXV];
    if (check) {
        rr_poly_shared(p, shared, filter); s_rr_pchk_n = s_rr_pchk_at = 0;
        for (int k = 0; k < tris; k++) {
            if (p->skip >> k & 1) continue;
            rr_poly_state(p, k);
            s_rr_pchk[s_rr_pchk_n].depth = rr_poly_build(p, k, shared, s_rr_pchk[s_rr_pchk_n].v); s_rr_pchk[s_rr_pchk_n++].filter = filter;
        }
        precise_consumed();
        return;
    }
    /* 15-bit pictures (prompts, banners), the sky's page, mods' textures, mask checking, the native-wide surface: the long way. */
    if (depth >= 2 || s_hd_native_authority || s_selected_bank_tex || s_mask_check || g_wide_w > 0 || !s_raster_ok || cpu_raster_required() ||
        ((p->tp & 0x1F) == (rr_sky_tp & 0x1F) && p->cx == (rr_sky_clut & 63) * 16 && p->cy == ((rr_sky_clut >> 6) & 511))) {
        for (int k = 0; k < tris; k++) {
            if (p->skip >> k & 1) continue;
            const uint8_t *ix = rr_poly_tri[k];
            int xs[3], ys[3], us[3], vs[3]; float col[9];
            for (int i = 0; i < 3; i++) {
                const uint32_t c = p->c[ix[i]];
                xs[i] = p->x[ix[i]]; ys[i] = p->y[ix[i]]; us[i] = p->u[ix[i]]; vs[i] = p->v[ix[i]];
                col[i * 3] = (float)(c & 0xFFu) / 255.0f; col[i * 3 + 1] = (float)(c >> 8 & 0xFFu) / 255.0f; col[i * 3 + 2] = (float)(c >> 16 & 0xFFu) / 255.0f;
            }
            rr_poly_state(p, k);
            if (s_raster_ok) gpu_textured_triangle(xs, ys, us, vs, col, p->tp, p->cx, p->cy, p->raw, p->semi, NULL);
            precise_consumed();
        }
        return;
    }
    if (s_up_nrects) flush_cpu_upload();
    if (s_pack_dirty.set) flush_pack_if_sampling((p->tp & 0xF) * 64, ((p->tp >> 4) & 1) * 256, depth, p->cx, p->cy);
    {
        int xs[4], ys[4], n = 0;
        for (int i = 0; i < p->corners; i++) {
            if (tris == 2 && ((i == 0 && p->skip & 1) || (i == 3 && p->skip & 2))) continue;   /* the rejected half's own corner */
            xs[n] = p->x[i]; ys[n++] = p->y[i];
        }
        s_rr_sprite = 0; s_rr_rect = s_rr_tri = s_rr_text = 0; s_pc_valid = 1;
        mark_prim_dirty(xs, ys, n, 1);
    }
    flush_flat_batch();   /* painter order: flat GEO before textured */
    rr_poly_shared(p, shared, filter);
    const GlBatchClass batch_class = gl_batch_classify(p->semi, 0, mod_texture_bank_batchable(0, 0, p->semi));
    for (int k = 0; k < tris; k++) {
        if (p->skip >> k & 1) continue;
        rr_poly_state(p, k);
        s_scene_prims_tex++;
        const int tdmode = pgxp_tri_depth_mode(p->semi);
        if (tdmode) depth_before_tri();
        if (s_tb_n > 0) {
            int reason = -1;
            if (s_tb_bank_tex || s_tb_hd_tex || batch_class.isolate) reason = 0;
            else if (batch_class.key != s_tb_semi) reason = 1;
            else if (s_mask_set != s_tb_mask) reason = 2;
            else if (s_tb_gate) reason = 4;
            else if (!s_twin_batching && (s_tw_mask_x != s_tb_twin[0] || s_tw_mask_y != s_tb_twin[1] || s_tw_off_x != s_tb_twin[2] || s_tw_off_y != s_tb_twin[3])) reason = 5;
            else if (tdmode != s_tb_depth && !rr_tb_two) reason = 7;
            else if (s_tb_n + 3 > TEXBATCH_MAXV) reason = 6;
            if (reason >= 0) { s_batch_reason[reason]++; flush_tex_batch(); }
        }
        if (s_tb_n == 0) {
            s_tb_semi = batch_class.key; s_tb_mask = s_mask_set; s_tb_filter = filter; s_tb_gate = 0; s_tb_depth = tdmode;
            s_tb_bank_tex = s_selected_bank_tex; s_tb_bank_live_clut = s_selected_bank_live_clut; s_tb_hd_tex = 0;
            s_tb_twin[0] = s_tw_mask_x; s_tb_twin[1] = s_tw_mask_y; s_tb_twin[2] = s_tw_off_x; s_tb_twin[3] = s_tw_off_y;
        }
        float *const v = rr_tb_slot(tdmode);
        (void)rr_poly_build(p, k, shared, v);
        rr_tb_add(v, tdmode);
        if (batch_class.isolate) flush_tex_batch();
    }
    precise_consumed();
}
/* The worker's side of the record (gpu.c). 0 while the renderer cannot take one: frame generation, the native-wide surface. */
int gl_renderer_rr_poly_ready(void) { return s_rth_on && !s_fg_on && s_rthm_wide_w <= 0; }
void gl_renderer_rr_poly(const RrPoly *p, int check) {
    void *at = rt_cmd_begin(RTH_RR_POLY, check ? 1u : 0u, (uint32_t)sizeof *p);
    if (!at) return;
    memcpy(at, p, sizeof *p); rt_cmd_commit();
    s_rr_rec_off_pc = s_rr_rec_off_pq = s_rr_rec_off_pz = 0;
}
int gl_renderer_rr_poly_recording(void) { return rth_record_mode(); }
#endif

#ifdef RR_POLY_WORKER
int gl_renderer_rr_poly_ready(void); int gl_renderer_rr_poly_recording(void); void gl_renderer_rr_poly(const RrPoly *p, int check);
extern int rr_pgxp_take(uint32_t word, int flags, int32_t ix, int32_t iy, int32_t *x, int32_t *y);   /* pgxp_fast.py */
extern int rr_ui_in_race(void);
static int rr_poly_on, rr_poly_want_depth;   /* 1 the short way, 2 both and compare; asked once a list */
static void rr_poly_list(void) {
    static int want = -1;
    if (want < 0) { const char *e = getenv("RR_POLY_FAST"); want = e && *e >= '0' && *e <= '2' ? *e - '0' : 1; }
    rr_poly_on = want && rr_ui_in_race() && ws_mode != 2 && !ws_view_camera_addr && !g_bg2d_host_size && !rr_gp0_log_on() &&
        gr_backend() == GR_BACKEND_OPENGL && gl_renderer_rr_poly_ready() && !gl_renderer_frame_generation() && !gte_fg_source_enabled() &&
        gte_geometry_correction_enabled() && s_texture_correction_enabled ? want : 0;
    rr_poly_want_depth = gl_renderer_pgxp_render_wanted();
}
/* The polygon at `first` in RAM (w: its n words). 1: drawn. 0: the long way draws it. */
static int rr_poly_take(uint32_t first, const uint32_t *w, uint32_t depth) {
    const uint32_t code = w[0] >> 24, shaded = code & 0x10u, corners = code & 8u ? 4u : 3u, step = shaded ? 3u : 2u;
    RrPoly p; int32_t vx[4], vy[4], px[4], py[4]; uint32_t took = 0;
    if (rr_sky_n || !gl_renderer_rr_poly_recording()) return 0;
    for (uint32_t i = 0; i < corners; i++) {
        const uint32_t k = 1u + step * i;
        const int f = rr_pgxp_snap(first + 4u * k, w[k], &px[i], &py[i], &p.z[i]);
        if (!f || !p.z[i]) return 0;
        parse_vertex(w[k], &vx[i], &vy[i]);
        const int t = rr_pgxp_take(w[k], f, vx[i], vy[i], &px[i], &py[i]);
        if (t < 0) return 0;
        if (t) took |= 1u << i;
        p.u[i] = (uint8_t)w[k + 1u]; p.v[i] = (uint8_t)(w[k + 1u] >> 8);
        p.c[i] = shaded ? w[3u * i] & 0xFFFFFFu : w[0] & 0xFFFFFFu;
    }
    if (!shaded && corners == 4u && vy[0] == vy[1] && vy[2] == vy[3] && vx[0] == vx[2] && vx[1] == vx[3] &&
        p.u[0] == p.u[2] && p.u[1] == p.u[3] && p.v[0] == p.v[1] && p.v[2] == p.v[3]) return 0;   /* may be drawn as a rectangle */
    const uint16_t tpage = (uint16_t)(w[2u + step] >> 16), clut = (uint16_t)(w[2] >> 16);
    const uint32_t f = (uint32_t)s_frame_count;
    if (rr_poly_on == 1) {   /* what the long way leaves behind */
        gp0_opcode_count[code]++; gp0_draw_count++;
        ws_bg_phase_note(code); ws_last_ovh_stamp = ws_sust_ovh_stamp = f;
        rr_hx.n = 0; rr_text_flag = 0;
        set_tpage_from_poly(tpage);
    }
    p.skip = (uint8_t)(psx_gpu_triangle_oversize(vx, vy, 0, 1, 2) ? 1 : 0);
    if (corners == 4u && psx_gpu_triangle_oversize(vx, vy, 2, 1, 3)) p.skip |= 2;
    if (p.skip == (corners == 4u ? 3 : 1)) return rr_poly_on == 1;
    for (uint32_t i = 0; i < corners; i++) {
        vx[i] += draw_offset_x; vy[i] += draw_offset_y;
        p.x[i] = (int16_t)vx[i]; p.y[i] = (int16_t)vy[i];
        p.fx[i] = px[i] + draw_offset_x * 65536; p.fy[i] = py[i] + draw_offset_y * 65536;
    }
    if (draw_area_out_bbox(vx, vy, (int)corners)) return rr_poly_on == 1;
    p.zshift = rr_poly_want_depth ? (uint8_t)(depth - 1u) : 0xFF;
    p.exact = rr_poly_want_depth ? 3 : (uint8_t)((took & 7u ? 1 : 0) | (took & 14u ? 2 : 0));
    p.cx = (uint16_t)((clut & 0x3Fu) * 16u); p.cy = (uint16_t)RR_CLUT_ROW(clut); p.tp = tpage & 0x1FFu;
    p.semi = code & 2u ? (int8_t)(tpage >> 5 & 3u) : -1;
    p.corners = (uint8_t)corners; p.raw = code & 1u;
    gl_renderer_rr_poly(&p, rr_poly_on == 2);
    return rr_poly_on == 1;
}
#endif
