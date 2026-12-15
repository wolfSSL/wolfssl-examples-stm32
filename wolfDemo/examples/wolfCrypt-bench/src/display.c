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
 * The benchmark results on the board's displays (DISPLAY3=1, DISPLAY2=1):
 * the speedometer on a round IPS Display 3 Click (display3.c) and the
 * results board on a square IPS Display 2 Click (display2.c). Either can be
 * built without the other. This is what they share: the benchmark output
 * and the timing of the animations, the colours and the font.
 *
 * display_putc() is fed every character of UART output. At the end of each
 * benchmark result line the displays animate from the previous result to
 * the new one. It blocks until the animation is over, like the LED bark
 * that follows it, and nothing is drawn while a benchmark is being timed,
 * so the displays do not affect the results.
 */

#include <stdint.h>
#include <string.h>
#include <math.h>

#include "board.h"
#include "display.h"

/* Length of the animation for each result */
#ifndef DISPLAY_ANIM_MS
#define DISPLAY_ANIM_MS     650u
#endif
#define BOOT_ANIM_MS        1100u

/* A frame of an animation takes at least this long. The speedometer takes
 * about as long to send, so the results board is drawn as often with it as
 * without it. */
#define FRAME_MS            12u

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
static unsigned result_index;   /* results so far in this run */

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

/* The end of a frame that started at start */
static void frame_end(uint32_t start)
{
    while (board_millis() - start < FRAME_MS) {
    }
}

void display_init(void)
{
#ifdef WOLFDEMO_DISPLAY3
    display3_init();
#endif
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
    result_index = 0;
    line_len     = 0;
#ifdef WOLFDEMO_DISPLAY3
    display3_run_start(run, build, kept->results);
#else
    (void)build;
#endif
#ifdef WOLFDEMO_DISPLAY2
    display2_run_start(run, kept);
#endif

    start = board_millis();
    do {
        uint32_t frame = board_millis();
        uint32_t elapsed = frame - start;

        t = (elapsed >= BOOT_ANIM_MS) ? 1.0f :
            (float)elapsed / (float)BOOT_ANIM_MS;
#ifdef WOLFDEMO_DISPLAY3
        display3_boot(t);
#endif
#ifdef WOLFDEMO_DISPLAY2
        display2_boot(t);
#endif
        frame_end(frame);
    } while (t < 1.0f);
}

void display_putc(char c)
{
    result_t r;
    uint32_t start;
    float    t;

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

    if (!parse_result(line, &r)) {
        return;
    }
    result_index++;
#ifdef WOLFDEMO_DISPLAY3
    display3_result(&r, result_index);
#endif
#ifdef WOLFDEMO_DISPLAY2
    display2_result(&r, result_index);
#endif

    start = board_millis();
    do {
        uint32_t frame = board_millis();
        uint32_t elapsed = frame - start;

        t = (elapsed >= DISPLAY_ANIM_MS) ? 1.0f :
            (float)elapsed / (float)DISPLAY_ANIM_MS;
#ifdef WOLFDEMO_DISPLAY3
        display3_animate(t);
#endif
#ifdef WOLFDEMO_DISPLAY2
        display2_animate(t);
#endif
        frame_end(frame);
    } while (t < 1.0f);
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
        uint32_t frame = board_millis();

        elapsed = frame - start;
        if (elapsed > ms) {
            elapsed = ms;
        }
#ifdef WOLFDEMO_DISPLAY3
        display3_idle((float)elapsed / (float)ms, elapsed);
#endif
#ifdef WOLFDEMO_DISPLAY2
        display2_idle((float)elapsed / (float)ms);
#endif
        frame_end(frame);
    } while (elapsed < ms);
}
