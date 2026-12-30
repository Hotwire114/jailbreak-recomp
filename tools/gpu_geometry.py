"""Allow a title to identify its own non-video frontend, and lay out the race
HUD correctly in widescreen: every widget keeps its screen edge and its 4:3
shape at sub-pixel precision, the minimap's clip follows its frame, and the
HUD stays laid out behind the pause menu.
The runtime's generic MDEC heuristic otherwise mistakes animated menu art for
full-screen video. No game instructions or assets. LGPL-2.1-or-later.
"""

# Exact HUD placement. auto_ui_squash keeps a widget's shape by squashing it
# about its screen-edge anchor, but GP0 coordinates are whole native pixels:
# every edge snapped to the 384-wide grid, so a 6-pixel glyph came out 4 or 5
# pixels wide at 16:9 (3 or 4 at 21:9), the digits of one readout were spaced
# unevenly and 2-pixel minimap dots lost half their width. The transform now
# also records the exact squashed position of the packet it moved; the draw
# hands that to the renderer as a 16.16 override (gpu_presentation.py) for the
# rectangle or the triangles the packet draws. The integer position is still
# what the GPU state, dirty tracking and the software mirror use. Overrides
# carry RR_HUD_MARK in y (8192 px, outside any real coordinate) so the
# renderer can tell them from the GTE's sub-pixel triangles.
EXACT_RECORD = r'''
typedef struct {
    int n, rect;
    uint32_t src, cmd;
    int32_t rx[4], ry[4];   /* packet vertex before the squash */
    double ex[4], ey[4];    /* exact squashed vertex, before the draw offset */
} RrHudExact;
static RrHudExact rr_hx;
#define RR_HUD_MARK 0x20000000
/* Lettering (native_ui text tags): the renderer draws it with the HD UI text
 * reconstruction. Far from RR_HUD_MARK, so off-screen (negative) y stays in range. */
#define RR_TEXT_MARK 0x40000000
static int rr_text_flag;   /* the packet being drawn is tagged text */
static double rr_ui_xd(int32_t x, int32_t ax, double s) {
    return ax + (double)(x - ax) * ws_xnum / ws_xden * (s < 1.0 ? s : 1.0);
}
static double rr_ui_yd(int32_t y, int32_t ay, double s) {
    return s >= 1.0 ? (double)y : ay + (double)(y - ay) * s;
}
static void rr_hx_begin(int rect) {
    rr_hx.n = 0;
    rr_hx.rect = rect;
    rr_hx.src = gp0_cmd_source_addr;
    rr_hx.cmd = gp0_cmd_buf[0];
}
static void rr_hx_add(int32_t x, int32_t y, double ex, double ey) {
    if (rr_hx.n >= 4) return;
    rr_hx.rx[rr_hx.n] = x; rr_hx.ry[rr_hx.n] = y;
    rr_hx.ex[rr_hx.n] = ex; rr_hx.ey[rr_hx.n] = ey;
    rr_hx.n++;
}
static int rr_hx_current(void) {
    return rr_hx.n && rr_hx.src == gp0_cmd_source_addr && rr_hx.cmd == gp0_cmd_buf[0];
}
static int32_t rr_fix(double v) { return (int32_t)lround(v * 65536.0); }
/* ws_projection_hud_transform, recording the exact position. */
static int rr_hx_projection(int32_t *vx, const int32_t *vy, int n) {
    int32_t a;
    if (!ws_projection_hud_anchor(&a)) return 0;
    rr_hx_begin(0);
    for (int i = 0; i < n; i++) {
        rr_hx_add(vx[i], vy[i], rr_ui_xd(vx[i], a, 1.0), vy[i]);
        vx[i] = ws_scale_about(vx[i], a);
    }
    return 1;
}
/* The auto-UI vertex squash, recording the exact position. */
static void rr_hx_ui(int32_t *vx, int32_t *vy, int n, const WsUiPrepassItem *it, double s) {
    const int32_t d = ws_shared_ui_delta();
    rr_hx_begin(0);
    for (int i = 0; i < n; i++) {
        rr_hx_add(vx[i], vy[i], rr_ui_xd(vx[i], it->group.anchor, s) + d,
                  rr_ui_yd(vy[i], it->anchor_y, s));
        vx[i] = ws_ui_x(vx[i], it->group.anchor, s) + d;
        vy[i] = ws_ui_y(vy[i], it->anchor_y, s);
    }
}
static void rr_hx_rect(int32_t x, int32_t y, int w, int h, int32_t a, int32_t ay,
                       double s, int32_t d) {
    rr_hx_begin(1);
    rr_hx_add(x, y, rr_ui_xd(x, a, s) + d, rr_ui_yd(y, ay, s));
    rr_hx_add(x + w, y + h, rr_ui_xd(x + w, a, s) + d, rr_ui_yd(y + h, ay, s));
}
/* A large panel admitted from the race overlay list (overlay_ranks). */
static int rr_big_admitted(void) {
    if (!rr_ui_race_active()) return 0;
    const WsUiPrepassItem *it = ws_auto_ui_item();
    return it && it->rr_big;
}
'''

# A race frame is three DMA lists: the sky (a few buckets of polygons), the
# world (~1300 buckets) and the 2D overlay (a dozen buckets: the HUD in one,
# and while paused the pause panel and its text in the buckets above). Only the
# overlay is UI. It is the small table that contains GP0 sprites/rectangles,
# which the GTE never produces; the sky and world lists admit nothing during a
# race (the prepass used to take the sky's front bucket as UI too).
# The prepass took only the frontmost populated bucket as UI, so with the pause
# menu up the HUD behind it was left at its 4:3 coordinates and stretched. In
# the overlay every bucket is UI: admit them all, including large panels (the
# pause box; a full-width strip is still never squashed), and group each bucket
# on its own so the pause panel does not merge with the HUD boxes its corners
# overlap.
GROUP_BY_RANK = r'''
static void rr_group_by_rank(WsUiGroupItem *groups, uint32_t count) {
    static WsUiGroupItem sub[WS_UI_PREPASS_MAX];
    static uint32_t idx[WS_UI_PREPASS_MAX];
    static uint8_t done[WS_UI_PREPASS_MAX];
    memset(done, 0, count);
    for (uint32_t i = 0; i < count; i++) {
        if (done[i]) continue;
        const uint16_t r = ws_ui_prepass[i].ot_rank;
        uint32_t n = 0;
        for (uint32_t j = i; j < count; j++) {
            if (done[j] || ws_ui_prepass[j].ot_rank != r) continue;
            idx[n] = j; sub[n] = groups[j]; done[j] = 1; n++;
        }
        ws_ui_group_assign(sub, n, ws_disp_w(), ws_auto_ui_dense, ws_auto_ui_in_place);
        for (uint32_t k = 0; k < n; k++) {
            groups[idx[k]].anchor = sub[k].anchor;
            groups[idx[k]].root = idx[sub[k].root < n ? sub[k].root : k];
        }
    }
}
'''


def overlay_ranks(source):
    source=_sub(source,'    uint8_t  enclosed_only;\n','    uint8_t  enclosed_only;\n    uint8_t  rr_big;\n',what='Prepass item')
    source=_sub(source,
        '    if ((min_x <= X + W / 64 && max_x >= X + W - W / 64) ||\n'
        '        (width > W / 2 && height > H / 4)) {\n'
        '        ws_ui_reject.too_big++;',
        '    const int rr_big = width > W / 2 && height > H / 4;\n'
        '    if ((min_x <= X + W / 64 && max_x >= X + W - W / 64) ||\n'
        '        (rr_big && !rr_ui_race_active())) {\n'
        '        ws_ui_reject.too_big++;',what='Prepass size gate')
    source=_sub(source,'    item->enclosed_only = (uint8_t)enclosed_only;\n',
                '    item->enclosed_only = (uint8_t)enclosed_only;\n    item->rr_big = (uint8_t)rr_big;\n',what='Prepass item fill')
    source=_sub(source,
        '    uint16_t max_rank = 0xFFFFu;\n',
        '    uint16_t max_rank = 0xFFFFu;\n    int rr_sprites = 0;\n',what='Prepass walk state')
    source=_sub(source,
        '                uint8_t op = (uint8_t)(first >> 24);\n',
        '                uint8_t op = (uint8_t)(first >> 24);\n'
        '                if (op >= 0x60u && op <= 0x7Fu) rr_sprites = 1;\n',what='Prepass walk')
    source=_sub(source,
        '    static uint8_t keep[WS_UI_PREPASS_MAX];\n'
        '    for (uint32_t i = 0; i < ws_ui_prepass_count; i++)\n'
        '        keep[i] = ws_ui_prepass[i].ot_rank == max_rank &&\n'
        '                  !ws_ui_prepass[i].enclosed_only;\n',
        '    const int rr_race = rr_ui_race_active();\n'
        '    const int rr_overlay = rr_race && rank < 16u && rr_sprites;\n'
        '    static uint8_t keep[WS_UI_PREPASS_MAX];\n'
        '    for (uint32_t i = 0; i < ws_ui_prepass_count; i++)\n'
        '        keep[i] = (ws_ui_prepass[i].ot_rank == max_rank || rr_overlay) &&\n'
        '                  (rr_overlay || !rr_race) &&\n'
        '                  !ws_ui_prepass[i].enclosed_only &&\n'
        '                  (!ws_ui_prepass[i].rr_big || rr_overlay);\n',what='Prepass rank filter')
    source=_sub(source,
        '            if (keep[i] || it->enclosed_only || it->ot_rank != backing_rank) continue;',
        '            if (keep[i] || it->enclosed_only || it->rr_big || it->ot_rank != backing_rank) continue;',
        what='Prepass backing filter')
    source=_sub(source,
        '        if (!it->enclosed_only || it->ot_rank != max_rank) continue;',
        '        if (!it->enclosed_only || (it->ot_rank != max_rank && !rr_overlay)) continue;',
        what='Prepass enclosed filter')
    source=_sub(source,
        '    ws_ui_group_assign(groups, ws_ui_prepass_count, ws_disp_w(),\n'
        '                       ws_auto_ui_dense, ws_auto_ui_in_place);\n',
        '    if (rr_overlay) rr_group_by_rank(groups, ws_ui_prepass_count);\n'
        '    else ws_ui_group_assign(groups, ws_ui_prepass_count, ws_disp_w(),\n'
        '                            ws_auto_ui_dense, ws_auto_ui_in_place);\n',what='Prepass grouping')
    anchor='void gpu_ws_prepass_linked_list(uint32_t start_addr) {'
    source=_sub(source,anchor,GROUP_BY_RANK+'\n'+anchor,what='Prepass interface')
    # The transforms' own size gates let an admitted panel through.
    source=_sub(source,
        '    if ((min_x <= X && max_x >= X + W && min_y <= 0 && max_y >= H) ||\n'
        '        (width > W / 2 && height > H / 4))\n'
        '        return 0;',
        '    if ((min_x <= X && max_x >= X + W && min_y <= 0 && max_y >= H) ||\n'
        '        (width > W / 2 && height > H / 4 && !rr_big_admitted()))\n'
        '        return 0;',what='Quad size gate')
    source=_sub(source,
        '    if ((*x <= X && *x + *w >= X + W && *y <= 0 && *y + *h >= H) ||\n'
        '        (*w > W / 2 && *h > H / 4))\n'
        '        return 0;',
        '    if ((*x <= X && *x + *w >= X + W && *y <= 0 && *y + *h >= H) ||\n'
        '        (*w > W / 2 && *h > H / 4 && !rr_big_admitted()))\n'
        '        return 0;',what='Rect size gate')
    return source

