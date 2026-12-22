// fps_meter.cpp - the "Show FPS" box of every recomp (framework.md 4.1): the same box as Crypt Killer's (engines/ps1-psxrecomp,
// runtime/src/host_frametime.c), painted by the same code. Copied from there with only its OpenGL part left out: the PS2 engine lays the
// painted picture over the game itself (window.cpp, menu_paint). Keep the painting the same in both engines.
#define PSX_FT_RASTER_TEST 1
void host_frametime_set_enabled(int on);
/* host_frametime.c - the "Show FPS" / "Show frame time" panel (framework 4.1).
 *
 * One rounded box in the top-left corner, drawn smooth (antialiased shapes and
 * a real font, no pixels showing): the frames per second the player sees in
 * large figures, the average frame time in milliseconds of the last half second and a line of the last 120 frame times with a soft
 * fill under it, over dashed guides at 16.7 and 33.3 ms (labelled).
 *
 * Measured once per presented frame (the game HUD layer, OpenGL). The box is
 * painted on the CPU into a small premultiplied RGBA image at the window's
 * pixel size (scale = window height / 1080), uploaded to a texture and drawn
 * 1:1 with its own tiny shader, blended over the picture. The font is the
 * system's (Segoe UI on Windows, read with stb_truetype); without one the
 * 5x7 figures below stand in. */

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#ifndef PSX_FT_RASTER_TEST
#include "psx_sdl.h"
#if defined(PSX_SDL3)
#include <SDL3/SDL_opengl.h>
#else
#include <SDL_opengl.h>
#endif
#endif
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <time.h>
#endif

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "host_stb_truetype.h"

static double now_ms(void) {
#if defined(_WIN32)
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
#endif
}

#define FT_N 120
static volatile int s_on, s_show_fps = 1, s_show_graph = 1;
/* The game's own frame time (framework.md 4.1): green while the game keeps its own pace (20 ms for a 50 Hz game, 50 ms for one that draws
 * 20 pictures a second), amber up to about twice that, red beyond; the guides of the graph are at 1x and 2x of it. 16.67 = 60 FPS. */
static float s_target_ms = 16.67f;
void host_frametime_set_target_ms(float ms) { s_target_ms = ms >= 5.f && ms <= 200.f ? ms : 16.67f; }
static float s_ms[FT_N];
static int s_head, s_count;
static double s_last, s_sec_start;
static int s_sec_frames;
static float s_fps, s_avg, s_worst, s_sec_worst;

void host_frametime_set_parts(int show_fps, int show_graph) {
    s_show_fps = show_fps ? 1 : 0;
    s_show_graph = show_graph ? 1 : 0;
    host_frametime_set_enabled(s_show_fps || s_show_graph);
}
void host_frametime_set_enabled(int on) {
    s_on = on ? 1 : 0;
    s_count = 0;
    s_last = 0.0;
    s_sec_start = 0.0;
    s_sec_frames = 0;
    s_fps = s_avg = s_worst = s_sec_worst = 0.0f;
}

/* ---- 5x7 font: rows top to bottom, 5 bits each (bit 4 = left) ---- */
static const unsigned char *glyph(char c) {
    static const unsigned char g[][7] = {
        {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14}, {14,17,1,2,4,8,31}, {31,2,4,2,1,17,14},
        {2,6,10,18,31,2,2},     {31,16,30,1,1,17,14}, {6,8,16,30,17,17,14}, {31,1,2,4,8,8,8},
        {14,17,17,14,17,17,14}, {14,17,17,15,1,2,12},
        {31,16,16,30,16,16,16}, /* F */ {30,17,17,30,16,16,16}, /* P */ {15,16,16,14,1,1,30}, /* S */
        {0,0,26,21,21,17,17},   /* m */ {0,0,14,16,14,1,30},    /* s */ {0,0,0,0,0,12,12},   /* . */
        {0,0,0,0,0,0,0},        /* space */
        {0,0,0,0,0,0,0},
        {17,27,21,21,17,17,17}, /* M */ {0,0,14,1,15,17,15},    /* a */ {0,0,17,10,4,10,17}, /* x */
    };
    if (c >= '0' && c <= '9') return g[c - '0'];
    switch (c) {
    case 'F': return g[10]; case 'P': return g[11]; case 'S': return g[12];
    case 'm': return g[13]; case 's': return g[14]; case '.': return g[15];
    case 'M': return g[18]; case 'a': return g[19]; case 'x': return g[20];
    default: return g[16];
    }
}


