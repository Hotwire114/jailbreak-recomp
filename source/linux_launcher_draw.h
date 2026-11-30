/* The Linux launcher's screen (linux_launcher.c): drawing into a 32-bit pixel buffer, our
 * HD lettering, the logo, the menu and the frame. Platform-neutral C, so the screens can be
 * checked as images anywhere (the includer defines rr_ticks()). LGPL-2.1-or-later.
 * Original author code; no game code or data. */
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "hd_font_data.h"
#ifndef RR_VERSION
#define RR_VERSION "dev"
#endif
#define HD_BLACK_STYLE 2   /* hd_font_data.h styles: 0 regular, 2 black */
static uint64_t rr_ticks(void);
static unsigned png_be32(const unsigned char *b) { return (unsigned)b[0] << 24 | (unsigned)b[1] << 16 | (unsigned)b[2] << 8 | b[3]; }

/* ---- Pixel buffer and drawing --------------------------------------------------------- */
static uint32_t *px; static int W, H; static double K = 1, OX, OY;   /* K: device pixels per layout unit */
static inline uint32_t blend(uint32_t d, uint32_t c, unsigned a) {
    if (a >= 255) return c | 0xFF000000u; if (!a) return d;
    unsigned r = ((c >> 16 & 255) * a + (d >> 16 & 255) * (255 - a)) / 255, g = ((c >> 8 & 255) * a + (d >> 8 & 255) * (255 - a)) / 255, b = ((c & 255) * a + (d & 255) * (255 - a)) / 255;
    return 0xFF000000u | r << 16 | g << 8 | b;
}
static void fill(double x, double y, double w, double h, uint32_t c, unsigned a) {
    int x0 = (int)lround(x * K + OX), y0 = (int)lround(y * K + OY), x1 = (int)lround((x + w) * K + OX), y1 = (int)lround((y + h) * K + OY);
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > W) x1 = W; if (y1 > H) y1 = H;
    for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++) px[(size_t)j * W + i] = blend(px[(size_t)j * W + i], c, a);
}
static void background(void) {
    for (int j = 0; j < H; j++) {
        double t = (double)j / (H > 1 ? H - 1 : 1);
        unsigned r = (unsigned)(14 + 16 * t), g = (unsigned)(13 + 10 * t), b = (unsigned)(18 + 14 * t);
        uint32_t c = 0xFF000000u | r << 16 | g << 8 | b;
        for (int i = 0; i < W; i++) px[(size_t)j * W + i] = c;
    }
    /* The red stripe of the Windows launcher's skin, across the whole window. */
    int stripe = (int)lround(6 * K); for (int j = 0; j < stripe && j < H; j++) for (int i = 0; i < W; i++) px[(size_t)j * W + i] = 0xFFC8102Eu;
}

/* HD lettering (the Windows launcher's launcher_skin.h rasteriser): even-odd spans, four
 * sub-rows per device pixel. */