# Race HUD editor (hud_editor.cpp, the F2 editor's "Race HUD" page): the
# owner's X/Y offset and size per widget, applied where the exact HUD position
# goes to the renderer (the override below), so in every aspect, after the
# widescreen squash. The integer packet position, the CPU-side clip tests, the
# software mirror and dirty tracking stay the game's own; only the drawn image
# moves. Packets count only while the race's 2D overlay list is drawn (its
# few ordering-table buckets and sprites, as overlay_ranks) and edits exist,
# so with no edits nothing here runs and 4:3 output is unchanged.
# A packet's widget is found from its 4:3 packet coordinates (before any
# squash) within the current view (the last full-view drawing area, so each
# split-screen view's HUD is placed in its own view): inside the minimap clip
# (the small drawing area of the overlay); else left third: speed box (upper
# half) or your bars and name (lower half); right third: position box or the
# opponent's bars and name; middle third: centre messages (not while paused:
# that is the pause menu). Large panels are never moved. Each widget is
# scaled about its corner at the screen edge (the centre group about its
# middle), taken from the widget's extent in the previous overlay of the same
# view, and moved by the offset in pixels of the 240-line picture (x narrowed
# by the widescreen squash, so an offset is the same on screen in any aspect).
# The minimap clip moves with its widget.
HUD_EDIT = r'''
extern int rr_hud_edit_live(void);
extern int rr_hud_edit_get(int g, double *dx, double *dy, double *s);
extern int rr_hud_edit_paused(void);
extern int rr_ui_in_race(void);
extern int rr_showroom_hud_off(void);    /* showroom.cpp: the Rider look showroom draws no HUD at all */
extern int rr_showroom_hud_keep(uint32_t addr);   /* showroom.cpp: but for the game's own health and bike bars */
enum { RR_HE_SPEED, RR_HE_POS, RR_HE_MAP, RR_HE_YOU, RR_HE_THEM, RR_HE_CENTRE, RR_HE_N };
static int rr_he_on;                     /* the race overlay list is being drawn, edits exist */
static uint32_t rr_he_serial;            /* bumps per overlay list */
static int32_t rr_he_view[4] = { 0, 0, 383, 239 };   /* last full-view drawing area (inclusive) */
static int32_t rr_he_map[4];
static uint32_t rr_he_map_serial;
static int rr_he_map_ok, rr_he_small_area;
typedef struct {
    int32_t key[4];
    uint32_t serial, used;
    double cur[RR_HE_N][4], last[RR_HE_N][4];
    uint8_t has_cur[RR_HE_N], has_last[RR_HE_N];
} RrHeSlot;
static RrHeSlot rr_he_slots[4];
static uint32_t rr_he_use;
static int32_t rr_he_sx(uint32_t v) { return ((int32_t)(v << 21)) >> 21; }
/* The packet being drawn: its box in 4:3 VRAM coordinates. */
static int rr_he_packet_box(int32_t b[4]) {
    const uint32_t op = gp0_cmd_buf[0] >> 24;
    int32_t x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
    if (op >= 0x20u && op <= 0x3Fu) {
        const int n = (op & 8u) ? 4 : 3, stride = 1 + ((op & 4u) ? 1 : 0) + ((op & 0x10u) ? 1 : 0);
        for (int i = 0; i < n; i++) {
            const uint32_t w = gp0_cmd_buf[1 + i * stride];
            const int32_t x = rr_he_sx(w), y = rr_he_sx(w >> 16);
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
        }
    } else if (op >= 0x60u && op <= 0x7Fu) {
        const uint32_t w = gp0_cmd_buf[1];
        int sw, sh;
        x0 = rr_he_sx(w); y0 = rr_he_sx(w >> 16);
        switch ((op >> 3) & 3u) {
        case 0: { const uint32_t wh = gp0_cmd_buf[(op & 4u) ? 3 : 2]; sw = (int)(wh & 0x3FFu); sh = (int)((wh >> 16) & 0x1FFu); break; }
        case 1: sw = sh = 1; break;
        case 2: sw = sh = 8; break;
        default: sw = sh = 16; break;
        }
        x1 = x0 + sw; y1 = y0 + sh;
    } else return 0;
    b[0] = x0 + draw_offset_x; b[2] = x1 + draw_offset_x;
    b[1] = y0 + draw_offset_y; b[3] = y1 + draw_offset_y;
    return 1;
}
static int rr_he_group(const int32_t b[4]) {
    const int32_t W = ws_disp_w(), H = ws_disp_h();
    if (b[2] - b[0] > W / 2 && b[3] - b[1] > H / 4) return -1;   /* panels, fades */
    const double cx = (b[0] + b[2]) * 0.5, cy = (b[1] + b[3]) * 0.5;
    if (rr_he_map_ok && rr_he_serial - rr_he_map_serial <= 8u &&
        cx >= rr_he_map[0] - 2 && cx <= rr_he_map[2] + 3 &&
        cy >= rr_he_map[1] - 2 && cy <= rr_he_map[3] + 3) return RR_HE_MAP;
    const double fx = (cx - rr_he_view[0]) / (double)(rr_he_view[2] - rr_he_view[0] + 1);
    const double fy = (cy - rr_he_view[1]) / (double)(rr_he_view[3] - rr_he_view[1] + 1);
    if (fx < 1.0 / 3.0) return fy < 0.5 ? RR_HE_SPEED : RR_HE_YOU;
    if (fx > 2.0 / 3.0) return fy < 0.5 ? RR_HE_POS : RR_HE_THEM;
    return rr_hud_edit_paused() ? -1 : RR_HE_CENTRE;
}
/* The current view's widget extents (this overlay and the previous one). */
static RrHeSlot *rr_he_slot(void) {
    RrHeSlot *s = NULL, *old = &rr_he_slots[0];
    for (int i = 0; i < 4; i++) {
        if (!memcmp(rr_he_slots[i].key, rr_he_view, sizeof rr_he_view) && rr_he_slots[i].used) { s = &rr_he_slots[i]; break; }
        if (rr_he_slots[i].used < old->used) old = &rr_he_slots[i];
    }
    if (!s) { s = old; memset(s, 0, sizeof *s); memcpy(s->key, rr_he_view, sizeof rr_he_view); s->serial = rr_he_serial; }
    s->used = ++rr_he_use;
    if (s->serial != rr_he_serial) {
        for (int g = 0; g < RR_HE_N; g++) {
            if (s->has_cur[g]) { memcpy(s->last[g], s->cur[g], sizeof s->cur[g]); s->has_last[g] = 1; }
            s->has_cur[g] = 0;
        }
        s->serial = rr_he_serial;
    }
    return s;
}
/* Anchor of widget g: its corner at the screen edge, the centre group's middle. */
static int rr_he_anchor(const RrHeSlot *sl, int g, double *ax, double *ay) {
    const double *a = sl->has_last[g] ? sl->last[g] : sl->has_cur[g] ? sl->cur[g] : NULL;
    if (!a) return 0;
    switch (g) {
    case RR_HE_SPEED: *ax = a[0]; *ay = a[1]; break;
    case RR_HE_POS: case RR_HE_MAP: *ax = a[2]; *ay = a[1]; break;
    case RR_HE_YOU: *ax = a[0]; *ay = a[3]; break;
    case RR_HE_THEM: *ax = a[2]; *ay = a[3]; break;
    default: *ax = (a[0] + a[2]) * 0.5; *ay = (a[1] + a[3]) * 0.5; break;
    }
    return 1;
}
static void rr_he_apply(int g, const double *dxys, double ax, double ay, double *x, double *y, int n) {
    const double xf = ws_active() && ws_xden > 0 ? (double)ws_xnum / (double)ws_xden : 1.0;
    for (int i = 0; i < n; i++) {
        x[i] = ax + (x[i] - ax) * dxys[2] + dxys[0] * xf;
        y[i] = ay + (y[i] - ay) * dxys[2] + dxys[1];
    }
    (void)g;
}
/* Edits the n final points (VRAM coordinates) of the packet being drawn. */
static int rr_he_points(double *x, double *y, int n) {
    if (!rr_he_on) return 0;
    if (rr_showroom_hud_off() && rr_showroom_hud_keep(gp0_cmd_source_addr)) return 0;
    if (rr_showroom_hud_off()) {   /* every piece of the race's 2D overlay, off screen */
        for (int i = 0; i < n; i++) { x[i] = -4000.0; y[i] = -4000.0; }
        return 1;
    }
    int32_t b[4];
    if (!rr_he_packet_box(b)) return 0;
    const int g = rr_he_group(b);
    if (g < 0) return 0;
    RrHeSlot *sl = rr_he_slot();
    double *c = sl->cur[g];
    for (int i = 0; i < n; i++) {
        if (!sl->has_cur[g]) { c[0] = c[2] = x[i]; c[1] = c[3] = y[i]; sl->has_cur[g] = 1; continue; }
        if (x[i] < c[0]) c[0] = x[i];
        if (x[i] > c[2]) c[2] = x[i];
        if (y[i] < c[1]) c[1] = y[i];
        if (y[i] > c[3]) c[3] = y[i];
    }
    double e[3], ax, ay;
    if (!rr_hud_edit_get(g, &e[0], &e[1], &e[2]) || !rr_he_anchor(sl, g, &ax, &ay)) return 0;
    rr_he_apply(g, e, ax, ay, x, y, n);
    return 1;
}
/* Drawing area changes (rr_set_draw_area): the raw area picks the view or the
 * minimap clip ... */
static void rr_he_note_area(int l, int t, int r, int b) {
    const int32_t W = ws_disp_w(), H = ws_disp_h(), w = r - l + 1, h = b - t + 1;
    rr_he_small_area = 0;
    if (w >= W / 2 && h >= H / 3) {
        rr_he_view[0] = l; rr_he_view[1] = t; rr_he_view[2] = r; rr_he_view[3] = b;
    } else if (rr_he_on && w > 0 && h > 0 && w < W / 2 && h < H / 2) {
        rr_he_map[0] = l; rr_he_map[1] = t; rr_he_map[2] = r; rr_he_map[3] = b;
        rr_he_map_serial = rr_he_serial; rr_he_map_ok = 1; rr_he_small_area = 1;
    }
}
/* ... and the minimap clip the renderer gets moves with the minimap. */
static void rr_he_area(int *l, int *t, int *r, int *b) {
    if (!rr_he_on || !rr_he_small_area) return;
    double e[3], ax, ay;
    if (!rr_hud_edit_get(RR_HE_MAP, &e[0], &e[1], &e[2])) return;
    if (!rr_he_anchor(rr_he_slot(), RR_HE_MAP, &ax, &ay)) { ax = *r + 1; ay = *t; }
    double x[2] = { (double)*l, (double)*r + 1 }, y[2] = { (double)*t, (double)*b + 1 };
    rr_he_apply(RR_HE_MAP, e, ax, ay, x, y, 2);
    *l = (int)floor(x[0] + 1e-6); *r = (int)ceil(x[1] - 1e-6) - 1;
    *t = (int)floor(y[0] + 1e-6); *b = (int)ceil(y[1] - 1e-6) - 1;
    if (*l < 0) *l = 0;
    if (*t < 0) *t = 0;
    if (*r > 1023) *r = 1023;
    if (*b > 511) *b = 511;
}
'''
# Before each linked list is drawn: is it the race's 2D overlay?
HUD_EDIT_LIST = r'''
static void rr_he_list(uint32_t start_addr) {
    rr_he_on = 0;
    if (!rr_ui_in_race() || (!rr_hud_edit_live() && !rr_showroom_hud_off())) return;
    uint32_t addr = psx_mod_gpu_dma_resolve_address(start_addr);
    int empty = 0, sprites = 0;
    for (uint32_t k = 0; k < 4096u; k++) {
        const uint32_t header = psx_read_word(addr), n = header >> 24;
        if (!n) { if (++empty > 16) return; }
        else if (!sprites) {
            const uint32_t base = psx_mod_gpu_dma_resolve_address(addr + 4u);
            for (uint32_t off = 0; off < n;) {
                const uint8_t op = (uint8_t)(psx_read_word(psx_mod_gpu_dma_resolve_address(base + off * 4u)) >> 24);
                const int count = gp0_command_word_count(op);
                if (count <= 0 || (op >= 0xA0u && op <= 0xBFu)) break;
                if (op >= 0x60u && op <= 0x7Fu) { sprites = 1; break; }
                off += (uint32_t)count;
            }
        }
        const uint32_t next = header & 0xFFFFFFu;
        if (next == 0xFFFFFFu) break;
        addr = psx_mod_gpu_dma_resolve_address(next);
    }
    if (sprites) { rr_he_on = 1; rr_he_serial++; }
}
'''

# Rectangles: send the exact box of the packet being drawn, when the integer
# rectangle is the one its transform produced (within a pixel); a HUD edit
# (HUD_EDIT) moves it from there, or from the integer box.
EXACT_RECTS = r'''
/* The HUD clip as moved by rr_set_draw_area (CLIP_FOLLOWS_HUD). */
static int rr_area_on;
static int32_t rr_area_l, rr_area_r;
static int rr_hx_rect_begin(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return 0;
    const int32_t mark = rr_text_flag ? RR_TEXT_MARK : RR_HUD_MARK;
    double px[2] = { (double)x, (double)(x + w) }, py[2] = { (double)y, (double)(y + h) };
    int exact = 0;
    if (rr_hx_current()) {
        double x0 = rr_hx.ex[0], x1 = x0, y0 = rr_hx.ey[0], y1 = y0;
        for (int i = 1; i < rr_hx.n; i++) {
            if (rr_hx.ex[i] < x0) x0 = rr_hx.ex[i];
            if (rr_hx.ex[i] > x1) x1 = rr_hx.ex[i];
            if (rr_hx.ey[i] < y0) y0 = rr_hx.ey[i];
            if (rr_hx.ey[i] > y1) y1 = rr_hx.ey[i];
        }
        x0 += draw_offset_x; x1 += draw_offset_x;
        y0 += draw_offset_y; y1 += draw_offset_y;
        if (fabs(x - x0) > 1.01 || fabs(x + w - x1) > 1.01 ||
            fabs(y - y0) > 1.01 || fabs(y + h - y1) > 1.01) {
            if (!rr_he_on) return 0;
        } else {
            px[0] = x0; px[1] = x1; py[0] = y0; py[1] = y1; exact = 1;
        }
    }
    const int edited = rr_he_points(px, py, 2);
    /* Unedited: the exact box, or untransformed lettering in its own box. */
    if (!exact && !edited && (rr_hx_current() || !rr_text_flag)) return 0;
    gr_set_precise_triangle(1, rr_fix(px[0]), rr_fix(py[0]) + mark,
                            rr_fix(px[1]), rr_fix(py[1]) + mark, INT32_MIN, INT32_MIN);
    return 1;
}
static void rr_hx_rect_end(int on) {
    if (on) gr_set_precise_triangle(0, 0, 0, 0, 0, 0, 0);
}
static void rr_draw_flat_rect(int x, int y, int w, int h, uint16_t c) {
    const int on = rr_hx_rect_begin(x, y, w, h);
    gr_draw_flat_rect(x, y, w, h, c);
    rr_hx_rect_end(on);
}
static void rr_draw_textured_rect(int x, int y, int w, int h, int u, int v,
                                  uint16_t cx, uint16_t cy, uint16_t tp) {
    const int on = rr_hx_rect_begin(x, y, w, h);
    gr_draw_textured_rect(x, y, w, h, u, v, cx, cy, tp);
    rr_hx_rect_end(on);
}
static void rr_draw_textured_rect_scaled(int x, int y, int w, int h, int u0, int v0,
                                         int u1, int v1, uint16_t cx, uint16_t cy,
                                         uint16_t tp) {
    const int on = rr_hx_rect_begin(x, y, w, h);
    gr_draw_textured_rect_scaled(x, y, w, h, u0, v0, u1, v1, cx, cy, tp);
    rr_hx_rect_end(on);
}
#define gr_draw_flat_rect rr_draw_flat_rect
#define gr_draw_textured_rect rr_draw_textured_rect
#define gr_draw_textured_rect_scaled rr_draw_textured_rect_scaled
'''

# Triangles (polygon HUD pieces: glyph quads, minimap dots): the exact position
# of each vertex, matched by its packet coordinates.
EXACT_TRIANGLES = r'''
static int rr_hx_triangle(int i0, int i1, int i2, const int32_t vx[3], const int32_t vy[3]) {
    int32_t fx[3], fy[3];
    double ex[3], ey[3];
    const int rec = rr_hx_current() && !rr_hx.rect;
    int exact = 0;
    if (rec) {   /* the transform's exact position of each vertex */
        const int idx[3] = { i0, i1, i2 };
        exact = 1;
        for (int k = 0; k < 3 && exact; k++) {
            int32_t raw_x, raw_y;
            parse_vertex(gp0_cmd_buf[idx[k]], &raw_x, &raw_y);
            int j = 0;
            while (j < rr_hx.n && (rr_hx.rx[j] != raw_x || rr_hx.ry[j] != raw_y)) j++;
            if (j == rr_hx.n) { exact = 0; break; }
            ex[k] = rr_hx.ex[j] + draw_offset_x; ey[k] = rr_hx.ey[j] + draw_offset_y;
            if (fabs(vx[k] - ex[k]) > 1.01 || fabs(vy[k] - ey[k]) > 1.01) exact = 0;
        }
        if (!exact && !rr_he_on) return 0;
    }
    if (!exact) for (int k = 0; k < 3; k++) { ex[k] = vx[k]; ey[k] = vy[k]; }
    const int edited = rr_he_points(ex, ey, 3);   /* HUD_EDIT */
    /* Unedited: the exact position, or untransformed lettering (text mark). */
    if (!exact && !edited && (rec || !rr_text_flag)) return 0;
    for (int k = 0; k < 3; k++) {
        fx[k] = rr_fix(ex[k]);
        fy[k] = rr_fix(ey[k]) + (rr_text_flag ? RR_TEXT_MARK : RR_HUD_MARK);
    }
    gr_set_precise_triangle(1, fx[0], fy[0], fx[1], fy[1], fx[2], fy[2]);
    return 1;
}
'''

# The race minimap draws its rider dots inside a drawing-area clip that matches
# its frame sprite (Stadium Park: x 339..362, y 21..68 of a 384x240 display).
# auto_ui_squash moves the frame and the dots towards the screen edge; the clip
# has to move with them, or the dots are drawn outside the frame or cut off.
# The clip takes the anchor of the HUD piece it overlaps most, so it follows
# whichever edge, centre or proportional size that widget was given, and covers
# every pixel the exact frame touches.
CLIP_FOLLOWS_HUD = r'''
static int32_t rr_overlap(int32_t a0, int32_t a1, int32_t b0, int32_t b1) {
    int32_t lo = a0 > b0 ? a0 : b0, hi = a1 < b1 ? a1 : b1;
    return hi > lo ? hi - lo : 0;
}
static void rr_set_draw_area(void) {
    int l = (int)draw_area_left, t = (int)draw_area_top;
    int r = (int)draw_area_right, b = (int)draw_area_bottom;
    rr_area_on = 0;
    rr_he_note_area(l, t, r, b);
    if (rr_ui_race_active() && ws_auto_ui_squash && ws_active() &&
        r >= l && b >= t && ws_ui_prepass_count) {
        const int32_t x0 = l - draw_offset_x, x1 = r + 1 - draw_offset_x;
        const int32_t y0 = t - draw_offset_y, y1 = b + 1 - draw_offset_y;
        const int32_t X = ws_disp_x(), W = ws_disp_w();
        const WsUiPrepassItem *best = NULL;
        int64_t best_area = 0;
        if (x1 - x0 < W / 2) {
            for (uint32_t i = 0; i < ws_ui_prepass_count; i++) {
                const WsUiPrepassItem *it = &ws_ui_prepass[i];
                const int32_t ix0 = X + it->group.x;
                const int64_t area =
                    (int64_t)rr_overlap(x0, x1, ix0, ix0 + it->group.width) *
                    rr_overlap(y0, y1, it->y, it->y + it->h);
                if (area > best_area) { best = it; best_area = area; }
            }
        }
        if (best) {
            const double s = ws_auto_ui_size();
            const int32_t a = best->group.anchor, d = ws_shared_ui_delta();
            l = draw_offset_x + (int)floor(rr_ui_xd(x0, a, s) + d + 1e-6);
            r = draw_offset_x + (int)ceil(rr_ui_xd(x1, a, s) + d - 1e-6) - 1;
            t = draw_offset_y + (int)floor(rr_ui_yd(y0, best->anchor_y, s) + 1e-6);
            b = draw_offset_y + (int)ceil(rr_ui_yd(y1, best->anchor_y, s) - 1e-6) - 1;
            if (l < 0) l = 0;
            if (t < 0) t = 0;
            if (r > 1023) r = 1023;
            if (b > 511) b = 511;
            rr_area_on = 1; rr_area_l = l; rr_area_r = r;
        }
    }
    rr_he_area(&l, &t, &r, &b);   /* HUD_EDIT: the renderer's clip only */
    gr_set_draw_area(l, t, r, b);
}
'''


