/* hw_init.c - STM32H573IIK3Q (STM32H573I-DK), bare-metal CMSIS only
 *
 * Copyright (C) 2026 wolfSSL Inc.
 *
 * Direct-register board init for STM32H573I-DK:
 *   - HSI 64 MHz as SYSCLK (no PLL); VOS0, flash latency 2WS
 *   - USART1 on PA9 (TX) / PA10 (RX) AF7, 115200 8N1, routed to ST-LINK VCP
 *   - Crypto: AES + HASH + RNG + SAES + PKA + DHUK
 *
 * No HAL drivers are pulled in. All state lives directly in MMIO.
 */

#include "stm32h5xx.h"
#include <stdio.h>
#include <stdint.h>

#include "board.h"

/* ---- printf retarget over USART1 -------------------------------------- */
void board_putc(int ch)
{
    while ((USART1->ISR & USART_ISR_TXE_TXFNF) == 0) {
        /* wait for TX FIFO space */
    }
    USART1->TDR = (uint32_t)ch & 0xFFu;
}


/* ---- Clock init ------------------------------------------------------- */
static void clock_init(void)
{
    /* HSI is on by default at reset (64 MHz). Keep it as SYSCLK.
     * Raise the core voltage to VOS0 first: at the reset-default low VOS,
     * 64 MHz with a single wait state is under-specified and causes
     * intermittent flash instruction-fetch bus errors. */
    PWR->VOSCR = (PWR->VOSCR & ~PWR_VOSCR_VOS_Msk) | PWR_VOSCR_VOS_Msk; /* VOS0 */
    while ((PWR->VOSSR & PWR_VOSSR_VOSRDY) == 0u) { }
    /* 2 wait states for flash at 64 MHz / VOS0 (1WS minimum; +1 margin). */
    FLASH->ACR = (FLASH->ACR & ~FLASH_ACR_LATENCY_Msk) | (2u << FLASH_ACR_LATENCY_Pos);

    /* Enable HSI48 -- required as the RNG kernel clock on H5. Without it,
     * the RNG never produces DRDY and wc_GenerateSeed spins forever. */
    RCC->CR |= RCC_CR_HSI48ON;
    while ((RCC->CR & RCC_CR_HSI48RDY) == 0u) {
        /* spin until ready */
    }
}

/* ---- USART1 init ------------------------------------------------------ */
static void uart_init(void)
{
    /* GPIOA clock (AHB2 on H5) + USART1 clock (APB2). */
    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOAEN;
    RCC->APB2ENR |= RCC_APB2ENR_USART1EN;
    (void)RCC->APB2ENR;

    /* PA9 (TX) / PA10 (RX) AF7, USART1 at PCLK2 = 64 MHz. */
    board_common_uart_pin_init(GPIOA, 9u, 10u, 7u);
    board_common_uart_basic_init(USART1, 64000000u, 115200u);
}

/* ---- Public board API ------------------------------------------------- */
void board_init(void)
{
    /* Force-enable FPU CP10/CP11 full access and disable lazy stacking,
     * as on the other H5 boards. */
    SCB->CPACR |= (0xFu << 20);
    FPU->FPCCR &= ~(FPU_FPCCR_LSPEN_Msk);
    __DSB();
    __ISB();

    /* Disable H5 ICACHE -- boot ROM may leave it in an inconsistent state
     * that returns 0xFFFFFFFF for some flash reads. */
    if ((ICACHE->CR & ICACHE_CR_EN) != 0u) {
        ICACHE->CR &= ~ICACHE_CR_EN;
        __DSB();
        __ISB();
    }

    SystemInit();   /* CMSIS template -- vector table + default clocks */
    clock_init();
    uart_init();
    board_common_systick_init(64000000u);
}

uint32_t board_sysclk_hz(void)
{
    return 64000000u;
}


const char *board_name(void)
{
    return "STM32H573I-DK";
}
