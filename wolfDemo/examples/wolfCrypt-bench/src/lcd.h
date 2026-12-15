/* lcd.h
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

/* Panel drivers for the MIKROE IPS Display 3 Click (GC9107, 128x115) and
 * IPS Display 2 Click (ST7789V2, 240x240) */

#ifndef WOLFDEMO_LCD_H
#define WOLFDEMO_LCD_H

#include <stdint.h>

#ifdef WOLFDEMO_DISPLAY3
/* The IPS Display 3 Click. The panel is a 128 pixel circle with the bottom
 * 13 rows cut off. */
#define LCD_WIDTH   128
#define LCD_HEIGHT  115

/* Bring up SPI1 and the panel, backlight off. Returns 0 on success. */
int  lcd_init(void);

/* Send a whole frame of LCD_WIDTH x LCD_HEIGHT RGB565 pixels, top row first.
 * The pixels are byte-swapped in place for the panel, so the buffer has to
 * be drawn again before the next call. Blocks for about 12 ms. */
void lcd_present(uint16_t *frame);

void lcd_backlight(int on);
#endif

#ifdef WOLFDEMO_DISPLAY2
/* The IPS Display 2 Click */
#define LCD2_WIDTH  240
#define LCD2_HEIGHT 240

/* Bring up SPI1 and the panel, backlight off. Returns 0 on success. */
int  lcd2_init(void);

/* Send the w x h pixels at x,y of a frame of LCD2_WIDTH x LCD2_HEIGHT RGB565
 * pixels. The frame is not changed. Blocks for about 0.4 ms per 1000
 * pixels. */
void lcd2_write(int x, int y, int w, int h, const uint16_t *frame);

void lcd2_backlight(int on);
#endif

#endif /* WOLFDEMO_LCD_H */
