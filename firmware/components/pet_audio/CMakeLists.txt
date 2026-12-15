idf_component_register(
    SRCS "pet_audio.cpp"
    INCLUDE_DIRS "include"
    REQUIRES port_bsp esp_driver_i2s
)
