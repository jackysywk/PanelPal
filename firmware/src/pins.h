/* ESP32-S3-BOX-3 pin map.
 *
 * Source: espressif/esp-bsp  bsp/esp-box-3/include/bsp/esp-box-3.h
 * (fetched 2026-12-14). Do not guess these numbers.
 */
#pragma once

#include "driver/gpio.h"

/* I2C (ES8311 codec, GT911 touch, ES7210 ADC) */
#define PIN_I2C_SCL          GPIO_NUM_18
#define PIN_I2C_SDA          GPIO_NUM_8

/* I2S to ES8311 (DAC) / from ES7210 (ADC) */
#define PIN_I2S_MCLK         GPIO_NUM_2
#define PIN_I2S_BCLK         GPIO_NUM_17
#define PIN_I2S_WS           GPIO_NUM_45
#define PIN_I2S_DOUT         GPIO_NUM_15
#define PIN_I2S_DIN          GPIO_NUM_16

/* Speaker power amplifier enable (active high) */
#define PIN_PA_EN            GPIO_NUM_46

/* LCD (ILI9341, SPI3) */
#define PIN_LCD_MOSI         GPIO_NUM_6
#define PIN_LCD_SCK          GPIO_NUM_7
#define PIN_LCD_CS           GPIO_NUM_5
#define PIN_LCD_DC           GPIO_NUM_4
#define PIN_LCD_RST          GPIO_NUM_48
#define PIN_LCD_BL           GPIO_NUM_47

/* Touch interrupt / address select (GT911). RST is shared with the LCD. */
#define PIN_LCD_TOUCH_INT    GPIO_NUM_3

/* Buttons */
#define PIN_BTN_CONFIG       GPIO_NUM_0
#define PIN_BTN_MUTE         GPIO_NUM_1
