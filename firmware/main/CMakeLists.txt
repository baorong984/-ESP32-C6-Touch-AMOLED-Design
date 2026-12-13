idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES port_bsp pmicpower qmi8658 app_bsp lvgl__lvgl pet_ui pet_link pet_atlas pet_anim pet_font esp_system espressif__button
)