# Text tags that last as long as their packet (native_ui.cpp). The framework's
# HUD tags expire two VBlanks after they are written. Races build and draw a
# frame within one VBlank, but the frontend, the results screen and loading
# build a label once and redraw the same packets for several VBlanks, so the
# tag was honoured on some frames and not on others: the label flipped between
# its proportioned and its stretched shape ("text jumps and stretches"). A
# packet whose words are unchanged is the same label, so these tags are matched
# by address and packet fingerprint and live for ten seconds.
#   own=0: race text, anchored at a screen edge or centre (edge -1/0/1), the
#          same role the HUD tag carries;
#   own=1: frontend/results text, narrowed about its own anchor (the x the
#          game laid the label out from), so it stays where the game put it in
#          its stretched box and keeps the original glyph proportions.
TEXT_TAGS = r'''
extern int rr_ui_in_race(void);
void psx_mod_counter_add(const char *name, uint32_t delta);
#define RR_TEXT_TAGS 4096u
#define RR_TEXT_FRESH 600u
typedef struct {
    uint32_t addr, frame;
    double anchor;
    uint8_t used, own;
    WsPrepassPacketGuard guard;
} RrTextTag;
static RrTextTag rr_text_tags[RR_TEXT_TAGS];
void rr_ws_tag_text(uint32_t prim, int own, double anchor) {
    uint32_t words[12], count = 0;
    if ((prim & 3u) || prim > UINT32_MAX - 4u ||
        !ws_hud_command_words(prim + 4u, words, &count)) return;
    const uint32_t addr = GPU_RAM_KEY(prim + 4u), now = (uint32_t)s_frame_count;
    uint32_t idx = (addr >> 2) & (RR_TEXT_TAGS - 1u), victim = idx;
    for (uint32_t i = 0; i < 8u; i++) {
        const uint32_t j = (idx + i) & (RR_TEXT_TAGS - 1u);
        if (!rr_text_tags[j].used || rr_text_tags[j].addr == addr) { victim = j; break; }
        if (now - rr_text_tags[j].frame > now - rr_text_tags[victim].frame) victim = j;
    }
    RrTextTag *t = &rr_text_tags[victim];
    t->used = 1; t->addr = addr; t->frame = now; t->own = own ? 1 : 0;
    t->anchor = own ? anchor : (anchor < 0 ? -1.0 : anchor > 0 ? 1.0 : 0.0);
    t->guard = ws_prepass_packet_guard(words, count);
}
static int rr_text_why;   /* last miss: 0 absent, 1 expired, 2 packet changed */
static RrTextTag *rr_text_lookup(void) {
    rr_text_why = 0;
    if (gp0_cmd_source_addr == 0xFFFFFFFFu || gp0_words_needed <= 0 || gp0_words_needed > 12)
        return NULL;
    const uint32_t addr = GPU_RAM_KEY(gp0_cmd_source_addr & 0x1FFFFFFFu), now = (uint32_t)s_frame_count;
    const uint32_t idx = (addr >> 2) & (RR_TEXT_TAGS - 1u);
    for (uint32_t i = 0; i < 8u; i++) {
        RrTextTag *t = &rr_text_tags[(idx + i) & (RR_TEXT_TAGS - 1u)];
        if (!t->used || t->addr != addr) continue;
        if (t->frame > now || now - t->frame > RR_TEXT_FRESH) { rr_text_why = 1; return NULL; }
        if (!ws_prepass_packet_matches(&t->guard, gp0_cmd_buf, (uint32_t)gp0_words_needed)) {
            rr_text_why = 2; return NULL;
        }
        /* Still drawn, word for word: the same label. Menus that sit still redraw a label
         * built once; refreshing here keeps it from expiring (and stretching) after 10 s. */
        t->frame = now;
        return t;
    }
    return NULL;
}
'''

# Frontend/results text: the glyph quad narrowed about its label's own anchor,
# at sub-pixel precision (the exact-HUD override, like the race HUD).
TEXT_QUAD = r'''
/* Row memory: the safety net for menu lettering. Each tagged frontend glyph records its line
 * (top y, palette, texture page), the label's anchor and the x span its glyphs cover. A glyph
 * quad that finds no tag of its own (the label was rebuilt, recoloured on highlight, moved, or
 * built by a path that does not tag) takes the anchor of the label it sits in on that line,
 * seen within the last second, so it never stretches out of its word. */
#define RR_TEXT_ROWS 128
#define RR_TEXT_ROW_FRESH 60u
#define RR_TEXT_ROW_SLACK 24
typedef struct { uint32_t key, frame; double anchor; int32_t xmin, xmax; } RrTextRow;
static RrTextRow rr_text_rows[RR_TEXT_ROWS];
static uint32_t rr_text_row_key(const int32_t vy[4]) {
    const uint32_t clut = gp0_cmd_buf[2] >> 16, page = (gp0_cmd_buf[4] >> 16) & 0x1FFu;
    return ((uint32_t)(vy[0] & 0x3FF) << 22) ^ (clut << 6) ^ page ^ 0x80000000u;
}
static int rr_text_is_glyph_quad(void) {   /* plain textured quad 0x2C-0x2F: the font's lettering */
    return gp0_words_needed == 9 && (gp0_cmd_buf[0] >> 26) == 0x0Bu;
}
static void rr_text_row_note(const RrTextTag *t, const int32_t vx[4], const int32_t vy[4]) {
    if (!rr_text_is_glyph_quad()) return;
    const uint32_t key = rr_text_row_key(vy), now = (uint32_t)s_frame_count;
    int32_t lo = vx[0], hi = vx[0];
    for (int i = 1; i < 4; i++) { if (vx[i] < lo) lo = vx[i]; if (vx[i] > hi) hi = vx[i]; }
    RrTextRow *slot = &rr_text_rows[0];
    for (int i = 0; i < RR_TEXT_ROWS; i++) {
        RrTextRow *r = &rr_text_rows[i];
        if (r->key == key && r->anchor == t->anchor && now - r->frame <= RR_TEXT_ROW_FRESH) {
            if (r->frame != now) { r->xmin = lo; r->xmax = hi; }   /* a fresh span each frame */
            else { if (lo < r->xmin) r->xmin = lo; if (hi > r->xmax) r->xmax = hi; }
            r->frame = now; return;
        }
        if (now - r->frame > now - slot->frame) slot = r;
    }
    slot->key = key; slot->frame = now; slot->anchor = t->anchor; slot->xmin = lo; slot->xmax = hi;
}
static const RrTextRow *rr_text_row_find(const int32_t vx[4], const int32_t vy[4]) {
    if (!rr_text_is_glyph_quad()) return NULL;
    const uint32_t key = rr_text_row_key(vy), now = (uint32_t)s_frame_count;
    const int32_t cx = (vx[0] + vx[1] + vx[2] + vx[3]) / 4;
    const RrTextRow *best = NULL; int32_t best_d = INT32_MAX;
    for (int i = 0; i < RR_TEXT_ROWS; i++) {
        const RrTextRow *r = &rr_text_rows[i];
        if (r->key != key || r->frame > now || now - r->frame > RR_TEXT_ROW_FRESH) continue;
        const int32_t d = cx < r->xmin ? r->xmin - cx : cx > r->xmax ? cx - r->xmax : 0;
        if (d <= RR_TEXT_ROW_SLACK && d < best_d) { best = r; best_d = d; }
    }
    return best;
}
/* A menu list over the picture panel (native_ui.cpp rr_ui_list_at): its dark panel and its
 * rows are drawn from the list's own corner, 256 wide. All of it narrows about the middle. */
extern int rr_ui_list_at(int, int);
static int32_t draw_offset_x, draw_offset_y;   /* defined below */
static int rr_list_quad(int32_t vx[4], const int32_t vy[4], int text) {
    if (rr_ui_in_race() || !ws_active() || !rr_ui_list_at(draw_offset_x, draw_offset_y)) return 0;
    if (text) rr_hx_begin(0);
    for (int i = 0; i < 4; i++) {
        const double ex = 128.0 + (double)(vx[i] - 128) * ws_xnum / ws_xden;
        if (text) rr_hx_add(vx[i], vy[i], ex, vy[i]);
        vx[i] = (int32_t)floor(ex + 0.5);
    }
    psx_mod_counter_add("rr.ui.list_quads", 1);
    return 1;
}
static int rr_text_quad(int32_t vx[4], const int32_t vy[4]) {
    const RrTextTag *t = rr_text_lookup();
    double row_anchor = 0.0; int from_row = 0;
    if (t && t->own && !rr_ui_in_race()) rr_text_row_note(t, vx, vy);
    if (!t && !rr_ui_in_race() && ws_active()) {
        const RrTextRow *r = rr_text_row_find(vx, vy);
        if (r) { row_anchor = r->anchor; from_row = 1; psx_mod_counter_add("rr.ui.text_row_saves", 1); }
    }
    rr_text_flag = t != NULL || from_row;   /* lettering, in every aspect */
    {   /* RR_TEXT_TRACE: one line per textured quad lookup (diagnostics) */
        static int on = -1, lines, ylo, yhi;
        static unsigned from;
        if (on < 0) {   /* RR_TEXT_TRACE=ylo,yhi limits it to one band; RR_TEXT_TRACE_FROM=<frame> starts it later */
            const char *e = getenv("RR_TEXT_TRACE"), *f = getenv("RR_TEXT_TRACE_FROM");
            on = e != NULL; ylo = -4096; yhi = 4096;
            if (e) sscanf(e, "%d,%d", &ylo, &yhi);
            from = f ? (unsigned)strtoul(f, NULL, 10) : 0u;
        }
        if (on && lines < 3000 && (unsigned)s_frame_count >= from && vy[0] >= ylo && vy[0] <= yhi) {
            lines++;
            fprintf(stderr, "TEXT f=%u src=%08X xy=%d,%d tag=%d own=%d a=%.1f why=%d row=%d w0=%08X\n", (unsigned)s_frame_count,
                    gp0_cmd_source_addr, vx[0], vy[0], t != NULL, t ? t->own : -1, t ? t->anchor : row_anchor,
                    rr_text_why, from_row, gp0_cmd_buf[0]);
        }
    }
    if (rr_list_quad(vx, vy, 1)) return 1;
    if (!from_row && (!t || !t->own || rr_ui_in_race() || !ws_active())) return 0;
    const double anchor = from_row ? row_anchor : t->anchor;
    rr_hx_begin(0);
    for (int i = 0; i < 4; i++) {
        const double ex = anchor + (double)(vx[i] - anchor) * ws_xnum / ws_xden;
        rr_hx_add(vx[i], vy[i], ex, vy[i]);
        vx[i] = (int32_t)floor(ex + 0.5);
    }
    psx_mod_counter_add("rr.ui.text_quads", 1);
    return 1;
}
'''


# Frontend title lettering ("MAIN MENU:", "TIME TRIALS:" ...) is one image drawn
# as 256-wide sprites in the top band. The stretched frontend widened it
# while the labels kept their proportions. Each title row narrows about its own
# left edge: the leftmost sprite of that row and palette, learned from the
# previous frame (the halves arrive right half first). Menu bars start at
# y 40+ and stay stretched, so labels stay inside them. Races are untouched.
TITLE_RECTS = r'''
/* Menu pictures (native_ui.cpp rr_ui_picture_at) are narrowed in the renderer
 * about their centre. Each pass the game first draws a sprite on the same
 * rectangle (a still of the picture from texture VRAM); left full-width, its
 * outer columns showed beside the narrowed picture ("|" left of the ROAD RASH
 * panel, the handcuff rims). A sprite lying on a current picture narrows about
 * the same centre by the same factor, so the sides show the menu backdrop. */
extern int rr_ui_picture_at(int, int, int, int, int *, int *, int *, int *, float *);
static int rr_picture_rect(int32_t *x0, int32_t y0, int w, int h) {
    if (rr_ui_in_race() || !ws_active() || w < 16 || h < 16) return 0;
    int rx0, ry0, rx1, ry1;
    float f;
    const int ax = *x0 + draw_offset_x, ay = y0 + draw_offset_y;
    if (!rr_ui_picture_at(ax, ay, ax + w - 1, ay + h - 1, &rx0, &ry0, &rx1, &ry1, &f)) return 0;
    const int32_t a = (rx0 + rx1) / 2 - draw_offset_x;
    rr_hx_rect(*x0, y0, w, h, a, 0, 1.0, 0);
    *x0 = ws_scale_about(*x0, a);
    psx_mod_counter_add("rr.ui.picture_sprites", 1);
    return 1;
}
typedef struct { uint32_t key, frame; int32_t min_now, min_last; } RrTitleRow;
static RrTitleRow rr_title_rows[8];
static int rr_title_rect(int32_t *x0, int32_t y0, int w, int h, uint16_t clut) {
    if (rr_ui_in_race() || !ws_active()) return 0;
    /* Any texture depth: the title banners are 15-bit images. Full-screen
     * backdrops (240 tall) and the picture panels (y 111) fall outside. */
    if (y0 >= 32 || y0 < -8 || h < 20 || h > 72 || w < 32 ||
        w >= (int)ws_disp_w() * 9 / 10) return 0;
    const uint32_t key = ((uint32_t)clut << 16) | (uint32_t)(y0 & 0xFFFF);
    const uint32_t now = (uint32_t)s_frame_count;
    RrTitleRow *r = NULL, *old = &rr_title_rows[0];
    for (int i = 0; i < 8; i++) {
        if (rr_title_rows[i].key == key && rr_title_rows[i].frame) { r = &rr_title_rows[i]; break; }
        if (rr_title_rows[i].frame < old->frame) old = &rr_title_rows[i];
    }
    if (!r) { r = old; r->key = key; r->frame = now; r->min_now = *x0; r->min_last = INT32_MAX; }
    if (r->frame != now) {
        r->min_last = now - r->frame <= 8u ? r->min_now : INT32_MAX;
        r->min_now = *x0; r->frame = now;
    } else if (*x0 < r->min_now) r->min_now = *x0;
    const int32_t a = r->min_last < *x0 ? r->min_last : *x0;
    rr_hx_rect(*x0, y0, w, h, a, 0, 1.0, 0);
    *x0 = ws_scale_about(*x0, a);
    psx_mod_counter_add("rr.ui.title_rects", 1);
    return 1;
}
'''


def title_rects(source):
    anchor = 'static void gp0_exec_textured_rect(void) {'
    source = _sub(source, anchor, TITLE_RECTS + '\n' + anchor, what='Textured rect interface')
    source = _sub(source,
        '    if (ws_active() && w > 0) {\n'
        '        int32_t ws_ax;\n'
        '        if (ws_tagged_anchor(&ws_ax)) {\n'
        '            x0 = ws_scale_about(x0, ws_ax);\n'
        '            ws_w = (int)ws_scale_len(w);\n'
        '        } else {\n',
        '    if (ws_active() && w > 0) {\n'
        '        int32_t ws_ax;\n'
        '        if (rr_picture_rect(&x0, y0, w, h) || rr_title_rect(&x0, y0, w, h, clut)) {\n'
        '            ws_w = (int)ws_scale_len(w);\n'
        '        } else if (ws_tagged_anchor(&ws_ax)) {\n'
        '            x0 = ws_scale_about(x0, ws_ax);\n'
        '            ws_w = (int)ws_scale_len(w);\n'
        '        } else {\n', what='Textured rect transform')
    return source


# Menu picture panels. Each menu screen draws one full-screen backdrop (two
# 256x240 sprites) whose bottom-right panel frame surrounds the picture slot
# (230,111 256x112). The picture narrows to its 4:3 proportions in widescreen,
# so in the stretched frame it left empty bands at both sides. The backdrop is
# drawn in three column pieces instead: the panel's columns narrow about the
# picture centre by the same factor, and the plain backdrop left and right of it
# widens to meet them (about 1.15x / 1.26x on the left at 16:9 / 21:9). Pieces
# span the full height, so no backdrop line breaks at a row.
PANEL_BACKDROP = r'''
extern int rr_ui_panel(int, int, uint32_t, int *, int *, int *, int *);
static int rr_panel_backdrop(int32_t x0, int32_t y0, int w, int h, int u0, int v0,
                             uint16_t clut_x, uint16_t clut_y, uint32_t color24,
                             int semi_trans, int raw_texture) {
    if (rr_ui_in_race() || !ws_active() || w < 64 || h < 200 || y0 > 8) return 0;
    int rx0, ry0, rx1, ry1;
    /* The packet's address tells native_ui which menu page this frame draws. */
    const uint32_t src = gp0_cmd_source_addr == 0xFFFFFFFFu ? 0u : gp0_cmd_source_addr & 0x1FFFFFFFu;
    if (!rr_ui_panel(y0 + draw_offset_y, y0 + draw_offset_y + h, src, &rx0, &ry0, &rx1, &ry1)) return 0;
    /* The frame's bevel lies 2-4 px outside the slot. */
    const int32_t c = (rx0 + rx1) / 2 - draw_offset_x;
    const int32_t pl = rx0 - draw_offset_x - 6, pr = rx1 - draw_offset_x + 6;
    const int32_t lo = ws_disp_x(), hi = ws_disp_x() + ws_disp_w();
    if (!(lo < pl && pr < hi)) return 0;
    const double f = (double)ws_xnum / ws_xden;
    const double gl = c + (pl - c) * f, gr = c + (pr - c) * f;
    const int32_t sa[3] = {INT32_MIN, pl, pr}, sb[3] = {pl, pr, INT32_MAX};
    setup_textured_draw(color24, semi_trans, raw_texture);
    for (int k = 0; k < 3; k++) {
        const int32_t a = x0 > sa[k] ? x0 : sa[k], b = x0 + w < sb[k] ? x0 + w : sb[k];
        if (b <= a) continue;
        double ea, eb;
        if (k == 0) { ea = lo + (a - lo) * (gl - lo) / (pl - lo); eb = lo + (b - lo) * (gl - lo) / (pl - lo); }
        else if (k == 1) { ea = c + (a - c) * f; eb = c + (b - c) * f; }
        else { ea = gr + (a - pr) * (hi - gr) / (hi - pr); eb = gr + (b - pr) * (hi - gr) / (hi - pr); }
        const int32_t ia = (int32_t)lround(ea), ib = (int32_t)lround(eb);
        if (ib <= ia) continue;
        const int32_t x = ia + draw_offset_x, y = y0 + draw_offset_y;
        if (draw_area_out_rect(x, y, ib - ia, h)) continue;
        rr_hx_begin(1);
        rr_hx_add(ia, y0, ea, y0);
        rr_hx_add(ib, y0 + h, eb, y0 + h);
        gr_draw_textured_rect_scaled(x, y, ib - ia, h, u0 + (a - x0), v0, u0 + (b - x0), v0 + h,
                                     clut_x, clut_y, current_texpage());
    }
    psx_mod_counter_add("rr.ui.panel_backdrops", 1);
    return 1;
}
'''


