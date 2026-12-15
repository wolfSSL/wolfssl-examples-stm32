/* lcd.c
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
 * Panel drivers for two MIKROE clicks, both write-only 4-wire SPI:
 *
 *   IPS Display 3 Click (MIKROE-6542): 0.99" 128x115 round IPS, GC9107
 *   IPS Display 2 Click (MIKROE-6078): 1.54" 240x240 IPS, ST7789V2
 *
 * Each is built in on its own, WOLFDEMO_DISPLAY3 and WOLFDEMO_DISPLAY2, for
 * mikroBUS socket 1 or 2, WOLFDEMO_DISPLAY3_SOCKET and
 * WOLFDEMO_DISPLAY2_SOCKET. They share SPI1:
 *
 *   mikroBUS  Socket 1  Socket 2  Display 3  Display 2
 *   SCK       PA1       PA1       SCK        SCK        SPI1_SCK
 *   MOSI      PA7       PA7       SDI        SDI        SPI1_MOSI
 *   CS        PA0       PA3       CS         CS
 *   INT       PB1       PB2       DC         RS         low = command
 *   PWM       PA8       PA11      BCK                   backlight, high = on
 *   AN        PA2       PA4                  BCK        backlight, high = on
 *   RST       NRST      NRST      RST        RST        the MCU's reset
 *
 * Neither click connects MISO, so the panels cannot be detected. Nothing
 * here fails if they are not fitted.
 */

#include "stm32u5xx_hal.h"

#include "lcd.h"

#ifndef WOLFDEMO_DISPLAY3_SOCKET
#define WOLFDEMO_DISPLAY3_SOCKET 1
#endif
#ifndef WOLFDEMO_DISPLAY2_SOCKET
#define WOLFDEMO_DISPLAY2_SOCKET 2
#endif

/* The pins of each socket: CS, PWM and AN are on port A, INT is on port B */
#define SOCKET1_CS   GPIO_PIN_0     /* PA0 */
#define SOCKET1_INT  GPIO_PIN_1     /* PB1 */
#define SOCKET1_PWM  GPIO_PIN_8     /* PA8 */
#define SOCKET1_AN   GPIO_PIN_2     /* PA2 */
#define SOCKET2_CS   GPIO_PIN_3     /* PA3 */
#define SOCKET2_INT  GPIO_PIN_2     /* PB2 */
#define SOCKET2_PWM  GPIO_PIN_11    /* PA11 */
#define SOCKET2_AN   GPIO_PIN_4     /* PA4 */

#ifdef WOLFDEMO_DISPLAY3
    #if WOLFDEMO_DISPLAY3_SOCKET == 1
        #define LCD_CS_PIN   SOCKET1_CS
        #define LCD_DC_PIN   SOCKET1_INT
        #define LCD_BCK_PIN  SOCKET1_PWM
    #elif WOLFDEMO_DISPLAY3_SOCKET == 2
        #define LCD_CS_PIN   SOCKET2_CS
        #define LCD_DC_PIN   SOCKET2_INT
        #define LCD_BCK_PIN  SOCKET2_PWM
    #else
        #error "WOLFDEMO_DISPLAY3_SOCKET must be 1 or 2"
    #endif
#endif
#ifdef WOLFDEMO_DISPLAY2
    #if WOLFDEMO_DISPLAY2_SOCKET == 1
        #define LCD2_CS_PIN  SOCKET1_CS
        #define LCD2_DC_PIN  SOCKET1_INT
        #define LCD2_BCK_PIN SOCKET1_AN
    #elif WOLFDEMO_DISPLAY2_SOCKET == 2
        #define LCD2_CS_PIN  SOCKET2_CS
        #define LCD2_DC_PIN  SOCKET2_INT
        #define LCD2_BCK_PIN SOCKET2_AN
    #else
        #error "WOLFDEMO_DISPLAY2_SOCKET must be 1 or 2"
    #endif
#endif
#if defined(WOLFDEMO_DISPLAY3) && defined(WOLFDEMO_DISPLAY2) && \
    WOLFDEMO_DISPLAY3_SOCKET == WOLFDEMO_DISPLAY2_SOCKET
    #error "The two displays cannot be in the same mikroBUS socket"
