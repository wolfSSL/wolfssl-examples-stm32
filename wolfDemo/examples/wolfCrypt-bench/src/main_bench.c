/* main_bench.c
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
 * Runs the wolfCrypt benchmark on the wolfDemo board in a loop, with a pause
 * between runs. Output goes to USART1 (the USB-C port) and each line makes
 * the wolf bark on the LED bars. With DISPLAY3=1 an IPS Display 3 Click shows
 * each result as well, and with DISPLAY2=1 an IPS Display 2 Click keeps a
 * board of them. Hold BT2 during reset for the LED-only demo instead.
 *
 * "make multi" puts three builds of this in the flash: standard C, with
 * assembly, and with the STM32 hardware and assembly. Each runs the
 * benchmark once and resets the MCU into the next one, see builds.c.
 */

#include "stm32u5xx_hal.h"
#include <stdio.h>

#include "wolfssl/wolfcrypt/settings.h"
#include "wolfssl/version.h"
#include "wolfssl/wolfcrypt/types.h"
#include "wolfssl/wolfcrypt/mem_track.h"
#include "wolfcrypt/benchmark/benchmark.h"

#include "board.h"

/* Pause between benchmark runs */
#define BENCH_RUN_DELAY_MS 5000

/* What this build uses: its name, for the UART banner and for the header of
 * the results board */
#if defined(WOLFDEMO_HW_ONLY)
    #define BENCH_BUILD_NAME  "HW"
    #define BENCH_ACCEL_DESC  "hardware accelerated"
    #define BENCH_ACCEL_SHORT "HW crypto"
#elif defined(WOLFDEMO_CONFIG_HW) && defined(WOLFDEMO_ARMASM)
    #define BENCH_BUILD_NAME  "HW + ASM"
    #define BENCH_ACCEL_DESC  "hardware accelerated + asm"
    #define BENCH_ACCEL_SHORT "HW crypto + asm"
#elif defined(WOLFDEMO_CONFIG_HW)
    #define BENCH_BUILD_NAME  "HW"
    #define BENCH_ACCEL_DESC  "hardware accelerated"
    #define BENCH_ACCEL_SHORT "HW crypto"
#elif defined(WOLFDEMO_ARMASM)
    #define BENCH_BUILD_NAME  "ASM"
    #define BENCH_ACCEL_DESC  "ASM optimised"
    #define BENCH_ACCEL_SHORT "ASM optimised"
#else
    #define BENCH_BUILD_NAME  "C"
    #define BENCH_ACCEL_DESC  "standard C"
    #define BENCH_ACCEL_SHORT "standard C"
#endif

/* The builds of "make multi", in the order they are in the flash */
#define BENCH_BUILD_NAMES "C, ASM, HW"

#ifdef WOLFDEMO_HW_ONLY
/* What the hardware build of "make multi" runs, as arguments to the
 * benchmark: the algorithms that the AES and HASH peripherals are faster at
 * than the assembly. AES-GCM brings GMAC with it. The rest would be the
 * results of the asm build again, or are slower through the hardware: AES
 * ECB, CTR, CCM and CMAC a block at a time, and most of ECC through the
 * PKA. */
static char *bench_args[] = {
    "benchmark", "-aes-cbc", "-aes-gcm", "-sha256", "-hmac-sha256"
};
#endif

/* current_time stub for benchmark (WOLFSSL_USER_CURRTIME) */
double current_time(int reset)
{
    (void)reset;
    return (double)HAL_GetTick() / 1000.0;
}

int main(void)
{
    unsigned long run = 0;

    hw_init();

    if (board_bt2_pressed()) {
        leds_fade_run();
    }

    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

#ifdef WOLFDEMO_DISPLAY
    display_init();
#endif
#ifdef WOLFDEMO_DISPLAY2
    {
        char mcu[24];

        snprintf(mcu, sizeof(mcu), "STM32U585 @ %lu MHz",
                 (unsigned long)(HAL_RCC_GetSysClockFreq() / 1000000u));
        display_info(mcu, LIBWOLFSSL_VERSION_STRING " " BENCH_ACCEL_SHORT);
    }
#endif

#ifdef HAVE_STACK_SIZE_VERBOSE
    /* Fill the stack with a known pattern so the benchmark can report the
     * peak stack use of each algorithm */
    STACK_SIZE_CHECK_INIT_TOP(_estack, (size_t)_Min_Stack_Size);
#endif

    while (1) {
#ifdef WOLFDEMO_BUILDS
        run = builds_run();
#else
        run++;
#endif

#ifdef WOLFDEMO_DISPLAY
        display_run_start(run, BENCH_BUILD_NAME);
#endif

        /* Clear the terminal and print the banner */
        printf("\x1b[2J\x1b[H");
        printf("\x1b[4m\x1b[97mwolf\x1b[96mSSL \x1b[38;2;255;210;0m"
               "STM32U585 @ %lu MHz, " BENCH_ACCEL_DESC "\x1b[0m\n",
               (unsigned long)(HAL_RCC_GetSysClockFreq() / 1000000u));
        printf("wolfSSL %s (CONFIG=%s), benchmark run %lu\n",
               LIBWOLFSSL_VERSION_STRING, BUILD_CONFIG_NAME, run);
#ifdef WOLFDEMO_BUILDS
        /* For ../bench_dash.py, which shows the builds side by side */
        printf("Build %d of %d: " BENCH_BUILD_NAMES "\n", WOLFDEMO_BUILD + 1,
               WOLFDEMO_BUILDS);
#endif

#ifdef WOLFDEMO_HW_ONLY
        (void)wolfcrypt_benchmark_main(
            (int)(sizeof(bench_args) / sizeof(bench_args[0])), bench_args);
#else
        (void)benchmark_test(NULL);
#endif

#ifdef WOLFDEMO_DISPLAY
        display_idle(BENCH_RUN_DELAY_MS);
#else
        HAL_Delay(BENCH_RUN_DELAY_MS);
#endif

#ifdef WOLFDEMO_BUILDS
        builds_next();
#endif
    }
}
