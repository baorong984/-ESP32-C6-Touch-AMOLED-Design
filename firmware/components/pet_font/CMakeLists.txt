idf_component_register(
    SRCS "pet_font.c" "noto_24.c" "noto_32.c" "noto_48.c" "noto_prism_68.c" "noto_ui_16.c" "noto_ui_24.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl pet_crc
)