/* ---- Canvas: premultiplied RGBA floats, painted with coverage ---------------- */
typedef struct { float r, g, b, a; } Col;
typedef struct { int w, h; float *px; } Canvas;

static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static void put(Canvas *c, int x, int y, Col k, float cov) {
    if (x < 0 || y < 0 || x >= c->w || y >= c->h) return;
    const float a = k.a * cov;
    if (a <= 0.0f) return;
    float *p = c->px + 4 * (y * c->w + x);
    p[0] = k.r * a + p[0] * (1.0f - a);
    p[1] = k.g * a + p[1] * (1.0f - a);
    p[2] = k.b * a + p[2] * (1.0f - a);
    p[3] = a + p[3] * (1.0f - a);
}
/* Signed distance to a rounded box (negative inside). */
static float rrect_sd(float px, float py, float x, float y, float w, float h, float r) {
    const float cx = x + w * 0.5f, cy = y + h * 0.5f;
    const float qx = fabsf(px - cx) - (w * 0.5f - r), qy = fabsf(py - cy) - (h * 0.5f - r);
    const float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    const float in = (qx > qy ? qx : qy);
    return sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - r;
}
/* Fill (stroke < 0) or outline of width `stroke`; `top`/`bot` give a vertical gradient. */
static void rrect(Canvas *c, float x, float y, float w, float h, float r,
                  Col top, Col bot, float stroke) {
    const int x0 = (int)floorf(x) - 1, y0 = (int)floorf(y) - 1;
    const int x1 = (int)ceilf(x + w) + 1, y1 = (int)ceilf(y + h) + 1;
    for (int j = y0; j <= y1; ++j) {
        const float t = clampf(((float)j + 0.5f - y) / h, 0.f, 1.f);
        const Col k = { top.r + (bot.r - top.r) * t, top.g + (bot.g - top.g) * t,
                        top.b + (bot.b - top.b) * t, top.a + (bot.a - top.a) * t };
        for (int i = x0; i <= x1; ++i) {
            const float d = rrect_sd((float)i + 0.5f, (float)j + 0.5f, x, y, w, h, r);
            float cov = clampf(0.5f - d, 0.f, 1.f);
            if (stroke > 0.f) cov -= clampf(0.5f - (d + stroke), 0.f, 1.f);
            if (cov > 0.f) put(c, i, j, k, cov);
        }
    }
}
/* Soft shadow under a rounded box. */
static void shadow(Canvas *c, float x, float y, float w, float h, float r, float blur, float alpha) {
    for (int j = 0; j < c->h; ++j)
        for (int i = 0; i < c->w; ++i) {
            const float d = rrect_sd((float)i + 0.5f, (float)j + 0.5f, x, y, w, h, r);
            if (d >= blur) continue;
            const float t = d <= 0.f ? 1.f : 1.f - d / blur;
            const Col k = { 0, 0, 0, alpha };
            put(c, i, j, k, t * t);
        }
}
/* Antialiased segment (round caps) of half width hw. */
static void segment(Canvas *c, float ax, float ay, float bx, float by, float hw, Col k) {
    const int x0 = (int)floorf((ax < bx ? ax : bx) - hw - 1), x1 = (int)ceilf((ax > bx ? ax : bx) + hw + 1);
    const int y0 = (int)floorf((ay < by ? ay : by) - hw - 1), y1 = (int)ceilf((ay > by ? ay : by) + hw + 1);
    const float dx = bx - ax, dy = by - ay, ll = dx * dx + dy * dy;
    for (int j = y0; j <= y1; ++j)
        for (int i = x0; i <= x1; ++i) {
            const float px = (float)i + 0.5f - ax, py = (float)j + 0.5f - ay;
            const float t = ll > 0.f ? clampf((px * dx + py * dy) / ll, 0.f, 1.f) : 0.f;
            const float ex = px - dx * t, ey = py - dy * t;
            const float cov = clampf(hw + 0.5f - sqrtf(ex * ex + ey * ey), 0.f, 1.f);
            if (cov > 0.f) put(c, i, j, k, cov);
        }
}

