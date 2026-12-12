cmake_minimum_required(VERSION 3.22)

set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../common/esp_freertos_cpp_test_support"
)
include($ENV{IDF_PATH}/tools/cmakev2/idf.cmake)
project(esp_freertos_cpp_catch2_tests C CXX ASM)
idf_project_default()
