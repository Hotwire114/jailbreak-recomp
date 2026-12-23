/* On-screen touch pad for the Android build: a PlayStation pad drawn over the frame (in the side
 * bars a wide phone leaves around the 4:3 picture) and read as Player 1's buttons.
 *   rr_touch_buttons()  active-low PSX pad word of the buttons held now (0xFFFF = none);
 *                       rider_menu.cpp ANDs it into pad 1, like the PC mouse clicks.
 *   rr_touch_draw(win)  draws the pad; native_ui.cpp calls it just before each frame is shown.
 * Shown until a game controller is connected, so a phone player always sees how to play.
 * Android only. */
#include <SDL3/SDL.h>
#include <GLES3/gl3.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

enum { B_SELECT = 1 << 0, B_START = 1 << 3, B_UP = 1 << 4, B_RIGHT = 1 << 5, B_DOWN = 1 << 6, B_LEFT = 1 << 7,
       B_L2 = 1 << 8, B_R2 = 1 << 9, B_L1 = 1 << 10, B_R1 = 1 << 11,
       B_TRIANGLE = 1 << 12, B_CIRCLE = 1 << 13, B_CROSS = 1 << 14, B_SQUARE = 1 << 15 };

/* Shapes the shader draws: 1 cross 2 circle 3 square 4 triangle 5 d-pad 6 text. */
typedef struct { uint16_t bit; uint8_t shape; const char *text; float x, y, hx, hy; } Button;
#define NB 13
static Button s_btn[NB];
static int s_w, s_h;                        /* layout made for this window size (pixels) */

#define MAXF 10
static struct { SDL_FingerID id; float x, y; int on; } s_f[MAXF];
static SDL_Mutex *s_lock;
static uint16_t s_held;                     /* active-high bits held, for drawing */
static int s_shown = 1;
/* A tap shorter than a game frame still counts: buttons touched are kept for the next
 * two pad reads even if the finger has already lifted. */
static uint16_t s_latch; static int s_latch_reads;

static void layout(int w, int h) {
    if (w == s_w && h == s_h) return;
    float u = (float)(w < h ? w : h), r = 0.075f * u, d = 0.135f * u;
    float fx = w - 0.27f * u, fy = h - 0.29f * u;           /* face buttons, right */
    Button b[NB] = {
        { B_UP | B_DOWN | B_LEFT | B_RIGHT, 5, 0, 0.27f * u, h - 0.29f * u, 0.2f * u, 0.2f * u },
        { B_CROSS, 1, 0, fx, fy + d, r, r }, { B_CIRCLE, 2, 0, fx + d, fy, r, r },
        { B_SQUARE, 3, 0, fx - d, fy, r, r }, { B_TRIANGLE, 4, 0, fx, fy - d, r, r },
        { B_L1, 6, "L1", 0.15f * u, 0.11f * u, 0.11f * u, 0.055f * u },
        { B_L2, 6, "L2", 0.15f * u, 0.25f * u, 0.11f * u, 0.055f * u },
        { B_R1, 6, "R1", w - 0.15f * u, 0.11f * u, 0.11f * u, 0.055f * u },
        { B_R2, 6, "R2", w - 0.15f * u, 0.25f * u, 0.11f * u, 0.055f * u },
        { B_SELECT, 6, "SELECT", w * 0.5f - 0.15f * u, h - 0.06f * u, 0.12f * u, 0.04f * u },
        { B_START, 6, "START", w * 0.5f + 0.15f * u, h - 0.06f * u, 0.12f * u, 0.04f * u },
        { 0, 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0 },
    };
    memcpy(s_btn, b, sizeof b);
    s_w = w; s_h = h;
}

