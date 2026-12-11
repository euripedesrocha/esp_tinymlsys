cmake_minimum_required(VERSION 3.24)

set(CMAKE_VERIFY_INTERFACE_HEADER_SETS ON)

include($ENV{IDF_PATH}/tools/cmakev2/idf.cmake)
project(esp_benchmark_catch2_tests C CXX ASM)
idf_project_default()