#endif
#define LCD_SCK_PIN      GPIO_PIN_1     /* PA1 */
#define LCD_MOSI_PIN     GPIO_PIN_7     /* PA7 */

/* SPI1 is clocked from PCLK2 (160 MHz), /8 gives 20 MHz. A frame of the
 * IPS Display 3 Click is 29440 bytes, about 12 ms. */
#define LCD_SPI_PRESCALER   SPI_BAUDRATEPRESCALER_8
#define LCD_SPI_TIMEOUT_MS  100u

/* The panel shows rows 13..127 of the controller's 128 line frame memory */
#define LCD_ROW_OFFSET      13u

/* Commands, the same for the GC9107 and the ST7789V2 */
#define CMD_SWRESET  0x01
#define CMD_SLPOUT   0x11
#define CMD_INVOFF   0x20
#define CMD_INVON    0x21
#define CMD_DISPON   0x29
#define CMD_CASET    0x2A
#define CMD_RASET    0x2B
#define CMD_RAMWR    0x2C
#define CMD_MADCTL   0x36
#define CMD_COLMOD   0x3A

/* A panel is its chip select, data/command and backlight pins */
typedef struct {
    uint16_t cs;    /* port A */
    uint16_t dc;    /* port B */
    uint16_t bck;   /* port A */
} lcd_pins_t;

#ifdef WOLFDEMO_DISPLAY3
static const lcd_pins_t lcd_pins = { LCD_CS_PIN, LCD_DC_PIN, LCD_BCK_PIN };
#endif
#ifdef WOLFDEMO_DISPLAY2
static const lcd_pins_t lcd2_pins = { LCD2_CS_PIN, LCD2_DC_PIN, LCD2_BCK_PIN };
#endif

static SPI_HandleTypeDef hspi1;
static int lcd_bus_ready;

#ifdef WOLFDEMO_DISPLAY3
/* Power-on register settings for the ER-TFT0.99-2 panel: each entry is a
 * command, a parameter count and the parameters. 0xFE and 0xEF unlock the
 * vendor registers that follow. The last entries select 16 bits per pixel
 * and the upright, RGB orientation. */
static const uint8_t lcd_init_seq[] = {
    0xFE, 0,
    0xEF, 0,
    0xB0, 1, 0xC0,
    0xB1, 1, 0x80,
    0xB2, 1, 0x2F,
    0xB3, 1, 0x03,
    0xB7, 1, 0x01,
    0xB6, 1, 0x19,
    0xAC, 1, 0xC8,
    0xAB, 1, 0x0F,
    0xB4, 1, 0x04,
    0xA8, 1, 0x07,
    0xB8, 1, 0x08,
    0xE7, 1, 0x5A,
    0xE8, 1, 0x23,
    0xE9, 1, 0x47,
    0xEA, 1, 0x99,
    0xC6, 1, 0x30,
    0xC7, 1, 0x1F,
    0xF0, 14, 0x05, 0x1D, 0x51, 0x2F, 0x85, 0x2A, 0x11,
              0x62, 0x00, 0x07, 0x07, 0x0F, 0x08, 0x1F,
    0xF1, 14, 0x2E, 0x41, 0x62, 0x56, 0xA5, 0x3A, 0x3F,
              0x60, 0x0F, 0x07, 0x0A, 0x18, 0x18, 0x1D,
    CMD_COLMOD, 1, 0x05,
    CMD_MADCTL, 1, 0x00
};

static int lcd_ready;
#endif

/* Start a transfer to a panel: commands have DC low, data has it high */
static void lcd_select(const lcd_pins_t *pins, int is_data)
{
    HAL_GPIO_WritePin(GPIOB, pins->dc,
        is_data ? GPIO_PIN_SET : GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOA, pins->cs, GPIO_PIN_RESET);
}

static void lcd_deselect(const lcd_pins_t *pins)
{
    HAL_GPIO_WritePin(GPIOA, pins->cs, GPIO_PIN_SET);
}

static void lcd_tx(const lcd_pins_t *pins, int is_data, const uint8_t *buf,
    uint16_t len)
{
    lcd_select(pins, is_data);
    (void)HAL_SPI_Transmit(&hspi1, buf, len, LCD_SPI_TIMEOUT_MS);
    lcd_deselect(pins);
}

