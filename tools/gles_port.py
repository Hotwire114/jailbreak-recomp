"""OpenGL ES 3.0 recipe (Android, PROGRESS-android.md): the GL renderer on phones.

Applied after gpu_presentation.py, to its output (gpu_presentation.c), and to main.cpp's
pacing copy (race_pacing.cpp), only when the build sets RR_GLES. Desktop builds never run
it, so Windows and Linux are unchanged.

What OpenGL ES 3.0 lacks, and what this does instead:
- GLSL 330 -> GLSL ES 300 with explicit precision; `noperspective` is dropped (PS1 screen
  vertices have w = 1, so plain interpolation is the same; PGXP 3D vertices are close).
- Dual-source blending (glBindFragDataLocationIndexed, SRC1_ALPHA): never used. A mixed
  solid / see-through batch takes two draws instead: colour, then the mask bit.
- BGRA uploads/readbacks, RGB readbacks, 16-bit integer (R16UI) readbacks: wrappers read or
  upload the formats ES always supports and convert on the CPU.
- glGetTexImage (debug dumps only): zero-filled. glClearDepth -> glClearDepthf.
- GL_FRAMEBUFFER_SRGB does not exist: treated as off.
- Context: OpenGL ES 3.0 instead of 3.3 core.
"""
import sys

GLSL_HDR = ('"#version 300 es\\n"\n'
            '    "precision highp float; precision highp int;\\n"\n'
            '    "precision highp sampler2D; precision highp usampler2D; precision highp isampler2D;\\n"\n'
            '    "#define noperspective\\n"\n')

