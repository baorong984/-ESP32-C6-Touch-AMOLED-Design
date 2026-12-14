idf_component_register(
    SRCS "pet_link.c"
    INCLUDE_DIRS "include"
    REQUIRES pet_ui pet_atlas pet_font pet_icon pet_crc json esp_driver_usb_serial_jtag esp_timer log
)
