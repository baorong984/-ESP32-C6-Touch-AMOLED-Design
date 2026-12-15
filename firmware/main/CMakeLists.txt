idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES port_bsp pmicpower qmi8658 pcf85063 pet_cfg pet_audio app_bsp lvgl__lvgl pet_ui pet_link pet_atlas pet_anim pet_font pet_icon pet_guard esp_system espressif__button
)
