/* builds.c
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
 * The builds of "make multi".
 *
 * wolfCrypt picks its implementation of each algorithm when it is compiled,
 * so comparing them on one board takes a build of the benchmark for each:
 * WOLFDEMO_BUILDS of them, linked WOLFDEMO_BUILD_SIZE bytes apart in the
 * flash. A build runs the benchmark once, notes which build is next and
 * resets the MCU, so every build starts from the same state.
 *
 * A reset always starts the build at the start of the flash. Before it does
 * anything else it looks at the note and jumps to the reset handler of the
 * build that is to run. The note is in RAM that the startup code leaves
 * alone (.kept in the linker script). A reset does not clear RAM, but power
 * on does: then the note is not valid and the first build runs.
 */

#include "stm32u5xx_hal.h"
#include <string.h>

#include "board.h"

#ifdef WOLFDEMO_BUILDS

#define KEPT_MAGIC 0x574D4231u  /* "WMB1" */

typedef struct {
    uint32_t magic;
    uint32_t size;      /* of this, so a new firmware starts again */
    uint32_t next;      /* the build to run after a reset */
    uint32_t next_inv;  /* ~next */
    uint32_t runs;      /* benchmark runs so far, by all the builds */
    uint8_t  keep[WOLFDEMO_BUILDS][BUILDS_KEEP_SIZE];
} kept_t;

static kept_t kept __attribute__((section(".kept")));

static int kept_valid(void)
{
    return kept.magic == KEPT_MAGIC && kept.size == sizeof(kept) &&
        kept.next < WOLFDEMO_BUILDS && kept.next_inv == ~kept.next;
}

static void kept_set_next(uint32_t next)
{
    kept.next     = next;
    kept.next_inv = ~next;
}

static void kept_check(void)
{
    if (!kept_valid()) {
        memset(&kept, 0, sizeof(kept));
        kept.magic = KEPT_MAGIC;
        kept.size  = sizeof(kept);
        kept_set_next(WOLFDEMO_BUILD);
    }
}

/* Called from SystemInit(), before .data and .bss are set up: nothing here
 * may use them */
void builds_select(void)
{
    const uint32_t *vectors;
    uint32_t        entry;

    if (!kept_valid() || kept.next == WOLFDEMO_BUILD) {
        return;
    }

    /* The vector table of the build: its stack pointer, then its reset
     * handler, which is Thumb code in its part of the flash. If there is
     * no build there this one runs instead. */
    vectors = (const uint32_t *)(FLASH_BASE +
        kept.next * (uint32_t)WOLFDEMO_BUILD_SIZE);
    entry = vectors[1];
    if ((entry & 1u) == 0 || entry < (uint32_t)vectors ||
            entry >= (uint32_t)vectors + (uint32_t)WOLFDEMO_BUILD_SIZE) {
        return;
    }

    /* It sets its own stack pointer and vector table */
    ((void (*)(void))entry)();
}

unsigned long builds_run(void)
{
    kept_check();
    /* A reset part way through the run starts this build again */
    kept_set_next(WOLFDEMO_BUILD);
    return ++kept.runs;
}

void *builds_keep(void)
{
    kept_check();
    return kept.keep[WOLFDEMO_BUILD];
}

void builds_next(void)
{
    kept_check();
    kept_set_next((WOLFDEMO_BUILD + 1u) % WOLFDEMO_BUILDS);
    NVIC_SystemReset();
    while (1) {
    }
}

#endif /* WOLFDEMO_BUILDS */