def panel_backdrop(source):
    anchor = 'static void gp0_exec_textured_rect(void) {'
    source = _sub(source, anchor, PANEL_BACKDROP + '\n' + anchor, what='Backdrop rect interface')
    old = '    /* Widescreen: tagged sprite parts squash around their projected anchor;\n'
    source = _sub(source, old,
        '    if (rr_panel_backdrop(x0, y0, w, h, u0, v0, clut_x, clut_y, color24,\n'
        '                          semi_trans, raw_texture)) return;\n' + old,
        what='Backdrop rect transform')
    return source


def text_tags(source):
    anchor = 'static int ws_explicit_hud_anchor(int *out_anchor) {'
    source = _sub(source, anchor, TEXT_TAGS + '\n' + anchor, what='HUD anchor interface')
    # Race text whose two-VBlank HUD tag expired keeps its role while its
    # packet is unchanged.
    source = _sub(source,
        '        &anchor);\n'
        '    ws_tag_stats_note_lookup(&ws_hud_tag_stats, result);\n',
        '        &anchor);\n'
        '    if (result != WS_HUD_ANCHOR_HIT) {\n'
        '        const RrTextTag *t = rr_text_lookup();\n'
        '        if (t && !t->own) { anchor = (int)t->anchor; result = WS_HUD_ANCHOR_HIT; }\n'
        '    }\n'
        '    ws_tag_stats_note_lookup(&ws_hud_tag_stats, result);\n', what='HUD anchor lookup')
    anchor = 'static uint32_t ws_auto_ui_group_key_words(const uint32_t *words,'
    source = _sub(source, anchor, TEXT_QUAD + '\n' + anchor, what='Text quad interface')
    source = _sub(source,
        '    ws_auto_ui_transform_quad(vx, vy);\n    ws_nw_backdrop_stretch_quad(vx, vy);',
        '    if (!rr_text_quad(vx, vy)) ws_auto_ui_transform_quad(vx, vy);\n'
        '    ws_nw_backdrop_stretch_quad(vx, vy);', what='Textured quad transform')
    source = _sub(source,
        '    if (!radial_mask && !screen_mask) ws_auto_ui_transform_quad(vx, vy);\n',
        '    if (!radial_mask && !screen_mask && !rr_list_quad(vx, vy, 0)) ws_auto_ui_transform_quad(vx, vy);\n',
        what='Flat quad transform')
    return source


# Widescreen cloud layer. The race sky (builder 0x800644F4 in the race
# overlay) is a chain of GTE-projected raw-texture quads (0x2C-0x2F, colour 0)
# of one 256-texel cloud panorama: texture rows v 192..254, u segments
# 0/64/128/192 (the last ends at 251), drawn right to left, each strip's right
# edge the previous strip's left edge. The game always builds 7 strips, which
# span about guest x -120..+420 depending on the heading: enough for its 384-
# wide 4:3 view. Widescreen shows guest x beyond that (16:9: -64..448) and the
# chain end moves with every turn of the road, so the sky edge jumped about as
# bare gradient. When a chain stops short of the widescreen view, continue it
# with the same panorama: each added strip repeats the end strip's edges, grown
# by the end strip's own growth ratio (the cylinder widens towards the edges),
# with the next texture segment, exactly what more game strips would draw.
# Widescreen races only; 4:3 output is unchanged. RR_SKY_EXTEND=0 turns it off.
SKYLINE = r'''
void psx_mod_counter_add(const char* name, uint32_t delta);
typedef struct { uint32_t w[9]; } RrSkyStrip;
static RrSkyStrip rr_sky_l, rr_sky_l2, rr_sky_r, rr_sky_r2;
static int rr_sky_n;
/* New skies (native_ui.cpp rr_sky_hd_draw): the page and CLUT of the chain's panorama and a key of
 * its words (the CLUT and every sixth texel row), read once per chain from the CPU's VRAM. For a
 * new key, also the panorama's 16 colours and how many texels use each (are its colours the
 * semi-transparent kind?). RR_SKY_SAVE=<folder>: each new panorama's words go to <key>.sky there
 * (16 CLUT words, then 63 rows of 63), for making the reference pictures the new art is drawn from. */
volatile uint64_t rr_sky_key;
volatile int rr_sky_tp = -1, rr_sky_clut = -1, rr_sky_semi;   /* semi: the strips are semi-transparent prims */
volatile uint16_t rr_sky_colours[16];
volatile uint32_t rr_sky_counts[16];
static void rr_sky_name(const uint32_t *b) {
    const int clut = (int)(b[2] >> 16) & 0x7FFF, tp = (int)(b[4] >> 16) & 0x1FF;
    const int px = (tp & 15) * 64, py = ((tp >> 4) & 1) * 256 + 192, cx = (clut & 63) * 16, cy = (clut >> 6) & 511;
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < 16; i++) { h ^= vram[cy * 1024 + cx + i]; h *= 1099511628211ull; }
    for (int r = 0; r < 63; r += 6)
        for (int c = 0; c < 63; c++) { h ^= vram[(py + r) * 1024 + px + c]; h *= 1099511628211ull; }
    if (!h) h = 1;
    if (h != rr_sky_key) {
        uint32_t n[16] = {0};
        for (int r = 0; r < 63; r++)
            for (int c = 0; c < 63; c++) {
                const uint16_t w = vram[(py + r) * 1024 + px + c];
                n[w & 15]++; n[(w >> 4) & 15]++; n[(w >> 8) & 15]++; n[w >> 12]++;
            }
        for (int i = 0; i < 16; i++) { rr_sky_colours[i] = vram[cy * 1024 + cx + i]; rr_sky_counts[i] = n[i]; }
        static const char *save; static int asked;
        if (!asked) { asked = 1; save = getenv("RR_SKY_SAVE"); }
        if (save && save[0]) {
            char path[600]; snprintf(path, sizeof path, "%s/%016llx.sky", save, (unsigned long long)h);
            FILE *f = fopen(path, "wb");
            if (f) { fwrite(&vram[cy * 1024 + cx], 2, 16, f); for (int r = 0; r < 63; r++) fwrite(&vram[(py + r) * 1024 + px], 2, 63, f); fclose(f); }
        }
    }
    rr_sky_semi = (int)(b[0] >> 25) & 1;
    rr_sky_tp = tp; rr_sky_clut = clut; rr_sky_key = h;
}
static int rr_sky_is_strip(const uint32_t *b) {
    /* Colour 0 raw texture: world quads that happen to use the same texel
     * window carry a colour. */
    if ((b[0] & 0xFCFFFFFFu) != 0x2C000000u) return 0;
    const int u0 = b[2] & 0xFF, u1 = b[4] & 0xFF, u2 = b[6] & 0xFF, u3 = b[8] & 0xFF;
    return (u0 & 63) == 0 && u1 == (u0 == 192 ? 251 : u0 + 63) && u2 == u0 && u3 == u1 &&
           ((b[2] >> 8) & 0xFF) == 192 && ((b[4] >> 8) & 0xFF) == 192 &&
           ((b[6] >> 8) & 0xFF) == 254 && ((b[8] >> 8) & 0xFF) == 254;
}
static double rr_sky_x(uint32_t w) { int32_t x, y; parse_vertex(w, &x, &y); return x; }
static double rr_sky_y(uint32_t w) { int32_t x, y; parse_vertex(w, &x, &y); return y; }
static uint32_t rr_sky_xy(double x, double y) {
    int32_t ix = (int32_t)lround(x), iy = (int32_t)lround(y);
    if (ix < -1024) ix = -1024; if (ix > 1023) ix = 1023;
    if (iy < -1024) iy = -1024; if (iy > 1023) iy = 1023;
    return ((uint32_t)(iy & 0x7FF) << 16) | (uint32_t)(ix & 0x7FF);
}
static void rr_sky_uv(RrSkyStrip *s, int u0) {
    const int u1 = u0 == 192 ? 251 : u0 + 63;
    s->w[2] = (s->w[2] & 0xFFFF0000u) | (192u << 8) | (uint32_t)u0;
    s->w[4] = (s->w[4] & 0xFFFF0000u) | (192u << 8) | (uint32_t)u1;
    s->w[6] = (254u << 8) | (uint32_t)u0;
    s->w[8] = (254u << 8) | (uint32_t)u1;
}
/* Width growth from the strip next to the end towards the end, kept sane. */
static double rr_sky_growth(const RrSkyStrip *end, const RrSkyStrip *next, int have_next) {
    if (!have_next) return 1.0;
    const double we = fabs(rr_sky_x(end->w[3]) - rr_sky_x(end->w[1]));
    const double wn = fabs(rr_sky_x(next->w[3]) - rr_sky_x(next->w[1]));
    double g = wn > 0.5 ? we / wn : 1.0;
    return g < 1.0 ? 1.0 : g > 1.6 ? 1.6 : g;
}
static void rr_sky_draw(const RrSkyStrip *s) {
    uint32_t save[9];
    const uint32_t src = gp0_cmd_source_addr;
    const int hx = rr_hx.n;
    memcpy(save, gp0_cmd_buf, sizeof save);
    memcpy(gp0_cmd_buf, s->w, sizeof s->w);
    gp0_cmd_source_addr = 0xFFFFFFFFu;   /* no packet identity: no tags, no exact HUD */
    rr_hx.n = 0;
    gp0_exec_textured_quad();
    rr_hx.n = hx;
    gp0_cmd_source_addr = src;
    memcpy(gp0_cmd_buf, save, sizeof save);
}
static void rr_sky_flush(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("RR_SKY_EXTEND"); on = !(e && e[0] == '0'); }
    const int n = rr_sky_n, have2 = n >= 2;
    rr_sky_n = 0;
    /* A skyline is 6-7 strips; never extend a stray pair. */
    if (n < 3 || !on) return;
    if (!rr_ui_race_active() || !ws_active() || ws_xnum <= 0 || ws_xnum >= ws_xden) {
        psx_mod_counter_add("rr.sky.chain_not_wide", 1); return;
    }
    psx_mod_counter_add("rr.sky.chains", 1);
    /* Guest x the widescreen view shows: the 4:3 view widened about its centre. */
    const double w = (double)ws_disp_w(), c = (double)ws_disp_x() + w / 2.0;
    const double half = w / 2.0 * (double)ws_xden / (double)ws_xnum + 8.0;
    const double lo = c - half - draw_offset_x, hi = c + half - draw_offset_x;
    int added = 0;
    RrSkyStrip e = rr_sky_l;   /* left end: TL w1, TR w3, BL w5, BR w7 */
    double g = rr_sky_growth(&rr_sky_l, &rr_sky_l2, have2);
    for (int k = 0; k < 6; k++) {
        const double tlx = rr_sky_x(e.w[1]), tly = rr_sky_y(e.w[1]), trx = rr_sky_x(e.w[3]), try_ = rr_sky_y(e.w[3]);
        const double blx = rr_sky_x(e.w[5]), bly = rr_sky_y(e.w[5]), brx = rr_sky_x(e.w[7]), bry = rr_sky_y(e.w[7]);
        if ((tlx < blx ? tlx : blx) <= lo || trx - tlx <= 0.5) break;
        RrSkyStrip s = e;
        s.w[3] = e.w[1]; s.w[7] = e.w[5];
        s.w[1] = rr_sky_xy(tlx + (tlx - trx) * g, tly + (tly - try_) * g);
        s.w[5] = rr_sky_xy(blx + (blx - brx) * g, bly + (bly - bry) * g);
        rr_sky_uv(&s, ((int)(e.w[2] & 0xFF) + 192) & 0xFF);
        rr_sky_draw(&s); added++;
        e = s;
    }
    e = rr_sky_r;
    g = rr_sky_growth(&rr_sky_r, &rr_sky_r2, have2);
    for (int k = 0; k < 6; k++) {
        const double tlx = rr_sky_x(e.w[1]), tly = rr_sky_y(e.w[1]), trx = rr_sky_x(e.w[3]), try_ = rr_sky_y(e.w[3]);
        const double blx = rr_sky_x(e.w[5]), bly = rr_sky_y(e.w[5]), brx = rr_sky_x(e.w[7]), bry = rr_sky_y(e.w[7]);
        if ((trx > brx ? trx : brx) >= hi || trx - tlx <= 0.5) break;
        RrSkyStrip s = e;
        s.w[1] = e.w[3]; s.w[5] = e.w[7];
        s.w[3] = rr_sky_xy(trx + (trx - tlx) * g, try_ + (try_ - tly) * g);
        s.w[7] = rr_sky_xy(brx + (brx - blx) * g, bry + (bry - bly) * g);
        rr_sky_uv(&s, ((int)(e.w[2] & 0xFF) + 64) & 0xFF);
        rr_sky_draw(&s); added++;
        e = s;
    }
    if (added) psx_mod_counter_add("rr.sky.extended_strips", (uint32_t)added);
}
/* Before each GP0 command: collect a strip chain, extend it when it ends. Any
 * command other than a NOP closes the chain first, so the added strips are
 * drawn with the texture window, texpage and mask state the game's own strips
 * used (keeping the chain open across E1-E6 drew wrong-state strips). */
static void rr_sky_note(uint8_t opcode) {
    if ((opcode & 0xFCu) == 0x2Cu && rr_sky_is_strip(gp0_cmd_buf)) {
        if (rr_sky_n && gp0_cmd_buf[3] == rr_sky_l.w[1] && gp0_cmd_buf[7] == rr_sky_l.w[5]) {
            if (rr_sky_n == 1) memcpy(rr_sky_r2.w, gp0_cmd_buf, sizeof rr_sky_r2.w);
            rr_sky_l2 = rr_sky_l;
            memcpy(rr_sky_l.w, gp0_cmd_buf, sizeof rr_sky_l.w);
            rr_sky_n++;
            return;
        }
        rr_sky_flush();
        memcpy(rr_sky_l.w, gp0_cmd_buf, sizeof rr_sky_l.w);
        rr_sky_name(gp0_cmd_buf);
        rr_sky_r = rr_sky_l;
        rr_sky_n = 1;
        return;
    }
    if (opcode == 0x00u) return;
    if (rr_sky_n) rr_sky_flush();
}
'''

def skyline(source):
    anchor = 'static void gp0_dispatch_command(uint8_t opcode) {\n'
    source = _sub(source, anchor, SKYLINE + '\n' + anchor, what='GP0 dispatch (sky)')
    return _sub(source, anchor + '    rr_hx.n = 0;\n', anchor + '    rr_sky_note(opcode);\n    rr_hx.n = 0;\n',
                what='GP0 dispatch (sky note)')


def _sub(source, old, new, count=1, what='interface'):
    if source.count(old) != count:
        raise ValueError(f'{what} changed')
    return source.replace(old, new)


