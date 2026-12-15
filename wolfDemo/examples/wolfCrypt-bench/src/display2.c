/* display2.c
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
 * Results board for the square IPS Display 2 Click (DISPLAY2=1).
 *
 * The speedometer on the round display (display3.c) shows the result that
 * has just been measured. This one keeps the rest of the run in view, with
 * or without it, top to bottom:
 *
 *   - what is running: the MCU, its clock and the wolfSSL build
 *   - a chart with a bar for every result of the run, on the same log scale
 *     as the speedometer, over the bars of the run before
 *   - the last four results, with the peak stack use of each
 *   - the run number and how far through the run it is
 *
 * display.c calls in here from its own animations, so this draws at the same
 * moments: after a result has been measured and before the next benchmark is
 * timed. A frame of this panel takes 46 ms to send, so the frame buffer is
 * kept and only what changed is sent: a few columns of the chart or the bar
 * of the newest result take well under a millisecond. The list is the
 * exception, it is sent on every other frame of the animation while it
 * scrolls, 20 ms each time.
 */

#include <stdint.h>
#include <string.h>

#include "board.h"
#include "display.h"
#include "lcd.h"

#define W LCD2_WIDTH
#define H LCD2_HEIGHT

/* ----- Layout ------------------------------------------------------------- */

#define MARGIN              8
#define RIGHT               (W - MARGIN)

/* Header: the logo, two lines about the build and a rule under them */
#define LOGO_Y              6
#define INFO_Y1             6
#define INFO_Y2             16
#define INFO_MAX            23
#define RULE_Y              27

/* Chart: what the bars are, the bars and a base line under them */
#define LABEL_Y             32
#define LABEL_H             9
#define CH_X0               6
#define CH_W                228
#define CH_Y0               42
#define CH_H                54
#define CH_BASE_H           2
#define CH_MAX              KEPT_BARS   /* bars at most */
#define CH_DEFAULT          114     /* bars before the length of a run is
                                     * known, two pixels each */
#define CH_BAR_MIN          2       /* height of the smallest bar */

/* List: each row is the name and the result in the large font, with the
 * operation, the stack use and the unit under them, then a bar */
#define LIST_Y              100
#define LIST_ROWS           4
#define ROW_H               28
#define LIST_H              (LIST_ROWS * ROW_H)
#define ROW_TITLE_Y         2
#define ROW_SUB_Y           18
#define ROW_BAR_Y           26
#define ROW_BAR_H           2
#define BAR_W               (W - 2 * MARGIN)
#define STACK_RIGHT         (RIGHT - 5 * FONT_ADV - 8)

/* Footer: progress of the run, the run number and the result counter */
#define PROG_Y              216
#define PROG_H              3
#define FOOT_Y              223

/* The large font is the 5x7 font doubled */
#define FONT2_W             (2 * FONT_W)
#define FONT2_H             (2 * FONT_H)

/* Part of a result's animation the list takes to scroll */
#define SCROLL_PART         0.38f

#define COL_TEXT_DIM        RGB565(150, 160, 172)
#define COL_DETAIL_DIM      RGB565(84, 92, 102)
#define COL_RULE            RGB565(36, 48, 62)
#define COL_CYAN            RGB565(0, 215, 255)

static const char * const theme_names[THEME_COUNT] = {
    "SYMMETRIC / HASH", "PUBLIC KEY", "POST-QUANTUM"
};

/* What the height of the chart is for each of them, see gauge_scale() */
static const char * const theme_scales[THEME_COUNT] = {
    "0.1 to 100 MiB/s", "1 to 3162 ops/s", "1 to 3162 ops/s"
};

/* ----- State -------------------------------------------------------------- */

static int      ready;
static uint16_t fb[W * H];

/* Only rows clip_y0 <= y < clip_y1 are drawn */
static int clip_y0;
static int clip_y1 = H;

/* The large font, bit 9 is the left column */
static uint16_t font2x[95][FONT2_H];

/* The gauge colours of each theme along a list bar and up a chart bar */
static uint16_t bar_lut[THEME_COUNT][BAR_W];
static uint16_t col_lut[THEME_COUNT][CH_H];

static char          info[2][INFO_MAX + 1];
static unsigned long run_number;
static uint32_t      run_start_ms;
static unsigned      result_total;  /* results in a run, 0 if not known */
static unsigned      result_count;  /* results so far in this run */

/* The list: rows[LIST_ROWS] is the newest and rows[0] is the one that
 * scrolls off as it arrives */
