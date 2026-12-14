/* Capacitive touch on the BOX-3 (GT911). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#include "lcd.h"
#include "panel.h"

typedef struct {
    int16_t x;       /* mapped to screen coordinates */
    int16_t y;
    int16_t raw_x;   /* straight off the controller */
    int16_t raw_y;
    int16_t size;
    uint8_t status;  /* raw 0x814E byte */
    uint8_t points;
    bool down;     /* finger is on the glass right now */
    bool pressed;  /* rising edge: it just landed this poll */
} touch_point_t;

/* Hold INT low before lcd_init(): the shared reset latches the GT911 address. */
void touch_prepare(void);

/* Probe and start reading. Call after lcd_init(). */
esp_err_t touch_init(void);

bool touch_present(void);
uint8_t touch_address(void);
uint8_t touch_ack_mask(void);

/* Coordinate transform, same encoding as the display orientation:
 * bit0 = flip x, bit1 = flip y. */
void touch_set_transform(unsigned mode);
unsigned touch_transform(void);

/* Full affine override, in Q8 fixed point:
 *     screen_x = ((swap ? raw_y : raw_x) * ax) >> 8) + bx
 *     screen_y = ((swap ? raw_x : raw_y) * ay) >> 8) + by
 * tools/touch-cal.py derives these numbers from five taps; baking them in here
 * beats guessing which axis is flipped. */
typedef struct {
    int32_t ax;
    int32_t bx;
    int32_t ay;
    int32_t by;
    uint8_t swap_xy;
} touch_affine_t;

void touch_set_affine(const touch_affine_t *affine);
const touch_affine_t *touch_affine(void);

/* Returns the number of points in the report (0 = no new report). */
uint8_t touch_poll(touch_point_t *out);

/* Raw registers as text, for working out whether the controller is really
 * answering or the bus is just floating. */
void touch_diag(char *out, size_t len);