# Graphics worker. In a race the emulated CPU is held for a whole linked-list GPU
# DMA (dma_fast.py rr_hold_fast_walk), so no guest instruction can see when the
# list is executed; executing it was about half of the emulation thread (capacity
# 101 VBlanks/s with it, 227 without; 120 FPS needs 120). The walk itself stays on
# the emulation thread, which charges its guest time as before, and hands each
# word (a copy, so guest RAM can change freely) to this one worker in order.
# The rule that keeps gpu.c single-threaded in effect: every public entry point
# first waits for the queue to empty (RR_GW_ENTER), so nothing else ever touches
# GPU state while the worker runs, and the render-thread ring only changes
# producer across such a wait. The first entry after a walk is normally the next
# frame's labels or the VBlank, long after the list is done. Each word goes with its
# exact position (Precise vertices) and rider-depth mark as they are at that moment, so
# the worker reads none of the game thread's tables. Off online, on phones, on PCs with
# fewer than six processor threads (four until 26 Dec) and with RR_GW=0.
GW_HEAD = r'''#include <stdatomic.h>
#include <process.h>
static _Atomic uint32_t rr_gw_head, rr_gw_tail;
static _Thread_local int rr_gw_self;
/* The words the worker is drawing, by address: exact position and depth mark (rr_gw_push). */
typedef struct { uint32_t key; int32_t x, y; uint16_t z, flags; uint32_t depth; } RrGwVert;
static RrGwVert rr_gw_vert[4096];
static const RrGwVert rr_gw_none;
#define RR_GW_KEY(a) ((a) & 0x7FFFFCu)
/* pgxp_fast.py: 0 = not the worker; else the word's shadow flags are in *flags (0: nothing tracked). */
int rr_gw_vertex(uint32_t addr, int32_t *x, int32_t *y, uint16_t *z, uint16_t *flags) {
    if (!rr_gw_self) return 0;
    const RrGwVert *v = &rr_gw_vert[addr >> 2 & 4095u];
    if (v->key != (RR_GW_KEY(addr) | 1u)) v = &rr_gw_none;
    *x = v->x; *y = v->y; *z = v->z; *flags = v->flags;
    return 1;
}
static uint32_t rr_vr_gpuread, rr_vr_mask, rr_vr_fast;   /* RR_GW_TRACE: VRAM reads (fast: from gpu.c's array) */
void rr_gw_drain(void); int rr_gw_busy(void); uint32_t rr_gw_side_left(void); void rr_gw_tag(uint32_t prim, uint32_t what); static const char *rr_gw_who;
#define RR_GW_ENTER() do { if (atomic_load_explicit(&rr_gw_head, memory_order_relaxed) != \
    atomic_load_explicit(&rr_gw_tail, memory_order_acquire) && !rr_gw_self) { rr_gw_who = __func__; rr_gw_drain(); } } while (0)
'''
GW_TAIL = r'''
/* ---- RR graphics worker (RoadRashJailbreak/tools/gpu_geometry.py) ---- */
#ifdef _WIN32
extern __declspec(dllimport) void __stdcall Sleep(unsigned long);
#define RR_GW_SLEEP() Sleep(1)
#define RR_GW_CALL __stdcall
#else   /* Linux: POSIX sleep and threads */
#include <pthread.h>
#include <time.h>
static void rr_gw_sleep1(void) { struct timespec ts = {0, 1000000}; nanosleep(&ts, NULL); }
#define RR_GW_SLEEP() rr_gw_sleep1()
#define RR_GW_CALL
#endif
/* Spin-wait hint: x86 PAUSE (PC builds, unchanged), ARM YIELD (Android phones). */
#if defined(__aarch64__) || defined(__arm__)
#define RR_GW_PAUSE() __asm__ __volatile__("yield")
#else
#define RR_GW_PAUSE() __builtin_ia32_pause()
#endif
extern int g_rr_pgxp_full;
extern int rr_pgxp_snap(uint32_t addr, uint32_t word, int32_t *x, int32_t *y, uint16_t *z);
extern void gl_renderer_worker_release(void);   /* gpu_presentation.py */
extern int rt_held(void);                         /* render_thread.c */
static uint32_t rr_gw_lists, rr_gw_lists_held;   /* walks given to the worker / kept here (held) */
enum { RR_GW_WORD, RR_GW_NODE, RR_GW_HEADER, RR_GW_END, RR_GW_SPAN, RR_GW_BEGIN, RR_GW_PEEK, RR_GW_TAG };
#define RR_GW_CAP (1u << 18)
typedef struct { uint32_t kind, a, b; RrGwVert v; } RrGwOp;
static RrGwOp *rr_gw_q;
extern void *SDL_CreateSemaphore(uint32_t); extern void SDL_SignalSemaphore(void *); extern void SDL_WaitSemaphore(void *);
extern int SDL_GetNumLogicalCPUCores(void); extern void SDL_Delay(uint32_t);
static void *rr_gw_sem; static _Atomic int rr_gw_asleep;
static uint32_t rr_gw_h;            /* the queue's end as the game thread has it; published in batches */
/* Asked on the game thread: is the worker still drawing? Then the few things below are answered without waiting for it.
 * Online never: how far the worker is depends on the PC, and every PC must read the same (it waits here, as 1.3.1 did). */
int rr_gw_busy(void) {
    extern int psx_netplay_active(void);
    if (atomic_load_explicit(&rr_gw_tail, memory_order_acquire) == rr_gw_h) return 0;
    if (psx_netplay_active() && !rr_gw_self) { rr_gw_drain(); return 0; }
    return 1;
}
void rr_gw_flush(void) {
    if (atomic_load_explicit(&rr_gw_head, memory_order_relaxed) == rr_gw_h) return;
    atomic_store_explicit(&rr_gw_head, rr_gw_h, memory_order_seq_cst);
    if (atomic_load_explicit(&rr_gw_asleep, memory_order_seq_cst) && atomic_exchange(&rr_gw_asleep, 0)) SDL_SignalSemaphore(rr_gw_sem);
}
/* The wait for the worker: spins, then gives its time slice away, then sleeps 1 ms. Sleep(0) alone hands over only to a
 * thread of the same priority: with every core taken by such waits the worker never ran and the game froze (28 Dec 2026,
 * two test copies on two cores). */
static void rr_gw_wait(uint32_t *spins) { RR_GW_PAUSE(); if (++*spins % 60000u == 0u) SDL_Delay(*spins > 180000u ? 1 : 0); }
/* RR_GW_TRACE=1 (tests): host time a list costs: the game thread's waits for the worker (and who waited longest), the worker's work. */
extern uint64_t SDL_GetPerformanceCounter(void), SDL_GetPerformanceFrequency(void);
static int rr_gw_trace(void) { static int on = -1; if (on < 0) { const char *e = getenv("RR_GW_TRACE"); on = e && *e == '1'; } return on; }
static struct { const char *who; uint64_t t, n; } rr_gw_by[16];
static uint64_t rr_gw_t_wait, rr_gw_t_full, rr_gw_waits; static _Atomic uint64_t rr_gw_t_work; static _Atomic uint32_t rr_gw_wakes;
/* A wait of two seconds is a hang: one log line with where the worker and the render thread's queue are. */
static _Atomic uint32_t rr_gw_step;
static void rr_gw_stuck(uint64_t since) {
    static int said;
    if (said || SDL_GetPerformanceCounter() - since < 2u * SDL_GetPerformanceFrequency()) return;
    said = 1;
    extern void rt_say(char *, int); char q[400]; rt_say(q, (int)sizeof q);
    const uint32_t t = atomic_load(&rr_gw_tail), h = atomic_load(&rr_gw_head), at = atomic_load(&rr_gw_step); const RrGwOp *op = &rr_gw_q[at & (RR_GW_CAP - 1u)];
    fprintf(stderr, "rr-gw: STUCK (%s): done %u, on %u of %u (kind %u, %08X, %08X), asleep %d; %s\n", rr_gw_who ? rr_gw_who : "?", t, at, h, op->kind, op->a, op->b, atomic_load(&rr_gw_asleep), q); fflush(stderr);
}
/* The render thread never waits here: the worker may be waiting for it to make room in the queue, and then both stood still for good
 * (29 Dec 2026: rr_banner_text reads the banner's picture with gpu_get_vram while it draws; a race of 100 riders froze at its start).
 * What it reads can change under it, as it always could: rr_menu_title_match checks its copy's fingerprint. */
extern int rt_on_render_thread(void);
void rr_gw_drain(void) {
    if (rt_on_render_thread()) return;
    uint32_t spins = 0; uint64_t since = 0;
    const uint64_t t0 = rr_gw_trace() ? SDL_GetPerformanceCounter() : 0u;
    while (atomic_load_explicit(&rr_gw_tail, memory_order_acquire) !=
           atomic_load_explicit(&rr_gw_head, memory_order_relaxed)) {
        rr_gw_wait(&spins);
        if (spins % 240000u == 0u) { if (!since) since = SDL_GetPerformanceCounter(); else rr_gw_stuck(since); }
    }
    if (t0 && spins) {
        const uint64_t d = SDL_GetPerformanceCounter() - t0; rr_gw_t_wait += d; rr_gw_waits++;
        for (int i = 0; i < 16; i++) if (!rr_gw_by[i].who || rr_gw_by[i].who == rr_gw_who) { rr_gw_by[i].who = rr_gw_who ? rr_gw_who : "list"; rr_gw_by[i].t += d; rr_gw_by[i].n++; break; }
    }
    rr_gw_who = "list";
}
/* Called when a thread is about to take the graphics context (gpu_presentation.py worker_first): the game thread lets the
 * worker finish first. A setting changed in the middle of a frame took it from under the worker's drawing. */
void rr_gw_sync(const char *why) {
    if (rr_gw_self || !rr_gw_q || atomic_load_explicit(&rr_gw_tail, memory_order_acquire) == atomic_load_explicit(&rr_gw_head, memory_order_relaxed)) return;
    if (rr_gw_trace()) { static uint32_t n; if (n++ < 40u) { fprintf(stderr, "rr-gw: %s while the worker draws\n", why); fflush(stderr); } }
    rr_gw_drain();
}
/* A whole node of the draw list (28 Dec 2026; dma_fast.py rr_ref_nodes): its header came with it, its words are read here,
 * from the polygon ring, as the PS1's graphics chip read them. One textured polygon, which is nearly all of a race: the
 * command is filled in one go. */
extern uint8_t *g_psx_ram;
/* RR_LIST_REF=2 (tests): the node's words and exact positions, fingerprinted when it is handed over and when it is drawn. */
static int rr_gw_checks(void) { static int on = -1; if (on < 0) { const char *e = getenv("RR_LIST_REF"); on = e && *e == '2'; } return on; }
static uint32_t rr_gw_print(uint32_t at, uint32_t n) {
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t w; int32_t x = 0, y = 0; uint16_t z = 0; memcpy(&w, g_psx_ram + at + 4u + 4u * i, 4);
        const uint32_t f = (uint32_t)rr_pgxp_snap(at + 4u + 4u * i, w, &x, &y, &z);
        h = (h ^ w) * 16777619u; if (f) { h = (h ^ (uint32_t)x) * 16777619u; h = (h ^ (uint32_t)y) * 16777619u; h = (h ^ z ^ f << 16) * 16777619u; }
    }
    return h;
}
#define RR_POLY_WORKER
#include "poly_fast.h"
static void rr_gw_span(const RrGwOp *op) {
    const uint32_t at = op->a, n = op->b >> 24, first = at + 4u;
    if (rr_gw_checks() && n) {
        static uint64_t same, other; static uint32_t said;
        if (rr_gw_print(at, n) == op->v.key) same++; else if (other++ < 20u) { fprintf(stderr, "rr-ref: node %06X (%u words) changed before it was drawn\n", at, n); fflush(stderr); }
        if ((same + other) / 2000000u != said) { said = (uint32_t)((same + other) / 2000000u); fprintf(stderr, "rr-ref: %llu nodes unchanged, %llu changed\n", (unsigned long long)same, (unsigned long long)other); fflush(stderr); }
    }
    if (ws_ui_prepass_count) { gpu_ws_validate_linked_list_header(at, op->b); gpu_ws_validate_linked_list_node(at, n); }
    gpu_set_gp0_linked_list_node(at, n);
    if (!n) return;
    uint32_t w[255];
    memcpy(w, g_psx_ram + first, 4u * n);
    if (w[0] >> 29 == 5u) rr_gw_uploads = 1;
    const uint32_t code = w[0] >> 24, step = code & 0x10u ? 3u : 2u, corners = code & 8u ? 4u : 3u;
    const int poly = gp0_state == GP0_IDLE && (code & 0xE4u) == 0x24u && n == step * corners + (code & 0x10u ? 0u : 1u);
    if (poly && rr_poly_on && op->v.depth && rr_poly_take(first, w, op->v.depth)) {   /* the short way */
        gp0_write_count += n; gp0_cmd_source_addr = first; gp0_next_source_addr = first + 4u * (n - 1u);
        gp0_words_collected = gp0_words_needed = (int)n;
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t a = first + 4u * i;
        RrGwVert *v = &rr_gw_vert[a >> 2 & 4095u];
        v->key = RR_GW_KEY(a) | 1u; v->depth = op->v.depth;
        v->flags = poly && (i == 0u || (i - 1u) % step) ? 0u : (uint16_t)rr_pgxp_snap(a, w[i], &v->x, &v->y, &v->z);
        if (!poly) { gpu_set_gp0_source(a); gpu_write_gp0_body(w[i]); }
    }
    if (!poly) return;
    memcpy(gp0_cmd_buf, w, 4u * n);
    gp0_write_count += n; gp0_cmd_source_addr = first; gp0_next_source_addr = first + 4u * (n - 1u);
    gp0_words_collected = gp0_words_needed = (int)n;
    gp0_execute_command();
}
static void rr_gw_exec(const RrGwOp *op) {
    switch (op->kind) {
    case RR_GW_SPAN: rr_gw_span(op); break;
    case RR_GW_TAG: if (op->b & 4u) rr_ws_tag_text(op->a, 0, (double)(op->b & 3u) - 1.0); else gpu_ws_tag_hud_prim(op->a, (int)(op->b & 3u) - 1); break;
    case RR_GW_PEEK: { extern void rr_frame_peek(uint32_t, uint32_t); rr_frame_peek(op->a, op->b); break; }
    case RR_GW_BEGIN: rr_poly_list(); gpu_ws_begin_linked_list(); gpu_ws_prepass_linked_list(op->a); break;   /* a list's set-up, in its turn */
    case RR_GW_WORD: rr_gw_vert[op->a >> 2 & 4095u] = op->v; gpu_set_gp0_source(op->a); gpu_write_gp0_body(op->b); break;
    case RR_GW_NODE: gpu_ws_validate_linked_list_node(op->a, op->b); gpu_set_gp0_linked_list_node(op->a, op->b); break;
    case RR_GW_HEADER: gpu_ws_validate_linked_list_header(op->a, op->b); break;
    default: gpu_ws_end_linked_list(); break;
    }
}
static unsigned RR_GW_CALL rr_gw_main(void *unused) {
    (void)unused;
    rr_gw_self = 1;
    uint32_t idle = 0;
    for (;;) {
        const uint32_t h = atomic_load_explicit(&rr_gw_head, memory_order_acquire);
        uint32_t t = atomic_load_explicit(&rr_gw_tail, memory_order_relaxed);
        if (h == t) {   /* spin between race frames; sleep once races stop */
            if (++idle < 3000u) { RR_GW_PAUSE(); continue; }
            atomic_store_explicit(&rr_gw_asleep, 1, memory_order_seq_cst);
            if (atomic_load_explicit(&rr_gw_head, memory_order_seq_cst) == t || !atomic_exchange(&rr_gw_asleep, 0)) SDL_WaitSemaphore(rr_gw_sem);
            idle = 0;
            continue;
        }
        idle = 0;
        const uint64_t t0 = rr_gw_trace() ? SDL_GetPerformanceCounter() : 0u;
        while (t != h) {
            atomic_store_explicit(&rr_gw_step, t, memory_order_relaxed);
            rr_gw_exec(&rr_gw_q[t & (RR_GW_CAP - 1u)]);
            t++;
            if (!(t & 255u) && t != h) atomic_store_explicit(&rr_gw_tail, t, memory_order_release);
        }
        /* A sync point here took the GL context onto this thread: give it back
         * before the queue reads empty, while no other thread can enter gpu.c. */
        gl_renderer_worker_release();
        if (t0) atomic_fetch_add(&rr_gw_t_work, SDL_GetPerformanceCounter() - t0);
        atomic_store_explicit(&rr_gw_tail, t, memory_order_release);
    }
    return 0;
}
#ifndef _WIN32
static void *rr_gw_thread(void *unused) { rr_gw_main(unused); return NULL; }
static int rr_gw_start(void) { pthread_t th; if (pthread_create(&th, NULL, rr_gw_thread, NULL)) return 0; pthread_detach(th); return 1; }
#endif
/* Whether this walk goes to the worker. */
int rr_gw_begin(void) {
#ifdef PSX_HAS_RECOMP_NET
    return 0;
#else
    static int off = -1;
    if (off < 0) {
        /* On since 21 Dec 2026: with every rider's full model the lists are three times as long. */
        const char *e = getenv("RR_GW");
#ifdef __ANDROID__
        off = !(e && e[0] == '1');
#else
        /* 26 Dec: six processor threads, not four. The game thread waits for the worker at its next GPU call (a busy
         * wait), the worker spins between frames, and the render and sound threads need a core too: pinned to four
         * slow cores a race frame took 11.1 ms with the worker and 9.9 without (hidden Windows rides). */
        off = e ? e[0] != '1' : SDL_GetNumLogicalCPUCores() < 6;
#endif
        if (!off) {
            rr_gw_q = (RrGwOp *)malloc(sizeof(RrGwOp) * RR_GW_CAP); rr_gw_sem = SDL_CreateSemaphore(0);
            #ifdef _WIN32
            off = !rr_gw_q || !rr_gw_sem || !_beginthreadex(NULL, 0, rr_gw_main, NULL, 0, NULL);
#else
            off = !rr_gw_q || !rr_gw_sem || !rr_gw_start();
#endif
        }
    }
    /* The emulation thread holds the GL context (an upload, an ineligible frame: rt_acquire
     * made it current there until the frame boundary): held draws go straight to GL, which
     * on the worker had no context (black frames). Such a list runs here as before. */
    if (rt_held()) { rr_gw_lists_held++; return 0; }
    /* Races only (the state block's first byte is 1): menus also run lean timing. */
    const uint32_t ctx = psx_read_word(0x8005B2F8u);
    if (ctx < 0x80010000u || ctx >= 0x80200000u || (psx_read_word(ctx & ~3u) >> ((ctx & 3u) * 8u) & 0xFFu) != 1u) return 0;
    if (off || (!g_rr_pgxp_full && pgxp_active())) return 0;   /* the simpler correction searches the game thread's tables */
    rr_gw_lists++;
    if (rr_gw_trace() && !(rr_gw_lists & 127u)) {
        extern uint64_t g_rr_walk_ticks; static uint64_t was[5]; const double k = 1000.0 / 128.0 / (double)SDL_GetPerformanceFrequency();
        const uint64_t now[5] = { rr_gw_t_wait, rr_gw_t_full, atomic_load(&rr_gw_t_work), g_rr_walk_ticks, rr_gw_waits };
        fprintf(stderr, "rr-gw: a list: game waits %.2f ms (%.1f times), queue full %.2f ms, worker works %.2f ms, hand-over %.2f ms\n", (double)(now[0] - was[0]) * k,
                (double)(now[4] - was[4]) / 128.0, (double)(now[1] - was[1]) * k, (double)(now[2] - was[2]) * k, (double)(now[3] - was[3]) * k); fflush(stderr);
        memcpy(was, now, sizeof was);
        extern uint64_t s_frame_count; static uint64_t f0; fprintf(stderr, "rr-gw:   %u lists, frame %llu (+%llu);", rr_gw_lists, (unsigned long long)s_frame_count, (unsigned long long)(s_frame_count - f0)); f0 = s_frame_count;
        for (int i = 0; i < 16 && rr_gw_by[i].who; i++) fprintf(stderr, " %s %.2f ms %.2fx,", rr_gw_by[i].who, (double)rr_gw_by[i].t * k, (double)rr_gw_by[i].n / 128.0), rr_gw_by[i].t = rr_gw_by[i].n = 0;
        fprintf(stderr, "\n"); fflush(stderr);
    }
    if (getenv("RR_GW_TRACE") && !(rr_gw_lists & 1023u))
        fprintf(stderr, "rr: graphics worker %u lists, %u kept (context held), VRAM reads: GPUREAD %u (%u from the array), mask check %u\n",
                rr_gw_lists, rr_gw_lists_held, rr_vr_gpuread, rr_vr_fast, rr_vr_mask);
    return 1;
#endif
}
void rr_gw_push(uint32_t kind, uint32_t a, uint32_t b) {
    const uint32_t h = rr_gw_h;
    if (!(h & 63u)) {
        rr_gw_flush();
        uint32_t spins = 0; const uint64_t t0 = rr_gw_trace() ? SDL_GetPerformanceCounter() : 0u;
        while (h - atomic_load_explicit(&rr_gw_tail, memory_order_acquire) >= RR_GW_CAP - 64u) rr_gw_wait(&spins);
        if (t0 && spins) rr_gw_t_full += SDL_GetPerformanceCounter() - t0;
    }
    RrGwOp *op = &rr_gw_q[h & (RR_GW_CAP - 1u)];
    op->kind = kind; op->a = a; op->b = b;
    if (kind == RR_GW_WORD) {
        op->v.key = RR_GW_KEY(a) | 1u;
        op->v.flags = (uint16_t)rr_pgxp_snap(a, b, &op->v.x, &op->v.y, &op->v.z);
        op->v.depth = rr_depth_map[(a & 0x7FFFFFu) >> 2];
    } else if (kind == RR_GW_SPAN) {
        op->v.depth = rr_depth_map[((a + 4u) & 0x7FFFFFu) >> 2];   /* a node is one object's */
        if (rr_gw_checks()) op->v.key = rr_gw_print(a, b >> 24);
    }
    rr_gw_h = h + 1u;
}
void rr_gw_tag(uint32_t prim, uint32_t what) { rr_gw_push(RR_GW_TAG, prim, what); rr_gw_flush(); }
void rr_gw_peek(uint32_t slot, uint32_t yx) { rr_gw_push(RR_GW_PEEK, slot, yx); rr_gw_flush(); }
'''
# Which VRAM pixels the GPU may have changed since their last upload (see gpu_worker:
# GPUREAD). One byte per pixel: set for every drawing area, fill and VRAM copy, cleared
# by an upload (without mask-bit checking) that rewrites them. A bounding box was not
# enough: the boot clear fills all of VRAM, then the palettes are uploaded over it.
GD_TRACK = r'''
#include <string.h>
static uint8_t rr_gd_map[512u * 1024u];
static void rr_gd_set(int x, int y, int w, int h, uint8_t v) {
    if (w <= 0 || h <= 0) return;
    for (int r = 0; r < h; r++) {
        const int yy = (y + r) & 511, x0 = x & 1023, n1 = w > 1024 - x0 ? 1024 - x0 : w;
        memset(&rr_gd_map[(uint32_t)yy * 1024u + (uint32_t)x0], v, (size_t)n1);
        if (w > n1) memset(&rr_gd_map[(uint32_t)yy * 1024u], v, (size_t)(w - n1 > 1024 ? 1024 : w - n1));   /* wraps */
    }
}
static void rr_gd_add(int x, int y, int w, int h) { rr_gd_set(x, y, w, h, 1); }
static int rr_gd_drawn(uint32_t x, uint32_t y) { return rr_gd_map[(y & 511u) * 1024u + (x & 1023u)]; }
extern void rr_probe_frame(void);   /* gpu_presentation.py: the race-frame count of the sun-flare pixel reads */
'''
# The adapters' own texture uploads (looks, paints, Road Rash 3D sheets) go through GP0 like the game's. One sent
# while the game is part way through its own upload was taken as that upload's pixels, and the rest of the game's
# pixels as drawing commands: "GP0 unimplemented command" and a frozen race start (19 Dec, 1 Big Game start in 14).
# They ask here first and try again next frame.
RR_SIDE = r'''
static uint32_t rr_gw_src; static int rr_gw_src_set;          /* the next word's address, kept until the worker is done */
static uint32_t rr_side_cmd[3]; static int rr_side_n;
static volatile int rr_gw_uploads;                            /* a list has carried an upload: gpu.c's array may be behind */
static void gpu_write_gp0_body(uint32_t val);
extern int rr_frame_pixel_side(int x, int y, uint16_t *v);
static int rr_side_read(uint32_t yx, uint32_t hw) {
    const uint32_t x = yx & 0x3FFu, y = yx >> 16 & 0x1FFu, w = hw & 0x3FFu, h = hw >> 16 & 0x1FFu;
    if (!w || !h || w * h > 1024u || x + w > 1024u || y + h > 512u || rr_gw_uploads) return 0;
    const int strip = (x == 588u && y == 504u) || (x == 652u && y == 376u);
    if (strip && !rr_gd_drawn(x, y)) rr_probe_frame();        /* counts the race's frames, as GPUREAD does */
    for (uint32_t r = 0, k = 0; r < h; r++)
        for (uint32_t c = 0; c < w; c++, k++) {
            if (!rr_gd_drawn(x + c, y + r)) rr_side_px[k] = vram[(y + r) * 1024u + x + c];
            else if (strip || !rr_frame_pixel_side((int)(x + c), (int)(y + r), &rr_side_px[k])) return 0;
        }
    rr_side_at = 0; rr_side_left = w * h;
    return 1;
}
uint32_t rr_gw_side_left(void) { return rr_side_left; }
/* One word the game thread writes to GP0 itself: 1 when it was dealt with here, without the worker. */
static int rr_gw_side(uint32_t val) {
    if (!rr_side_n) {
        if (!rr_gw_busy()) { rr_side_left = 0; return 0; }
        if (val >> 24 == 0x01u) return 1;                     /* clear the texture cache: nothing here */
        if (val >> 24 != 0xC0u) { rr_side_left = 0; return 0; }
    }
    rr_side_cmd[rr_side_n++] = val;
    if (rr_side_n < 3) return 1;
    rr_side_n = 0; rr_side_left = 0;
    if (rr_gw_busy() && rr_side_read(rr_side_cmd[1], rr_side_cmd[2])) return 1;
    RR_GW_ENTER();
    for (int i = 0; i < 3; i++) gpu_write_gp0_body(rr_side_cmd[i]);
    return 1;
}
'''
GP0_FREE = r'''
int rr_gp0_free(void) { RR_GW_ENTER(); return gp0_state == GP0_IDLE; }
'''
# Called constantly from the game thread and only read settings: no wait.
GW_NO_WAIT = {'gpu_ws_display_width', 'gpu_vram_peek_cpu', 'gpu_read_gpustat', 'gpu_ws_precise_nclip_enabled',
              'gpu_ws_present_native_43', 'gpu_get_display_info'}
