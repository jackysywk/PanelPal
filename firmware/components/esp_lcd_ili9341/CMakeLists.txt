# Vendored from espressif/esp-bsp :: components/lcd/esp_lcd_ili9341 (Apache-2.0).
# Only the CMakeLists is ours: upstream pulls in the private `package_manager`.
idf_component_register(
    SRCS "esp_lcd_ili9341.c"
    INCLUDE_DIRS "include"
    REQUIRES "esp_lcd" "esp_driver_gpio"
)

# Upstream generates these from the component manifest (cu_pkg_define_version);
# we vendor the source, so define them here instead.
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    ESP_LCD_ILI9341_VER_MAJOR=2
    ESP_LCD_ILI9341_VER_MINOR=1
    ESP_LCD_ILI9341_VER_PATCH=0
)