typedef struct { float x0, y0, x1, y1; } Edge;
static int fcmp(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return (x > y) - (x < y); }
static double hd_cap(int style) {
    static double cache[RR_HD_STYLES]; if (cache[style]) return cache[style];
    const int16_t *d = rr_hd_data + rr_hd_index[style]['H' - RR_HD_FIRST]; int nc = *d++, top = 0;
    for (int c = 0; c < nc; c++) { int np = *d++; for (int i = 0; i < np; i++, d += 2) if (d[1] < top) top = d[1]; }
    return cache[style] = top < 0 ? -top : 700;
}
static double text_width(int style, const char *s, double cap) {
    double sc = cap / hd_cap(style), w = 0;
    for (; *s; s++) { int c = (unsigned char)*s; if (c >= 32 && c <= RR_HD_LAST) w += rr_hd_advance[style][c - 32] * sc; }
    return w;
}
/* One line, cap top at y (layout units). align: 0 left, 1 centre, 2 right of x. */
static void text(int style, const char *s, double x, double y, double cap, uint32_t color, unsigned opacity, int align) {
    if (align) x -= text_width(style, s, cap) * (align == 1 ? .5 : 1);
    double sc = cap * K / hd_cap(style), pen = x * K + OX, base = (y + cap) * K + OY, x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
    int ne = 0, room = 0; Edge *e = NULL;
    for (; *s; s++) {
        int c = (unsigned char)*s; if (c > 126 || (c < 32)) c = '?';
        if (c >= RR_HD_FIRST && c <= RR_HD_LAST) {
            const int16_t *d = rr_hd_data + rr_hd_index[style][c - RR_HD_FIRST]; int nc = *d++;
            for (int k = 0; k < nc; k++) {
                int np = *d++;
                for (int j = 0; j < np; j++) {
                    const int16_t *a = d + j * 2, *b = j + 1 < np ? a + 2 : d;
                    if (ne == room) { room = room ? room * 2 : 1024; Edge *g = realloc(e, sizeof *e * room); if (!g) { free(e); return; } e = g; }
                    Edge q = { (float)(pen + a[0] * sc), (float)(base + a[1] * sc), (float)(pen + b[0] * sc), (float)(base + b[1] * sc) };
                    e[ne++] = q; x0 = fmin(x0, q.x0); x1 = fmax(x1, q.x0); y0 = fmin(y0, q.y0); y1 = fmax(y1, q.y0);
                }
                d += np * 2;
            }
        }
        pen += rr_hd_advance[style][c - 32] * sc;
    }
    if (!ne) { free(e); return; }
    int mx = (int)floor(x0) - 1, my = (int)floor(y0) - 1, mw = (int)ceil(x1) - mx + 2, mh = (int)ceil(y1) - my + 2;
    float *cov = calloc((size_t)mw * mh, sizeof(float)), *xs = malloc(sizeof(float) * ne);
    if (!cov || !xs) { free(cov); free(xs); free(e); return; }
    for (int py = 0; py < mh; py++) for (int k = 0; k < 4; k++) {
        float yc = my + py + (k + .5f) * .25f; int nx = 0; float *row = cov + (size_t)py * mw;
        for (int i = 0; i < ne; i++) if ((e[i].y0 <= yc) != (e[i].y1 <= yc)) xs[nx++] = e[i].x0 + (yc - e[i].y0) / (e[i].y1 - e[i].y0) * (e[i].x1 - e[i].x0) - mx;
        qsort(xs, nx, sizeof(float), fcmp);
        for (int i = 0; i + 1 < nx; i += 2) {
            float a = fmaxf(0, xs[i]), b = fminf((float)mw, xs[i + 1]); if (b <= a) continue;
            int ia = (int)a, ib = (int)b;
            if (ia == ib) { row[ia] += .25f * (b - a); continue; }
            row[ia] += .25f * (ia + 1 - a); for (int p = ia + 1; p < ib; p++) row[p] += .25f; if (ib < mw) row[ib] += .25f * (b - ib);
        }
    }
    for (int j = 0; j < mh; j++) {
        int Y = my + j; if (Y < 0 || Y >= H) continue;
        for (int i = 0; i < mw; i++) {
            float v = cov[(size_t)j * mw + i]; if (v <= 0) continue; int X = mx + i; if (X < 0 || X >= W) continue;
            unsigned a = (unsigned)((v >= 1 ? 1 : v) * opacity + .5f);
            px[(size_t)Y * W + X] = blend(px[(size_t)Y * W + X], color, a);
        }
    }
    free(cov); free(xs); free(e);
}
/* Word-wrapped text inside width w; returns the height used. */
static double text_wrapped(int style, const char *s, double x, double y, double w, double cap, double line, uint32_t color, int align) {
    char buf[1024]; double used = 0;
    while (*s) {
        size_t n = 0, fit = 0;
        for (;;) {
            size_t m = n; while (s[m] && s[m] != ' ' && s[m] != '\n') m++;
            if (m >= sizeof buf) m = sizeof buf - 1;
            memcpy(buf, s, m); buf[m] = 0;
            if (fit && text_width(style, buf, cap) > w) break;
            fit = m; n = m;
            if (!s[m] || s[m] == '\n') break;
            n = m + 1;
        }
        memcpy(buf, s, fit); buf[fit] = 0;
        text(style, buf, x, y + used, cap, color, 255, align);
        used += line; s += fit;
        while (*s == ' ') s++;
        if (*s == '\n') s++;
    }
    return used;
}

