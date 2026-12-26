cmake_minimum_required(VERSION 3.16)
project(pet_sim C CXX)

set(CMAKE_C_STANDARD 11)

# LVGL 源码默认取固件工程里组件管理器拉取的那一份，保证预览与真机同版本
if(NOT LVGL_DIR)
  set(LVGL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../firmware/managed_components/lvgl__lvgl)
endif()

if(NOT EXISTS ${LVGL_DIR}/lvgl.h)
  message(FATAL_ERROR
    "未找到 LVGL 源码：${LVGL_DIR}\n"
    "请先在 firmware/ 目录执行一次 idf.py build（组件管理器会拉取 lvgl），\n"
    "或手动指定 -DLVGL_DIR=<lvgl 源码目录>")
endif()

# 让 LVGL 与本工程都用 sim/lv_conf.h
include_directories(${CMAKE_CURRENT_SOURCE_DIR})
add_compile_definitions(LV_CONF_INCLUDE_SIMPLE)

add_subdirectory(${LVGL_DIR} lvgl_build)

set(FW_COMPONENTS ${CMAKE_CURRENT_SOURCE_DIR}/../firmware/components)

add_executable(pet_sim
    main.c
    ${FW_COMPONENTS}/pet_ui/pet_ui.c
    ${FW_COMPONENTS}/pet_ui/pet_ui_icons.c
    ${FW_COMPONENTS}/pet_font/pet_font.c
    ${FW_COMPONENTS}/pet_font/noto_24.c
    ${FW_COMPONENTS}/pet_font/noto_32.c
    ${FW_COMPONENTS}/pet_font/noto_48.c
    ${FW_COMPONENTS}/pet_font/noto_prism_68.c
    ${FW_COMPONENTS}/pet_font/noto_ui_16.c
    ${FW_COMPONENTS}/pet_font/noto_ui_24.c
    ${FW_COMPONENTS}/pet_icon/pet_icon.c
    ${FW_COMPONENTS}/pet_crc/pet_crc.c
    ${FW_COMPONENTS}/pet_guard/pet_guard.c)

target_include_directories(pet_sim PRIVATE
    ${FW_COMPONENTS}/pet_ui/include
    ${FW_COMPONENTS}/pet_font/include
    ${FW_COMPONENTS}/pet_icon/include
    ${FW_COMPONENTS}/pet_crc/include
    ${FW_COMPONENTS}/pet_guard/include)

target_link_libraries(pet_sim PRIVATE lvgl)

file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/out)
