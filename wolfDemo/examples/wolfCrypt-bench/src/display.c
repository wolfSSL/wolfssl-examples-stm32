/* display.c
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
 * Benchmark dashboard for the round IPS Display 3 Click (DISPLAY=1). With
 * DISPLAY2=1 it drives the results board on an IPS Display 2 Click as well,
 * see display2.c.
 *
 * The panel is a 128 pixel circle with a flat bottom edge, so the benchmark
 * results are shown as a speedometer: a segmented gauge runs clockwise from
 * the bottom left to the bottom right, on a log scale, around the algorithm,
 * the result and its unit. The gap at the bottom holds the result counter
 * and the progress of the run.
 *
 * display_putc() is fed every character of UART output. At the end of each
 * benchmark result line it animates from the previous result to the new one:
 * a ring pulses out from the centre, the number counts and the gauge sweeps
 * to the new value. It blocks until the animation is over, like the LED
 * bark that follows it, and nothing is drawn while a benchmark is being
 * timed, so the display does not affect the results.
 *
 * Every frame is drawn into a frame buffer and sent whole, about 70 frames
 * per second. Everything that needs a square root or an arc tangent is
 * worked out once in display_init().
 */

#include <stdint.h>
#include <string.h>
#include <math.h>

#include "board.h"
#include "display.h"
#include "lcd.h"

#define W LCD_WIDTH
#define H LCD_HEIGHT

/* Length of the animation for each result */
#ifndef DISPLAY_ANIM_MS
#define DISPLAY_ANIM_MS     650u
#endif
#define BOOT_ANIM_MS        1100u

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

/* ----- Colours ------------------------------------------------------------ */

const theme_t disp_themes[THEME_COUNT] = {
    /* Ciphers, hashes and MACs: ice */
    { {   0,  70, 255 }, {   0, 215, 255 }, { 190, 255, 235 },
      {   0, 215, 255 } },
    /* Public key: fire */
    { { 255,   0, 110 }, { 255, 130,   0 }, { 255, 235,  90 },
      { 255, 160,  30 } },
    /* Post-quantum: forest, dark green to light green */
    { {   0, 105,  45 }, {  40, 215, 105 }, { 205, 255, 170 },
      {  70, 240, 150 } }
};

const char * const disp_unit_names[] = { "", "MiB/s", "KiB/s", "ops/s" };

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
static unsigned long run_number;
static const char   *build_name;    /* what this build uses, NULL for none */
static unsigned      result_index;  /* results so far in this run */
static unsigned      result_total;  /* results in the last run of this build,
                                     * 0 if there has not been one */

/* What is kept of the last run of this build. With "make multi" it is in
 * memory that the reset between the builds leaves alone. */
#ifdef WOLFDEMO_BUILDS
_Static_assert(sizeof(disp_kept_t) <= BUILDS_KEEP_SIZE,
    "disp_kept_t does not fit in what a build keeps");
static disp_kept_t *kept;
#else
static disp_kept_t  kept_run;
static disp_kept_t *kept = &kept_run;
#endif

static char     line[200];
static unsigned line_len;

/* ----- Font --------------------------------------------------------------- */

