/* display3.c
 *
 * Copyright (C) 2026 wolfSSL Inc.
 *
 * This file is part of wolfssl-examples.
 *
 * wolfssl-examples is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * wolfssl-examples is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1335, USA
 */

/*
 * Speedometer for the round IPS Display 3 Click (DISPLAY3=1).
 *
 * The panel is a 128 pixel circle with a flat bottom edge, so the benchmark
 * results are shown as a speedometer: a segmented gauge runs clockwise from
 * the bottom left to the bottom right, on a log scale, around the algorithm,
 * the result and its unit. The gap at the bottom holds the result counter
 * and the progress of the run.
 *
 * display.c calls in here for each frame of its animations. For a result a
 * ring pulses out from the centre, the number counts and the gauge sweeps
 * to the new value.
 *
 * Every frame is drawn into a frame buffer and sent whole, about 70 frames
 * per second. Everything that needs a square root or an arc tangent is
 * worked out once in display3_init().
 */

#include <stdint.h>
#include <string.h>
#include <math.h>

#include "display.h"
#include "lcd.h"

#define W LCD_WIDTH
#define H LCD_HEIGHT

/* ----- Geometry ----------------------------------------------------------- */

/* The centre of the panel's circle. Rows below LCD_HEIGHT do not exist. */
#define CX                  63.5f
#define CY                  63.5f
#define PANEL_R             64.0f

/* The gauge leaves GAUGE_GAP_DEG clear either side of straight down, where
 * the flat edge is. It is a wedge, thin at the low end and thick at the
 * high end. */
#define GAUGE_SEGS          35
#define GAUGE_GAP_DEG       40.0f
#define GAUGE_SWEEP_DEG     (360.0f - 2.0f * GAUGE_GAP_DEG)
#define GAUGE_R_OUT         62.0f
#define GAUGE_T_MIN         3.5f
#define GAUGE_T_MAX         8.0f
#define GAUGE_SEG_GAP       0.24f       /* fraction of a segment left dark */

/* Layout, top to bottom */
#define TEXT_CX             64
#define TITLE_Y             29
#define SUB_Y               39
#define BIG_Y               48
#define UNIT_Y              76
#define COUNT_Y             97
#define BAR_Y               108
#define BAR_X0              44
#define BAR_X1              84

/* Large digit cell */
#define BIG_W               16
#define BIG_H               24
#define BIG_ADV             18
#define BIG_DOT_ADV         8
#define BIG_STROKE          1.65f       /* half the stroke width */

/* ----- State -------------------------------------------------------------- */

static int      ready;
static uint16_t fb[W * H];

/* Distance of each pixel from the centre in quarter pixels, 255 outside the
 * panel. The pulse only depends on it, so each frame starts as a 256 entry
 * lookup. */
static uint8_t  rad_q[W * H];
static uint16_t rad_lut[256];

/* The pixels of the gauge: frame buffer index, segment and coverage */
typedef struct {
    uint16_t idx;
    uint8_t  seg;
    uint8_t  cov;
} ring_px_t;

#define RING_PX_MAX 2800
static ring_px_t ring_px[RING_PX_MAX];
static uint16_t  ring_px_count;

/* Large digits 0-9 and the decimal point, as coverage */
#define BIG_GLYPHS  11
#define BIG_DOT     10
static uint8_t big_glyph[BIG_GLYPHS][BIG_H][BIG_W];

static result_t      shown;         /* the result on the display */
static result_t      next;          /* the one it is changing to */
static unsigned long run_number;
static const char   *build_name;    /* what this build uses, NULL for none */
static unsigned      result_index;  /* results so far in this run */
static unsigned      result_total;  /* results in the last run of this build,
                                     * 0 if there has not been one */

/* The large digits are strokes through a grid of 5 x 9 points. Each digit is
 * one or two paths: a point count, with PATH_CLOSED added for a loop, then
 * that many x,y pairs. 0 ends the list. Corners are rounded unless SQ is
 * added to x, which keeps 2 and 5 from reading as Z and S. */
#define PATH_CLOSED 0x80
#define SQ          0x10
#define PATH_X(v)   ((v) & 0x0F)