/* ---- Logo (source/project-logo.png: 8-bit RGBA, decoded with zlib) --------------------- */
static uint32_t *logo; static unsigned logo_w, logo_h;
static uint32_t *logo_scaled; static int logo_sw, logo_sh;
static int paeth(int a, int b, int c) { int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c); return pa <= pb && pa <= pc ? a : pb <= pc ? b : c; }
static void load_logo(const char *path) {
    FILE *f = fopen(path, "rb"); if (!f) return;
    fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char *b = size > 33 ? malloc((size_t)size) : NULL;
    if (!b || fread(b, 1, (size_t)size, f) != (size_t)size || memcmp(b, "\x89PNG\r\n\x1a\n", 8)) { free(b); fclose(f); return; }
    fclose(f);
    unsigned w = png_be32(b + 16), h = png_be32(b + 20);
    if (b[24] != 8 || b[25] != 6 || b[28] != 0 || w > 8192 || h > 8192) { free(b); return; }   /* 8-bit RGBA, not interlaced */
    size_t zcap = 0, zn = 0; unsigned char *z = NULL;
    for (long p = 8; p + 12 <= size;) {
        unsigned len = png_be32(b + p); if (p + 12 + (long)len > size) break;
        if (!memcmp(b + p + 4, "IDAT", 4)) { if (zn + len > zcap) { zcap = (zn + len) * 2; unsigned char *nz = realloc(z, zcap); if (!nz) break; z = nz; } memcpy(z + zn, b + p + 8, len); zn += len; }
        if (!memcmp(b + p + 4, "IEND", 4)) break;
        p += 12 + len;
    }
    free(b);
    size_t stride = (size_t)w * 4, rawn = (stride + 1) * h; unsigned char *raw = malloc(rawn);
    uLongf out = (uLongf)rawn;
    if (!z || !raw || uncompress(raw, &out, z, (uLong)zn) != Z_OK || out != rawn) { free(z); free(raw); return; }
    free(z);
    logo = malloc(sizeof(uint32_t) * w * h);
    unsigned char *prev = calloc(stride, 1), *cur = malloc(stride);
    if (!logo || !prev || !cur) { free(logo); logo = NULL; free(prev); free(cur); free(raw); return; }
    for (unsigned y = 0; y < h; y++) {
        unsigned char ft = raw[y * (stride + 1)]; const unsigned char *in = raw + y * (stride + 1) + 1;
        for (size_t i = 0; i < stride; i++) {
            int a = i >= 4 ? cur[i - 4] : 0, up = prev[i], c = i >= 4 ? prev[i - 4] : 0, v = in[i];
            cur[i] = (unsigned char)(ft == 1 ? v + a : ft == 2 ? v + up : ft == 3 ? v + (a + up) / 2 : ft == 4 ? v + paeth(a, up, c) : v);
        }
        for (unsigned x = 0; x < w; x++) logo[y * w + x] = (uint32_t)cur[x * 4 + 3] << 24 | cur[x * 4] << 16 | cur[x * 4 + 1] << 8 | cur[x * 4 + 2];
        memcpy(prev, cur, stride);
    }
    free(prev); free(cur); free(raw);
    logo_w = w; logo_h = h;
}
static void draw_logo(double x, double y, double w, double h) {
    if (!logo) return;
    double s = fmin(w / logo_w, h / logo_h);
    int dw = (int)(logo_w * s * K), dh = (int)(logo_h * s * K);
    if (dw < 2 || dh < 2) return;
    if (dw != logo_sw || dh != logo_sh) {   /* box-filtered copy at this size, kept until the size changes */
        free(logo_scaled); logo_scaled = malloc(sizeof(uint32_t) * dw * dh); logo_sw = dw; logo_sh = dh;
        if (!logo_scaled) { logo_sw = 0; return; }
        for (int j = 0; j < dh; j++) for (int i = 0; i < dw; i++) {
            unsigned sx0 = (unsigned)((double)i * logo_w / dw), sx1 = (unsigned)((double)(i + 1) * logo_w / dw), sy0 = (unsigned)((double)j * logo_h / dh), sy1 = (unsigned)((double)(j + 1) * logo_h / dh);
            if (sx1 <= sx0) sx1 = sx0 + 1; if (sy1 <= sy0) sy1 = sy0 + 1;
            unsigned long r = 0, g = 0, b = 0, a = 0, n = 0;
            for (unsigned yy = sy0; yy < sy1 && yy < logo_h; yy++) for (unsigned xx = sx0; xx < sx1 && xx < logo_w; xx++) {
                uint32_t p = logo[yy * logo_w + xx]; unsigned al = p >> 24; a += al; r += (p >> 16 & 255) * al; g += (p >> 8 & 255) * al; b += (p & 255) * al; n++;
            }
            logo_scaled[j * dw + i] = a ? (uint32_t)(a / n) << 24 | (uint32_t)(r / a) << 16 | (uint32_t)(g / a) << 8 | (uint32_t)(b / a) : 0;
        }
    }
    int ox = (int)lround((x + (w - logo_w * s) / 2) * K + OX), oy = (int)lround((y + (h - logo_h * s) / 2) * K + OY);
    for (int j = 0; j < dh; j++) { int Y = oy + j; if (Y < 0 || Y >= H) continue;
        for (int i = 0; i < dw; i++) { int X = ox + i; if (X < 0 || X >= W) continue; uint32_t p = logo_scaled[j * dw + i]; px[(size_t)Y * W + X] = blend(px[(size_t)Y * W + X], p & 0xFFFFFF, p >> 24); } }
}