const uint8_t disp_font5x7[95][FONT_H] = {
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },   /* space */
    { 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04 },   /* ! */
    { 0x0A, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00 },   /* " */
    { 0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A },   /* # */
    { 0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04 },   /* $ */
    { 0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03 },   /* % */
    { 0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D },   /* & */
    { 0x04, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00 },   /* ' */
    { 0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02 },   /* ( */
    { 0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08 },   /* ) */
    { 0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00 },   /* * */
    { 0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00 },   /* + */
    { 0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08 },   /* , */
    { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 },   /* - */
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C },   /* . */
    { 0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00 },   /* / */
    { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E },   /* 0 */
    { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E },   /* 1 */
    { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F },   /* 2 */
    { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E },   /* 3 */
    { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 },   /* 4 */
    { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E },   /* 5 */
    { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E },   /* 6 */
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 },   /* 7 */
    { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E },   /* 8 */
    { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C },   /* 9 */
    { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00 },   /* : */
    { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x04, 0x08 },   /* ; */
    { 0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02 },   /* < */
    { 0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00 },   /* = */
    { 0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08 },   /* > */
    { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04 },   /* ? */
    { 0x0E, 0x11, 0x01, 0x0D, 0x15, 0x15, 0x0E },   /* @ */
    { 0x0E, 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11 },   /* A */
    { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E },   /* B */
    { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E },   /* C */
    { 0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C },   /* D */
    { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F },   /* E */
    { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 },   /* F */
    { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F },   /* G */
    { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 },   /* H */
    { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E },   /* I */
    { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C },   /* J */
    { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 },   /* K */
    { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F },   /* L */
    { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 },   /* M */
    { 0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11 },   /* N */
    { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E },   /* O */
    { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 },   /* P */
    { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D },   /* Q */
    { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 },   /* R */
    { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E },   /* S */
    { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 },   /* T */
    { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E },   /* U */
    { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 },   /* V */
    { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A },   /* W */
    { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 },   /* X */
    { 0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04 },   /* Y */
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F },   /* Z */
    { 0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E },   /* [ */
    { 0x00, 0x10, 0x08, 0x04, 0x02, 0x01, 0x00 },   /* \ */
    { 0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E },   /* ] */
    { 0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00 },   /* ^ */
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F },   /* _ */
    { 0x08, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00 },   /* ` */
    { 0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F },   /* a */
    { 0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E },   /* b */
    { 0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E },   /* c */
    { 0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F },   /* d */
    { 0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E },   /* e */
    { 0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08 },   /* f */
    { 0x0F, 0x11, 0x11, 0x11, 0x0F, 0x01, 0x0E },   /* g */
    { 0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11 },   /* h */
    { 0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E },   /* i */
    { 0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C },   /* j */
    { 0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12 },   /* k */
    { 0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E },   /* l */
    { 0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11 },   /* m */
    { 0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11 },   /* n */
    { 0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E },   /* o */
    { 0x1E, 0x11, 0x11, 0x11, 0x1E, 0x10, 0x10 },   /* p */
    { 0x0F, 0x11, 0x11, 0x11, 0x0F, 0x01, 0x01 },   /* q */
    { 0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10 },   /* r */
    { 0x00, 0x00, 0x0E, 0x10, 0x0E, 0x01, 0x1E },   /* s */
    { 0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06 },   /* t */
    { 0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D },   /* u */
    { 0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04 },   /* v */
    { 0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A },   /* w */
    { 0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11 },   /* x */
    { 0x11, 0x11, 0x11, 0x11, 0x0F, 0x01, 0x0E },   /* y */
    { 0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F },   /* z */
    { 0x02, 0x04, 0x04, 0x08, 0x04, 0x04, 0x02 },   /* { */
    { 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 },   /* | */
    { 0x08, 0x04, 0x04, 0x02, 0x04, 0x04, 0x08 },   /* } */
    { 0x00, 0x00, 0x08, 0x15, 0x02, 0x00, 0x00 }    /* ~ */
};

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

/* ----- Helpers ------------------------------------------------------------ */

/* The gauge colour of a theme at pos 0..1, at brightness 0..1 with
 * white 0..1 mixed in */
uint16_t disp_gauge_colour(const theme_t *th, float pos, float bright,
    float white)
{
    const uint8_t *a;
    const uint8_t *b;
    uint8_t out[3];
    float   f;
    int     i;

    if (pos < 0.5f) {
        a = th->lo;
        b = th->mid;
        f = pos * 2.0f;
    }
    else {
        a = th->mid;
        b = th->hi;
        f = (pos - 0.5f) * 2.0f;
    }
    for (i = 0; i < 3; i++) {
        float v = (float)a[i] + ((float)b[i] - (float)a[i]) * f;

        v = v + (255.0f - v) * white;
        out[i] = (uint8_t)(v * bright);
    }
    return rgb(out);
}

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

char *disp_put_uint(char *p, unsigned long v)
{
    char tmp[12];
    int  n = 0;

    do {
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0 && n < (int)sizeof(tmp));
    while (n > 0) {
        *p++ = tmp[--n];
    }
    *p = '\0';
    return p;
}

