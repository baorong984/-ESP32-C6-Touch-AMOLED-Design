idf_component_register(
    SRCS "pet_audio.cpp" "pet_sfx_data.c"
    INCLUDE_DIRS "include"
    REQUIRES port_bsp esp_driver_i2s
)