/* Send a command and its parameters, each in its own chip select frame */
static void lcd_cmd(const lcd_pins_t *pins, uint8_t cmd,
    const uint8_t *params, uint16_t len)
{
    lcd_tx(pins, 0, &cmd, 1);
    if (len > 0) {
        lcd_tx(pins, 1, params, len);
    }
}

/* Send a table of register settings: each entry is a command, a parameter
 * count and the parameters */
static void lcd_cmd_table(const lcd_pins_t *pins, const uint8_t *seq,
    uint32_t size)
{
    uint32_t i = 0;

    while (i < size) {
        uint8_t len = seq[i + 1];

        lcd_cmd(pins, seq[i], &seq[i + 2], len);
        i += 2u + len;
    }
}

/* The pins of a panel, with chip select idle (high) and the backlight off
 * before they become outputs */
static void lcd_pins_init(const lcd_pins_t *pins)
{
    GPIO_InitTypeDef gpio = {0};

    HAL_GPIO_WritePin(GPIOA, pins->cs, GPIO_PIN_SET);
    HAL_GPIO_WritePin(GPIOA, pins->bck, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOB, pins->dc, GPIO_PIN_SET);

    gpio.Pin   = pins->cs | pins->bck;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &gpio);

    gpio.Pin   = pins->dc;
    HAL_GPIO_Init(GPIOB, &gpio);
}

/* SPI1 and the pins, shared by the panels. The chip select of every panel
 * has to be idle before any of them is sent anything. That goes for both
 * sockets, so that a click that is fitted but not built for stays off the
 * bus. */
static int lcd_bus_init(void)
{
    GPIO_InitTypeDef gpio = {0};

    if (lcd_bus_ready) {
        return 0;
    }

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    /* Kernel clock is PCLK2 (reset default) */
    __HAL_RCC_SPI1_CLK_ENABLE();

    gpio.Pin       = LCD_SCK_PIN | LCD_MOSI_PIN;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_NOPULL;
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF5_SPI1;
    HAL_GPIO_Init(GPIOA, &gpio);

    HAL_GPIO_WritePin(GPIOA, SOCKET1_CS | SOCKET2_CS, GPIO_PIN_SET);
    gpio.Pin   = SOCKET1_CS | SOCKET2_CS;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &gpio);

#ifdef WOLFDEMO_DISPLAY3
    lcd_pins_init(&lcd_pins);
#endif
#ifdef WOLFDEMO_DISPLAY2
    lcd_pins_init(&lcd2_pins);
#endif

    /* Mode 0, MSB first, transmit only. A FIFO threshold of four bytes lets
     * the HAL write the pixel data a word at a time. */
    hspi1.Instance               = SPI1;
    hspi1.Init.Mode              = SPI_MODE_MASTER;
    hspi1.Init.Direction         = SPI_DIRECTION_2LINES_TXONLY;
    hspi1.Init.DataSize          = SPI_DATASIZE_8BIT;
    hspi1.Init.CLKPolarity       = SPI_POLARITY_LOW;
    hspi1.Init.CLKPhase          = SPI_PHASE_1EDGE;
    hspi1.Init.NSS               = SPI_NSS_SOFT;
    hspi1.Init.BaudRatePrescaler = LCD_SPI_PRESCALER;
    hspi1.Init.FirstBit          = SPI_FIRSTBIT_MSB;
    hspi1.Init.TIMode            = SPI_TIMODE_DISABLE;
    hspi1.Init.CRCCalculation    = SPI_CRCCALCULATION_DISABLE;
    hspi1.Init.CRCPolynomial     = 0x7;
    hspi1.Init.NSSPMode          = SPI_NSS_PULSE_DISABLE;
    hspi1.Init.NSSPolarity       = SPI_NSS_POLARITY_LOW;
    hspi1.Init.FifoThreshold     = SPI_FIFO_THRESHOLD_04DATA;
    hspi1.Init.MasterKeepIOState = SPI_MASTER_KEEP_IO_STATE_ENABLE;
    if (HAL_SPI_Init(&hspi1) != HAL_OK) {
        return -1;
    }

    lcd_bus_ready = 1;
    return 0;
}