static result_t rows[LIST_ROWS + 1];

/* The chart: the height of each bar of this run and of the last one, 0 for
 * none, and the theme it is coloured by */
static unsigned chart_n;
static uint8_t  cur_h[CH_MAX];
static uint8_t  cur_theme[CH_MAX];
static uint8_t  ghost_h[CH_MAX];
static uint8_t  ghost_theme[CH_MAX];
static int      active_col = -1;    /* the bar of the newest result */
static int      boot_col = -1;      /* where the sweep at the start is */
static int      label_theme = -1;

/* The result that used the most stack in this run */
static result_t peak;
static int      have_peak;

/* The animation of the newest result */
static unsigned frame;
static int      scroll_done;

/* ----- Drawing ------------------------------------------------------------ */

static void clip(int y0, int y1)
{
    clip_y0 = y0;
    clip_y1 = y1;
}

/* Fill x0 <= x < x1, y0 <= y < y1 */
static void fill(int x0, int y0, int x1, int y1, uint16_t col)
{
    int x;
    int y;

    if (x0 < 0) {
        x0 = 0;
    }
    if (x1 > W) {
        x1 = W;
    }
    if (y0 < clip_y0) {
        y0 = clip_y0;
    }
    if (y1 > clip_y1) {
        y1 = clip_y1;
    }
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            fb[y * W + x] = col;
        }
    }
}

static int text_width(const char *s, int scale)
{
    int n = (int)strlen(s);

    return (n > 0) ? (n * FONT_ADV - 1) * scale : 0;
}

/* Text with its top left corner at x,y, in the 5x7 font for scale 1 or the
 * large font for scale 2 */
static void draw_text(int x, int y, const char *s, uint16_t col, int scale)
{
    for (; *s != '\0'; s++, x += FONT_ADV * scale) {
        int gx;
        int gy;

        if (*s < 32 || *s > 126) {
            continue;
        }
        for (gy = 0; gy < FONT_H * scale; gy++) {
            int      py = y + gy + FONT_DROP(*s) * scale;
            uint32_t bits;

            if (py < clip_y0 || py >= clip_y1) {
                continue;
            }
            /* Move the left column to bit 15 */
            if (scale == 2) {
                bits = (uint32_t)font2x[*s - 32][gy] << 6;
            }
            else {
                bits = (uint32_t)disp_font5x7[*s - 32][gy] << 11;
            }
            for (gx = 0; bits != 0; gx++, bits = (bits << 1) & 0xFFFFu) {
                if ((bits & 0x8000u) != 0 && x + gx >= 0 && x + gx < W) {
                    fb[py * W + x + gx] = col;
                }
            }
        }
    }
}

/* Text that ends at x */
static void draw_text_r(int x, int y, const char *s, uint16_t col, int scale)
{
    draw_text(x - text_width(s, scale), y, s, col, scale);
}

static void draw_text_c(int y, const char *s, uint16_t col, int scale)
{
    draw_text((W - text_width(s, scale)) / 2, y, s, col, scale);
}

/* The 5x7 font at twice the size. Every pixel becomes four, and where two
 * edges of a pixel meet a diagonal the corner between them follows it
 * (Scale2x), which takes the steps out of the diagonal strokes. */
static void init_font2x(void)
{
    int c;
    int x;
    int y;

    for (c = 0; c < 95; c++) {
        const uint8_t *g = disp_font5x7[c];

        for (y = 0; y < FONT_H; y++) {
            for (x = 0; x < FONT_W; x++) {
                int p     = (g[y] >> (FONT_W - 1 - x)) & 1;
                int up    = (y > 0) ? (g[y - 1] >> (FONT_W - 1 - x)) & 1 : 0;
                int down  = (y < FONT_H - 1) ?
                                (g[y + 1] >> (FONT_W - 1 - x)) & 1 : 0;
                int left  = (x > 0) ? (g[y] >> (FONT_W - x)) & 1 : 0;
                int right = (x < FONT_W - 1) ?
                                (g[y] >> (FONT_W - 2 - x)) & 1 : 0;
                int tl = (left == up && left != down && up != right) ?
                             up : p;
                int tr = (up == right && up != left && right != down) ?
                             right : p;
                int bl = (left == down && left != up && down != right) ?
                             left : p;
                int br = (down == right && left != down && up != right) ?
                             right : p;

                font2x[c][2 * y] |= (uint16_t)(((tl << 1) | tr) <<
                    (FONT2_W - 2 - 2 * x));
                font2x[c][2 * y + 1] |= (uint16_t)(((bl << 1) | br) <<
                    (FONT2_W - 2 - 2 * x));
            }
        }
    }
}