void disp_format_value(float v, char *out)
{
    unsigned long scaled;
    int decimals = 3;
    int i;
    char digits[12];
    int  n;

    if (v < 0.0f) {
        v = 0.0f;
    }
    if (v >= 999.95f) {
        decimals = 0;
    }
    else if (v >= 99.995f) {
        decimals = 1;
    }
    else if (v >= 9.9995f) {
        decimals = 2;
    }
    for (i = 0; i < decimals; i++) {
        v *= 10.0f;
    }
    scaled = (unsigned long)(v + 0.5f);
    if (decimals == 0 && scaled > 9999u) {
        scaled = 9999u;
    }

    n = (int)(disp_put_uint(digits, scaled) - digits);
    /* Pad with zeros so that there is a digit before the point */
    while (n <= decimals) {
        memmove(digits + 1, digits, (size_t)n + 1);
        digits[0] = '0';
        n++;
    }
    for (i = 0; i < n; i++) {
        if (i == n - decimals) {
            *out++ = '.';
        }
        *out++ = digits[i];
    }
    *out = '\0';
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

static void animate_result(const result_t *to)
{
    uint32_t start = board_millis();
    float    t;

    do {
        uint32_t elapsed = board_millis() - start;

        t = (elapsed >= DISPLAY_ANIM_MS) ? 1.0f :
            (float)elapsed / (float)DISPLAY_ANIM_MS;
        render_result(&shown, to, t);
        lcd_present(fb);
#ifdef WOLFDEMO_DISPLAY2
        display2_animate(t);
#endif
    } while (t < 1.0f);

    shown = *to;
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

/* ----- Benchmark output --------------------------------------------------- */

static int is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static const char *skip_spaces(const char *p)
{
    while (*p == ' ') {
        p++;
    }
    return p;
}

static float parse_float(const char *p)
{
    float v = 0.0f;
    float scale = 0.1f;

    for (; is_digit(*p); p++) {
        v = v * 10.0f + (float)(*p - '0');
    }
    if (*p == '.') {
        for (p++; is_digit(*p); p++, scale *= 0.1f) {
            v += (float)(*p - '0') * scale;
        }
    }
    return v;
}

static void append(char *dst, size_t max, const char *src, size_t len)
{
    size_t n = strlen(dst);

    if (len > max - n) {
        len = max - n;
    }
    memcpy(dst + n, src, len);
    dst[n + len] = '\0';
}

static void upper(char *s)
{
    for (; *s != '\0'; s++) {
        if (*s >= 'a' && *s <= 'z') {
            *s = (char)(*s - 'a' + 'A');
        }
        else if (*s == '_' || *s == '-') {
            *s = ' ';
        }
    }
}

/* A cipher, hash or MAC, for example "AES-128-GCM-enc-no_AAD",
 * "GMAC ARM ASM" or "SHA-256" */
static void name_stream(const char *name, size_t len, result_t *r)
{
    const char *end = name + len;
    const char *p;
    const char *split = NULL;

    for (p = name; p < end; p++) {
        if (*p == ' ') {
            split = p;
            break;
        }
        if (end - p >= 4 && (p + 4 == end || p[4] == '-') &&
                (memcmp(p, "-enc", 4) == 0 || memcmp(p, "-dec", 4) == 0)) {
            append(r->title, TITLE_MAX, name, (size_t)(p - name));
            append(r->sub, SUB_MAX, (p[1] == 'e') ? "ENCRYPT" : "DECRYPT", 7);
            append(r->sub, SUB_MAX, p + 4, (size_t)(end - (p + 4)));
            upper(r->sub);
            return;
        }
    }
    if (split == NULL && len > TITLE_MAX) {
        /* Too long for one line, break it at the last dash */
        for (p = end - 1; p > name; p--) {
            if (*p == '-') {
                split = p;
                break;
            }
        }
    }
    if (split == NULL) {
        split = end;
    }
    append(r->title, TITLE_MAX, name, (size_t)(split - name));
    if (split < end) {
        append(r->sub, SUB_MAX, split + 1, (size_t)(end - (split + 1)));
        upper(r->sub);
    }
}

/* A public key operation, for example "RSA 2048 public",
 * "ECDSA [ SECP256R1] 256 sign" or "ML-KEM 512 128 key gen" */
static void name_ops(const char *name, size_t len, result_t *r)
{
    const char *tok[8];
    size_t      tlen[8];
    uint8_t     bracket[8];
    const char *end = name + len;
    const char *p = name;
    int in_bracket = 0;
    int n = 0;
    int nop = 1;
    int numbers = 0;
    int skip_number = 0;
    int joined;
    int i;

    while (p < end && n < 8) {
        while (p < end && (*p == ' ' || *p == '[' || *p == ']')) {
            if (*p != ' ') {
                in_bracket = (*p == '[');
            }
            p++;
        }
        if (p >= end) {
            break;
        }
        tok[n] = p;
        while (p < end && *p != ' ' && *p != '[' && *p != ']') {
            p++;
        }
        tlen[n] = (size_t)(p - tok[n]);
        bracket[n] = (uint8_t)in_bracket;
        n++;
    }
    if (n == 0) {
        return;
    }

    /* The operation is the last word, or the last two for "key gen" */
    if (n >= 3 && tlen[n - 2] == 3 && memcmp(tok[n - 2], "key", 3) == 0) {
        nop = 2;
    }
    if (n > nop) {
        for (i = n - nop; i < n; i++) {
            if (i > n - nop) {
                append(r->sub, SUB_MAX, " ", 1);
            }
            append(r->sub, SUB_MAX, tok[i], tlen[i]);
        }
        upper(r->sub);
        n -= nop;
    }

    /* "CURVE 25519" and "ED 448" read better as Curve25519 and Ed448 */
    joined = 1;
    if (tlen[0] == 5 && memcmp(tok[0], "CURVE", 5) == 0) {
        append(r->title, TITLE_MAX, "Curve", 5);
    }
    else if (tlen[0] == 2 && memcmp(tok[0], "ED", 2) == 0) {
        append(r->title, TITLE_MAX, "Ed", 2);
    }
    else {
        append(r->title, TITLE_MAX, tok[0], tlen[0]);
        joined = 0;
    }

    for (i = 1; i < n; i++) {
        if (bracket[i]) {
            /* A curve: SECP256R1 is P-256. The key size follows it. */
            append(r->title, TITLE_MAX, " ", 1);
            if (tlen[i] == 9 && memcmp(tok[i], "SECP", 4) == 0 &&
                    memcmp(tok[i] + 7, "R1", 2) == 0) {
                append(r->title, TITLE_MAX, "P-", 2);
                append(r->title, TITLE_MAX, tok[i] + 4, 3);
            }
            else {
                append(r->title, TITLE_MAX, tok[i], tlen[i]);
            }
            skip_number = 1;
            continue;
        }
        if (is_digit(tok[i][0]) && is_digit(tok[i][tlen[i] - 1])) {
            numbers++;
            /* Leave out the key size after a curve, the security strength
             * of ML-KEM and the RNG's reseed size */
            if (skip_number || (numbers == 2 && tlen[0] == 6 &&
                    memcmp(tok[0], "ML-KEM", 6) == 0) ||
                    (tlen[0] == 3 && memcmp(tok[0], "RNG", 3) == 0)) {
                skip_number = 0;
                continue;
            }
        }
        if (!joined) {
            append(r->title, TITLE_MAX, " ", 1);
        }
        append(r->title, TITLE_MAX, tok[i], tlen[i]);
        joined = 0;
    }
}

/* Where a result sits on the gauge: a log scale from 0.1 to 100 MiB/s or
 * from 1 to 3162 ops/s */
static float gauge_scale(float value, int unit)
{
    float v;

    if (value <= 0.0f) {
        return 0.0f;
    }
    if (unit == UNIT_OPS) {
        v = log10f(value) / 3.5f;
    }
    else {
        if (unit == UNIT_KIB) {
            value /= 1024.0f;
        }
        v = (log10f(value) + 1.0f) / 3.0f;
    }
    return clamp01(v);
}

/* Parse a line of benchmark output. Results look like
 *   AES-128-CBC-enc      11 MiB took 1.001 seconds,   11.073 MiB/s ...
 *   RSA  2048  public   218 ops took 1.008 sec, avg 4.624 ms, 216.270 ops/sec
 * Returns 1 and fills in r for a result, 0 for any other line. */
static int parse_result(const char *s, result_t *r)
{
    const char *took = strstr(s, " took ");
    const char *p;
    const char *unit;
    const char *rate;

    if (took == NULL) {
        return 0;
    }

    /* Before " took " is the name, a count and its unit */
    p = took;
    while (p > s && p[-1] == ' ') {
        p--;
    }
    while (p > s && p[-1] != ' ' && !is_digit(p[-1])) {
        p--;
    }
    unit = p;
    while (p > s && p[-1] == ' ') {
        p--;
    }
    if (p == s || !is_digit(p[-1])) {
        return 0;
    }
    while (p > s && is_digit(p[-1])) {
        p--;
    }
    while (p > s && p[-1] == ' ') {
        p--;
    }
    if (p == s) {
        return 0;
    }

    memset(r, 0, sizeof(*r));
    if (memcmp(unit, "ops", 3) == 0) {
        /* The rate is the number before "ops/sec" */
        rate = strstr(took, "ops/sec");
        if (rate == NULL) {
            return 0;
        }
        while (rate > took && rate[-1] == ' ') {
            rate--;
        }
        while (rate > took && (is_digit(rate[-1]) || rate[-1] == '.')) {
            rate--;
        }
        r->unit  = UNIT_OPS;
        r->value = parse_float(rate);
        name_ops(s, (size_t)(p - s), r);
        r->theme = (memcmp(r->title, "ML-", 3) == 0) ? THEME_PQ : THEME_PK;
    }
    else {
        /* The rate and its unit follow "seconds," */
        rate = strstr(took, "seconds,");
        if (rate == NULL) {
            return 0;
        }
        rate = skip_spaces(rate + 8);
        if (!is_digit(*rate)) {
            return 0;
        }
        r->value = parse_float(rate);
        while (is_digit(*rate) || *rate == '.') {
            rate++;
        }
        rate = skip_spaces(rate);
        if (*rate == 'K') {
            r->unit = UNIT_KIB;
        }
        else {
            r->unit = UNIT_MIB;
            if (*rate == 'G') {
                r->value *= 1024.0f;
            }
        }
        name_stream(s, (size_t)(p - s), r);
        r->theme = THEME_SYM;
    }
    r->gauge = gauge_scale(r->value, r->unit);

    /* With stack tracking the line ends "stack 384 bytes]" */
    p = strstr(took, "stack ");
    if (p != NULL && is_digit(p[6])) {
        for (p += 6; is_digit(*p); p++) {
            r->stack = r->stack * 10u + (uint32_t)(*p - '0');
        }
        r->has_stack = 1;
    }
    return 1;
}

/* ----- API ---------------------------------------------------------------- */

void display_init(void)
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
#ifdef WOLFDEMO_DISPLAY2
    display2_init();
#endif
#ifdef WOLFDEMO_BUILDS
    kept = builds_keep();
#endif
    ready = 1;
}

#ifdef WOLFDEMO_DISPLAY2
void display_info(const char *line1, const char *line2)
{
    display2_info(line1, line2);
}
#endif

void display_run_start(unsigned long run, const char *build)
{
    uint32_t start;
    float    t;

    if (!ready) {
        return;
    }
    result_total = kept->results;
    result_index = 0;
    run_number   = run;
    build_name   = build;
    line_len     = 0;
    memset(&shown, 0, sizeof(shown));
#ifdef WOLFDEMO_DISPLAY2
    display2_run_start(run, kept);
#endif

    start = board_millis();
    do {
        uint32_t elapsed = board_millis() - start;

        t = (elapsed >= BOOT_ANIM_MS) ? 1.0f :
            (float)elapsed / (float)BOOT_ANIM_MS;
        render_boot(t);
        lcd_present(fb);
#ifdef WOLFDEMO_DISPLAY2
        display2_boot(t);
#endif
    } while (t < 1.0f);
}

void display_putc(char c)
{
    result_t r;

    if (!ready) {
        return;
    }
    if (c != '\n') {
        if (c >= ' ' && line_len < sizeof(line) - 1) {
            line[line_len++] = c;
        }
        return;
    }
    line[line_len] = '\0';
    line_len = 0;

    if (parse_result(line, &r)) {
        result_index++;
#ifdef WOLFDEMO_DISPLAY2
        display2_result(&r, result_index);
#endif
        animate_result(&r);
    }
}

void display_idle(uint32_t ms)
{
    uint32_t start = board_millis();
    uint32_t elapsed;

    if (!ready) {
        while (board_millis() - start < ms) {
        }
        return;
    }
    /* The run is over: keep the size of it for the next one */
    if (result_index > 0) {
        kept->results = (uint16_t)result_index;
    }
#ifdef WOLFDEMO_DISPLAY2
    display2_idle_start(kept);
#endif
    do {
        elapsed = board_millis() - start;
        if (elapsed > ms) {
            elapsed = ms;
        }
        render_idle((float)elapsed / (float)ms, elapsed);
        lcd_present(fb);
#ifdef WOLFDEMO_DISPLAY2
        display2_idle((float)elapsed / (float)ms);
#endif
    } while (elapsed < ms);
}