/* Bits one finger at (px,py) holds: the d-pad by direction (8-way), else the nearest button. */
static uint16_t hit(float px, float py) {
    const Button *dp = &s_btn[0];
    float dx = px - dp->x, dy = py - dp->y, rr = dp->hx;
    if (dx * dx + dy * dy < (1.5f * rr) * (1.5f * rr)) {
        uint16_t m = 0; float t = 0.3f * rr;
        if (dx > t) m |= B_RIGHT; if (dx < -t) m |= B_LEFT;
        if (dy > t) m |= B_DOWN;  if (dy < -t) m |= B_UP;
        return m;
    }
    uint16_t best = 0; float bd = 1e30f;
    for (int i = 1; i < NB && s_btn[i].bit; i++) {
        const Button *b = &s_btn[i];
        float ex = (px - b->x) / (b->hx * 1.3f), ey = (py - b->y) / (b->hy * 1.6f), e = ex * ex + ey * ey;
        if (e < 1.f && e < bd) { bd = e; best = b->bit; }
    }
    return best;
}

static bool SDLCALL on_event(void *ud, SDL_Event *e) {
    (void)ud;
    if (e->type == SDL_EVENT_GAMEPAD_ADDED) s_shown = 0;
    if (e->type == SDL_EVENT_GAMEPAD_REMOVED) s_shown = !SDL_HasGamepad();
    if (e->type != SDL_EVENT_FINGER_DOWN && e->type != SDL_EVENT_FINGER_MOTION &&
        e->type != SDL_EVENT_FINGER_UP && e->type != SDL_EVENT_FINGER_CANCELED) return true;
    SDL_LockMutex(s_lock);
    int k = -1, free_slot = -1;
    for (int i = 0; i < MAXF; i++) {
        if (s_f[i].on && s_f[i].id == e->tfinger.fingerID) k = i;
        if (!s_f[i].on && free_slot < 0) free_slot = i;
    }
    if (e->type == SDL_EVENT_FINGER_UP || e->type == SDL_EVENT_FINGER_CANCELED) { if (k >= 0) s_f[k].on = 0; }
    else {
        if (k < 0) k = free_slot;
        if (k >= 0) { s_f[k].id = e->tfinger.fingerID; s_f[k].x = e->tfinger.x; s_f[k].y = e->tfinger.y; s_f[k].on = 1; }
        if (k >= 0 && s_w) { uint16_t b = hit(e->tfinger.x * s_w, e->tfinger.y * s_h); if (b) { s_latch |= b; s_latch_reads = 2; } }
    }
    SDL_UnlockMutex(s_lock);
    return true;
}

static void touch_init(void) {
    static int done;
    if (done) return;
    done = 1;
    s_lock = SDL_CreateMutex();
    /* Touches stay touches: no made-up mouse clicks on menu items under the buttons. */
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_AddEventWatch(on_event, NULL);
}

uint16_t rr_touch_buttons(void) {
    if (!s_lock || !s_w || !s_shown) return 0xFFFF;
    uint16_t m = 0;
    SDL_LockMutex(s_lock);
    for (int i = 0; i < MAXF; i++) if (s_f[i].on) m |= hit(s_f[i].x * s_w, s_f[i].y * s_h);
    if (s_latch_reads > 0) { m |= s_latch; if (--s_latch_reads == 0) s_latch = 0; }
    SDL_UnlockMutex(s_lock);
    s_held = m;
    return (uint16_t)~m;
}

/* ---- drawing: one quad per button, the shape worked out in the fragment shader ---- */
static const char *VS =
    "#version 300 es\n"
    "uniform vec4 u_rect; uniform vec2 u_view; out vec2 v_p;\n"
    "void main(){ vec2 c = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0;\n"
    "  v_p = c * (u_rect.zw + 3.0);\n"
    "  vec2 px = u_rect.xy + v_p;\n"
    "  gl_Position = vec4(px.x / u_view.x * 2.0 - 1.0, 1.0 - px.y / u_view.y * 2.0, 0.0, 1.0); }\n";