#ifdef WOLFDEMO_DISPLAY3

/* ----- IPS Display 3 Click ------------------------------------------------ */

int lcd_init(void)
{
    if (lcd_bus_init() != 0) {
        return -1;
    }

    /* The panel's reset pin is the MCU's NRST, so it has already had a
     * hardware reset. A software reset as well covers a debugger restarting
     * the MCU without pulsing NRST. */
    lcd_cmd(&lcd_pins, CMD_SWRESET, NULL, 0);
    HAL_Delay(120);

    lcd_cmd_table(&lcd_pins, lcd_init_seq, sizeof(lcd_init_seq));

    lcd_cmd(&lcd_pins, CMD_SLPOUT, NULL, 0);
    HAL_Delay(120);
    lcd_cmd(&lcd_pins, CMD_INVOFF, NULL, 0);
    lcd_cmd(&lcd_pins, CMD_DISPON, NULL, 0);

    lcd_ready = 1;
    return 0;
}

void lcd_present(uint16_t *frame)
{
    static const uint8_t cols[4] = { 0, 0, 0, LCD_WIDTH - 1 };
    static const uint8_t rows[4] = {
        0, LCD_ROW_OFFSET, 0, LCD_ROW_OFFSET + LCD_HEIGHT - 1
    };
    uint32_t i;

    if (!lcd_ready) {
        return;
    }

    /* The panel takes each pixel high byte first */
    for (i = 0; i < (uint32_t)LCD_WIDTH * LCD_HEIGHT; i++) {
        frame[i] = __REV16(frame[i]);
    }

    lcd_cmd(&lcd_pins, CMD_CASET, cols, sizeof(cols));
    lcd_cmd(&lcd_pins, CMD_RASET, rows, sizeof(rows));
    lcd_cmd(&lcd_pins, CMD_RAMWR, (const uint8_t *)frame,
        (uint16_t)(LCD_WIDTH * LCD_HEIGHT * 2));
}

void lcd_backlight(int on)
{
    if (lcd_ready) {
        HAL_GPIO_WritePin(GPIOA, lcd_pins.bck,
            on ? GPIO_PIN_SET : GPIO_PIN_RESET);
    }
}

#endif /* WOLFDEMO_DISPLAY3 */

#ifdef WOLFDEMO_DISPLAY2

/* ----- IPS Display 2 Click ------------------------------------------------ */

/* Which way up the picture is, in degrees clockwise: 0, 90, 180 or 270. The
 * ST7789V2 has 320 lines of frame memory for the panel's 240, so the picture
 * is 80 lines into it when it is turned over. */
#ifndef LCD2_ROTATION
#define LCD2_ROTATION 0
#endif

#if LCD2_ROTATION == 0
    #define LCD2_MADCTL   0x00
    #define LCD2_X_OFFSET 0u
    #define LCD2_Y_OFFSET 0u
#elif LCD2_ROTATION == 90
    #define LCD2_MADCTL   0x60      /* MX, MV */
    #define LCD2_X_OFFSET 0u
    #define LCD2_Y_OFFSET 0u
#elif LCD2_ROTATION == 180
    #define LCD2_MADCTL   0xC0      /* MX, MY */
    #define LCD2_X_OFFSET 0u
    #define LCD2_Y_OFFSET 80u
#elif LCD2_ROTATION == 270
    #define LCD2_MADCTL   0xA0      /* MY, MV */
    #define LCD2_X_OFFSET 80u
    #define LCD2_Y_OFFSET 0u
#else
    #error "LCD2_ROTATION must be 0, 90, 180 or 270"
#endif

/* Pixels are copied to this many at a time to be sent high byte first */
#define LCD2_TX_PIXELS 2048u

/* Power-on register settings for the ER-TFT1.54-2 panel, in the same form
 * as lcd_init_seq[]: porch, gate and power control, then the gamma curves */