static void init_luts(void)
{
    int t;
    int i;

    for (t = 0; t < THEME_COUNT; t++) {
        for (i = 0; i < BAR_W; i++) {
            bar_lut[t][i] = disp_gauge_colour(&disp_themes[t],
                (float)i / (float)(BAR_W - 1), 1.0f, 0.0f);
        }
        for (i = 0; i < CH_H; i++) {
            col_lut[t][i] = disp_gauge_colour(&disp_themes[t],
                (float)i / (float)(CH_H - 1), 1.0f, 0.0f);
        }
    }
}

/* ----- Header and footer -------------------------------------------------- */

static void draw_header(void)
{
    clip(0, RULE_Y + 1);
    fill(0, 0, W, RULE_Y + 1, COL_BLACK);
    draw_text(MARGIN, LOGO_Y, "wolf", COL_WHITE, 2);
    draw_text(MARGIN + 4 * FONT_ADV * 2, LOGO_Y, "SSL", COL_CYAN, 2);
    draw_text_r(RIGHT, INFO_Y1, info[0], COL_TEXT_DIM, 1);
    draw_text_r(RIGHT, INFO_Y2, info[1], COL_GREY, 1);
    fill(MARGIN, RULE_Y, RIGHT, RULE_Y + 1, COL_RULE);
}

/* What the chart is showing: the kind of algorithm and the range of its
 * scale, or the name of the benchmark before the first result */
static void draw_label(void)
{
    clip(LABEL_Y, LABEL_Y + LABEL_H);
    fill(0, LABEL_Y, W, LABEL_Y + LABEL_H, COL_BLACK);
    if (label_theme < 0) {
        draw_text(MARGIN, LABEL_Y, "WOLFCRYPT BENCHMARK", COL_GREY, 1);
    }
    else {
        draw_text(MARGIN, LABEL_Y, theme_names[label_theme],
            rgb(disp_themes[label_theme].accent), 1);
        draw_text_r(RIGHT, LABEL_Y, theme_scales[label_theme], COL_GREY, 1);
    }
}

/* The progress bar filled to part 0..1 */
static void draw_progress(uint16_t accent, float part)
{
    int lit = MARGIN + (int)(clamp01(part) * (float)BAR_W + 0.5f);

    clip(PROG_Y, PROG_Y + PROG_H);
    fill(MARGIN, PROG_Y, RIGHT, PROG_Y + PROG_H,
        blend565(COL_BLACK, accent, 46));
    fill(MARGIN, PROG_Y, lit, PROG_Y + PROG_H, accent);
}

/* The run number on the left and the result counter on the right. The
 * number of results in a run is known from the second run on. */
static void draw_footer(void)
{
    char  buf[24];
    char *p;

    clip(FOOT_Y, H);
    fill(0, FOOT_Y, W, H, COL_BLACK);

    memcpy(buf, "RUN ", 4);
    disp_put_uint(buf + 4, run_number);
    draw_text(MARGIN, FOOT_Y, buf, COL_GREY, 2);

    if (result_count > 0) {
        p = disp_put_uint(buf, result_count);
        if (result_total >= result_count) {
            *p++ = '/';
            disp_put_uint(p, result_total);
        }
        draw_text_r(RIGHT, FOOT_Y, buf, COL_WHITE, 2);
    }
}

/* ----- Chart -------------------------------------------------------------- */

static int col_x(unsigned i)
{
    return CH_X0 + (int)(i * CH_W / chart_n);
}

/* Draw bar i of the chart h pixels high, over the bar of the last run. A
 * hot bar has a white tip, a marked one is picked out on the base line and
 * sweep 0..255 is how much of the sweep at the start of a run is on it. */