static const uint8_t big_paths[10][20] = {
    { 4 | PATH_CLOSED, 0,0, 4,0, 4,8, 0,8, 0 },                     /* 0 */
    { 3, 1,2, 3|SQ,0, 3,8, 0 },                                     /* 1 */
    { 6, 0,0, 4,0, 4,4, 0|SQ,4, 0|SQ,8, 4,8, 0 },                   /* 2 */
    { 4, 0,0, 4,0, 4,8, 0,8, 2, 1,4, 4,4, 0 },                      /* 3 */
    { 3, 0,0, 0|SQ,5, 4,5, 2, 4,0, 4,8, 0 },                        /* 4 */
    { 6, 4,0, 0|SQ,0, 0|SQ,4, 4,4, 4,8, 0,8, 0 },                   /* 5 */
    { 6, 4,0, 0,0, 0,8, 4,8, 4,4, 0,4, 0 },                         /* 6 */
    { 3, 0,0, 4|SQ,0, 2,8, 0 },                                     /* 7 */
    { 4 | PATH_CLOSED, 0,0, 4,0, 4,8, 0,8, 2, 0,4, 4,4, 0 },        /* 8 */
    { 6, 4,4, 0,4, 0,0, 4,0, 4,8, 0,8, 0 }                          /* 9 */
};

/* ----- Tables ------------------------------------------------------------- */

static void init_tables(void)
{
    const float sweep_rad = GAUGE_SWEEP_DEG * 3.14159265f / 180.0f;
    int x;
    int y;

    ring_px_count = 0;
    for (y = 0; y < H; y++) {
        for (x = 0; x < W; x++) {
            float dx = (float)x - CX;
            float dy = (float)y - CY;
            float r  = sqrtf(dx * dx + dy * dy);
            float deg;
            float pos;
            float frac;
            float cov_r;
            float cov_a;
            float cov;
            int   seg;
            int   q;

            q = (int)(r * 4.0f + 0.5f);
            if (r > PANEL_R - 0.5f || q > 254) {
                q = 255;
            }
            rad_q[y * W + x] = (uint8_t)q;

            if (r > GAUGE_R_OUT + 1.0f ||
                    r < GAUGE_R_OUT - GAUGE_T_MAX - 1.0f) {
                continue;
            }

            /* Degrees clockwise from straight down */
            deg = atan2f(-dx, dy) * (180.0f / 3.14159265f);
            if (deg < 0.0f) {
                deg += 360.0f;
            }
            pos = (deg - GAUGE_GAP_DEG) / GAUGE_SWEEP_DEG;
            if (pos < 0.0f || pos >= 1.0f) {
                continue;
            }
            seg  = (int)(pos * (float)GAUGE_SEGS);
            frac = pos * (float)GAUGE_SEGS - (float)seg;

            /* Coverage across the wedge, then along the segment */
            cov_r = r - (GAUGE_R_OUT - (GAUGE_T_MIN +
                        (GAUGE_T_MAX - GAUGE_T_MIN) * pos));
            if (GAUGE_R_OUT - r < cov_r) {
                cov_r = GAUGE_R_OUT - r;
            }
            cov_a = frac - GAUGE_SEG_GAP / 2.0f;
            if (1.0f - GAUGE_SEG_GAP / 2.0f - frac < cov_a) {
                cov_a = 1.0f - GAUGE_SEG_GAP / 2.0f - frac;
            }
            cov_a *= r * sweep_rad / (float)GAUGE_SEGS;
            cov = clamp01(cov_r + 0.5f) * clamp01(cov_a + 0.5f);

            if (cov > 0.02f && ring_px_count < RING_PX_MAX) {
                ring_px[ring_px_count].idx = (uint16_t)(y * W + x);
                ring_px[ring_px_count].seg = (uint8_t)seg;
                ring_px[ring_px_count].cov = (uint8_t)(cov * 255.0f);
                ring_px_count++;
            }
        }
    }
}

/* Squared distance from p to the line segment a-b */
static float seg_dist2(float px, float py, float ax, float ay, float bx,
    float by)
{
    float vx = bx - ax;
    float vy = by - ay;
    float wx = px - ax;
    float wy = py - ay;
    float len2 = vx * vx + vy * vy;
    float t = 0.0f;

    if (len2 > 0.0f) {
        t = clamp01((wx * vx + wy * vy) / len2);
    }
    wx -= vx * t;
    wy -= vy * t;
    return wx * wx + wy * wy;
}

