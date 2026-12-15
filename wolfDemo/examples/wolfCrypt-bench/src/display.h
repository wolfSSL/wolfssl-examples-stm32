/* display.h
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

/* What the benchmark displays share. display.c reads the benchmark output
 * and times the animations of display3.c, the speedometer on the IPS Display
 * 3 Click, and display2.c, the results board on the IPS Display 2 Click.
 * The functions the rest of the firmware calls are in board.h. */

#ifndef WOLFDEMO_DISPLAY_H
#define WOLFDEMO_DISPLAY_H

#include <stdint.h>

/* ----- Colours ------------------------------------------------------------ */

#define RGB565(r, g, b) \
    ((uint16_t)((((r) & 0xF8u) << 8) | (((g) & 0xFCu) << 3) | ((b) >> 3)))

#define COL_BLACK   RGB565(0, 0, 0)
#define COL_WHITE   RGB565(255, 255, 255)
#define COL_GREY    RGB565(130, 140, 150)

typedef struct {
    uint8_t lo[3];      /* gauge colour at the low end */
    uint8_t mid[3];
    uint8_t hi[3];      /* gauge colour at the high end */
    uint8_t accent[3];  /* labels, pulse */
} theme_t;

/* Ciphers, hashes and MACs, then public key, then post-quantum */
enum { THEME_SYM, THEME_PK, THEME_PQ, THEME_COUNT };

extern const theme_t disp_themes[THEME_COUNT];

/* ----- Result ------------------------------------------------------------- */

enum { UNIT_NONE, UNIT_MIB, UNIT_KIB, UNIT_OPS };

extern const char * const disp_unit_names[];

#define TITLE_MAX           13
#define SUB_MAX             15

typedef struct {
    char     title[TITLE_MAX + 1];
    char     sub[SUB_MAX + 1];
    float    value;
    float    gauge;     /* 0..1 */
    uint32_t stack;     /* peak stack use in bytes */
    uint8_t  has_stack; /* the benchmark reported the stack use */
    uint8_t  unit;
    uint8_t  theme;
} result_t;

/* ----- What is kept of a run ---------------------------------------------- */

#define KEPT_BARS           128     /* bars on the chart of the results board
                                     * at most */

/* What the displays keep of a run for the next run of the same build: how
 * many results there were and the chart of the results board. With "make
 * multi" the builds take turns, and each finds its own again. */
typedef struct {
    uint16_t results;               /* 0 if there has not been a run */
    uint8_t  bar_h[KEPT_BARS];      /* height of each bar, 0 for none */
    uint8_t  bar_theme[KEPT_BARS];
} disp_kept_t;

/* ----- Font --------------------------------------------------------------- */

#define FONT_W              5
#define FONT_H              7
#define FONT_ADV            6

/* 5x7 font for ASCII 32..126, one byte per row, bit 4 is the left column.
 * g, p, q and y are drawn FONT_DROP() rows lower. */
extern const uint8_t disp_font5x7[95][FONT_H];

#define FONT_DROP(c) \
    (((c) == 'g' || (c) == 'p' || (c) == 'q' || (c) == 'y') ? 2 : 0)

/* ----- Helpers ------------------------------------------------------------ */

static inline float clamp01(float v)
{
    if (v < 0.0f) {
        return 0.0f;
    }
    if (v > 1.0f) {
        return 1.0f;
    }
    return v;
}

static inline float ease_out(float u)
{
    float v = 1.0f - u;

    return 1.0f - v * v * v;
}

/* Like ease_out() but it goes a little past 1 before settling */
static inline float ease_out_back(float u)
{
    float v = u - 1.0f;

    return 1.0f + 2.2f * v * v * v + 1.2f * v * v;
}

/* Blend fg over bg, alpha 0..255 */
static inline uint16_t blend565(uint16_t bg, uint16_t fg, uint32_t alpha)
{
    uint32_t a = (alpha + 4u) >> 3;     /* 0..32 */
    uint32_t b = (bg | ((uint32_t)bg << 16)) & 0x07E0F81Fu;
    uint32_t f = (fg | ((uint32_t)fg << 16)) & 0x07E0F81Fu;

    b = (b + (((f - b) * a) >> 5)) & 0x07E0F81Fu;
    return (uint16_t)(b | (b >> 16));
}

static inline uint16_t rgb(const uint8_t *c)
{
    return RGB565(c[0], c[1], c[2]);
}

/* The gauge colour of a theme at pos 0..1, at brightness 0..1 with
 * white 0..1 mixed in */
uint16_t disp_gauge_colour(const theme_t *th, float pos, float bright,
    float white);

/* Write v in decimal at p, returns the end of it */
char *disp_put_uint(char *p, unsigned long v);

/* Four significant digits: 9.137, 17.85, 216.3 or 1049 */
void disp_format_value(float v, char *out);

/* ----- The displays ------------------------------------------------------- */

/* display.c calls these for the start of a run, for each result and then
 * for every frame of its animations. Every t is 0..1 and each animation
 * ends with a call at t = 1. */

#ifdef WOLFDEMO_DISPLAY3
/* The speedometer. build is the name of this build or NULL, and total is
 * the number of results in the last run of this build, 0 if there has not
 * been one. A call for a frame takes about 12 ms. */
void display3_init(void);
void display3_run_start(unsigned long run, const char *build, unsigned total);
void display3_boot(float t);
void display3_result(const result_t *r, unsigned index);
void display3_animate(float t);
void display3_idle(float t, uint32_t elapsed_ms);
#endif

#ifdef WOLFDEMO_DISPLAY2
/* The results board. last is what was kept of the last run of this build,
 * which the board shows the new run against and adds its chart to when the
 * run is over. */
void display2_init(void);
void display2_info(const char *line1, const char *line2);
void display2_run_start(unsigned long run, const disp_kept_t *last);
void display2_boot(float t);
void display2_result(const result_t *r, unsigned index);
void display2_animate(float t);
void display2_idle_start(disp_kept_t *last);
void display2_idle(float t);
#endif

#endif /* WOLFDEMO_DISPLAY_H */
