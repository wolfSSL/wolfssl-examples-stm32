/* board.h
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

/* wolfDemo board support shared by the test and benchmark entry points */

#ifndef WOLFDEMO_BOARD_H
#define WOLFDEMO_BOARD_H

#include <stdint.h>

#ifndef BUILD_CONFIG_NAME
#define BUILD_CONFIG_NAME "unknown"
#endif

/* Linker script symbols. _Min_Stack_Size is a size, use its address. */
extern uint8_t _end[];             /* end of .bss, start of the heap */
extern uint8_t _estack[];          /* top of the stack */
extern uint8_t _Min_Stack_Size[];  /* stack size */

#ifdef WOLFDEMO_BUILDS
/* builds.c: "make multi" puts WOLFDEMO_BUILDS builds of the benchmark in the
 * flash, WOLFDEMO_BUILD_SIZE bytes apart. Each runs the benchmark once and
 * resets the MCU into the next one. */
#define BUILDS_KEEP_SIZE 512

void          builds_select(void);  /* go to the build that is to run */
unsigned long builds_run(void);     /* the number of the run that starts */
void         *builds_keep(void);    /* BUILDS_KEEP_SIZE bytes that this build
                                     * finds again at its next run, zero at
                                     * its first */
void          builds_next(void);    /* reset into the next build */
#endif

/* hw_init.c */
void     hw_init(void);
int      board_bt2_pressed(void);
uint32_t board_millis(void);

/* leds.c */
void leds_bark(void);
void leds_fade_run(void);

/* display.c, the benchmark on the IPS displays (DISPLAY3=1, DISPLAY2=1) */
void display_init(void);
void display_run_start(unsigned long run, const char *build);
void display_putc(char c);
void display_idle(uint32_t ms);

/* Two lines for the header of the IPS Display 2 Click results board
 * (DISPLAY2=1), at most 23 characters each */
void display_info(const char *line1, const char *line2);

#endif /* WOLFDEMO_BOARD_H */
