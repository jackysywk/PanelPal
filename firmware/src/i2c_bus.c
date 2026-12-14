#include "i2c_bus.h"

#include "esp_check.h"
#include "esp_log.h"
#include "pins.h"

static const char *TAG = "i2c";

static bool s_installed;

esp_err_t i2c_bus_ensure(void)
{
    if (s_installed) {
        return ESP_OK;
    }

    const i2c_config_t cfg = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = 100000,
    };
    ESP_RETURN_ON_ERROR(i2c_param_config(APP_I2C_PORT, &cfg), TAG, "i2c_param_config");

    const esp_err_t err = i2c_driver_install(APP_I2C_PORT, I2C_MODE_MASTER, 0, 0, 0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "i2c_driver_install: %s", esp_err_to_name(err));
        return err;
    }

    s_installed = true;
    ESP_LOGI(TAG, "i2c master up (sda=%d scl=%d 100 kHz)", PIN_I2C_SDA, PIN_I2C_SCL);
    return ESP_OK;
}