/* Draw the large digits. Every rounded corner of a path is replaced by a
 * curve, giving a list of points, and each pixel is then lit by how far it
 * is from the nearest line between them. */
#define BIG_PTS_MAX     48
#define BIG_CORNER      4.5f    /* pixels of each stroke taken by a corner */
#define BIG_CURVE_STEPS 4

static void init_big_glyphs(void)
{
    const float margin = BIG_STROKE + 0.5f;
    const float sx = ((float)BIG_W - 1.0f - 2.0f * margin) / 4.0f;
    const float sy = ((float)BIG_H - 1.0f - 2.0f * margin) / 8.0f;
    int d;

    memset(big_glyph, 0, sizeof(big_glyph));

    for (d = 0; d < 10; d++) {
        const uint8_t *p = big_paths[d];

        while (*p != 0) {
            float ptx[BIG_PTS_MAX];
            float pty[BIG_PTS_MAX];
            int   closed = (*p & PATH_CLOSED) != 0;
            int   n = *p & ~PATH_CLOSED;
            int   npts = 0;
            int   i;
            int   x;
            int   y;

            p++;
            for (i = 0; i < n; i++) {
                float cx = margin + (float)PATH_X(p[i * 2]) * sx;
                float cy = margin + (float)p[i * 2 + 1] * sy;
                int   ip = (i + n - 1) % n;
                int   in = (i + 1) % n;
                float ax;
                float ay;
                float bx;
                float by;
                float la;
                float lb;
                float ca;
                float cb;
                int   s;

                if ((p[i * 2] & SQ) != 0 ||
                        (!closed && (i == 0 || i == n - 1))) {
                    ptx[npts] = cx;
                    pty[npts] = cy;
                    npts++;
                    continue;
                }

                /* Start and end the curve part way along the two strokes
                 * that meet here, no further than half way */
                ax = margin + (float)PATH_X(p[ip * 2]) * sx - cx;
                ay = margin + (float)p[ip * 2 + 1] * sy - cy;
                bx = margin + (float)PATH_X(p[in * 2]) * sx - cx;
                by = margin + (float)p[in * 2 + 1] * sy - cy;
                la = sqrtf(ax * ax + ay * ay);
                lb = sqrtf(bx * bx + by * by);
                ca = (la / 2.0f < BIG_CORNER) ? la / 2.0f : BIG_CORNER;
                cb = (lb / 2.0f < BIG_CORNER) ? lb / 2.0f : BIG_CORNER;
                ax = cx + ax * ca / la;
                ay = cy + ay * ca / la;
                bx = cx + bx * cb / lb;
                by = cy + by * cb / lb;
                for (s = 0; s <= BIG_CURVE_STEPS; s++) {
                    float t = (float)s / (float)BIG_CURVE_STEPS;
                    float u = 1.0f - t;

                    ptx[npts] = u * u * ax + 2.0f * u * t * cx + t * t * bx;
                    pty[npts] = u * u * ay + 2.0f * u * t * cy + t * t * by;
                    npts++;
                }
            }
            if (closed) {
                ptx[npts] = ptx[0];
                pty[npts] = pty[0];
                npts++;
            }
            p += n * 2;

            for (y = 0; y < BIG_H; y++) {
                for (x = 0; x < BIG_W; x++) {
                    float best = 1.0e9f;
                    float cov;

                    for (i = 0; i + 1 < npts; i++) {
                        float d2 = seg_dist2((float)x, (float)y, ptx[i],
                            pty[i], ptx[i + 1], pty[i + 1]);

                        if (d2 < best) {
                            best = d2;
                        }
                    }
                    cov = clamp01(BIG_STROKE + 0.5f - sqrtf(best)) * 255.0f;
                    if ((uint8_t)cov > big_glyph[d][y][x]) {
                        big_glyph[d][y][x] = (uint8_t)cov;
                    }
                }
            }
        }
    }

    /* The decimal point sits on the baseline, in a narrower cell */
    {
        const float r  = BIG_STROKE + 0.45f;
        const float cx = ((float)BIG_DOT_ADV - 3.0f) / 2.0f;
        const float cy = (float)BIG_H - 1.0f - margin;
        int x;
        int y;

        for (y = 0; y < BIG_H; y++) {
            for (x = 0; x < BIG_W; x++) {
                float dx = (float)x - cx;
                float dy = (float)y - cy;

                big_glyph[BIG_DOT][y][x] = (uint8_t)(clamp01(r + 0.5f -
                    sqrtf(dx * dx + dy * dy)) * 255.0f);
            }
        }
    }
}