/* ---- Text --------------------------------------------------------------------- */
enum { F_REG, F_BOLD, F_N };
static stbtt_fontinfo s_font[F_N];
static unsigned char *s_font_data[F_N];
static int s_font_ok[F_N], s_font_tried;

static unsigned char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = (n > 0 && n < 64L * 1024 * 1024) ? (unsigned char *)malloc((size_t)n) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    return b;
}
static void fonts_load(void) {
    if (s_font_tried) return;
    s_font_tried = 1;
    static const char *const reg[] = {
#if defined(_WIN32)
        "C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\arial.ttf", "C:\\Windows\\Fonts\\tahoma.ttf",
#elif defined(__APPLE__)
        "/System/Library/Fonts/Supplemental/Arial.ttf", "/Library/Fonts/Arial.ttf",
#else
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
#endif
        NULL };
    static const char *const bold[] = {
#if defined(_WIN32)
        "C:\\Windows\\Fonts\\seguisb.ttf", "C:\\Windows\\Fonts\\segoeuib.ttf", "C:\\Windows\\Fonts\\arialbd.ttf",
#elif defined(__APPLE__)
        "/System/Library/Fonts/Supplemental/Arial Bold.ttf", "/Library/Fonts/Arial Bold.ttf",
#else
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
#endif
        NULL };
    const char *const *lists[F_N] = { reg, bold };
    const char *env[F_N] = { getenv("PSX_HUD_FONT"), getenv("PSX_HUD_FONT_BOLD") };
    for (int f = 0; f < F_N; ++f) {
        if (env[f] && *env[f] && (s_font_data[f] = read_file(env[f])) &&
            stbtt_InitFont(&s_font[f], s_font_data[f], stbtt_GetFontOffsetForIndex(s_font_data[f], 0))) {
            s_font_ok[f] = 1;
            continue;
        }
        for (int i = 0; lists[f][i] && !s_font_ok[f]; ++i) {
            free(s_font_data[f]);
            s_font_data[f] = read_file(lists[f][i]);
            if (s_font_data[f] &&
                stbtt_InitFont(&s_font[f], s_font_data[f], stbtt_GetFontOffsetForIndex(s_font_data[f], 0)))
                s_font_ok[f] = 1;
        }
    }
    if (!s_font_ok[F_BOLD] && s_font_ok[F_REG]) {   /* one face is enough */
        s_font[F_BOLD] = s_font[F_REG];
        s_font_ok[F_BOLD] = 1;
    }
}