static const char *FS =
    "#version 300 es\nprecision highp float; precision highp int;\n"
    "uniform vec4 u_rect; uniform int u_shape; uniform int u_held; uniform int u_text[6]; uniform int u_len;\n"
    "in vec2 v_p; out vec4 frag;\n"
    "float seg(vec2 p, vec2 a, vec2 b){ vec2 pa=p-a, ba=b-a; return length(pa-ba*clamp(dot(pa,ba)/dot(ba,ba),0.0,1.0)); }\n"
    "float box(vec2 p, vec2 h, float r){ vec2 q=abs(p)-h+r; return length(max(q,0.0))+min(max(q.x,q.y),0.0)-r; }\n"
    "float tri(vec2 p, float s){ vec2 a=vec2(0.0,-s), b=vec2(0.87*s,0.5*s), c=vec2(-0.87*s,0.5*s);\n"
    "  return min(min(seg(p,a,b),seg(p,b,c)),seg(p,c,a)); }\n"
    "float glyph(int g, vec2 q){ ivec2 c=ivec2(floor(q)); if(c.x<0||c.x>4||c.y<0||c.y>4) return 0.0;\n"
    "  return float((g >> (24 - c.y*5 - c.x)) & 1); }\n"
    "void main(){\n"
    "  vec2 h = u_rect.zw; float r = min(h.x,h.y); float aa = 1.0;\n"
    "  float body = box(v_p, h, r);\n"
    "  float held = u_held != 0 ? 1.0 : 0.0;\n"
    "  vec4 col = vec4(0.0);\n"
    "  float fill = 1.0 - smoothstep(-aa, aa, body);\n"
    "  col = vec4(vec3(0.05), (0.28 + 0.25*held) * fill);\n"
    "  float ring = 1.0 - smoothstep(0.0, 2.0*aa, abs(body + 1.5) - 1.5);\n"
    "  col = mix(col, vec4(vec3(1.0), 0.55 + 0.4*held), ring);\n"
    "  float ic = 1e9; float lw = max(2.0, r*0.09);\n"
    "  vec3 ink = vec3(1.0);\n"
    "  if (u_shape == 1) { float s=r*0.42; ic = min(seg(v_p,vec2(-s),vec2(s)), seg(v_p,vec2(-s,s),vec2(s,-s))) - lw; ink=vec3(0.55,0.7,1.0); }\n"
    "  if (u_shape == 2) { ic = abs(length(v_p) - r*0.42) - lw; ink=vec3(1.0,0.45,0.45); }\n"
    "  if (u_shape == 3) { ic = abs(box(v_p, vec2(r*0.38), 0.0)) - lw; ink=vec3(1.0,0.6,0.85); }\n"
    "  if (u_shape == 4) { ic = tri(v_p + vec2(0.0, r*0.08), r*0.5) - lw; ink=vec3(0.4,0.95,0.75); }\n"
    "  if (u_shape == 5) {\n"
    "    float a = 1e9; float s = r*0.16;\n"
    "    for (int k=0;k<4;k++){ vec2 d = k==0?vec2(0,-1):k==1?vec2(1,0):k==2?vec2(0,1):vec2(-1,0);\n"
    "      int bit = k==0?16:k==1?32:k==2?64:128; vec2 t=vec2(-d.y,d.x); vec2 c=d*r*0.62;\n"
    "      vec2 q=v_p-c; float e = max(max(dot(q,-d)-s*0.6, dot(q, normalize(d*0.5+t))-s*0.55), dot(q, normalize(d*0.5-t))-s*0.55);\n"
    "      float on = (u_held & bit) != 0 ? 1.0 : 0.0;\n"
    "      col = mix(col, vec4(vec3(1.0), 0.6+0.4*on), 1.0 - smoothstep(-aa, aa, e)); }\n"
    "  }\n"
    "  if (u_shape == 6) { float units = float(u_len)*6.0 - 1.0;\n"
    "    float ch = min(h.y*0.9, (h.x*2.0 - h.y*1.2) / units * 5.0); float tw = units*ch/5.0;\n"
    "    vec2 q = (v_p + vec2(tw*0.5, ch*0.5)) / (ch/5.0); int i = int(floor(q.x/6.0));\n"
    "    if (i >= 0 && i < u_len && glyph(u_text[i], vec2(q.x - float(i)*6.0, q.y)) > 0.5) ic = -1.0; }\n"
    "  col = mix(col, vec4(ink, 0.75 + 0.25*held), 1.0 - smoothstep(-aa, aa, ic));\n"
    "  frag = col; }\n";