WRAPPERS = r'''
/* ---- RR gles_port.py: OpenGL ES 3.0 stand-ins for desktop-only calls ---- */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#ifndef GL_RGBA_INTEGER
#define GL_RGBA_INTEGER 0x8D99
#endif
#ifndef GL_UNSIGNED_INT
#define GL_UNSIGNED_INT 0x1405
#endif
static void *rr_es_tmp(size_t n) {
    static _Thread_local void *buf; static _Thread_local size_t cap;   /* render + emulation threads */
    if (n > cap) { free(buf); buf = malloc(n); cap = buf ? n : 0; }
    return buf;
}
/* Pixel-store and pixel-buffer state kept here instead of asked for: every glGet is a round
 * trip to the driver (on phones with threaded drivers a stall). Per thread, as GL contexts are
 * (render and present threads). Every glPixelStorei and p_glBindBuffer in the renderer comes
 * through these (macros below); controls_screen.cpp's capture restores what it changes. */
static _Thread_local GLint rr_es_unpack_row, rr_es_pack_row, rr_es_pack_align = 4, rr_es_pack_pbo, rr_es_unpack_pbo;
static void rr_es_pixel_store(GLenum p, GLint v) {
    if (p == 0x0CF2) rr_es_unpack_row = v;
    else if (p == 0x0D02) rr_es_pack_row = v;
    else if (p == 0x0D05) rr_es_pack_align = v;
    glPixelStorei(p, v);
}
static void rr_es_note_buffer(GLenum t, GLuint b) {
    if (t == 0x88EB) rr_es_pack_pbo = (GLint)b;
    else if (t == 0x88EC) rr_es_unpack_pbo = (GLint)b;
}
static void rr_es_swap_rb(uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++, p += 4) { uint8_t t = p[0]; p[0] = p[2]; p[2] = t; }
}
/* Readbacks stall the CPU until the GPU drains (worst on phone GPUs): game.log gets a
 * "rr-gles:" line every 2 s while any happen (count, MB read, ms spent, which function asked),
 * only with RR_GLES_STATS=1. Found the debug display ring reading all of VRAM every frame (15 Dec). */
static unsigned long long rr_es_reads, rr_es_read_bytes, rr_es_read_ns, rr_es_read_next, rr_es_reads16, rr_es_reads16_fast, rr_es_read_px;
static unsigned long long rr_es_now_ns(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long long)t.tv_sec * 1000000000ull + (unsigned long long)t.tv_nsec;
}
/* Which renderer function asked for each readback (diagnostic, 15 Dec). */
static const char *rr_es_tag; static const char *rr_es_tags[8]; static unsigned rr_es_tag_n[8];
static void rr_es_read_note(unsigned long long t0, size_t bytes, int vram16, int fast, size_t px) {
    static int on = -1;   /* opt-in: RR_GLES_STATS=1 (rr-env.txt on a phone) */
    if (on < 0) { const char *e = getenv("RR_GLES_STATS"); on = e && *e == '1'; }
    if (!on) { rr_es_tag = 0; return; }
    { const char *t = rr_es_tag ? rr_es_tag : "other"; for (int i = 0; i < 8; i++) { if (!rr_es_tags[i]) rr_es_tags[i] = t; if (rr_es_tags[i] == t) { rr_es_tag_n[i]++; break; } } rr_es_tag = 0; }
    const unsigned long long t1 = rr_es_now_ns();
    __atomic_add_fetch(&rr_es_reads, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&rr_es_read_bytes, (unsigned long long)bytes, __ATOMIC_RELAXED);
    __atomic_add_fetch(&rr_es_read_ns, t1 - t0, __ATOMIC_RELAXED);
    __atomic_add_fetch(&rr_es_read_px, (unsigned long long)px, __ATOMIC_RELAXED);
    if (vram16) __atomic_add_fetch(&rr_es_reads16, 1, __ATOMIC_RELAXED);
    if (fast) __atomic_add_fetch(&rr_es_reads16_fast, 1, __ATOMIC_RELAXED);
    unsigned long long next = __atomic_load_n(&rr_es_read_next, __ATOMIC_RELAXED);
    if (!next) { __atomic_store_n(&rr_es_read_next, t1 + 2000000000ull, __ATOMIC_RELAXED); return; }
    if (t1 < next || !__atomic_compare_exchange_n(&rr_es_read_next, &next, t1 + 2000000000ull, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return;
    const unsigned long long n = __atomic_exchange_n(&rr_es_reads, 0, __ATOMIC_RELAXED),
        b = __atomic_exchange_n(&rr_es_read_bytes, 0, __ATOMIC_RELAXED), ns = __atomic_exchange_n(&rr_es_read_ns, 0, __ATOMIC_RELAXED);
    const unsigned long long v = __atomic_exchange_n(&rr_es_reads16, 0, __ATOMIC_RELAXED), f = __atomic_exchange_n(&rr_es_reads16_fast, 0, __ATOMIC_RELAXED),
        pxs = __atomic_exchange_n(&rr_es_read_px, 0, __ATOMIC_RELAXED);
    printf("rr-gles: %llu readbacks (%llu VRAM 16-bit, %llu of them direct), %llu px avg, %.1f MB, %.1f ms in the last 2 s\n",
           n, v, f, n ? pxs / n : 0, b / 1048576.0, ns / 1e6);
    for (int i = 0; i < 8 && rr_es_tags[i]; i++) if (rr_es_tag_n[i]) { printf("rr-gles:   from %s: %u\n", rr_es_tags[i], rr_es_tag_n[i]); rr_es_tag_n[i] = 0; }
    fflush(stdout);
}
static int rr_es_read_pixels_impl(GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, void *out);
static void rr_es_read_pixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, void *out) {
    const unsigned long long t0 = rr_es_now_ns();
    const int fast = rr_es_read_pixels_impl(x, y, w, h, fmt, type, out);
    if (w > 0 && h > 0) rr_es_read_note(t0, (size_t)w * h * (fast ? 2u : fmt == 0x8D94 ? 16u : 4u), fmt == 0x8D94, fast, (size_t)w * h);
}
/* Returns 1 when a VRAM (R16UI) read went straight through in the driver's own 2-byte format. */
static int rr_es_read_pixels_impl(GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, void *out) {
    if (w <= 0 || h <= 0) return 0;
    if (!((fmt == GL_BGRA || fmt == GL_RGB) && type == GL_UNSIGNED_BYTE) &&
        !(fmt == 0x8D94 /* RED_INTEGER */ && type == GL_UNSIGNED_SHORT)) {
        glReadPixels(x, y, w, h, fmt, type, out);
        return 0;
    }
    const GLint row = rr_es_pack_row, align = rr_es_pack_align, pbo = rr_es_pack_pbo;
    if (pbo) { glReadPixels(x, y, w, h, fmt, type, out); return 0; }   /* not used with these formats */
    const int integer = fmt == 0x8D94;
    /* ES 3.0 always allows RGBA_INTEGER/UNSIGNED_INT (16 bytes a pixel) for an R16UI target, and
     * also the driver's own second pair: on most phones RED_INTEGER/UNSIGNED_SHORT, the 2 bytes the
     * renderer wants. Asked once per thread (the R16UI VRAM target is the only integer one). */
    static _Thread_local int direct16 = -1;
    if (integer && direct16 < 0) {
        GLint f = 0, t = 0;
        glGetIntegerv(0x8B9B /* IMPLEMENTATION_COLOR_READ_FORMAT */, &f); glGetIntegerv(0x8B9A /* _TYPE */, &t);
        direct16 = f == 0x8D94 && t == GL_UNSIGNED_SHORT;
        printf("rr-gles: VRAM reads %s (driver read format 0x%X type 0x%X)\n", direct16 ? "direct, 2 bytes a pixel" : "through RGBA_INTEGER", f, t); fflush(stdout);
    }
    if (integer && direct16 == 1) { glReadPixels(x, y, w, h, fmt, type, out); return 1; }
    const size_t px = integer ? 16u : 4u;
    uint8_t *tmp = (uint8_t *)rr_es_tmp((size_t)w * h * px);
    if (!tmp) return 0;
    /* Rows outside the framebuffer are never written by glReadPixels: start from zero, as the
     * desktop path's fresh buffers do, not from the previous read's bytes (green top band). */
    memset(tmp, 0, (size_t)w * h * px);
    if (row) glPixelStorei(0x0D02, 0);
    if (align != 4) glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(x, y, w, h, integer ? GL_RGBA_INTEGER : GL_RGBA, integer ? GL_UNSIGNED_INT : GL_UNSIGNED_BYTE, tmp);
    if (row) glPixelStorei(0x0D02, row);
    if (align != 4) glPixelStorei(GL_PACK_ALIGNMENT, align);
    const size_t out_px = integer ? 2u : (fmt == GL_RGB ? 3u : 4u);
    size_t stride = (size_t)(row > 0 ? row : w) * out_px;
    if (align > 1) stride = (stride + (size_t)align - 1) / (size_t)align * (size_t)align;
    for (GLsizei r = 0; r < h; r++) {
        uint8_t *d = (uint8_t *)out + (size_t)r * stride;
        const uint8_t *s = tmp + (size_t)r * w * px;
        if (integer) {
            const uint32_t *s32 = (const uint32_t *)s;
            for (GLsizei c = 0; c < w; c++) ((uint16_t *)d)[c] = (uint16_t)s32[c * 4];
        } else if (fmt == GL_RGB) {
            for (GLsizei c = 0; c < w; c++) { d[c*3] = s[c*4]; d[c*3+1] = s[c*4+1]; d[c*3+2] = s[c*4+2]; }
        } else {
            memcpy(d, s, (size_t)w * 4u); rr_es_swap_rb(d, (size_t)w);
        }
    }
    return 0;
}
static const void *rr_es_rgba_from_bgra(GLsizei w, GLsizei h, const void *px) {
    if (!px) return NULL;
    const GLint row = rr_es_unpack_row;
    if (rr_es_unpack_pbo) return px;
    const size_t stride = (size_t)(row > 0 ? row : w) * 4u;
    uint8_t *tmp = (uint8_t *)rr_es_tmp((size_t)w * h * 4u);
    if (!tmp) return NULL;
    for (GLsizei r = 0; r < h; r++) {
        memcpy(tmp + (size_t)r * w * 4u, (const uint8_t *)px + (size_t)r * stride, (size_t)w * 4u);
        rr_es_swap_rb(tmp + (size_t)r * w * 4u, (size_t)w);
    }
    if (row) glPixelStorei(0x0CF2, 0);
    return tmp;
}
static void rr_es_tex_image(GLenum t, GLint l, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum fmt, GLenum type, const void *px) {
    if (fmt == GL_BGRA) {
        const GLint row = rr_es_unpack_row;
        glTexImage2D(t, l, GL_RGBA8, w, h, b, GL_RGBA, type, rr_es_rgba_from_bgra(w, h, px));
        if (row && !rr_es_unpack_pbo) glPixelStorei(0x0CF2, row);
        return;
    }
    if (ifmt == GL_RGBA && type == GL_UNSIGNED_BYTE) ifmt = GL_RGBA8;
    glTexImage2D(t, l, ifmt, w, h, b, fmt, type, px);
}
static void rr_es_tex_sub_image(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, const void *px) {
    if (fmt == GL_BGRA) {
        const GLint row = rr_es_unpack_row;
        glTexSubImage2D(t, l, x, y, w, h, GL_RGBA, type, rr_es_rgba_from_bgra(w, h, px));
        if (row && !rr_es_unpack_pbo) glPixelStorei(0x0CF2, row);
        return;
    }
    glTexSubImage2D(t, l, x, y, w, h, fmt, type, px);
}
static void rr_es_get_tex_image(GLenum t, GLint l, GLenum fmt, GLenum type, void *px) {
    (void)t; (void)l; (void)fmt; (void)type; (void)px;   /* debug dumps only: not on ES */
}
#define glReadPixels(x, y, w, h, f, t, p) (rr_es_tag = rr_es_tag ? rr_es_tag : __func__, rr_es_read_pixels(x, y, w, h, f, t, p))
#define glTexImage2D(a, b, c, d, e, f, g, h, i) rr_es_tex_image(a, b, c, d, e, f, g, h, i)
#define glTexSubImage2D(a, b, c, d, e, f, g, h, i) rr_es_tex_sub_image(a, b, c, d, e, f, g, h, i)
#define glGetTexImage(a, b, c, d, e) rr_es_get_tex_image(a, b, c, d, e)
#define glPixelStorei(p, v) rr_es_pixel_store(p, v)
#define p_glBindBuffer(t, b) (rr_es_note_buffer((t), (b)), (p_glBindBuffer)((t), (b)))
#if defined(__ANDROID__)
#define glClearDepth(d) glClearDepthf((GLfloat)(d))
#endif
/* ---- end gles_port.py ---- */
'''


