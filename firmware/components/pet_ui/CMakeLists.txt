idf_component_register(
    SRCS "pet_ui.c" "pet_ui_icons.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl pet_font pet_icon
)