static void draw_col(unsigned i, int h, int hot, int marked, uint32_t sweep)
{
    int x0 = col_x(i);
    int x1 = col_x(i + 1);
    int xb = (x1 - x0 >= 3) ? x1 - 1 : x1;  /* wide bars have a gap */
    int level;

    clip(CH_Y0, CH_Y0 + CH_H + CH_BASE_H);
    for (level = 0; level < CH_H; level++) {
        int      y = CH_Y0 + CH_H - 1 - level;
        uint16_t c = COL_BLACK;

        if (level < ghost_h[i]) {
            c = blend565(c, col_lut[ghost_theme[i]][level], 60);
        }
        if (level < h) {
            c = col_lut[cur_theme[i]][level];
            /* Every other bar is darker, so that bars that touch can be
             * told apart */
            if ((i & 1u) != 0) {
                c = blend565(c, COL_BLACK, 56);
            }
            if (hot && level >= h - 2) {
                c = blend565(c, COL_WHITE, 210);
            }
        }
        if (sweep != 0) {
            c = blend565(c, COL_CYAN, sweep);
        }
        fill(x0, y, xb, y + 1, c);
        fill(xb, y, x1, y + 1, COL_BLACK);
    }
    fill(x0, CH_Y0 + CH_H, x1, CH_Y0 + CH_H + CH_BASE_H,
        marked ? COL_WHITE : COL_RULE);
}

/* Send bars first..last */
static void send_cols(unsigned first, unsigned last)
{
    int x0 = col_x(first);

    lcd2_write(x0, CH_Y0, col_x(last + 1) - x0, CH_H + CH_BASE_H, fb);
}

static int bar_height(float gauge)
{
    return CH_BAR_MIN + (int)(clamp01(gauge) * (float)(CH_H - CH_BAR_MIN) +
        0.5f);
}

/* ----- List --------------------------------------------------------------- */

/* The bar under a row with its top at y, filled to part 0..1. lit 0..1 is
 * how far the row is picked out as the newest. */
static void draw_row_bar(const result_t *r, int y, float lit, float part)
{
    uint16_t track = blend565(COL_BLACK, rgb(disp_themes[r->theme].accent),
                         40);
    uint32_t alpha = 105u + (uint32_t)(lit * 150.0f);
    int      end = (int)(clamp01(part) * (float)BAR_W + 0.5f);
    int      x;
    int      row;

    for (row = y + ROW_BAR_Y; row < y + ROW_BAR_Y + ROW_BAR_H; row++) {
        if (row < clip_y0 || row >= clip_y1) {
            continue;
        }
        for (x = 0; x < BAR_W; x++) {
            fb[row * W + MARGIN + x] = (x < end) ?
                blend565(COL_BLACK, bar_lut[r->theme][x], alpha) : track;
        }
    }
}

static void draw_row(const result_t *r, int y, float lit, float part)
{
    uint16_t accent = rgb(disp_themes[r->theme].accent);
    uint32_t alpha = (uint32_t)(lit * 255.0f);
    uint16_t text = blend565(COL_TEXT_DIM, COL_WHITE, alpha);
    uint16_t sub = blend565(blend565(COL_BLACK, accent, 150), accent, alpha);
    uint16_t detail = blend565(COL_DETAIL_DIM, COL_GREY, alpha);
    char     buf[24];
    char    *p;

    if (r->title[0] == '\0') {
        return;
    }

    /* A block at the left edge picks out the newest row */
    fill(0, y + ROW_TITLE_Y, 3, y + ROW_SUB_Y + FONT_H,
        blend565(COL_BLACK, accent, alpha));

    draw_text(MARGIN, y + ROW_TITLE_Y, r->title, text, 2);
    disp_format_value(r->value, buf);
    draw_text_r(RIGHT, y + ROW_TITLE_Y, buf, text, 2);

    draw_text(MARGIN, y + ROW_SUB_Y, r->sub, sub, 1);
    draw_text_r(RIGHT, y + ROW_SUB_Y, disp_unit_names[r->unit], sub, 1);
    if (r->has_stack) {
        memcpy(buf, "stack ", 6);
        p = disp_put_uint(buf + 6, r->stack);
        memcpy(p, " B", 3);
        draw_text_r(STACK_RIGHT, y + ROW_SUB_Y, buf, detail, 1);
    }

    draw_row_bar(r, y, lit, part);
}

/* The list with the newest row scroll 0..1 of the way in and its bar filled
 * to part 0..1. The row before it stops being picked out as it moves up. */
static void draw_list(float scroll, float part)
{
    int shift = (int)((1.0f - scroll) * (float)ROW_H + 0.5f);
    int k;

    clip(LIST_Y, LIST_Y + LIST_H);
    fill(0, LIST_Y, W, LIST_Y + LIST_H, COL_BLACK);
    for (k = 0; k <= LIST_ROWS; k++) {
        float lit = 0.0f;

        if (k == LIST_ROWS) {
            lit = 1.0f;
        }
        else if (k == LIST_ROWS - 1) {
            lit = 1.0f - scroll;
        }
        draw_row(&rows[k], LIST_Y + (k - 1) * ROW_H + shift, lit,
            (k == LIST_ROWS) ? part : rows[k].gauge);
    }
}

