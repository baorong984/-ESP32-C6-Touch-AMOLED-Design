idf_component_register(
    SRCS "main.cpp" "prism_scenes.c"
    INCLUDE_DIRS "."
    REQUIRES app_bsp port_bsp pmicpower qmi8658 pcf85063 lvgl__lvgl button driver esp_timer nvs_flash
)