# A frame sends about six lists, and between them the game reads the status word (its VSync(-1) before every GPU command) and
# sets the DMA direction. Each of those waited for the worker to finish: the game and the worker took turns (28 Dec 2026:
# the game waited as long as the worker worked). The status bits that GP0 commands change are given as they last were at rest
# (the game never looks at them); the rest is the game thread's own. gpu_get_display_info reads only what GP1 writes set (the
# game thread's own too). gpu_ws_present_native_43 is asked for every projected corner: in a race it answers before it looks
# at anything of the worker's, and waits only past that point.

def gpu_worker(source):
    import re
    count = 0
    def enter(m):
        nonlocal count
        if m[2] in GW_NO_WAIT: return m[0]
        count += 1
        return m[0] + '    RR_GW_ENTER();\n'
    source = re.sub(r'^((?!static\b)[A-Za-z_][\w \t\*]*?\b(gpu_\w+|psx_ws_sprite_tag|rr_ws_tag_text)\([^;{}\n]*\)\s*\{)[ \t]*\n',
                    enter, source, flags=re.M)
    if count < 60: raise ValueError(f'gpu_worker: only {count} entry points found')
    # The race HUD's marks (native_ui.cpp finish(): which edge of the wide picture a letter belongs to) are the worker's tables:
    # while it is busy they join the queue, ahead of the list that holds the letters. Menus (own anchors) still wait.
    source = _sub(source, 'void gpu_ws_tag_hud_prim(uint32_t prim, int anchor) {\n    RR_GW_ENTER();\n', 'void gpu_ws_tag_hud_prim(uint32_t prim, int anchor) {\n'
                  '    if (!rr_gw_self && rr_gw_busy() && anchor >= -1 && anchor <= 1) { rr_gw_tag(prim, (uint32_t)(anchor + 1)); return; }\n    RR_GW_ENTER();\n', what='HUD marks')
    source = _sub(source, 'void rr_ws_tag_text(uint32_t prim, int own, double anchor) {\n    RR_GW_ENTER();\n', 'void rr_ws_tag_text(uint32_t prim, int own, double anchor) {\n'
                  '    if (!own && !rr_gw_self && rr_gw_busy()) { rr_gw_tag(prim, 4u | (anchor < 0 ? 0u : anchor > 0 ? 2u : 1u)); return; }\n    RR_GW_ENTER();\n', what='text marks')
    source = _sub(source, '    if (rr_ui_race_active()) return 0;\n    if (s_ws_native_scene_predicate && s_ws_native_scene_predicate())\n',
                  '    if (rr_ui_race_active()) return 0;\n    RR_GW_ENTER();\n    if (s_ws_native_scene_predicate && s_ws_native_scene_predicate())\n', what='4:3 question')
    # GPUREAD without a render-thread sync where the GPU never draws. Every race frame the
    # game reads back 32 palette pixels (588,504, one row) through VRAM-to-CPU; under the
    # GL backend each read synced the render thread first: 3-4 ms of every 8.3 ms frame at
    # 120 FPS, and the frame's list could not go to the graphics worker. Palette rows are
    # only ever written by uploads, which gpu.c's own array holds at once. So a pixel
    # outside everything the GPU has drawn into (every drawing area, fill and VRAM copy
    # since boot, rr_gd_*) is read from that array; anything else syncs as before.
    source = _sub(source, '    gr_fill_rect((int)dst_x, (int)dst_y, (int)width, (int)height, color16);\n',
                  '    rr_gd_add((int)dst_x, (int)dst_y, (int)width, (int)height);\n'
                  '    gr_fill_rect((int)dst_x, (int)dst_y, (int)width, (int)height, color16);\n', what='Fill area')
    source = _sub(source, '            gr_copy_rect(src_x, src_y, dst_x, dst_y, w, h);\n',
                  '            rr_gd_add((int)dst_x, (int)dst_y, (int)w, (int)h);\n'
                  '            gr_copy_rect(src_x, src_y, dst_x, dst_y, w, h);\n', what='Copy area')
    old = ('    draw_area_right  = param & 0x3FF;\n'
           '    draw_area_bottom = (param >> 10) & 0x3FF;\n')
    source = _sub(source, old, old + '    rr_gd_add((int)draw_area_left, (int)draw_area_top, (int)draw_area_right - (int)draw_area_left + 1,\n'
                  '              (int)draw_area_bottom - (int)draw_area_top + 1);\n', what='Draw area')
    old = '    gr_vram_upload_begin(vram_write_x, vram_write_y, vram_write_w, vram_write_h);\n'
    source = _sub(source, old, '    if (!check_mask_bit) rr_gd_set((int)vram_write_x, (int)vram_write_y, (int)vram_write_w, (int)vram_write_h, 0);\n' + old,
                  what='Upload area')
    # Which VRAM reads still force a render-thread sync (RR_GW_TRACE): GPUREAD, or the mask-bit check of an upload.
    source = _sub(source, '        value |= (uint32_t)gr_vram_read((int)rx, (int)ry) << (i * 16);\n',
                  '        rr_vr_gpuread++;\n'
                  '        if (((rx == 588u && ry == 504u) || (rx == 652u && ry == 376u)) && !rr_gd_drawn(rx, ry)) rr_probe_frame();   /* the per-frame strip, served below */\n'
                  '        value |= (uint32_t)(rr_gd_drawn(rx, ry) ? gr_vram_read((int)rx, (int)ry)\n'
                  '                                                : (rr_vr_fast++, vram[(uint32_t)ry * 1024u + rx])) << (i * 16);\n', what='GPUREAD read')
    source = _sub(source, '            if (check_mask_bit && (gr_vram_read((int)wx, (int)wy) & 0x8000)) {\n',
                  '            if (check_mask_bit && (rr_vr_mask++, gr_vram_read((int)wx, (int)wy) & 0x8000)) {\n', what='Mask-bit read')
    source = _sub(source, 'uint32_t gpu_read_gpustat(void) {\n', 'uint32_t gpu_read_gpustat(void) {\n    (void)rr_gw_busy();   /* online: waits */\n', what='GPUSTAT online')
    source = _sub(source, '    stat |= (lcf & 1) << 31;\n\n    return stat;\n', '    stat |= (lcf & 1) << 31;\n\n'
                  '    {   static uint32_t rest; const uint32_t own = 0x0100FFFFu & ~0x6000u;   /* GP0 state: page, blending, mask bits, IRQ1 */\n'
                  '        if (rr_gw_busy()) stat = (stat & ~own) | rest; else rest = stat & own; }\n'
                  '    return stat;\n', what='GPUSTAT')
    # The game thread's own small commands between lists (28 Dec 2026): twice a frame it reads back a row of palette pixels and,
    # with the sun in view, a few of the picture around it (the flare test). Each made it wait for all the drawing. While the
    # worker is busy such a read is answered on the side: pixels the GPU never drew from gpu.c's array, drawn ones from the
    # window copied two frames ago (gpu_presentation.py rr_frame_pixel). Anything else waits, as before.
    source = _sub(source, 'void gpu_set_gp0_source(uint32_t addr) {\n    RR_GW_ENTER();\n', RR_SIDE +
                  'void gpu_set_gp0_source(uint32_t addr) {\n'
                  '    if (!rr_gw_self && rr_gw_busy()) { rr_gw_src = addr; rr_gw_src_set = 1; return; }\n', what='GP0 source')
    source = _sub(source, 'uint32_t gpu_read_gpuread(void) {\n    RR_GW_ENTER();\n',
                  'static uint16_t rr_side_px[1024]; static uint32_t rr_side_at, rr_side_left;\n'
                  'uint32_t gpu_read_gpuread(void) {\n'
                  '    if (rr_side_left && !rr_gw_self) {\n'
                  '        const uint32_t v = rr_side_px[rr_side_at] | (rr_side_left > 1u ? (uint32_t)rr_side_px[rr_side_at + 1u] << 16 : 0u);\n'
                  '        rr_side_at += 2u; rr_side_left -= rr_side_left > 1u ? 2u : 1u; return v; }\n'
                  '    RR_GW_ENTER();\n', what='GPUREAD side')
    source = _sub(source, '    if (vram_read_active)\n        stat |= (1u << 27);\n', '    if (rr_gw_side_left() || (!rr_gw_busy() && vram_read_active))\n        stat |= (1u << 27);\n', what='GPUSTAT ready to send')
    source = _sub(source, 'void gpu_write_gp0(uint32_t val) {\n    RR_GW_ENTER();\n', 'void gpu_write_gp0(uint32_t val) {\n'
                  '    if (!rr_gw_self && rr_gw_side(val)) return;\n    RR_GW_ENTER();\n'
                  '    if (rr_gw_src_set && !rr_gw_self) { rr_gw_src_set = 0; gp0_next_source_addr = rr_gw_src; }\n', what='GP0 side')
    source = _sub(source, 'void gpu_write_gp1(uint32_t val) {\n    RR_GW_ENTER();\n',
                  'void gpu_write_gp1(uint32_t val) {\n'
                  '    if ((val >> 24 & 0x3Fu) == 4u && !rr_gw_self) { dma_direction = val & 3u; return; }   /* before every list: nothing the worker reads */\n'
                  '    RR_GW_ENTER();\n', what='GP1 direction')
    return GW_HEAD + GD_TRACK + source + GW_TAIL + GP0_FREE


