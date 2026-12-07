/* main_aesrace.c
 *
 * Copyright (C) 2026 wolfSSL Inc.
 *
 * Two FreeRTOS tasks of equal priority run hardware AES at the same time, one
 * AES-CBC and one AES-GCM, with STM32_HW_CLOCK_AUTO on the CubeMX/HAL build.
 * Each task does a little unrelated work and sometimes blocks between
 * operations, as a TLS or DTLS task does around its record processing. If the
 * port switches the CRYP/AES clock outside the crypt HW mutex, one task turns
 * the clock off while the other is in a HAL operation, and that operation
 * times out (WC_TIMEOUT_E / bad output). A monitor task reports progress every
 * second and the result after RACE_SECONDS.
 *
 *   make BOARD=h573dk BUILD=cubemx CONFIG=bare TARGET=aesrace \
 *        FREERTOS_DIR=<FreeRTOS-Kernel> flash
 */

#include <stdio.h>
#include <string.h>

#include "board.h"

#include "wolfssl/wolfcrypt/settings.h"
#include "wolfssl/version.h"
#include "wolfssl/wolfcrypt/types.h"
#include "wolfssl/wolfcrypt/wc_port.h"
#include "wolfssl/wolfcrypt/error-crypt.h"
#include "wolfssl/wolfcrypt/aes.h"

#include "FreeRTOS.h"
#include "task.h"

#include "gcm_vectors.h"

#ifndef RACE_SECONDS
#define RACE_SECONDS 60
#endif
/* a task that has not completed an operation for this long is stuck */
#define RACE_STALL_MS 3000

#define TASK_STACK_WORDS 2048

typedef struct {
    const char*       name;
    volatile uint32_t ops;
    volatile uint32_t errors;
    volatile int32_t  firstErr;
    volatile uint32_t firstErrOp;
    uint32_t          seed;
} race_stats_t;

static race_stats_t s_cbc = { "cbc", 0, 0, 0, 0, 0x1234567u };
static race_stats_t s_gcm = { "gcm", 0, 0, 0, 0, 0x89abcdeu };

static byte s_cbcRef[64];

volatile struct {
    uint32_t magic;
    uint32_t cbcOps, cbcErr, gcmOps, gcmErr;
    int32_t  overall;
} g_aesrace_res;

