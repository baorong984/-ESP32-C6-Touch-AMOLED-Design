idf_component_register(
    SRCS "pet_atlas.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_partition pet_crc log
)