def _sub(src, old, new, count=1):
    n = src.count(old)
    if (count == 'any' and n == 0) or (count != 'any' and n != count):
        raise RuntimeError(f'gles_port: expected {count} match(es) for {old[:70]!r}, found {n}')
    return src.replace(old, new)


def extend_renderer(src):
    # Phones: the GLES 3 headers. Desktop GL headers stay for the Linux ES test build.
    src = _sub(src,
        '#if defined(PSX_SDL3)\n#include <SDL3/SDL_opengl.h>\n#else\n#include <SDL_opengl.h>\n#endif\n',
        '#if defined(__ANDROID__)\n#include <GLES3/gl3.h>\n#include <GLES2/gl2ext.h>\n'
        '#ifndef APIENTRY\n#define APIENTRY GL_APIENTRY\n#endif\n'
        '#elif defined(PSX_SDL3)\n#include <SDL3/SDL_opengl.h>\n#else\n#include <SDL_opengl.h>\n#endif\n')
    # Wrappers go after the first block of GL enum fallbacks (they use GL_BGRA).
    src = _sub(src, '#ifndef GL_RGBA8\n#define GL_RGBA8 0x8058\n#endif\n',
               '#ifndef GL_RGBA8\n#define GL_RGBA8 0x8058\n#endif\n' + WRAPPERS)
    n = src.count('"#version 330\\n"')
    if n < 20:
        raise RuntimeError(f'gles_port: expected 20+ GLSL 330 headers, found {n}')
    src = _sub(src, '/* ---- GPU primitives ---', '#define ensure_cpu() (rr_es_tag = __func__, ensure_cpu())\n/* ---- GPU primitives ---')
    src = src.replace('"#version 330\\n"', GLSL_HDR)
    # No dual-source blending: optional entry point, never bound, one-draw path off.
    src = _sub(src, '    LOAD(p_glBindFragDataLocationIndexed, "glBindFragDataLocationIndexed");\n',
               '    p_glBindFragDataLocationIndexed = NULL;   /* RR gles_port: not on ES 3.0 */\n')
    src = _sub(src, '    if (dual_source) {\n        p_glBindFragDataLocationIndexed(p, 0, 0, "frag");',
               '    if (dual_source && p_glBindFragDataLocationIndexed) {\n        p_glBindFragDataLocationIndexed(p, 0, 0, "frag");')
    # Batch key 4 = solid and see-through shapes in one draw, in painter's order. On a PC that takes
    # dual-source blending. Phones do the same in two draws a batch, whatever its size (19 Dec):
    #   1. colour only, the shader's "how much of the picture behind stays" in the alpha output
    #      (u_semipass 3) as the blend factor: the same sum as the PC's, shape by shape in order;
    #   2. alpha only, no blending: the mask bit, last shape wins, as in one draw.
    # Neither reads what the other writes (mask checking is off for key 4). Before this each
    # see-through shape was drawn alone: hundreds of draws a frame in the menus, 15-30 FPS on a phone.
    src = _sub(src, '        p_glBlendFuncSeparate(GL_ONE, PSXGL_SRC1_ALPHA, GL_ONE, GL_ZERO);\n'
                    '        if (tb_mask) mask_stencil_ex(1, check); else glDisable(GL_STENCIL_TEST);\n'
                    '        p_glUniform1i(s_uSemipass, 0);\n'
                    '        glDrawArrays(GL_TRIANGLES, 0, nverts);\n',
                    '        p_glBlendFuncSeparate(GL_ONE, GL_SRC_ALPHA, GL_ONE, GL_ZERO);   /* RR gles_port: two draws */\n'
                    '        if (tb_mask) mask_stencil_ex(1, check); else glDisable(GL_STENCIL_TEST);\n'
                    '        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);\n'
                    '        p_glUniform1i(s_uSemipass, 3);\n'
                    '        glDrawArrays(GL_TRIANGLES, 0, nverts);\n'
                    '        glDisable(GL_BLEND);\n'
                    '        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);\n'
                    '        p_glUniform1i(s_uSemipass, 0);\n'
                    '        glDrawArrays(GL_TRIANGLES, 0, nverts);\n'
                    '        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);\n')
    src = _sub(src, '    "  blend_factor = vec4(0.0, 0.0, 0.0, dst_factor);\\n"\n',
                    '    "  blend_factor = vec4(0.0, 0.0, 0.0, dst_factor);\\n"\n'
                    '    "  if (u_semipass == 3) frag.a = dst_factor;\\n"   /* RR gles_port */\n')
    # With a depth test the second draw would meet the first one's depth: those keep the two-pass
    # way, each shape in its own blend mode, see-through ones alone.
    src = _sub(src, '        const int tdmode = pgxp_tri_depth_mode(semi);\n        if (tdmode) depth_before_tri();\n        int reason = -1;\n',
                    '        const int tdmode = pgxp_tri_depth_mode(semi);\n        if (tdmode) depth_before_tri();\n'
                    '        if (batch_semi == 4 && tdmode) { batch_semi = semi; isolate = semi >= 0; }   /* RR gles_port */\n'
                    '        int reason = -1;\n')
    src = _sub(src, 'out vec4 frag; out vec4 blend_factor;\\n', 'out vec4 frag; vec4 blend_factor;\\n')
    src = _sub(src, 'gfap(PSXGL_FRAMEBUFFER, GL_BACK_LEFT, ', 'gfap(PSXGL_FRAMEBUFFER, GL_BACK, ')   # ES name of the window's buffer
    src = _sub(src, 'glIsEnabled(0x8DB9); /* GL_FRAMEBUFFER_SRGB */', 'GL_FALSE; /* RR gles_port: no sRGB switch on ES */')
    return src


def extend_main(src):
    return _sub(src,
        '    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);\n    int major = 3, minor = 3;\n',
        '    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);   /* RR gles_port */\n'
        '    int major = 3, minor = 0;\n')


if __name__ == '__main__':
    kind, path = sys.argv[1], sys.argv[2]
    text = open(path, encoding='utf-8').read()
    text = extend_renderer(text) if kind == 'renderer' else extend_main(text)
    open(path, 'w', encoding='utf-8', newline='\n').write(text)