typedef struct { int font, cp, px; unsigned char *bmp; int w, h, xo, yo; float adv; } Glyph;
#define GC_MAX 192
static Glyph s_gc[GC_MAX];
static int s_gcn;
static void gc_clear(void) {
    for (int i = 0; i < s_gcn; ++i) stbtt_FreeBitmap(s_gc[i].bmp, NULL);
    s_gcn = 0;
}
static const Glyph *gc_get(int font, int cp, int px) {
    for (int i = 0; i < s_gcn; ++i)
        if (s_gc[i].font == font && s_gc[i].cp == cp && s_gc[i].px == px) return &s_gc[i];
    if (s_gcn >= GC_MAX) gc_clear();
    Glyph *g = &s_gc[s_gcn++];
    const float sc = stbtt_ScaleForPixelHeight(&s_font[font], (float)px);
    int adv = 0, lsb = 0;
    stbtt_GetCodepointHMetrics(&s_font[font], cp, &adv, &lsb);
    g->font = font; g->cp = cp; g->px = px;
    g->adv = (float)adv * sc;
    g->bmp = stbtt_GetCodepointBitmap(&s_font[font], sc, sc, cp, &g->w, &g->h, &g->xo, &g->yo);
    return g;
}
static int next_cp(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    int cp = *p++;
    if ((cp & 0xE0) == 0xC0 && (*p & 0xC0) == 0x80) cp = ((cp & 0x1F) << 6) | (*p++ & 0x3F);
    *s = (const char *)p;
    return cp;
}
/* Pixel fallback: the 5x7 figures in whole blocks of `k` pixels. */
static int fb_k(int px) { const int k = px / 9; return k < 1 ? 1 : k; }
static float text_w(int font, int px, const char *s) {
    float w = 0.f;
    if (!s_font_ok[font]) return (float)(strlen(s) * 6 * fb_k(px) - fb_k(px));
    while (*s) w += gc_get(font, next_cp(&s), px)->adv;
    return w;
}
/* Height of the figures above the baseline. */
static float cap_h(int font, int px) {
    if (!s_font_ok[font]) return (float)(7 * fb_k(px));
    return (float)(-gc_get(font, '0', px)->yo);
}
static float text(Canvas *c, int font, int px, float x, float base, const char *s, Col k) {
    const float x_start = x;
    if (!s_font_ok[font]) {
        const int b = fb_k(px);
        for (; *s; ++s) {
            const char ch = (*s & 0x80) ? 'a' : *s;
            if ((*s & 0xC0) == 0x80) continue;
            const unsigned char *g = glyph(ch);
            for (int row = 0; row < 7; ++row)
                for (int col = 0; col < 5; ++col)
                    if (g[row] & (16 >> col))
                        for (int yy = 0; yy < b; ++yy)
                            for (int xx = 0; xx < b; ++xx)
                                put(c, (int)x + col * b + xx, (int)base - 7 * b + row * b + yy, k, 1.f);
            x += 6 * b;
        }
        return x - x_start;
    }
    while (*s) {
        const Glyph *g = gc_get(font, next_cp(&s), px);
        const int gx = (int)floorf(x + 0.5f) + g->xo, gy = (int)floorf(base + 0.5f) + g->yo;
        for (int j = 0; j < g->h; ++j)
            for (int i = 0; i < g->w; ++i) {
                const unsigned char v = g->bmp[j * g->w + i];
                if (v) put(c, gx + i, gy + j, k, (float)v / 255.f);
            }
        x += g->adv;
    }
    return x - x_start;
}

/* ---- The panel ------------------------------------------------------------------ */
static const Col C_GOOD = { 0.40f, 0.90f, 0.58f, 1.f };
static const Col C_WARN = { 1.00f, 0.78f, 0.32f, 1.f };
static const Col C_BAD  = { 1.00f, 0.45f, 0.42f, 1.f };
static Col state_col(float ms) { return ms <= s_target_ms * 1.05f ? C_GOOD : (ms <= s_target_ms * 2.07f ? C_WARN : C_BAD); }
static Col with_a(Col k, float a) { k.a = a; return k; }

static Canvas s_cv;
static unsigned char *s_rgba;
static float s_scale_cached = -1.f;

/* Paints the panel for a window `win_h` pixels tall; returns the canvas, its
 * top-left (where it goes in the window) through ox/oy. */