/* What the list shows between runs: how long the run took and the result
 * that used the most stack */
static void draw_summary(void)
{
    uint16_t accent = rgb(disp_themes[THEME_PQ].accent);
    uint32_t secs = (board_millis() - run_start_ms + 500u) / 1000u;
    char     buf[48];
    char    *p;

    clip(LIST_Y, LIST_Y + LIST_H);
    fill(0, LIST_Y, W, LIST_Y + LIST_H, COL_BLACK);

    memcpy(buf, "RUN ", 4);
    p = disp_put_uint(buf + 4, run_number);
    memcpy(p, " COMPLETE", 10);
    draw_text_c(LIST_Y + 4, buf, COL_WHITE, 2);

    p = disp_put_uint(buf, result_count);
    memcpy(p, " results in ", 12);
    p = disp_put_uint(p + 12, secs / 60u);
    *p++ = ':';
    *p++ = (char)('0' + (secs % 60u) / 10u);
    *p++ = (char)('0' + (secs % 60u) % 10u);
    *p = '\0';
    draw_text_c(LIST_Y + 26, buf, accent, 1);

    if (have_peak) {
        draw_text_c(LIST_Y + 46, "PEAK STACK", COL_GREY, 1);
        p = disp_put_uint(buf, peak.stack);
        memcpy(p, " bytes", 7);
        draw_text_c(LIST_Y + 58, buf, COL_WHITE, 2);

        buf[0] = '\0';
        strcat(buf, peak.title);
        if (peak.sub[0] != '\0') {
            strcat(buf, " ");
            strcat(buf, peak.sub);
        }
        draw_text_c(LIST_Y + 80, buf, rgb(disp_themes[peak.theme].accent),
            1);
    }
}

/* ----- API ---------------------------------------------------------------- */

void display2_init(void)
{
    if (lcd2_init() != 0) {
        return;
    }
    init_font2x();
    init_luts();
    chart_n = CH_DEFAULT;

    /* Clear the panel before the backlight comes on */
    memset(fb, 0, sizeof(fb));
    lcd2_write(0, 0, W, H, fb);
    lcd2_backlight(1);
    ready = 1;
}

void display2_info(const char *line1, const char *line2)
{
    memset(info, 0, sizeof(info));
    strncpy(info[0], line1, INFO_MAX);
    strncpy(info[1], line2, INFO_MAX);
}

void display2_run_start(unsigned long run, const disp_kept_t *last)
{
    unsigned total = last->results;
    unsigned i;

    if (!ready) {
        return;
    }

    /* The bars of the last run of this build stay on the chart, dimmed */
    memcpy(ghost_h, last->bar_h, sizeof(ghost_h));
    memcpy(ghost_theme, last->bar_theme, sizeof(ghost_theme));
    memset(cur_h, 0, sizeof(cur_h));
    memset(rows, 0, sizeof(rows));

    run_number   = run;
    run_start_ms = board_millis();
    result_total = total;
    result_count = 0;
    have_peak    = 0;
    active_col   = -1;
    boot_col     = -1;
    label_theme  = -1;

    /* Once the number of results is known the chart is as wide as a run */
    chart_n = (total > 0) ? total : CH_DEFAULT;
    if (chart_n > CH_MAX) {
        chart_n = CH_MAX;
    }

    memset(fb, 0, sizeof(fb));
    draw_header();
    draw_label();
    for (i = 0; i < chart_n; i++) {
        draw_col(i, 0, 0, 0, 0);
    }
    draw_progress(COL_CYAN, 0.0f);
    draw_footer();
    lcd2_write(0, 0, W, H, fb);
}

/* The start of a run: a line sweeps across the chart and back with the
 * gauge of the speedometer */
void display2_boot(float t)
{
    float u = clamp01(t / 0.85f);
    float sweep = (u < 0.5f) ? ease_out(u * 2.0f) :
                               1.0f - ease_out((u - 0.5f) * 2.0f);
    int   col = (t >= 1.0f) ? -1 :
                    (int)(sweep * (float)(chart_n - 1) + 0.5f);
    int   lo;
    int   hi;
    int   i;

    if (!ready || col == boot_col) {
        return;
    }

    /* The line fades over three bars either side. Draw from where it was
     * to where it is now. */
    lo = (col >= 0) ? col : boot_col;
    hi = lo;
    if (boot_col >= 0 && boot_col < lo) {
        lo = boot_col;
    }
    if (boot_col > hi) {
        hi = boot_col;
    }
    lo = (lo > 3) ? lo - 3 : 0;
    hi = (hi + 3 < (int)chart_n) ? hi + 3 : (int)chart_n - 1;
    for (i = lo; i <= hi; i++) {
        int d = (i > col) ? i - col : col - i;

        draw_col((unsigned)i, 0, 0, 0,
            (col >= 0 && d <= 3) ? (uint32_t)(220 - 60 * d) : 0u);
    }
    send_cols((unsigned)lo, (unsigned)hi);
    boot_col = col;
}

