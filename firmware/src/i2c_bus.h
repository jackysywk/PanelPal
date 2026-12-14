/* The one I2C master everybody shares.
 *
 * The ES8311 codec and the touch controller both sit on SDA 8 / SCL 18, so the
 * bus has to be installed once and handed out, not created per driver.
 */
#pragma once

#include "driver/i2c.h"
#include "esp_err.h"

#define APP_I2C_PORT I2C_NUM_0

/* Idempotent: safe to call from every driver that needs the bus. */
esp_err_t i2c_bus_ensure(void);