static Canvas *paint(int win_h, int *ox, int *oy) {
    fonts_load();
    float s = (float)win_h / 1080.f;
    s = clampf(s, 0.75f, 4.f);
    if (s != s_scale_cached) { gc_clear(); s_scale_cached = s; }
    const int show_head = s_show_fps, show_graph = s_show_graph;

    const int big = (int)lroundf(21.f * s), med = (int)lroundf(12.5f * s), sml = (int)lroundf(10.f * s);
    const float pad = roundf(8.f * s), gapg = roundf(6.f * s), m = roundf(8.f * s);   /* m: shadow room */
    const float graph_w = roundf(124.f * s), graph_h = roundf(30.f * s);
    char lab1[8], lab2[8];
    snprintf(lab1, sizeof lab1, "%d", (int)s_target_ms);
    snprintf(lab2, sizeof lab2, "%d", (int)(2.f * s_target_ms));
    const float lab_w = text_w(F_REG, sml, lab2) + roundf(5.f * s);
    const float cap_big = cap_h(F_BOLD, big), cap_med = cap_h(F_BOLD, med), cap_sml = cap_h(F_REG, sml);

    char fps[16], ms[24];
    snprintf(fps, sizeof fps, "%.0f", s_fps > 999.0f ? 999.0f : s_fps);
    snprintf(ms, sizeof ms, "%.1f ms", s_avg);

    float head_h;
    float box_w;
    if (show_graph) {
        box_w = pad * 2 + graph_w + lab_w;
        head_h = show_head ? cap_big : cap_med;
    } else {
        box_w = pad * 2 + text_w(F_BOLD, big, "000") + roundf(4.f * s) + text_w(F_REG, sml, "FPS");
        head_h = cap_big;
    }
    const float box_h = pad + head_h + (show_graph ? gapg + graph_h : 0.f) + pad;
    const int cw = (int)ceilf(box_w + 2 * m), ch = (int)ceilf(box_h + 2 * m);
    if (cw != s_cv.w || ch != s_cv.h) {
        free(s_cv.px); free(s_rgba);
        s_cv.w = cw; s_cv.h = ch;
        s_cv.px = (float *)malloc(sizeof(float) * 4 * (size_t)cw * (size_t)ch);
        s_rgba = (unsigned char *)malloc(4 * (size_t)cw * (size_t)ch);
        if (!s_cv.px || !s_rgba) { s_cv.w = s_cv.h = 0; return NULL; }
    }
    memset(s_cv.px, 0, sizeof(float) * 4 * (size_t)cw * (size_t)ch);
    Canvas *c = &s_cv;

    /* Box: soft shadow, dark glass with a gentle gradient, thin light rim. */
    const float bx = m, by = m, r = roundf(7.f * s);
    shadow(c, bx, by + roundf(1.5f * s), box_w, box_h, r, roundf(6.f * s), 0.40f);
    const Col bg_top = { 0.115f, 0.120f, 0.160f, 0.90f }, bg_bot = { 0.060f, 0.064f, 0.090f, 0.90f };
    rrect(c, bx, by, box_w, box_h, r, bg_top, bg_bot, -1.f);
    const Col rim_t = { 1.f, 1.f, 1.f, 0.16f }, rim_b = { 1.f, 1.f, 1.f, 0.06f };
    rrect(c, bx, by, box_w, box_h, r, rim_t, rim_b, fmaxf(1.f, roundf(s)));

    const Col white = { 0.94f, 0.95f, 0.98f, 1.f }, grey = { 0.60f, 0.62f, 0.70f, 1.f };
    const float hx = bx + pad, hy = by + pad;
    const Col fcol = state_col(s_avg > 0.f ? s_avg : s_target_ms);
    if (show_head) {
        const float fw = text(c, F_BOLD, big, hx, hy + cap_big, fps, fcol);
        text(c, F_REG, sml, hx + fw + roundf(4.f * s), hy + cap_big, "FPS", grey);
    }
    if (show_graph) {
        const float rx = bx + box_w - pad;
        if (show_head) text(c, F_BOLD, med, rx - text_w(F_BOLD, med, ms), hy + head_h, ms, white);
        else text(c, F_BOLD, med, hx, hy + cap_med, ms, fcol);

        /* Graph well, dashed guides with their labels, soft fill, the line. */
        const float gx = hx, gy = hy + head_h + gapg, gw = graph_w, gh = graph_h;
        const float in = roundf(2.f * s), top_ms = 3.f * s_target_ms;
        const Col well = { 1.f, 1.f, 1.f, 0.045f };
        rrect(c, gx, gy, gw, gh, roundf(4.f * s), well, well, -1.f);
        const float lw = fmaxf(1.f, roundf(s));
        for (int g = 1; g <= 2; ++g) {
            const float ly = gy + gh - in - (gh - 2 * in) * (s_target_ms * (float)g) / top_ms;
            const Col guide = { 1.f, 1.f, 1.f, 0.16f };
            const float dash = roundf(3.f * s), skip = roundf(3.f * s);
            for (float x = gx + in; x < gx + gw - in; x += dash + skip) {
                const float x2 = fminf(x + dash, gx + gw - in);
                for (int yy = 0; yy < (int)lw; ++yy)
                    for (int xx = (int)x; xx < (int)x2; ++xx) put(c, xx, (int)ly + yy, guide, 1.f);
            }
            text(c, F_REG, sml, gx + gw + roundf(4.f * s), ly + lw * 0.5f + cap_sml * 0.5f,
                 g == 1 ? lab1 : lab2, grey);
        }
        if (s_count > 1) {
            const float step = (gw - 2 * in) / (float)(FT_N - 1);
            float px_[FT_N], py_[FT_N], pv[FT_N];
            for (int i = 0; i < s_count; ++i) {
                const float v0 = s_ms[(s_head - s_count + i + FT_N) % FT_N];
                const float v = v0 > top_ms ? top_ms : v0;
                px_[i] = gx + in + (float)(FT_N - s_count + i) * step;
                py_[i] = gy + gh - in - (gh - 2 * in) * v / top_ms;
                pv[i] = v0;
            }
            /* Fill under the line: fades from the line down to the floor. */
            const float floor_y = gy + gh - in;
            int seg_i = 0;
            for (int xx = (int)floorf(px_[0]); xx < (int)ceilf(px_[s_count - 1]); ++xx) {
                const float cx = (float)xx + 0.5f;
                while (seg_i + 2 < s_count && cx > px_[seg_i + 1]) ++seg_i;
                const float t = clampf((cx - px_[seg_i]) / (px_[seg_i + 1] - px_[seg_i]), 0.f, 1.f);
                const float ly = py_[seg_i] + (py_[seg_i + 1] - py_[seg_i]) * t;
                const Col k = state_col(pv[seg_i + 1]);
                for (int yy = (int)floorf(ly); yy < (int)floor_y; ++yy) {
                    const float f = 1.f - clampf(((float)yy + 0.5f - ly) / (floor_y - ly + 1.f), 0.f, 1.f);
                    const float cov = (yy == (int)floorf(ly)) ? 1.f - (ly - floorf(ly)) : 1.f;
                    put(c, xx, yy, with_a(k, 0.22f * f * f), cov);
                }
            }
            const float hw = 0.7f * fmaxf(1.f, s);
            for (int i = 0; i + 1 < s_count; ++i)
                segment(c, px_[i], py_[i], px_[i + 1], py_[i + 1], hw, state_col(pv[i + 1]));
        }
    }
    *ox = (int)lroundf(10.f * s - m);
    *oy = (int)lroundf(10.f * s - m);
    return c;
}

