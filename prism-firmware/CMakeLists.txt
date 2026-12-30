cmake_minimum_required(VERSION 3.16)

# 仅复用原工程中已验证的板级硬件驱动组件（屏幕/触摸/电源/陀螺仪/RTC），
# 不引入任何桌宠、串口协议、图集或旧 UI 代码。
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_SOURCE_DIR}/../firmware/components/app_bsp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../firmware/components/port_bsp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../firmware/components/pmicpower"
    "${CMAKE_CURRENT_SOURCE_DIR}/../firmware/components/qmi8658"
    "${CMAKE_CURRENT_SOURCE_DIR}/../firmware/components/pcf85063"
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(holo_prism)

# Windows MAX_PATH (260) workaround: gcc 14.2 emits un-normalized `bin/../lib/.../../../../../`
# multilib C++ include paths that exceed 260 chars when LongPathsEnabled=0.
if(CMAKE_HOST_WIN32 AND DEFINED ENV{IDF_TOOLS_PATH})
    set(_rv_cxx_ml "$ENV{IDF_TOOLS_PATH}/tools/riscv32-esp-elf/esp-14.2.0_20251107/riscv32-esp-elf/riscv32-esp-elf/include/c++/14.2.0/riscv32-esp-elf/rv32imac_zicsr_zifencei/ilp32/no-rtti")
    file(TO_CMAKE_PATH "${_rv_cxx_ml}" _rv_cxx_ml)
    if(EXISTS "${_rv_cxx_ml}/bits/error_constants.h")
        idf_build_set_property(CXX_COMPILE_OPTIONS "-isystem;${_rv_cxx_ml}" APPEND)
    endif()
endif()