enum { S_NO_GAME, S_IMPORTING, S_NEED_BUILD, S_BUILDING, S_FAILED, S_READY, S_RUNNING };
static int state; static char notice[600], detail[600];
static volatile int import_progress = -1, build_percent = -1;   /* import: written by its thread */
/* ---- Menu --------------------------------------------------------------------------------- */
enum { A_FIND, A_SETUP, A_PLAY, A_REBUILD, A_FOLDER, A_LOG, A_QUIT };
typedef struct { int action; const char *label; } Item;
static Item items[8]; static int nitems, sel, hover = -1;
static void build_menu(void) {
    nitems = 0;
#define ADD(a, l) (items[nitems].action = (a), items[nitems].label = (l), nitems++)
    switch (state) {
    case S_NO_GAME: ADD(A_FIND, "Find your game (.bin)"); ADD(A_QUIT, "Quit"); break;
    case S_IMPORTING: case S_BUILDING: break;
    case S_NEED_BUILD: case S_FAILED: ADD(A_SETUP, state == S_FAILED ? "Run setup again" : "Run setup"); ADD(A_FIND, "Change game (.bin)"); if (state == S_FAILED) ADD(A_LOG, "Open the setup log"); ADD(A_FOLDER, "Open the game folder"); break;
    case S_READY: ADD(A_PLAY, "Play"); ADD(A_REBUILD, "Rebuild the game"); ADD(A_FIND, "Change game (.bin)"); ADD(A_FOLDER, "Open the game folder"); break;
    case S_RUNNING: ADD(A_QUIT, "Close the launcher"); break;
    }
#undef ADD
    if (sel >= nitems) sel = nitems ? nitems - 1 : 0;
}
/* ---- Frame -------------------------------------------------------------------------------- */
#define ROW_Y 440.0
#define ROW_H 40.0
#define ROW_GAP 8.0
#define ROW_W 380.0
static double rows_top = ROW_Y;   /* where frame() put the first row (hit_row uses it) */
static void frame(void) {
    background();
    draw_logo(380, 34, 520, 316);
    const char *title = notice[0] ? notice : "";
    text(HD_BLACK_STYLE, title, 640, 370, 22, 0xF2F2F2, 255, 1);
    double y = 404;
    if (detail[0]) y += text_wrapped(0, detail, 640, y, 900, 15, 22, 0xB8B8C0, 1);
    if (state == S_IMPORTING || state == S_BUILDING) {
        int pct = state == S_IMPORTING ? import_progress : build_percent;
        double bx = 340, by = fmax(y + 12, ROW_Y), bw = 600, bh = 14;
        fill(bx, by, bw, bh, 0x2A2A33, 255);
        if (pct >= 0) fill(bx, by, bw * (pct > 100 ? 100 : pct) / 100.0, bh, 0xC8102E, 255);
        else { double t = fmod(rr_ticks() / 1400.0, 1.0); fill(bx + (bw - 120) * t, by, 120, bh, 0xC8102E, 255); }
        /* The setup's own status line already says how far and "keep this window open"
         * while it compiles; the download and the import say less. */
        if (!strstr(detail, "%")) { char line[64]; if (pct >= 0) { snprintf(line, sizeof line, "%d%%", pct); text(0, line, 640, by + 26, 14, 0xD0D0D8, 255, 1); } }
        if (!strstr(detail, "keep this window open"))
            text(0, state == S_IMPORTING ? "Copying your disc image into the launcher's folder." : "Keep this window open. The first setup downloads the build tools once, then compiles the game on this PC.", 640, by + 56, 13, 0x8C8C96, 255, 1);
    } else {
        double top = rows_top = fmax(y + 14, ROW_Y);
        for (int i = 0; i < nitems; i++) {
            double ry = top + i * (ROW_H + ROW_GAP), rx = 640 - ROW_W / 2;
            int on = i == sel;
            fill(rx, ry, ROW_W, ROW_H, on ? 0xC8102E : 0x24242C, on ? 255 : 235);
            if (!on && i == hover) fill(rx, ry, ROW_W, ROW_H, 0xFFFFFF, 18);
            text(on ? HD_BLACK_STYLE : 0, items[i].label, 640, ry + (ROW_H - 16) / 2, 16, on ? 0xFFFFFF : 0xD8D8E0, 255, 1);
        }
    }
    text(0, "Arrows / D-pad: choose    Enter / A: select    Esc / B: quit", 24, 760 - 34, 12, 0x7A7A84, 255, 0);
    text(0, "Jailbreak Recomp " RR_VERSION " for Linux - bring your own disc", 1280 - 24, 760 - 34, 12, 0x7A7A84, 255, 2);
}
static int hit_row(float mx, float my) {
    if (state == S_IMPORTING || state == S_BUILDING) return -1;
    double top = rows_top, lx = (mx - OX) / K, ly = (my - OY) / K;
    for (int i = 0; i < nitems; i++) { double ry = top + i * (ROW_H + ROW_GAP); if (lx >= 640 - ROW_W / 2 && lx < 640 + ROW_W / 2 && ly >= ry && ly < ry + ROW_H) return i; }
    return -1;
}