# Line primitives in the race HUD. Five-O's top bar is a frame of lines holding
# badge sprites; the sprites are squashed with the HUD in widescreen but the
# framework's line handlers are not, so the frame stayed 4:3-wide and the badges
# sat outside their boxes. Lines are squashed about the screen centre, where the
# frame is centred. Only straight lines in the top strip of a full-width view:
# world lines are projected (already wide), and split-screen views have their own centre.
HUD_LINES = r'''
static void rr_hud_line(int32_t *x0, int32_t y0, int32_t *x1, int32_t y1) {
    const int32_t W = ws_disp_w();
    if (!ws_active() || !rr_ui_race_active() || ws_xden <= 0) return;
    if (*x0 != *x1 && y0 != y1) return;
    if ((int32_t)draw_area_right - (int32_t)draw_area_left < W * 3 / 4) return;
    if (y0 - draw_offset_y >= 48 || y1 - draw_offset_y >= 48) return;
    const int32_t c = draw_offset_x + W / 2;
    *x0 = c + (int32_t)lround((double)(*x0 - c) * ws_xnum / ws_xden);
    *x1 = c + (int32_t)lround((double)(*x1 - c) * ws_xnum / ws_xden);
}
'''

def hud_lines(source):
    anchor = 'static void gp0_exec_mono_line(void) {\n'
    source = _sub(source, anchor, HUD_LINES + anchor, what='Mono line interface')
    old = ('    x1 += draw_offset_x; y1 += draw_offset_y;\n'
           '    {\n'
           '        int32_t lx[2] = { x0, x1 }, ly[2] = { y0, y1 };\n')
    source = _sub(source, old, '    x1 += draw_offset_x; y1 += draw_offset_y;\n    rr_hud_line(&x0, y0, &x1, y1);\n' + old.split('\n', 1)[1],
                  count=2, what='Line handlers')
    old = '            gr_draw_line(polyline_prev_x, polyline_prev_y, x, y, polyline_color);\n'
    source = _sub(source, old,
                  '            { int32_t hx0 = polyline_prev_x, hx1 = x; rr_hud_line(&hx0, polyline_prev_y, &hx1, y);\n'
                  '              gr_draw_line(hx0, polyline_prev_y, hx1, y, polyline_color); }\n', what='Mono polyline')
    old = ('            if (!psx_gpu_line_oversize(polyline_prev_x, polyline_prev_y, x, y))\n'
           '                gr_draw_shaded_line(polyline_prev_x, polyline_prev_y,\n'
           '                                    polyline_prev_c, x, y, polyline_color);\n')
    source = _sub(source, old,
                  '            if (!psx_gpu_line_oversize(polyline_prev_x, polyline_prev_y, x, y)) {\n'
                  '                int32_t hx0 = polyline_prev_x, hx1 = x; rr_hud_line(&hx0, polyline_prev_y, &hx1, y);\n'
                  '                gr_draw_shaded_line(hx0, polyline_prev_y, polyline_prev_c, hx1, y, polyline_color);\n'
                  '            }\n', what='Shaded polyline')
    return source


# gpu_vram_peek without a renderer sync, for VRAM the GPU never draws into:
# CLUT rows and texture pages, which only uploads write (palettes, the bike's
# texture). gpu.c's array holds every upload at once (it is the renderer's
# emulation-side copy). rider_enhancements.cpp reads palette rows with it a
# few times a second in races: through gpu_vram_peek each read drained the
# render thread's queue, a hitch at 120 FPS (24 Oct).
VRAM_PEEK_CPU = r'''
uint16_t gpu_vram_peek_cpu(int x, int y) {
    if (x < 0 || x >= 1024 || y < 0 || y >= 512) return 0;
    return vram[(uint32_t)y * 1024u + (uint32_t)x];
}
'''


# HUD bar fades (owner, 17 Dec: "gradient options" for the HUD colours). The
# game draws each bar as one flat box (GP0 0x60, colour from its table at
# 0x800CC698). For a fade, rider_enhancements.cpp bar_colours puts a marker in
# the table (R 1, G 3, B 0x40 + slot) and the slot's two colours here; a box of
# a marker colour is drawn as two Gouraud triangles, left colour to right, at
# the exact HUD box the flat one would have had (EXACT_RECTS).
BAR_FADES = r'''
static volatile uint32_t rr_bar_fade_rgb[32][2];
void rr_bar_fade_set(int slot, uint32_t left, uint32_t right) {
    if (slot < 0 || slot >= 32) return;
    rr_bar_fade_rgb[slot][0] = left; rr_bar_fade_rgb[slot][1] = right;
}
static uint16_t rr_bar_fade_555(uint32_t rgb) {   /* 0xRRGGBB */
    return rgb888_to_rgb555(((rgb >> 16) & 0xFFu) | (rgb & 0xFF00u) | ((rgb & 0xFFu) << 16));
}
static int rr_bar_fade_draw(uint32_t cmd, int x, int y, int w, int h) {
    if ((cmd & 0xE0FFFFu) != 0x400301u) return 0;
    if (w <= 0 || h <= 0) return 1;
    const int slot = (int)((cmd >> 16) & 31u);
    const uint16_t a = rr_bar_fade_555(rr_bar_fade_rgb[slot][0]), b = rr_bar_fade_555(rr_bar_fade_rgb[slot][1]);
    double px[2] = { (double)x, (double)(x + w) }, py[2] = { (double)y, (double)(y + h) };
    int exact = 0;
    if (rr_hx_current()) {
        double x0 = rr_hx.ex[0], x1 = x0, y0 = rr_hx.ey[0], y1 = y0;
        for (int i = 1; i < rr_hx.n; i++) {
            if (rr_hx.ex[i] < x0) x0 = rr_hx.ex[i];
            if (rr_hx.ex[i] > x1) x1 = rr_hx.ex[i];
            if (rr_hx.ey[i] < y0) y0 = rr_hx.ey[i];
            if (rr_hx.ey[i] > y1) y1 = rr_hx.ey[i];
        }
        x0 += draw_offset_x; x1 += draw_offset_x;
        y0 += draw_offset_y; y1 += draw_offset_y;
        if (fabs(x - x0) <= 1.01 && fabs(x + w - x1) <= 1.01 &&
            fabs(y - y0) <= 1.01 && fabs(y + h - y1) <= 1.01) {
            px[0] = x0; px[1] = x1; py[0] = y0; py[1] = y1; exact = 1;
        }
    }
    const int edited = rr_he_points(px, py, 2);
    const int precise = exact || edited;
    const int32_t fx0 = rr_fix(px[0]), fx1 = rr_fix(px[1]);
    const int32_t fy0 = rr_fix(py[0]) + RR_HUD_MARK, fy1 = rr_fix(py[1]) + RR_HUD_MARK;
    const int32_t tx[2][3] = { { x, x + w, x }, { x + w, x + w, x } };
    const int32_t ty[2][3] = { { y, y, y + h }, { y, y + h, y + h } };
    const uint16_t tc[2][3] = { { a, b, a }, { b, b, a } };
    const int32_t qx[2][3] = { { fx0, fx1, fx0 }, { fx1, fx1, fx0 } };
    const int32_t qy[2][3] = { { fy0, fy0, fy1 }, { fy0, fy1, fy1 } };
    gr_set_perspective_triangle(0, 0.0f, 0.0f, 0.0f);
    if (gl_renderer_pgxp_render_wanted()) gr_set_depth_triangle(0, 0.0f, 0.0f, 0.0f);
    for (int t = 0; t < 2; t++) {
        if (gr_backend() == GR_BACKEND_OPENGL && gte_fg_source_enabled()) {
            uint32_t id[3] = { 0, 0, 0 };
            int32_t pc[9] = { 0 }, hd[3] = { 0, 0, 0 };
            gl_renderer_fg_source(id, pc, hd, tx[t], ty[t]);
        }
        if (precise) gr_set_precise_triangle(1, qx[t][0], qy[t][0], qx[t][1], qy[t][1], qx[t][2], qy[t][2]);
        else gr_set_precise_triangle(0, 0, 0, 0, 0, 0, 0);
        gr_draw_gouraud_triangle(tx[t][0], ty[t][0], tc[t][0], tx[t][1], ty[t][1], tc[t][1], tx[t][2], ty[t][2], tc[t][2]);
    }
    gr_set_precise_triangle(0, 0, 0, 0, 0, 0, 0);
    return 1;
}
'''


# A player's rider and bike sorted by true depth against each other (owner, 21 Dec: "parts flicker at certain
# angles. Like their leg will cull behind the bike"). The PS1 sorts whole triangles, so a long one (a thigh, a
# forearm) goes wholly in front of or behind the engine or tank. The framework's PGXP depth buffer settles it by
# pixel, but only between these triangles: the scenery's depth is on another scale (with every triangle tested the
# road covered the bikes). They are known by palette: rider_enhancements.cpp gives each seat's, which no other
# rider, bike or car uses. Colour pass and depth in one (gpu_presentation.py rider_depth).
RIDER_DEPTH = r'''
/* Which words of the primitive ring hold a rider's, a bike's or a weapon's polygons (pc_services.cpp
 * far_observe): 1 + how far their depth is shifted up to the finest unit. Wiped as each frame starts to
 * draw: the ring is used again, and a piece of road with depth hid the bike under it. */
static uint8_t rr_depth_map[0x800000 >> 2]; static uint32_t rr_depth_at[512][2]; static int rr_depth_n, rr_depth_up;
void rr_depth_frame(void) {
    while (rr_depth_n) { rr_depth_n--; memset(rr_depth_map + rr_depth_at[rr_depth_n][0], 0, rr_depth_at[rr_depth_n][1]); }
}
void rr_depth_range(uint32_t from, uint32_t to, int up) {
    from &= 0x7FFFFFu; to &= 0x7FFFFFu;
    if (to <= from || to - from > 0x20000u || up < 0 || up > 4 || rr_depth_n >= 512) return;
    rr_depth_at[rr_depth_n][0] = from >> 2; rr_depth_at[rr_depth_n++][1] = (to - from) >> 2;
    memset(rr_depth_map + (from >> 2), 1 + up, (to - from) >> 2);
}
static int rr_depth_poly(void) {
    const uint32_t op = gp0_cmd_buf[0] >> 24, at = gp0_cmd_source_addr;
    if ((op & 0xE4u) != 0x24u || at == 0xFFFFFFFFu) return 0;   /* textured polygons */
    int v;
    if (rr_gw_self) { const RrGwVert *q = &rr_gw_vert[at >> 2 & 4095u]; v = q->key == (RR_GW_KEY(at) | 1u) ? (int)q->depth : 0; }
    else v = rr_depth_map[(at & 0x7FFFFFu) >> 2];
    rr_depth_up = v - 1;
    return v != 0;
}
/* One unit for all of them. The renderer keeps depth below 65,536: exact close by, eight times coarser far out. */
static float rr_depth_unit(uint16_t z) {
    const float f = (float)((uint32_t)z << rr_depth_up);
    return f <= 24000.0f ? f : 24000.0f + (f - 24000.0f) * 0.125f;
}
'''


def bar_fades(source):
    anchor = 'static void gp0_exec_mono_rect(void) {\n'
    source = _sub(source, anchor, BAR_FADES + anchor, what='Mono rect interface')
    old = ('    if (draw_area_out_rect(x0, y0, w, h)) return;\n'
           '    gr_set_semi_transparency(semi_trans, (int)semi_transparency);\n'
           '    gr_draw_flat_rect(x0, y0, w, h, color);\n}\n')
    return _sub(source, old, old.replace('    gr_draw_flat_rect(', '    if (rr_bar_fade_draw(gp0_cmd_buf[0] & 0xFFFFFFu, x0, y0, w, h)) return;\n    gr_draw_flat_rect(', 1),
                what='Mono rect draw')


# A polygon's palette row; ours (the top bit, rows 490-495: rider colour slots 48-63, wide_riders.py) lie past the PS1's 512.
def own_colours(source):
    row = '    uint16_t clut_y = (clut >> 6) & 0x1FF;\n'
    for shape in ('v0, texcoord0+clut, v1, texcoord1+tpage, v2, texcoord2', 'v0, tc0+clut, v1, tc1+tpage, v2, tc2, v3, tc3',
                  'V0, TC0+clut, C1, V1, TC1+tpage, C2, V2, TC2 ', 'V0, TC0+clut, C1, V1, TC1+tpage, C2, V2, TC2, C3, V3, TC3'):
        if source.count(shape) != 1: raise ValueError('Polygon palette interface changed')
        at = source.index(row, source.index(shape))
        if at - source.index(shape) > 900: raise ValueError('Polygon palette interface changed')
        source = source[:at] + '    uint16_t clut_y = (uint16_t)RR_CLUT_ROW(clut);\n' + source[at + len(row):]
    first = source.index('#include ')
    return source[:first] + '#define RR_CLUT_ROW(c) (((c) >> 15 & 1u) && ((c) >> 6 & 0x1FFu) < 496u ? 1007u - ((c) >> 6 & 0x1FFu) : ((c) >> 6 & 0x1FFu))\n' + source[first:]

def extend(source):
    source = own_colours(source)
    # (0.14's rr_motion_source_id vertex identity hook was removed in 0.15 with
    # the Smooth reprojection path it served.)
    old='int gpu_ws_present_native_43(void) {\n    if (!ws_engaged()) return 0;'
    # Races never show full-screen video. Recent MDEC activity (the loading
    # screen, streamed race textures) otherwise pinned race frames to a 4:3
    # pillarbox while widescreen was selected.
    source=_sub(source,old,old+'\n    if (rr_ui_wide_frontend()) return 0;\n    if (rr_ui_race_active()) return 0;',
                what='Widescreen scene interface')

    # Exact HUD placement: record in the transforms ...
    anchor='static uint32_t ws_auto_ui_group_key_words(const uint32_t *words,'
    source=_sub(source,anchor,EXACT_RECORD+'\n'+anchor,what='HUD transform interface')
    source=_sub(source,'    if (ws_projection_hud_transform(vx, n)) return 1;',
                '    if (rr_hx_projection(vx, vy, n)) return 1;',what='HUD part transform')
    source=_sub(source,'    if (ws_projection_hud_transform(vx, 4)) return 1;',
                '    if (rr_hx_projection(vx, vy, 4)) return 1;',what='HUD quad transform')
    for n in ('n','4'):
        source=_sub(source,
            f'    for (int i = 0; i < {n}; i++) {{\n'
            '        vx[i] = ws_ui_x(vx[i], it->group.anchor, s) + ws_shared_ui_delta();\n'
            '        vy[i] = ws_ui_y(vy[i], it->anchor_y, s);\n'
            '    }\n',
            f'    rr_hx_ui(vx, vy, {n}, it, s);\n',what='HUD vertex squash')
    source=_sub(source,
        '    if (ws_projection_hud_anchor(&explicit_anchor)) {\n'
        '        *x = ws_scale_about(*x, explicit_anchor);',
        '    if (ws_projection_hud_anchor(&explicit_anchor)) {\n'
        '        rr_hx_rect(*x, *y, *w, *h, explicit_anchor, 0, 1.0, 0);\n'
        '        *x = ws_scale_about(*x, explicit_anchor);',what='HUD tagged rect')
    source=_sub(source,
        '    const double s = ws_auto_ui_size();\n'
        '    if (s >= 1.0) {\n'
        '        *x = ws_scale_about(*x, it->group.anchor) + ws_shared_ui_delta();',
        '    const double s = ws_auto_ui_size();\n'
        '    rr_hx_rect(*x, *y, *w, *h, it->group.anchor, it->anchor_y, s, ws_shared_ui_delta());\n'
        '    if (s >= 1.0) {\n'
        '        *x = ws_scale_about(*x, it->group.anchor) + ws_shared_ui_delta();',what='HUD auto rect')
    # ... and apply at the draw. A record belongs to one GP0 packet.
    anchor='static int32_t draw_offset_x, draw_offset_y;\n'
    source=_sub(source,anchor,anchor+HUD_EDIT+EXACT_RECTS,what='Draw offset interface')
    anchor='static void prepare_precise_triangle(int i0, int i1, int i2,'
    source=_sub(source,anchor,EXACT_TRIANGLES+RIDER_DEPTH+'\n'+anchor,what='Precise triangle interface')
    old='        gr_set_depth_triangle(1, (float)vz[0], (float)vz[1], (float)vz[2]);'
    source=_sub(source,old,'        gr_set_depth_triangle(1, rr_depth_unit(vz[0]), rr_depth_unit(vz[1]), rr_depth_unit(vz[2]));',what='Depth triangle unit')
    old='    const int want_depth = gl_renderer_pgxp_render_wanted();'
    source=_sub(source,old,'    const int want_depth = rr_depth_poly() && gl_renderer_pgxp_render_wanted();',what='Depth triangle gate')
    old='    const int geometry = gte_geometry_correction_enabled();\n    if (!geometry && !s_native_wide_projection_correction) {'
    source=_sub(source,old,'    if (rr_hx_triangle(i0, i1, i2, vx, vy)) return;\n'+old,what='Precise triangle gate')
    old='static void gp0_dispatch_command(uint8_t opcode) {\n    switch (opcode) {'
    source=_sub(source,old,old.replace('{\n','{\n    rr_hx.n = 0;\n    rr_text_flag = 0;\n',1),what='GP0 dispatch')

    # Draw-area changes go through rr_set_draw_area (the minimap clip above).
    # The CPU-side reject tests must see the moved clip too: at 21:9 the
    # squashed dots lie right of the guest's x 362 and were dropped before the
    # renderer saw them.
    source=_sub(source,
        '    *left  = (int32_t)draw_area_left;\n    *right = (int32_t)draw_area_right;\n',
        '    *left  = (int32_t)draw_area_left;\n    *right = (int32_t)draw_area_right;\n'
        '    if (rr_area_on) {\n'
        '        if (rr_area_l < *left)  *left  = rr_area_l;\n'
        '        if (rr_area_r > *right) *right = rr_area_r;\n'
        '    }\n',what='Draw area reject bounds')
    anchor='static void gp0_exec_draw_area_tl(void) {'
    source=_sub(source,anchor,CLIP_FOLLOWS_HUD+'\n'+anchor,what='Draw area interface')
    source=_sub(source,
        '    split_trace_note_draw_area();\n    gr_set_draw_area((int)draw_area_left, (int)draw_area_top,\n'
        '                     (int)draw_area_right, (int)draw_area_bottom);\n    ws_nw_sync_target();',
        '    split_trace_note_draw_area();\n    rr_set_draw_area();\n    ws_nw_sync_target();',
        count=2,what='Draw area handlers')

    # A race HUD is never a dense 2D menu. With both riders' health bars and
    # names on screen it reaches 32+ pieces, and "dense" anchored every widget
    # at the screen centre: the whole HUD jumped back to its 4:3 positions.
    old=('    ws_auto_ui_dense = ws_ui_prepass_count >= 32u && !ws_gte_game_mode_cfg &&\n'
         '        !ws_local_native_split();')
    source=_sub(source,old,old[:-1]+' && !rr_ui_race_active();',what='Dense UI interface')
    source=overlay_ranks(source)
    anchor='void gpu_ws_prepass_linked_list(uint32_t start_addr) {\n'
    source=_sub(source,anchor,HUD_EDIT_LIST+'\n'+anchor+'    rr_he_list(start_addr);   /* HUD_EDIT */\n',what='Prepass interface (HUD edit)')
    source=hud_lines(source)
    source=bar_fades(source)
    source=text_tags(source)
    source=title_rects(source)
    source=panel_backdrop(source)
    source=skyline(source)
    source=_sub(source,'uint16_t gpu_vram_peek(int x, int y) {\n',VRAM_PEEK_CPU+'uint16_t gpu_vram_peek(int x, int y) {\n',what='VRAM peek interface')
    source=gpu_worker(source)
    source=prepass_reads(source)
    source=gp0_unknown_skip(source)
    source=ws_lookups(source)
    return 'extern int rr_ui_wide_frontend(void);\nextern int rr_ui_race_active(void);\n'+source