static int glyph_bits(char c) {   /* 5x5 letters, top row in bits 24..20 */
    switch (c) {
    case 'L': return 0x108421F;  /* 10000 10000 10000 10000 11111 */
    case 'R': return 0x1E8FA51;  /* 11110 10001 11110 10010 10001 */
    case '1': return 0x046108E;  /* 00100 01100 00100 00100 01110 */
    case '2': return 0x1E0BA1F;  /* 11110 00001 01110 10000 11111 */
    case 'S': return 0x0F8383E;  /* 01111 10000 01110 00001 11110 */
    case 'T': return 0x1F21084;  /* 11111 00100 00100 00100 00100 */
    case 'A': return 0x0E8FE31;  /* 01110 10001 11111 10001 10001 */
    case 'E': return 0x1F87A1F;  /* 11111 10000 11110 10000 11111 */
    case 'C': return 0x0F8420F;  /* 01111 10000 10000 10000 01111 */
    default:  return 0;
    }
}

static GLuint s_prog, s_vao;
static GLint u_rect, u_view, u_shape, u_held, u_text, u_len;

static GLuint compile(GLenum t, const char *src) {
    GLuint s = glCreateShader(t);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[1024]; glGetShaderInfoLog(s, sizeof log, NULL, log); SDL_Log("rr touch shader: %s", log); }
    return s;
}

void rr_touch_draw(SDL_Window *win) {
    touch_init();
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(win, &w, &h);
    if (w <= 0 || h <= 0) return;
    layout(w, h);
    if (!s_shown) return;
    if (!s_prog) {
        s_prog = glCreateProgram();
        glAttachShader(s_prog, compile(GL_VERTEX_SHADER, VS));
        glAttachShader(s_prog, compile(GL_FRAGMENT_SHADER, FS));
        glLinkProgram(s_prog);
        GLint ok = 0; glGetProgramiv(s_prog, GL_LINK_STATUS, &ok);
        if (!ok) { SDL_Log("rr touch: shader link failed"); return; }
        u_rect = glGetUniformLocation(s_prog, "u_rect"); u_view = glGetUniformLocation(s_prog, "u_view");
        u_shape = glGetUniformLocation(s_prog, "u_shape"); u_held = glGetUniformLocation(s_prog, "u_held");
        u_text = glGetUniformLocation(s_prog, "u_text"); u_len = glGetUniformLocation(s_prog, "u_len");
        glGenVertexArrays(1, &s_vao);
    }
    /* No state queries (each one is a round trip to the driver, and on threaded phone drivers a
     * stall): like the renderer's own overlays (gl_draw_osd_image) set what we need and leave
     * blending off, program and vertex array 0. The renderer sets all of these before it draws. */
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glViewport(0, 0, w, h);
    glDisable(GL_DEPTH_TEST); glDisable(GL_SCISSOR_TEST); glDisable(GL_STENCIL_TEST);
    glEnable(GL_BLEND); glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glUseProgram(s_prog); glBindVertexArray(s_vao);
    glUniform2f(u_view, (float)w, (float)h);
    uint16_t held = s_held;
    for (int i = 0; i < NB && s_btn[i].bit; i++) {
        const Button *b = &s_btn[i];
        glUniform4f(u_rect, b->x, b->y, b->hx, b->hy);
        glUniform1i(u_shape, b->shape);
        glUniform1i(u_held, b->shape == 5 ? (held & b->bit) : (held & b->bit) != 0);
        int t[6] = { 0 }, n = 0;
        for (const char *c = b->text; c && *c && n < 6; c++) t[n++] = glyph_bits(*c);
        glUniform1iv(u_text, 6, t); glUniform1i(u_len, n);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glDisable(GL_BLEND);
    glUseProgram(0); glBindVertexArray(0);
}
