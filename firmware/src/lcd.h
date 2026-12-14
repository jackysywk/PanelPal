#pragma once

#include <stdint.h>

#define LCD_H_RES 320
#define LCD_V_RES 240

void lcd_init(void);

/* 320x240 RGB565 framebuffer, drawn by ui.c then pushed with lcd_flush(). */
uint16_t *lcd_framebuffer(void);

/* Push the whole framebuffer. Blocks until the SPI transfer completed. */
void lcd_flush(void);

void lcd_backlight(int percent);

/* Colour space of the panel, 0..3: bit0 = BGR element order (MADCTL bit 3),
 * bit1 = invert the whole picture (INVON). The ILI9341 datasheet does not say
 * which combination a given module is wired for, so we sweep both knobs with
 * tools/color-scan.py and a labelled colour card. */
void lcd_set_color_mode(unsigned mode);