/* A result has been measured, display2_animate() brings it in */
void display2_result(const result_t *r, unsigned index)
{
    if (!ready) {
        return;
    }
    result_count = index;

    memmove(&rows[0], &rows[1], sizeof(rows[0]) * LIST_ROWS);
    rows[LIST_ROWS] = *r;

    if (r->has_stack && (!have_peak || r->stack > peak.stack)) {
        peak = *r;
        have_peak = 1;
    }

    /* The bar of the result before this one is no longer the newest */
    if (active_col >= 0) {
        draw_col((unsigned)active_col, cur_h[active_col], 0, 0, 0);
        send_cols((unsigned)active_col, (unsigned)active_col);
    }
    active_col = -1;
    if (index >= 1 && index <= chart_n) {
        active_col = (int)index - 1;
        cur_h[active_col] = (uint8_t)bar_height(r->gauge);
        cur_theme[active_col] = r->theme;
    }

    if (r->theme != label_theme) {
        label_theme = r->theme;
        draw_label();
        lcd2_write(0, LABEL_Y, W, LABEL_H, fb);
    }

    draw_progress(rgb(disp_themes[r->theme].accent),
        (result_total >= index) ? (float)index / (float)result_total : 0.0f);
    lcd2_write(0, PROG_Y, W, PROG_H, fb);
    draw_footer();
    lcd2_write(W / 2, FOOT_Y, W / 2, FONT2_H, fb);

    frame = 0;
    scroll_done = 0;
}

/* Called for each frame of the animation of a result. The
 * list scrolls the new row in first, then its bar and the bar on the chart
 * grow with the gauge. */
void display2_animate(float t)
{
    const result_t *r = &rows[LIST_ROWS];
    float scroll = ease_out(clamp01(t / SCROLL_PART));
    float grow = clamp01(ease_out_back(clamp01((t - 0.08f) / 0.72f)));

    if (!ready) {
        return;
    }
    frame++;

    if (active_col >= 0) {
        draw_col((unsigned)active_col,
            CH_BAR_MIN + (int)(grow * (float)(cur_h[active_col] -
                CH_BAR_MIN) + 0.5f), t < 1.0f, 1, 0);
        send_cols((unsigned)active_col, (unsigned)active_col);
    }

    if (!scroll_done) {
        /* The list is a lot to send: every other frame until it is home */
        if (scroll >= 1.0f || (frame & 1u) != 0) {
            draw_list(scroll, r->gauge * grow);
            lcd2_write(0, LIST_Y, W, LIST_H, fb);
            scroll_done = (scroll >= 1.0f);
        }
    }
    else {
        int y = LIST_Y + (LIST_ROWS - 1) * ROW_H;

        clip(LIST_Y, LIST_Y + LIST_H);
        draw_row_bar(r, y, 1.0f, r->gauge * grow);
        lcd2_write(0, y + ROW_BAR_Y, W, ROW_BAR_H, fb);
    }
}

/* The pause between runs: the summary of the run in place of the list. The
 * chart is kept for the next run of this build. */
void display2_idle_start(disp_kept_t *last)
{
    if (!ready) {
        return;
    }
    if (result_count > 0) {
        memcpy(last->bar_h, cur_h, sizeof(cur_h));
        memcpy(last->bar_theme, cur_theme, sizeof(cur_theme));
    }
    if (active_col >= 0) {
        draw_col((unsigned)active_col, cur_h[active_col], 0, 0, 0);
        send_cols((unsigned)active_col, (unsigned)active_col);
        active_col = -1;
    }
    draw_summary();
    lcd2_write(0, LIST_Y, W, LIST_H, fb);
}

/* The progress bar runs down to the next run */
void display2_idle(float t)
{
    if (!ready) {
        return;
    }
    draw_progress(rgb(disp_themes[THEME_PQ].accent), 1.0f - t);
    lcd2_write(0, PROG_Y, W, PROG_H, fb);
}
