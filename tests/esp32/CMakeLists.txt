# crosspad-core compiled for the ESP32-S3, warnings and types as the board has
# them (uint32_t is unsigned long there). Nothing here runs:
#
#   idf.py -C tests/esp32 reconfigure
#   ninja -C tests/esp32/build esp-idf/crosspad-core/libcrosspad-core.a
cmake_minimum_required(VERSION 3.16)
get_filename_component(_core "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(EXTRA_COMPONENT_DIRS "${_core}")
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(crosspad_core_esp32)
