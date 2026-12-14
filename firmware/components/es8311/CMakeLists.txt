# Vendored from espressif/esp-bsp :: components/es8311 (Apache-2.0).
# Only the CMakeLists is ours: the upstream one pulls in the private
# `package_manager` helper, which PlatformIO does not provide.
idf_component_register(
    SRCS "es8311.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "priv_include"
    # IDF 6 split the `driver` component: gpio/i2c moved to esp_driver_*,
    # but the legacy `driver/i2c.h` this codec uses is still published by the
    # `driver` umbrella component.
    REQUIRES "driver" "esp_driver_gpio" "esp_driver_i2c"
)