/* ----- Drawing ------------------------------------------------------------ */

/* Start a frame: black, with a pulse of the accent colour at pulse_r pixels
 * from the centre with strength 0..1 */
static void frame_begin(const theme_t *th, float pulse_r, float pulse_a)
{
    uint16_t accent = rgb(th->accent);
    uint32_t i;

    for (i = 0; i < 255; i++) {
        float    r = (float)i / 4.0f;
        float    a;
        uint16_t c = COL_BLACK;

        if (pulse_a > 0.0f) {
            /* A bright front with a glow trailing behind it */
            a = 1.0f - fabsf(r - pulse_r) / 3.0f;
            if (r < pulse_r && a < 0.30f * r / pulse_r) {
                a = 0.30f * r / pulse_r;
            }
            if (a > 0.0f) {
                c = blend565(c, accent, (uint32_t)(a * pulse_a * 255.0f));
            }
        }
        rad_lut[i] = c;
    }
    rad_lut[255] = COL_BLACK;

    for (i = 0; i < (uint32_t)W * H; i++) {
        fb[i] = rad_lut[rad_q[i]];
    }
}

/* The gauge filled to fill 0..1. hot 0..1 whitens the leading segment and
 * shimmer 0..1 runs a highlight along the lit segments. */
static void draw_gauge(const theme_t *th, float fill, float hot,
    float shimmer)
{
    uint16_t seg_col[GAUGE_SEGS];
    float    lit = clamp01(fill) * (float)GAUGE_SEGS;
    uint32_t i;
    int      s;

    for (s = 0; s < GAUGE_SEGS; s++) {
        float pos   = (float)s / (float)(GAUGE_SEGS - 1);
        float level = clamp01(lit - (float)s);
        float white = 0.0f;

        if (level > 0.0f) {
            /* The last lit segment is the leading one */
            if (lit - (float)s <= 1.0f) {
                white = hot;
            }
            if (shimmer > 0.0f && shimmer < 1.0f) {
                float d = fabsf((float)s - shimmer * (lit + 4.0f) + 2.0f);

                if (d < 3.0f && white < 0.6f * (1.0f - d / 3.0f)) {
                    white = 0.6f * (1.0f - d / 3.0f);
                }
            }
        }
        seg_col[s] = disp_gauge_colour(th, pos, 0.13f + 0.87f * level, white);
    }

    for (i = 0; i < ring_px_count; i++) {
        const ring_px_t *px = &ring_px[i];

        fb[px->idx] = blend565(fb[px->idx], seg_col[px->seg], px->cov);
    }
}

static int text_width(const char *s, int scale)
{
    int n = (int)strlen(s);

    return (n > 0) ? (n * FONT_ADV - 1) * scale : 0;
}

/* Text in the 5x7 font with its top left corner at x,y. Each character
 * takes its colour from cols[]: a string of digits which index pal[], cols
 * may be NULL to use pal[0] for them all. */
static void draw_text(int x, int y, const char *s, const char *cols,
    const uint16_t *pal, uint32_t alpha, int scale)
{
    if (alpha == 0) {
        return;
    }
    for (; *s != '\0'; s++, x += FONT_ADV * scale) {
        const uint8_t *g;
        uint16_t col = pal[(cols != NULL) ? (*cols++ - '0') : 0];
        int gx;
        int gy;

        if (*s < 32 || *s > 126) {
            continue;
        }
        g = disp_font5x7[*s - 32];
        for (gy = 0; gy < FONT_H * scale; gy++) {
            int     py = y + gy + FONT_DROP(*s) * scale;
            uint8_t row = g[gy / scale];

            if (py < 0 || py >= H) {
                continue;
            }
            for (gx = 0; gx < FONT_W * scale; gx++) {
                int px = x + gx;

                if ((row & (0x10u >> (gx / scale))) != 0 && px >= 0 &&
                        px < W) {
                    fb[py * W + px] = blend565(fb[py * W + px], col, alpha);
                }
            }
        }
    }
}