static const uint8_t lcd2_init_seq[] = {
    CMD_MADCTL, 1, LCD2_MADCTL,
    CMD_COLMOD, 1, 0x05,
    0xB2, 5, 0x0C, 0x0C, 0x00, 0x33, 0x33,
    0xB7, 1, 0x35,
    0xBB, 1, 0x3A,
    0xC2, 1, 0x01,
    0xC3, 1, 0x19,
    0xC4, 1, 0x20,
    0xC6, 1, 0x0F,
    0xD0, 2, 0xA4, 0xA1,
    0xE0, 14, 0xD0, 0x08, 0x0E, 0x09, 0x09, 0x05, 0x31,
              0x33, 0x48, 0x17, 0x14, 0x15, 0x31, 0x34,
    0xE1, 14, 0xD0, 0x08, 0x0E, 0x09, 0x09, 0x15, 0x31,
              0x33, 0x48, 0x17, 0x14, 0x15, 0x31, 0x34
};

static int lcd2_ready;

int lcd2_init(void)
{
    if (lcd_bus_init() != 0) {
        return -1;
    }

    /* The panel's reset pin is the MCU's NRST, so it has already had a
     * hardware reset */
    lcd_cmd(&lcd2_pins, CMD_SWRESET, NULL, 0);
    HAL_Delay(150);
    lcd_cmd(&lcd2_pins, CMD_SLPOUT, NULL, 0);
    HAL_Delay(120);

    lcd_cmd_table(&lcd2_pins, lcd2_init_seq, sizeof(lcd2_init_seq));

    /* The panel is IPS, which shows the frame memory inverted */
    lcd_cmd(&lcd2_pins, CMD_INVON, NULL, 0);
    lcd_cmd(&lcd2_pins, CMD_DISPON, NULL, 0);

    lcd2_ready = 1;
    return 0;
}

void lcd2_write(int x, int y, int w, int h, const uint16_t *frame)
{
    static uint16_t tx[LCD2_TX_PIXELS];
    static const uint8_t ramwr = CMD_RAMWR;
    uint8_t  win[4];
    uint32_t first;
    uint32_t last;
    uint32_t n = 0;
    int      row;
    int      col;

    if (!lcd2_ready || w <= 0 || h <= 0 || x < 0 || y < 0 ||
            x + w > LCD2_WIDTH || y + h > LCD2_HEIGHT) {
        return;
    }

    /* With the offset the last column or line can be past 255 */
    first = (uint32_t)x + LCD2_X_OFFSET;
    last  = first + (uint32_t)w - 1u;
    win[0] = (uint8_t)(first >> 8);
    win[1] = (uint8_t)first;
    win[2] = (uint8_t)(last >> 8);
    win[3] = (uint8_t)last;
    lcd_cmd(&lcd2_pins, CMD_CASET, win, sizeof(win));
    first = (uint32_t)y + LCD2_Y_OFFSET;
    last  = first + (uint32_t)h - 1u;
    win[0] = (uint8_t)(first >> 8);
    win[1] = (uint8_t)first;
    win[2] = (uint8_t)(last >> 8);
    win[3] = (uint8_t)last;
    lcd_cmd(&lcd2_pins, CMD_RASET, win, sizeof(win));
    lcd_tx(&lcd2_pins, 0, &ramwr, 1);

    /* The pixels go in one chip select frame, high byte first */
    lcd_select(&lcd2_pins, 1);
    for (row = 0; row < h; row++) {
        const uint16_t *src = &frame[(y + row) * LCD2_WIDTH + x];

        for (col = 0; col < w; col++) {
            tx[n++] = (uint16_t)__REV16(src[col]);
            if (n == LCD2_TX_PIXELS) {
                (void)HAL_SPI_Transmit(&hspi1, (const uint8_t *)tx,
                    (uint16_t)(n * 2u), LCD_SPI_TIMEOUT_MS);
                n = 0;
            }
        }
    }
    if (n > 0) {
        (void)HAL_SPI_Transmit(&hspi1, (const uint8_t *)tx,
            (uint16_t)(n * 2u), LCD_SPI_TIMEOUT_MS);
    }
    lcd_deselect(&lcd2_pins);
}

void lcd2_backlight(int on)
{
    if (lcd2_ready) {
        HAL_GPIO_WritePin(GPIOA, lcd2_pins.bck,
            on ? GPIO_PIN_SET : GPIO_PIN_RESET);
    }
}

#endif /* WOLFDEMO_DISPLAY2 */