/* Premultiplied floats -> RGBA8. */
static void pack(const Canvas *c) {
    const size_t n = (size_t)c->w * (size_t)c->h;
    for (size_t i = 0; i < n; ++i)
        for (int k = 0; k < 4; ++k) {
            const float v = c->px[4 * i + k] * 255.f + 0.5f;
            s_rgba[4 * i + k] = (unsigned char)(v < 0.f ? 0.f : (v > 255.f ? 255.f : v));
        }
}

static void sample_frame(void) {
    const double now = now_ms();
    if (s_last > 0.0) {
        const float ms = (float)(now - s_last);
        if (ms < 250.0f) {   /* a pause (menu, loading) is not a frame */
            s_ms[s_head] = ms;
            s_head = (s_head + 1) % FT_N;
            if (s_count < FT_N) ++s_count;
            if (ms > s_sec_worst) s_sec_worst = ms;
            ++s_sec_frames;
        }
    }
    s_last = now;
    if (s_sec_start <= 0.0) s_sec_start = now;
    if (now - s_sec_start >= 500.0) {          /* the numbers refresh twice a second */
        const double span = now - s_sec_start;
        s_fps = (float)(s_sec_frames * 1000.0 / span);
        s_avg = s_sec_frames ? (float)(span / s_sec_frames) : 0.0f;
        s_worst = s_sec_worst;
        s_sec_start = now;
        s_sec_frames = 0;
        s_sec_worst = 0.0f;
    }
}

#ifdef PSX_FT_RASTER_TEST
/* Test hook: paint with given numbers and return the RGBA image. */
const unsigned char *fps_meter_paint(int win_h, int show_fps, int show_graph, float fps,
                                               float avg, float worst, const float *ms, int n,
                                               int *w, int *h) {
    s_show_fps = show_fps; s_show_graph = show_graph;
    s_fps = fps; s_avg = avg; s_worst = worst;
    s_count = 0; s_head = 0;
    for (int i = 0; i < n && i < FT_N; ++i) { s_ms[s_head] = ms[i]; s_head = (s_head + 1) % FT_N; ++s_count; }
    int ox, oy;
    Canvas *c = paint(win_h, &ox, &oy);
    if (!c) return NULL;
    pack(c);
    *w = c->w; *h = c->h;
    return s_rgba;
}
#endif