static void draw_text_c(int y, const char *s, uint16_t col, uint32_t alpha)
{
    draw_text(TEXT_CX - text_width(s, 1) / 2, y, s, NULL, &col, alpha, 1);
}

/* Cross-fade a line of text from one string to another as u goes 0..1, the
 * old one rising out and the new one rising in. Nothing moves if they are
 * the same. */
static void draw_text_change(int y, const char *from, const char *to,
    uint16_t col, float u)
{
    if (strcmp(from, to) == 0 || u >= 1.0f) {
        draw_text_c(y, to, col, 255);
    }
    else {
        draw_text_c(y - (int)(u * 4.0f), from, col,
            (uint32_t)((1.0f - u) * 255.0f));
        draw_text_c(y + 4 - (int)(u * 4.0f), to, col, (uint32_t)(u * 255.0f));
    }
}

/* A number in the large digits, centred, shading from top to bottom */
static void draw_big(int y, const char *s, uint16_t top, uint16_t bottom)
{
    const char *p;
    int width = -(BIG_ADV - BIG_W);
    int x;

    for (p = s; *p != '\0'; p++) {
        width += (*p == '.') ? BIG_DOT_ADV : BIG_ADV;
    }
    x = TEXT_CX - width / 2;

    for (p = s; *p != '\0'; p++) {
        int g = (*p == '.') ? BIG_DOT : (*p - '0');
        int gx;
        int gy;

        if (g < 0 || g >= BIG_GLYPHS) {
            continue;
        }
        for (gy = 0; gy < BIG_H; gy++) {
            uint16_t col = blend565(top, bottom,
                (uint32_t)(gy * 255 / (BIG_H - 1)));
            int py = y + gy;

            if (py < 0 || py >= H) {
                continue;
            }
            for (gx = 0; gx < BIG_W; gx++) {
                int     px = x + gx;
                uint8_t cov = big_glyph[g][gy][gx];

                if (cov != 0 && px >= 0 && px < W) {
                    fb[py * W + px] = blend565(fb[py * W + px], col, cov);
                }
            }
        }
        x += (*p == '.') ? BIG_DOT_ADV : BIG_ADV;
    }
}

/* The result counter and the progress of the run, in the gap at the bottom
 * of the gauge. The number of results in a run is known from the second run
 * on. */
static void draw_progress(const theme_t *th)
{
    uint16_t accent = rgb(th->accent);
    char     buf[24];
    char    *p;
    int      x;
    int      fill;

    if (result_index == 0) {
        return;
    }
    p = disp_put_uint(buf, result_index);
    if (result_total >= result_index) {
        *p++ = '/';
        disp_put_uint(p, result_total);
    }
    draw_text_c(COUNT_Y, buf, COL_GREY, 255);

    if (result_total >= result_index) {
        fill = BAR_X0 + (int)((BAR_X1 - BAR_X0) * result_index /
            result_total);
        for (x = BAR_X0; x < BAR_X1; x++) {
            uint16_t c = (x < fill) ? accent : blend565(COL_BLACK, accent, 50);

            fb[BAR_Y * W + x]       = c;
            fb[(BAR_Y + 1) * W + x] = c;
        }
    }
}

/* ----- Scenes ------------------------------------------------------------- */

/* The change from one result to the next, t 0..1. t = 1 is the frame that
 * stays up while the next benchmark runs. */
static void render_result(const result_t *from, const result_t *to, float t)
{
    const theme_t *th = &disp_themes[to->theme];
    uint16_t accent = rgb(th->accent);
    float    u_text  = clamp01(t / 0.30f);
    float    u_sweep = clamp01((t - 0.08f) / 0.72f);
    float    u_pulse = clamp01(t / 0.55f);
    float    value;
    char     num[12];

    if (from->unit == to->unit) {
        value = from->value + (to->value - from->value) * ease_out(u_sweep);
    }
    else {
        value = to->value * ease_out(u_sweep);
    }
    disp_format_value(value, num);

    frame_begin(th, 4.0f + 50.0f * ease_out(u_pulse),
        (1.0f - u_pulse) * (1.0f - u_pulse));
    draw_gauge(th,
        from->gauge + (to->gauge - from->gauge) * ease_out_back(u_sweep),
        0.35f + 0.65f * (1.0f - clamp01((t - 0.75f) / 0.25f)),
        clamp01((t - 0.25f) / 0.60f));

    draw_text_change(TITLE_Y, from->title, to->title, COL_WHITE, u_text);
    draw_text_change(SUB_Y, from->sub, to->sub, accent, u_text);
    draw_big(BIG_Y, num, COL_WHITE, blend565(COL_WHITE, accent, 110));
    draw_text_change(UNIT_Y, disp_unit_names[from->unit],
        disp_unit_names[to->unit], accent, u_text);
    draw_progress(th);
}