# Widescreen UI prepass: each node's words are read once into payload[] (for the
# packet guard), then upstream read every command's first word and its words again
# from memory, three full memory reads per word (about 2-3% of the game thread at
# max settings). They are the same addresses (word_addr == first_addr, and
# offset + count <= num_words), and the emulated CPU is held for the whole list
# (gpu_worker / RR_GW_ENTER), so nothing writes them in between: reuse payload[].
# Exact (6 Dec 2026, PROGRESS-0.15-lowend.md).
def prepass_reads(source):
    source=_sub(source,
        '                uint32_t first = psx_read_word(\n'
        '                    psx_mod_gpu_dma_resolve_address(\n'
        '                        word_addr + offset * 4u));\n',
        '                uint32_t first = payload[offset];   /* RR: read once above */\n',
        what='Prepass first word')
    source=_sub(source,
        '                    words[i] = psx_read_word(\n'
        '                        psx_mod_gpu_dma_resolve_address(\n'
        '                            word_addr + (offset + (uint32_t)i) * 4u));\n',
        '                    words[i] = payload[offset + (uint32_t)i];   /* RR: read once above */\n',
        what='Prepass command words')
    # A node in plain RAM is copied whole (19 Dec 2026): the same words psx_read_word gives one at a
    # time. Nodes in the enhancement aperture, or while lockstep / shard recording is on, keep the calls.
    source=_sub(source,
        '        for (uint32_t i = 0; i < num_words; i++) {\n'
        '            payload[i] = psx_read_word(psx_mod_gpu_dma_resolve_address(\n'
        '                first_addr + i * 4u));\n'
        '        }\n',
        '        {   /* RR (gpu_geometry.py): plain RAM whole */\n'
        '            extern uint8_t *g_psx_ram; extern int g_ls_mode; extern volatile int g_ds_recording;\n'
        '            if (g_ls_mode == 0 && !g_ds_recording && first_addr <= g_psx_ram_mask &&\n'
        '                num_words * 4u <= g_psx_ram_mask + 1u - first_addr)\n'
        '                memcpy(payload, g_psx_ram + first_addr, num_words * 4u);\n'
        '            else\n'
        '                for (uint32_t i = 0; i < num_words; i++)\n'
        '                    payload[i] = psx_read_word(psx_mod_gpu_dma_resolve_address(first_addr + i * 4u));\n'
        '        }\n',
        what='Prepass payload')
    return source

# An unknown GP0 command word (opcodes 0xF0-0xFE; the framework already treats
# 0x03-0x1E, 0xE7-0xEF and 0xFF as one-word NOPs, as DuckStation does) halted the
# whole emulation: the game froze mid-race. Reproduced 6 Dec 2026 in Jail Break with
# the CPU 2.5x slower and a second slow lane running (frame 3339, word 0xF9CE4CF6,
# during a linked-list GPU DMA started from the game's draw queue while it was
# overrunning its frame). The GPU ignores such a word and goes on with the next one
# (DuckStation logs it and drops one word), so do that: the frame may show what the
# console would show, but the game keeps running. RR_GPU_STRICT=1 keeps the halt,
# with the post-mortem rings, for diagnosis. The first 8 are logged.
GP0_UNKNOWN_OLD = ('        snprintf(reason, sizeof(reason),\n'
                   '                 "GPU GP0 unknown command 0x%02X (word 0x%08X)", opcode, val);\n'
                   '        psx_fatal_halt(reason);\n'
                   '    }\n')
GP0_UNKNOWN_NEW = ('        snprintf(reason, sizeof(reason),\n'
                   '                 "GPU GP0 unknown command 0x%02X (word 0x%08X)", opcode, val);\n'
                   '        { static int rr_strict = -1;   /* RR (gpu_geometry.py gp0_unknown_skip) */\n'
                   '          if (rr_strict < 0) { const char *e = getenv("RR_GPU_STRICT"); rr_strict = (e && e[0] == \'1\'); }\n'
                   '          if (rr_strict) psx_fatal_halt(reason); }\n'
                   '        { static unsigned rr_unknown_n = 0;\n'
                   '          if (rr_unknown_n++ < 8u) { fprintf(stdout, "psxrecomp: %s ignored, as the GPU does\\n", reason); fflush(stdout); } }\n'
                   '        return;   /* one word consumed; the next word starts a new command */\n'
                   '    }\n')

GP1_HEAD = '/* ---- GP1 write (0x1F801814 write) ---- */\n'
# Draw-list words (dma_fast.py gpu_ll_emit_word): a word that only fills the command being collected
# is stored here; a word that starts or completes one takes the normal way (19 Dec 2026).
GP0_FEED = '''/* RR (gpu_geometry.py): one draw-list word. */
void rr_gp0_feed(uint32_t addr, uint32_t val) {
    RR_GW_ENTER();
    gp0_next_source_addr = addr;
    if (gp0_state == GP0_COLLECTING && gp0_words_collected + 1 < gp0_words_needed) {
        gp0_write_count++;
        gp0_cmd_buf[gp0_words_collected++] = val;
        return;
    }
    gpu_write_gp0(val);
}

'''
# Developer logs of every drawing command (19 Dec 2026, PROGRESS-0.15-lowend.md): a 104-byte record
# in a 109 MB ring and a 24-byte one in a 48 MB ring, per shape, read only by debug commands. Off
# unless RR_FN_TRACE=1; every reader already copes with an empty ring.
GP0_LOG_ON = '''/* RR (gpu_geometry.py gp0_logs_off): the per-command developer rings. */
static int rr_gp0_log_on(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("RR_FN_TRACE"); on = e && e[0] == '1'; }
    return on;
}
'''
# The draw-list pass fingerprints every packet before the list is drawn, and again when a tag is
# matched. Same use, word at a time instead of byte at a time (both sides are in this file).
GUARD_FAST = '''#define PSXRECOMP_WS_PREPASS_GUARD_H   /* RR (gpu_geometry.py): ws_prepass_guard.h, word at a time */
typedef struct {
    uint32_t word_count;
    uint64_t fingerprint;
} WsPrepassPacketGuard;
static inline uint64_t ws_prepass_packet_fingerprint(const uint32_t *words, uint32_t word_count) {
    uint64_t h = UINT64_C(0x9E3779B97F4A7C15) ^ word_count;
    for (uint32_t i = 0; i < word_count; i++) {
        h = (h ^ words[i]) * UINT64_C(0xD6E8FEB86659FD93);
        h ^= h >> 32;
    }
    return h;
}
static inline WsPrepassPacketGuard ws_prepass_packet_guard(const uint32_t *words, uint32_t word_count) {
    WsPrepassPacketGuard guard = { word_count, ws_prepass_packet_fingerprint(words, word_count) };
    return guard;
}
static inline int ws_prepass_packet_matches(const WsPrepassPacketGuard *guard, const uint32_t *words,
                                            uint32_t word_count) {
    return guard && guard->word_count == word_count &&
           guard->fingerprint == ws_prepass_packet_fingerprint(words, word_count);
}
'''
def gp0_logs_off(source):
    source = _sub(source, '    if (gp0_ring_frozen) return;\n', '    if (gp0_ring_frozen || !rr_gp0_log_on()) return;\n', what='GP0 command ring')
    source = _sub(source, '    if (!ws_census_on) return;\n', '    if (!ws_census_on || !rr_gp0_log_on()) return;\n', what='Draw census ring')
    source = _sub(source, '#define GP0_RING_CAP        (1u << 20)', GP0_LOG_ON + '#define GP0_RING_CAP        (1u << 20)', what='GP0 ring size')
    return _sub(source, '#include "ws_prepass_guard.h"\n', GUARD_FAST, what='Packet guard header')

def gp0_unknown_skip(source):
    source = gp0_logs_off(source)
    source = _sub(source, GP1_HEAD, GP0_FEED + GP1_HEAD, what='GP1 write section')
    return _sub(source, GP0_UNKNOWN_OLD, GP0_UNKNOWN_NEW, what='GP0 unknown-command interface')

# Widescreen HUD lookups, once per primitive (26 Dec 2026). Every polygon of a race goes through the widescreen
# HUD code to learn that it is not HUD: psx_ws_prim_is_tagged (16 table probes) is asked up to four times for the
# same primitive, ws_explicit_hud_anchor (a hash lookup and the text-tag lookup) two or three times, and
# ws_auto_ui_item walks the whole list of HUD items the prepass found (up to 2,048) for each of them. Together
# about a tenth of the game thread's computing in a race (hidden Windows profile, everything on one thread).
# All three give the same answer for the whole of one primitive: the tables only change through the public entry
# points, which wait for the list to finish (RR_GW_ENTER), never while a primitive is being drawn. So:
# - the first two remember their answer for the primitive being dispatched (rr_prim_live);
# - the item list has an 8,192-bit map of the addresses in it, rebuilt after any change (rr_ui_ver); an address
#   whose bit is clear is in no item, which is the answer the walk gave.
# Exact: same answers, same counters (the lookup statistics are still noted on every call).
WS_ONCE_DECL = (
    'static uint32_t rr_ui_ver = 1u;                       /* RR (gpu_geometry.py ws_lookups): the HUD item list changed */\n'
    'static int rr_prim_live;                              /* a primitive is being dispatched */\n'
    'static uint32_t rr_tag_src = 0xFFFFFFFEu; static int rr_tag_val;\n'
    'static uint32_t rr_hud_src = 0xFFFFFFFEu; static int rr_hud_result, rr_hud_anchor;\n')
def ws_lookups(source):
    decl = 'static uint32_t ws_ui_prepass_count;\n'
    source = _sub(source, decl, decl + WS_ONCE_DECL, what='HUD item count')
    # every change of the item list bumps the version
    for old, n in (('ws_ui_prepass_count = 0;', 7), ('ws_ui_prepass_count = out;', 1),
                   ('WsUiPrepassItem *item = &ws_ui_prepass[ws_ui_prepass_count++];', 1)):
        source = _sub(source, old, old + ' rr_ui_ver++;', count=n, what='HUD item list change')
    old = '    if (restore) {\n        memcpy(ws_ui_prepass, s_pass_presentation.ws_ui_prepass,'
    source = _sub(source, old, '    if (restore) {\n        rr_ui_ver++;\n        memcpy(ws_ui_prepass, s_pass_presentation.ws_ui_prepass,', what='HUD item list restore')
    old = ('    uint32_t src = GPU_RAM_KEY(gp0_cmd_source_addr);\n'
           '    for (uint32_t i = 0; i < ws_ui_prepass_count; i++) {\n'
           '        if (ws_ui_prepass[i].src_addr != src) continue;\n'
           '        if (!ws_prepass_packet_matches(&ws_ui_prepass[i].packet_guard,\n')
    source = _sub(source, old,
           '    uint32_t src = GPU_RAM_KEY(gp0_cmd_source_addr);\n'
           '    {   /* RR (ws_lookups): no item has this address */\n'
           '        static uint8_t bits[1024]; static uint32_t built;\n'
           '        if (built != rr_ui_ver) {\n'
           '            memset(bits, 0, sizeof bits);\n'
           '            for (uint32_t i = 0; i < ws_ui_prepass_count; i++) {\n'
           '                const uint32_t h = (ws_ui_prepass[i].src_addr >> 2) * 2654435761u >> 19;\n'
           '                bits[h >> 3] |= (uint8_t)(1u << (h & 7u));\n'
           '            }\n'
           '            built = rr_ui_ver;\n'
           '        }\n'
           '        const uint32_t h = (src >> 2) * 2654435761u >> 19;\n'
           '        if (!(bits[h >> 3] >> (h & 7u) & 1u)) return NULL;\n'
           '    }\n' + old.split('\n', 1)[1], what='HUD item lookup')
    # one answer per primitive
    live = '{ rr_prim_live = 1; rr_tag_src = rr_hud_src = 0xFFFFFFFEu; gp0_dispatch_command(opcode); rr_prim_live = 0; }\n'
    source = _sub(source, '            gp0_dispatch_command(opcode);\n', '            ' + live, what='GP0 dispatch call (shared)')
    source = _sub(source, '        gp0_dispatch_command(opcode);\n    }\n}\n', '        ' + live + '    }\n}\n', what='GP0 dispatch call')
    old = ('int psx_ws_prim_is_tagged(void) {\n'
           '    if (!ws_engaged() || gp0_cmd_source_addr == 0xFFFFFFFFu) return 0;\n'
           '    uint32_t now = (uint32_t)s_frame_count;\n')
    source = _sub(source, old,
           'static int rr_ws_prim_is_tagged_walk(void);\n'
           'int psx_ws_prim_is_tagged(void) {\n'
           '    if (!ws_engaged() || gp0_cmd_source_addr == 0xFFFFFFFFu) return 0;\n'
           '    if (!rr_prim_live) return rr_ws_prim_is_tagged_walk();\n'
           '    if (rr_tag_src != gp0_cmd_source_addr) { rr_tag_val = rr_ws_prim_is_tagged_walk(); rr_tag_src = gp0_cmd_source_addr; }\n'
           '    return rr_tag_val;\n'
           '}\n'
           'static int rr_ws_prim_is_tagged_walk(void) {\n'
           '    uint32_t now = (uint32_t)s_frame_count;\n', what='Tagged primitive lookup')
    look = ('ws_hud_anchor_lookup_result(\n'
           '        ws_hud_anchor_tags, WS_HUD_ANCHOR_TABLE_SIZE, GPU_RAM_KEY(command_addr),\n'
           '        gp0_cmd_buf, (uint32_t)gp0_words_needed, (uint32_t)s_frame_count,\n'
           '        &anchor);\n'
           '    if (result != WS_HUD_ANCHOR_HIT) {\n'
           '        const RrTextTag *t = rr_text_lookup();\n'
           '        if (t && !t->own) { anchor = (int)t->anchor; result = WS_HUD_ANCHOR_HIT; }\n'
           '    }\n')
    source = _sub(source, '    int anchor = 0;\n    int result = ' + look,
           '    int anchor = 0;\n'
           '    int result;\n'
           '    if (rr_prim_live && rr_hud_src == gp0_cmd_source_addr) { result = rr_hud_result; anchor = rr_hud_anchor; }\n'
           '    else {\n'
           '    result = ' + look +
           '    if (rr_prim_live) { rr_hud_src = gp0_cmd_source_addr; rr_hud_result = result; rr_hud_anchor = anchor; }\n'
           '    }\n', what='HUD anchor lookup')
    return source


if __name__=='__main__':
    import pathlib,sys
    pathlib.Path(sys.argv[2]).write_text(extend(pathlib.Path(sys.argv[1]).read_text()))