static uint32_t xorshift(uint32_t* s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

/* Non-AES work between operations, then sometimes block, so the other task
 * runs while this one is anywhere in its AES call sequence. */
static void between_ops(race_stats_t* st)
{
    volatile uint32_t spin;
    uint32_t r = xorshift(&st->seed);

    for (spin = 0; spin < (r & 0x7FFu); spin++) {
    }
    if ((r >> 16) % 8u == 0) {
        vTaskDelay(1);
    }
}

static void record_err(race_stats_t* st, int ret)
{
    if (st->errors == 0) {
        st->firstErr = ret;
        st->firstErrOp = st->ops;
    }
    st->errors++;
}

static int cbc_once(const byte* ref)
{
    Aes  aes;
    byte ct[64];
    byte pt[64];
    int  ret;

    ret = wc_AesInit(&aes, NULL, INVALID_DEVID);
    if (ret != 0)
        return ret;
    ret = wc_AesSetKey(&aes, gcm_tc_key, sizeof(gcm_tc_key), gcm_tc_iv,
        AES_ENCRYPTION);
    if (ret == 0)
        ret = wc_AesCbcEncrypt(&aes, ct, gcm_tc3_pt, sizeof(gcm_tc3_pt));
    if (ret == 0 && ref != NULL && XMEMCMP(ct, ref, sizeof(ct)) != 0)
        ret = -1000;
    if (ret == 0 && ref == NULL)
        XMEMCPY(s_cbcRef, ct, sizeof(ct));
    if (ret == 0)
        ret = wc_AesSetKey(&aes, gcm_tc_key, sizeof(gcm_tc_key), gcm_tc_iv,
            AES_DECRYPTION);
    if (ret == 0)
        ret = wc_AesCbcDecrypt(&aes, pt, ct, sizeof(ct));
    if (ret == 0 && XMEMCMP(pt, gcm_tc3_pt, sizeof(pt)) != 0)
        ret = -1001;
    wc_AesFree(&aes);
    return ret;
}

static int gcm_once(void)
{
    Aes  aes;
    byte ct[sizeof(gcm_tc4_pt)];
    byte pt[sizeof(gcm_tc4_pt)];
    byte tag[16];
    int  ret;

    ret = wc_AesInit(&aes, NULL, INVALID_DEVID);
    if (ret != 0)
        return ret;
    ret = wc_AesGcmSetKey(&aes, gcm_tc_key, sizeof(gcm_tc_key));
    if (ret == 0)
        ret = wc_AesGcmEncrypt(&aes, ct, gcm_tc4_pt, sizeof(gcm_tc4_pt),
            gcm_tc_iv, sizeof(gcm_tc_iv), tag, sizeof(tag),
            gcm_tc4_aad, sizeof(gcm_tc4_aad));
    if (ret == 0 && (XMEMCMP(ct, gcm_tc4_ct, sizeof(ct)) != 0 ||
                     XMEMCMP(tag, gcm_tc4_tag, sizeof(tag)) != 0))
        ret = -1002;
    if (ret == 0)
        ret = wc_AesGcmDecrypt(&aes, pt, ct, sizeof(ct),
            gcm_tc_iv, sizeof(gcm_tc_iv), tag, sizeof(tag),
            gcm_tc4_aad, sizeof(gcm_tc4_aad));
    if (ret == 0 && XMEMCMP(pt, gcm_tc4_pt, sizeof(pt)) != 0)
        ret = -1003;
    wc_AesFree(&aes);
    return ret;
}

static void cbc_task(void* arg)
{
    (void)arg;
    for (;;) {
        int ret = cbc_once(s_cbcRef);
        if (ret != 0)
            record_err(&s_cbc, ret);
        s_cbc.ops++;
        between_ops(&s_cbc);
    }
}

static void gcm_task(void* arg)
{
    (void)arg;
    for (;;) {
        int ret = gcm_once();
        if (ret != 0)
            record_err(&s_gcm, ret);
        s_gcm.ops++;
        between_ops(&s_gcm);
    }
}

static void print_stats(const race_stats_t* st)
{
    printf("  %s: ops=%lu errors=%lu", st->name, (unsigned long)st->ops,
        (unsigned long)st->errors);
    if (st->errors != 0) {
        printf(" (first %ld at op %lu)", (long)st->firstErr,
            (unsigned long)st->firstErrOp);
    }
    printf("\n");
}

static void monitor_task(void* arg)
{
    uint32_t sec;
    uint32_t lastCbc = 0, lastGcm = 0;
    TickType_t cbcSeen, gcmSeen;
    int stalled = 0;
    int pass;

    (void)arg;
    cbcSeen = gcmSeen = xTaskGetTickCount();
    for (sec = 1; sec <= RACE_SECONDS; sec++) {
        TickType_t now;
        vTaskDelay(pdMS_TO_TICKS(1000));
        now = xTaskGetTickCount();
        if (s_cbc.ops != lastCbc) {
            lastCbc = s_cbc.ops;
            cbcSeen = now;
        }
        if (s_gcm.ops != lastGcm) {
            lastGcm = s_gcm.ops;
            gcmSeen = now;
        }
        printf("t=%lus\n", (unsigned long)sec);
        print_stats(&s_cbc);
        print_stats(&s_gcm);
        if ((now - cbcSeen) > pdMS_TO_TICKS(RACE_STALL_MS) ||
            (now - gcmSeen) > pdMS_TO_TICKS(RACE_STALL_MS)) {
            printf("  a task made no progress for %u ms\n", RACE_STALL_MS);
            stalled = 1;
            break;
        }
    }

    pass = (!stalled && s_cbc.errors == 0 && s_gcm.errors == 0 &&
            s_cbc.ops > 0 && s_gcm.ops > 0);
    g_aesrace_res.cbcOps = s_cbc.ops;
    g_aesrace_res.cbcErr = s_cbc.errors;
    g_aesrace_res.gcmOps = s_gcm.ops;
    g_aesrace_res.gcmErr = s_gcm.errors;
    g_aesrace_res.overall = pass ? 0 : -1;
    g_aesrace_res.magic = 0xC0DEFEEDu;
    printf("Result: %d (%s)\n", pass ? 0 : -1, pass ? "PASS" : "FAIL");
    printf("Test complete\n");
    vTaskSuspendAll();
    for (;;) {
    }
}

extern void xPortSysTickHandler(void);

void board_rtos_tick(void)
{
    if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) {
        xPortSysTickHandler();
    }
}

void vAssertCalled(const char* file, int line)
{
    taskDISABLE_INTERRUPTS();
    printf("FreeRTOS assert %s:%d\n", file, line);
    for (;;) {
    }
}

void vApplicationMallocFailedHook(void)
{
    vAssertCalled("malloc", 0);
}

void vApplicationStackOverflowHook(TaskHandle_t t, char* name)
{
    (void)t;
    vAssertCalled(name, 0);
}

int main(void)
{
    int ret;

    board_init();
    printf("\n=== AES clock race (two FreeRTOS tasks, HW AES) ===\n");
    printf("Board: %s\n", board_name());
    printf("wolfSSL: %s\n", LIBWOLFSSL_VERSION_STRING);
#ifdef STM32_HW_CLOCK_AUTO
    printf("STM32_HW_CLOCK_AUTO: on\n");
#endif
    printf("Duration: %d s\n", RACE_SECONDS);

    ret = wolfCrypt_Init();
    if (ret == 0)
        ret = cbc_once(NULL);
    if (ret == 0)
        ret = gcm_once();
    if (ret != 0) {
        printf("single-task KAT failed: %d\n", ret);
        printf("Result: %d (FAIL)\nTest complete\n", ret);
        for (;;) {
        }
    }
    printf("single-task KAT: ok\n");

    xTaskCreate(cbc_task, "cbc", TASK_STACK_WORDS, NULL, 1, NULL);
    xTaskCreate(gcm_task, "gcm", TASK_STACK_WORDS, NULL, 1, NULL);
    xTaskCreate(monitor_task, "mon", TASK_STACK_WORDS, NULL, 3, NULL);
    vTaskStartScheduler();

    printf("scheduler exited\n");
    for (;;) {
    }
    return 0;
}
