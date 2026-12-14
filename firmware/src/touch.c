/* Capacitive touch on the BOX-3 (GT911 over the shared I2C bus).
 *
 * No esp_lcd_touch dependency on purpose: we need one register read, and pulling
 * a component in here once already cost us a day of download stalls. The GT911
 * report block is small enough to speak directly:
 *
 *   0x814E  status: bit7 = a fresh report is ready, bits 3:0 = point count
 *   0x814F  point 0: track id, x_lo, x_hi, y_lo, y_hi, size_lo, size_hi, spare
 *
 * Writing 0 to 0x814E acknowledges the report.
 *
 * NB the point block starts one byte earlier than most write-ups say. Reading
 * it from 0x8150 shifts every field by a byte and the coordinates come out as
 * nonsense (0x4500 …), which then clamps to a corner. Read the whole report
 * from 0x814E in one burst instead: status, track id, x, y, size.
 *
 * The touch reset line is shared with the LCD (GPIO48), so whichever pin the
 * controller latches as its I2C address is decided while the LCD resets. We
 * hold INT low through lcd_init() to get the primary address 0x5D, and still
 * probe the alternates in case the latch went the other way.
 */
#include "touch.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "i2c_bus.h"
#include "pins.h"

static const char *TAG = "touch";

#define GT911_ADDR_PRIMARY   0x5D
#define GT911_ADDR_ALTERNATE 0x14
#define TT21100_ADDR         0x2C

#define GT911_REG_STATUS 0x814E
#define GT911_REG_POINT0 0x8150
#define GT911_REG_ID     0x8140

static uint8_t s_addr;
static bool s_gt911;
static bool s_ready;
static bool s_down;
static uint8_t s_transform = PANEL_TOUCH_TRANSFORM;
static uint8_t s_id[4];
static uint8_t s_ack_mask;
static touch_affine_t s_affine = {
    .ax = PANEL_TOUCH_AX,
    .bx = PANEL_TOUCH_BX,
    .ay = PANEL_TOUCH_AY,
    .by = PANEL_TOUCH_BY,
    .swap_xy = PANEL_TOUCH_SWAP,
};

/* ------------------------------------------------------------------ */
/* i2c plumbing                                                        */
/* ------------------------------------------------------------------ */

static esp_err_t probe(uint8_t addr)
{
    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (addr << 1) | I2C_MASTER_WRITE, true);
    i2c_master_stop(cmd);
    const esp_err_t err = i2c_master_cmd_begin(APP_I2C_PORT, cmd, pdMS_TO_TICKS(50));
    i2c_cmd_link_delete(cmd);
    return err;
}

static esp_err_t reg_read(uint16_t reg, uint8_t *buf, size_t len)
{
    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (s_addr << 1) | I2C_MASTER_WRITE, true);
    i2c_master_write_byte(cmd, (uint8_t)(reg >> 8), true);
    i2c_master_write_byte(cmd, (uint8_t)(reg & 0xFF), true);
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (s_addr << 1) | I2C_MASTER_READ, true);
    if (len > 1) {
        i2c_master_read(cmd, buf, len - 1, I2C_MASTER_ACK);
    }
    i2c_master_read_byte(cmd, buf + len - 1, I2C_MASTER_NACK);
    i2c_master_stop(cmd);
    const esp_err_t err = i2c_master_cmd_begin(APP_I2C_PORT, cmd, pdMS_TO_TICKS(50));
    i2c_cmd_link_delete(cmd);
    return err;
}

static esp_err_t reg_write_u8(uint16_t reg, uint8_t value)
{
    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (s_addr << 1) | I2C_MASTER_WRITE, true);
    i2c_master_write_byte(cmd, (uint8_t)(reg >> 8), true);
    i2c_master_write_byte(cmd, (uint8_t)(reg & 0xFF), true);
    i2c_master_write_byte(cmd, value, true);
    i2c_master_stop(cmd);
    const esp_err_t err = i2c_master_cmd_begin(APP_I2C_PORT, cmd, pdMS_TO_TICKS(50));
    i2c_cmd_link_delete(cmd);
    return err;
}

/* ------------------------------------------------------------------ */
/* public                                                              */
/* ------------------------------------------------------------------ */

void touch_prepare(void)
{
    /* Drive INT low and leave it there: the GT911 samples this pin when the
     * shared reset line rises, and low selects the primary address. */
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << PIN_LCD_TOUCH_INT,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
    gpio_set_level(PIN_LCD_TOUCH_INT, 0);
}

