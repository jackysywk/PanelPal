# Replaces the CMakeLists.txt that PlatformIO auto-generates for projects that
# use the default `src/` layout. The generated one has no REQUIRES at all, so
# our sources would not see driver/esp_timer headers.
file(GLOB_RECURSE app_sources "${CMAKE_CURRENT_LIST_DIR}/*.c")

idf_component_register(
    SRCS ${app_sources}
    INCLUDE_DIRS "."
    REQUIRES
        driver
        esp_timer
        esp_driver_gpio
        esp_driver_i2c
        esp_driver_i2s
        esp_driver_spi
        esp_driver_ledc
        esp_driver_usb_serial_jtag
        esp_lcd
)