/* The start of a run: the gauge sweeps up and back like a dashboard being
 * switched on while the title fades in */
static void render_boot(float t)
{
    static const uint16_t pal[2] = { COL_WHITE, RGB565(0, 215, 255) };
    const theme_t *th = &disp_themes[THEME_SYM];
    uint16_t accent = rgb(th->accent);
    float    u = clamp01(t / 0.85f);
    float    sweep = (u < 0.5f) ? ease_out(u * 2.0f) :
                                  1.0f - ease_out((u - 0.5f) * 2.0f);
    uint32_t fade = (uint32_t)(clamp01(t / 0.35f) * 255.0f);
    char     buf[24];

    frame_begin(th, 4.0f + 50.0f * ease_out(clamp01(t / 0.5f)),
        (1.0f - clamp01(t / 0.5f)));
    draw_gauge(th, sweep, 1.0f, 0.0f);

    draw_text(TEXT_CX - text_width("wolfSSL", 2) / 2, 38, "wolfSSL",
        "0000111", pal, fade, 2);
    draw_text_c(58, "wolfCrypt", accent, fade);
    draw_text_c(68, "benchmark", accent, fade);
    if (build_name != NULL) {
        draw_text_c(82, build_name, COL_WHITE, fade);
    }

    memcpy(buf, "run ", 4);
    disp_put_uint(buf + 4, run_number);
    draw_text_c(COUNT_Y, buf, COL_GREY, fade);
}

/* The pause between runs: the number of results, a pulse every second and
 * the gauge running down to the next run */
static void render_idle(float t, uint32_t elapsed_ms)
{
    const theme_t *th = &disp_themes[THEME_PQ];
    uint16_t accent = rgb(th->accent);
    float    beat = (float)(elapsed_ms % 1000u) / 1000.0f;
    char     buf[24];

    frame_begin(th, 4.0f + 50.0f * ease_out(beat),
        (1.0f - beat) * (1.0f - beat) * 0.8f);
    draw_gauge(th, 1.0f - t, 0.5f, beat);

    memcpy(buf, "run ", 4);
    disp_put_uint(buf + 4, run_number);
    draw_text_c(TITLE_Y, buf, COL_WHITE, 255);
    draw_text_c(SUB_Y, "COMPLETE", accent, 255);
    disp_put_uint(buf, result_index);
    draw_big(BIG_Y, buf, COL_WHITE, blend565(COL_WHITE, accent, 110));
    draw_text_c(UNIT_Y, "results", accent, 255);
}

/* ----- API ---------------------------------------------------------------- */

void display3_init(void)
{
    if (lcd_init() != 0) {
        return;
    }
    init_tables();
    init_big_glyphs();

    /* Clear the panel before the backlight comes on */
    memset(fb, 0, sizeof(fb));
    lcd_present(fb);
    lcd_backlight(1);
    ready = 1;
}

void display3_run_start(unsigned long run, const char *build, unsigned total)
{
    run_number   = run;
    build_name   = build;
    result_total = total;
    result_index = 0;
    memset(&shown, 0, sizeof(shown));
    memset(&next, 0, sizeof(next));
}

void display3_boot(float t)
{
    if (!ready) {
        return;
    }
    render_boot(t);
    lcd_present(fb);
}

void display3_result(const result_t *r, unsigned index)
{
    shown = next;
    next = *r;
    result_index = index;
}

void display3_animate(float t)
{
    if (!ready) {
        return;
    }
    render_result(&shown, &next, t);
    lcd_present(fb);
}

void display3_idle(float t, uint32_t elapsed_ms)
{
    if (!ready) {
        return;
    }
    render_idle(t, elapsed_ms);
    lcd_present(fb);
}