esp_err_t touch_init(void)
{
    /* Hand the pin back to the controller (open drain is what the GT911 drives). */
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << PIN_LCD_TOUCH_INT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));

    vTaskDelay(pdMS_TO_TICKS(120)); /* controller boot time after the reset */

    if (probe(GT911_ADDR_PRIMARY) == ESP_OK) {
        s_ack_mask |= 1u;
        s_addr = GT911_ADDR_PRIMARY;
        s_gt911 = true;
    }
    if (probe(GT911_ADDR_ALTERNATE) == ESP_OK) {
        s_ack_mask |= 2u;
        if (s_addr == 0) {
            s_addr = GT911_ADDR_ALTERNATE;
            s_gt911 = true;
        }
    }
    if (probe(TT21100_ADDR) == ESP_OK) {
        s_ack_mask |= 4u;
        if (s_addr == 0) {
            s_addr = TT21100_ADDR;
            s_gt911 = false;
        }
    }
    if (s_addr == 0) {
        ESP_LOGW(TAG, "no touch controller answered (0x5D/0x14/0x2C)");
        return ESP_ERR_NOT_FOUND;
    }

    if (s_gt911) {
        reg_read(GT911_REG_ID, s_id, sizeof(s_id));
        ESP_LOGI(TAG, "GT911 at 0x%02X, id '%c%c%c'", s_addr, s_id[0], s_id[1], s_id[2]);
    } else {
        /* TT21100 needs a different report format; detected but not driven. */
        ESP_LOGW(TAG, "TT21100 at 0x%02X -- not driven yet", s_addr);
    }

    s_ready = true;
    return ESP_OK;
}

bool touch_present(void)
{
    return s_ready;
}

uint8_t touch_address(void)
{
    return s_addr;
}

uint8_t touch_ack_mask(void)
{
    return s_ack_mask;
}

void touch_diag(char *out, size_t len)
{
    if (out == NULL || len == 0) {
        return;
    }
    /* One burst from the status byte through the first point block, so the
     * samples cannot straddle a controller update. */
    uint8_t raw[17] = {0};
    const esp_err_t err = reg_read(GT911_REG_STATUS, raw, sizeof(raw));

    char hex[3 * sizeof(raw) + 1];
    size_t at = 0;
    for (size_t i = 0; i < sizeof(raw) && at + 3 < sizeof(hex); i++) {
        at += (size_t)snprintf(hex + at, sizeof(hex) - at, "%02X", raw[i]);
    }
    hex[at] = '\0';

    snprintf(out, len, "addr=%02X acks=%X err=%d raw=%s",
             s_addr, s_ack_mask, (int)err, hex);
}

void touch_set_transform(unsigned mode)
{
    s_transform = (uint8_t)(mode & 3u);
    /* Plain flips: unit scale, offset from the far edge when flipped. */
    s_affine.swap_xy = 0;
    s_affine.ax = (s_transform & 1u) ? -256 : 256;
    s_affine.bx = (s_transform & 1u) ? (LCD_H_RES - 1) : 0;
    s_affine.ay = (s_transform & 2u) ? -256 : 256;
    s_affine.by = (s_transform & 2u) ? (LCD_V_RES - 1) : 0;
}

unsigned touch_transform(void)
{
    return s_transform;
}

void touch_set_affine(const touch_affine_t *affine)
{
    if (affine == NULL) {
        return;
    }
    s_affine = *affine;
}

const touch_affine_t *touch_affine(void)
{
    return &s_affine;
}

uint8_t touch_poll(touch_point_t *out)
{
    if (!s_ready || !s_gt911 || out == NULL) {
        return 0;
    }

    uint8_t status = 0;
    if (reg_read(GT911_REG_STATUS, &status, 1) != ESP_OK) {
        return 0;
    }
    out->status = status;
    out->points = status & 0x0F;
    out->raw_x = 0;
    out->raw_y = 0;

    if ((status & 0x80) == 0) {
        return 0; /* no new report since the last acknowledge */
    }
    if (out->points > 5) {
        /* A GT911 never reports more than five points: this is bus noise, and
         * the point block that follows is 0xFFFF garbage. */
        reg_write_u8(GT911_REG_STATUS, 0);
        return 0;
    }

    const uint8_t points = status & 0x0F;
    if (points > 0) {
        /* One burst from the status byte so the fields cannot straddle a
         * controller update: status, track id, x lo/hi, y lo/hi, size lo/hi. */
        uint8_t raw[8] = {0};
        if (reg_read(GT911_REG_STATUS, raw, sizeof(raw)) == ESP_OK) {
            int x = raw[2] | (raw[3] << 8);
            int y = raw[4] | (raw[5] << 8);
            out->raw_x = (int16_t)x;
            out->raw_y = (int16_t)y;

            const int xr = s_affine.swap_xy ? y : x;
            const int yr = s_affine.swap_xy ? x : y;
            x = (int)(((int32_t)xr * s_affine.ax) >> 8) + (int)s_affine.bx;
            y = (int)(((int32_t)yr * s_affine.ay) >> 8) + (int)s_affine.by;
            if (x < 0) { x = 0; }
            if (y < 0) { y = 0; }
            if (x >= LCD_H_RES) { x = LCD_H_RES - 1; }
            if (y >= LCD_V_RES) { y = LCD_V_RES - 1; }

            out->x = (int16_t)x;
            out->y = (int16_t)y;
            out->size = (int16_t)(raw[6] | (raw[7] << 8));
            out->pressed = !s_down; /* rising edge */
            out->down = true;
            s_down = true;
        }
    } else {
        out->down = false;
        out->pressed = false;
        out->size = 0;
        s_down = false;
    }

    reg_write_u8(GT911_REG_STATUS, 0); /* ack, or the controller never updates */
    return points;
}
